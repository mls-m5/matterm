#include "filetransfers.h"

#include "android.h"

#include <SDL.h>
#ifdef __ANDROID__
#include <jni.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <sys/stat.h>
#include <utility>

namespace {

// What the picker gave, filled on Android's UI thread and emptied on the GUI thread.
struct Document {
    int purpose = 0;
    posix::UniqueFd fd;
    std::string name;
    long long size = -1;
};
class Documents {
public:
    void add(Document d) {
        std::lock_guard lock(mutex_);
        waiting_.push_back(std::move(d));
    }
    std::vector<Document> take() {
        std::lock_guard lock(mutex_);
        return std::exchange(waiting_, {});
    }

private:
    std::mutex mutex_;
    std::vector<Document> waiting_;
};
Documents &documents() {
    static Documents d;
    return d;
}

std::string joinPath(const std::string &folder, const std::string &relative) {
    return folder == "/" ? "/" + relative : folder + "/" + relative;
}
std::string baseName(const std::string &path) {
    return path.substr(path.rfind('/') + 1);
}
std::string sizeText(std::uint64_t bytes) {
    const char *units[] = {"B", "kB", "MB", "GB", "TB"};
    double value = double(bytes);
    int unit = 0;
    while (value >= 1000 && unit < 4) {
        value /= 1000;
        ++unit;
    }
    char text[32];
    std::snprintf(text, sizeof text, unit == 0 || value >= 100 ? "%.0f %s" : "%.1f %s", value, units[unit]);
    return text;
}

} // namespace

FileTransfers::FileTransfers(Host host)
    : host_(std::move(host)) {}

void FileTransfers::picked(int purpose, int fd, std::string name, long long size) {
    Document d;
    d.purpose = purpose;
    d.fd.reset(fd);
    d.name = std::move(name);
    d.size = size;
    documents().add(std::move(d));
}

void FileTransfers::commands(std::vector<mobile::Palette::Item> &items) const {
    items.push_back({"Fetch a file from the computer", "fetch"});
    items.push_back({"Send a file to the computer", "send"});
    if (session_ && session_->busy()) {
        items.push_back({"Stop fetching or sending", "files-stop"});
    }
}

bool FileTransfers::run(const std::string &id, const std::string &words) {
    if (id == "fetch") {
        filesAt({}, false);
    }
    else if (id == "send") {
        pickToSend();
    }
    else if (id == "send-path") {
        sendLocalPath(words);
    }
    else if (id == "files-stop") {
        if (session_) {
            session_->cancel();
        }
    }
    else if (id == "fetch-up" || id == "send-up") {
        const auto slash = listedFolder_.rfind('/');
        filesAt(slash == 0 || slash == std::string::npos ? "/" : listedFolder_.substr(0, slash), id == "send-up");
    }
    else if (id == "fetch-dir") {
        filesAt(joinPath(listedFolder_, words), false);
    }
    else if (id == "fetch-file") {
        pickToSave(joinPath(listedFolder_, words));
    }
    else if (id == "send-to") {
        sendInto(words.empty() ? listedFolder_ : joinPath(listedFolder_, words), false);
    }
    else if (id == "send-replace") {
        if (words == "yes") {
            sendInto(replaceFolder_, true);
        }
        else {
            outgoingFd_.reset();
        }
    }
    else {
        return false;
    }
    return true;
}

void FileTransfers::poll() {
    if (session_) {
        session_->poll();
        if (session_ && session_->ended() && !session_->busy()) {
            session_.reset();
        }
    }
    takeDocuments();
}

void FileTransfers::reset() {
    session_.reset();
    outgoingFd_.reset();
    pendingFetch_.clear();
    listedFolder_.clear();
    listedPaths_.clear();
}

// The session for files, opened when first needed (a control connection of its own).
mobile::FileSession *FileTransfers::session() {
    if (!session_ || session_->ended()) {
        session_.reset();
        const int fd = host_.openStream();
        if (fd < 0) {
            host_.note("Not connected to the computer's daemon");
            return nullptr;
        }
        session_ = std::make_unique<mobile::FileSession>(fd);
    }
    return session_.get();
}

// Lists `folder` (empty: where the shown terminal is) in the palette: files to fetch, or
// (`sending`) folders to send the chosen file into.
void FileTransfers::filesAt(const std::string &folder, bool sending) {
    if (folder.empty()) {
        const std::string terminal = host_.terminal();
        const int fd = terminal.empty() ? -1 : host_.openStream();
        if (fd < 0) {
            host_.note("Not connected to the computer's daemon");
            return;
        }
        mtd::GetSessionDetails request;
        request.ids = {terminal};
        host_.call(std::make_unique<mobile::ControlCall>(
            fd, request, [this, sending](std::optional<mtd::ControlReply> reply, const mtd::ControlWelcome &) {
                std::string cwd;
                if (const auto *d = reply ? std::get_if<mtd::SessionDetails>(&*reply) : nullptr) {
                    if (!d->rows.empty()) {
                        cwd = d->rows.front().cwd;
                    }
                }
                if (cwd.empty() || cwd.front() != '/') {
                    host_.note("The daemon did not say where this terminal is");
                    outgoingFd_.reset();
                    return;
                }
                host_.later([this, cwd, sending] { filesAt(cwd, sending); });
            }));
        return;
    }
    auto *files = session();
    if (!files) {
        outgoingFd_.reset();
        return;
    }
    host_.note("Listing " + folder + " ...");
    files->list(folder, [this, sending](std::optional<mobile::FileSession::Listing> listing, const std::string &error) {
        if (!listing) {
            host_.note("Could not list: " + error);
            outgoingFd_.reset();
            return;
        }
        showListing(std::move(*listing), sending);
    });
}

void FileTransfers::showListing(mobile::FileSession::Listing listing, bool sending) {
    listedFolder_ = listing.folder;
    listedPaths_.clear();
    std::vector<mobile::Palette::Item> items;
    if (sending) {
        items.push_back({"Here: " + listing.folder, "send-to"});
    }
    if (listing.folder != "/") {
        items.push_back({".. (the folder above)", sending ? "send-up" : "fetch-up"});
    }
    for (const auto &e : listing.entries) {
        listedPaths_.push_back(e.path);
        if (e.folder) {
            items.push_back({e.path + "/", (sending ? "send-to:" : "fetch-dir:") + e.path});
        }
        else if (!sending) {
            items.push_back({e.path, "fetch-file:" + e.path, {}, {}, sizeText(e.size)});
        }
    }
    if (listing.truncated) {
        items.push_back({"(more files than listed: go into a folder)", "noop"});
    }
    host_.show(std::move(items), (sending ? "Send " + outgoingName_ + " into " : "Fetch from ") + listing.folder);
}

// Progress, at most a few times a second, as a note.
void FileTransfers::progress(const std::string &what, std::uint64_t done, std::uint64_t total) {
    const std::uint64_t now = SDL_GetTicks64();
    if (now - progressAt_ < 300 && done < total) {
        return;
    }
    progressAt_ = now;
    std::string text = what + " " + sizeText(done);
    if (total > 0) {
        text += " of " + sizeText(total) + " (" + std::to_string(done * 100 / total) + "%)";
    }
    host_.note(text);
}

// Fetches `path` into `fd` (a file this phone's user chose).
void FileTransfers::fetchInto(const std::string &path, int fd, const std::string &shownAs) {
    posix::UniqueFd out(fd);
    auto *files = session();
    if (!files) {
        return;
    }
    const std::string name = baseName(path);
    files->download(
        path, out.release(), [this, name](std::uint64_t done, std::uint64_t total) { progress("Fetching " + name, done, total); },
        [this, name, shownAs](const std::string &error) {
            host_.note(error.empty() ? "Fetched " + name + (shownAs.empty() ? std::string() : " to " + shownAs)
                                     : "Could not fetch " + name + ": " + error);
        });
}

// The file to send is chosen (fd and name): where on the computer?
void FileTransfers::outgoing(int fd, const std::string &name, std::uint64_t size) {
    outgoingFd_.reset(fd);
    outgoingName_ = name.empty() ? "file" : name;
    outgoingSize_ = size;
    filesAt({}, true);
}

// `name` in `folder`, as a path relative to the folder listed last (`folder` is that one or one
// under it).
std::string FileTransfers::relativeToListed(const std::string &folder, const std::string &name) const {
    if (folder.size() <= listedFolder_.size()) {
        return name;
    }
    const std::size_t skip = listedFolder_.size() + (listedFolder_ == "/" ? 0 : 1);
    return folder.substr(skip) + "/" + name;
}

// Sends the chosen file into `folder`; one that is there already only after a yes.
void FileTransfers::sendInto(const std::string &folder, bool replace) {
    if (!outgoingFd_) {
        host_.note("No file chosen to send");
        return;
    }
    const std::string relative = relativeToListed(folder, outgoingName_);
    if (!replace && std::find(listedPaths_.begin(), listedPaths_.end(), relative) != listedPaths_.end()) {
        replaceFolder_ = folder;
        host_.ask({"Replace it", "send-replace", outgoingName_ + " is there already. Type yes to replace it:"});
        return;
    }
    auto *files = session();
    if (!files) {
        outgoingFd_.reset();
        return;
    }
    const std::string name = outgoingName_, target = joinPath(folder, name);
    files->upload(
        outgoingFd_.release(), outgoingSize_, target, replace,
        [this, name](std::uint64_t done, std::uint64_t total) { progress("Sending " + name, done, total); },
        [this, name, target](const std::string &error) {
            host_.note(error.empty()       ? "Sent " + name + " to " + target
                       : error == "exists" ? name + " is there already; not replaced"
                                           : "Could not send " + name + ": " + error);
        });
}

void FileTransfers::pickToSend() {
#ifdef __ANDROID__
    android::pickDocument(android::kDocumentSend, {});
#else
    host_.ask({"Send it", "send-path", "File to send (a path on this computer):"});
#endif
}

// A path typed on a computer without the system's file picker.
void FileTransfers::sendLocalPath(const std::string &typed) {
    std::string path = typed;
    if (path.rfind("~/", 0) == 0 && std::getenv("HOME")) {
        path = std::getenv("HOME") + path.substr(1);
    }
    posix::UniqueFd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
    struct stat st {};
    if (!fd || ::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
        host_.note("Not a file here: " + typed);
        return;
    }
    outgoing(fd.release(), baseName(path), std::uint64_t(st.st_size));
}

void FileTransfers::pickToSave(const std::string &remote) {
#ifdef __ANDROID__
    pendingFetch_ = remote;
    android::pickDocument(android::kDocumentSave, baseName(remote));
#else
    // Without the picker: into the Downloads folder (or the app's data), never over a file.
    const char *xdg = std::getenv("XDG_DOWNLOAD_DIR");
    const char *home = std::getenv("HOME");
    const std::string folder = xdg ? std::string(xdg) : home ? std::string(home) + "/Downloads" : host_.downloads;
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const std::string name = baseName(remote);
    std::string target = folder + "/" + name;
    for (int i = 1; std::filesystem::exists(target) && i < 1000; ++i) {
        target = folder + "/" + std::to_string(i) + "-" + name;
    }
    const int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) {
        host_.note("Cannot write " + target);
        return;
    }
    fetchInto(remote, fd, target);
#endif
}

// What the picker answered (Android), on the GUI thread.
void FileTransfers::takeDocuments() {
    for (auto &d : documents().take()) {
        if (!d.fd) {
            if (!d.name.empty()) {
                host_.note("The file picker failed: " + d.name);
            }
            pendingFetch_.clear();
            continue;
        }
        if (d.purpose == android::kDocumentSave && !pendingFetch_.empty()) {
            fetchInto(std::exchange(pendingFetch_, {}), d.fd.release(), d.name);
        }
        else if (d.purpose == android::kDocumentSend) {
            struct stat st {};
            const std::uint64_t size = d.size >= 0                          ? std::uint64_t(d.size)
                                       : ::fstat(d.fd.get(), &st) == 0 ? std::uint64_t(st.st_size)
                                                                         : 0;
            outgoing(d.fd.release(), d.name, size);
        }
        // Else unasked for: closed with d.
    }
}

#ifdef __ANDROID__
// MattermActivity.nativeDocument: the file picker's answer (android/java/.../MattermActivity.java).
extern "C" JNIEXPORT void JNICALL Java_se_laserskold_matterm_MattermActivity_nativeDocument(
    JNIEnv *env, jclass, jint purpose, jint fd, jstring name, jlong size) {
    std::string text;
    if (name) {
        if (const char *chars = env->GetStringUTFChars(name, nullptr)) {
            text = chars;
            env->ReleaseStringUTFChars(name, chars);
        }
    }
    FileTransfers::picked(int(purpose), int(fd), std::move(text), (long long)size);
}
#endif
