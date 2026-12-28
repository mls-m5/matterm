#include "files.h"

#include "framing.h"
#include "message.h"
#include "uniquefd.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mtd {
namespace {

// Room in an error's reason (ControlError's text is at most 255 bytes).
constexpr std::size_t kMaxReason = 250;

// Folders a listing does not go into: hidden ones (.git, .cache) and the usual heaps of
// dependencies. They are still listed themselves, so that one can be chosen.
bool skipInside(const std::string &name) {
    return name.front() == '.' || name == "node_modules";
}

ControlError failed(const std::string &what, const std::string &path, int error = errno) {
    std::string reason = what + " " + path + ": " + std::strerror(error);
    if (reason.size() > kMaxReason) {
        reason = what + " ...: " + std::strerror(error);
    }
    return {ControlErrorCode::FileFailed, reason};
}

// "<path> is not a file", the path shortened to fit an error's reason.
ControlError notAFile(const std::string &path) {
    return {ControlErrorCode::FileFailed, std::string(protocol::utf8Prefix(path, kMaxReason - 20)) + " is not a file"};
}

using Fd = posix::UniqueFd;

} // namespace

std::vector<FileList> listFiles(const std::string &folder, std::string &error) {
    char resolved[PATH_MAX];
    struct stat st {};
    if (!::realpath(folder.c_str(), resolved) || ::stat(resolved, &st) != 0) {
        error = "cannot open " + folder + ": " + std::strerror(errno);
        return {};
    }
    if (!S_ISDIR(st.st_mode)) {
        error = folder + " is not a folder";
        return {};
    }
    const std::string root = resolved;
    std::vector<FileEntry> all;
    bool truncated = false;
    // The daemon serves every terminal from one thread: a listing may hold it only briefly.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    std::size_t listedBytes = 0;
    std::deque<std::string> folders{""}; // Relative to the root, breadth first.
    while (!folders.empty() && !truncated) {
        const std::string relative = folders.front();
        folders.pop_front();
        const std::string here = relative.empty() ? root : root + "/" + relative;
        DIR *dir = ::opendir(here.c_str());
        if (!dir) {
            if (relative.empty()) {
                error = "cannot open " + root + ": " + std::strerror(errno);
                return {};
            }
            continue; // A folder we may not read: left out.
        }
        std::vector<FileEntry> entries;
        while (const dirent *d = ::readdir(dir)) {
            const std::string name = d->d_name;
            if (name == "." || name == ".." || !protocol::validUtf8(name)) {
                continue;
            }
            const std::string path = relative.empty() ? name : relative + "/" + name;
            if (path.size() > kMaxFilePath - root.size() - 1) {
                continue;
            }
            struct stat link {};
            if (::fstatat(dirfd(dir), d->d_name, &link, AT_SYMLINK_NOFOLLOW) != 0) {
                continue;
            }
            struct stat target = link;
            const bool symlink = S_ISLNK(link.st_mode);
            if (symlink && ::fstatat(dirfd(dir), d->d_name, &target, 0) != 0) {
                continue; // A dangling link.
            }
            if (S_ISDIR(target.st_mode)) {
                entries.push_back({path, true, 0});
                if (!symlink && !skipInside(name)) { // Links to folders are not followed (loops).
                    folders.push_back(path);
                }
            }
            else if (S_ISREG(target.st_mode)) {
                entries.push_back({path, false, std::uint64_t(target.st_size)});
            }
        }
        ::closedir(dir);
        std::sort(entries.begin(), entries.end(), [](const FileEntry &a, const FileEntry &b) {
            return a.folder != b.folder ? a.folder : a.path < b.path;
        });
        for (auto &e : entries) {
            listedBytes += encodedSize(e);
            if (all.size() >= kMaxListedFiles || listedBytes > kMaxListedBytes) {
                truncated = true;
                break;
            }
            all.push_back(std::move(e));
        }
        if (std::chrono::steady_clock::now() > deadline) {
            truncated = truncated || !folders.empty();
            break;
        }
    }
    // Into replies that fit a frame each.
    std::vector<FileList> replies(1);
    replies.back().folder = root;
    std::size_t bytes = encodedSize(replies.back());
    for (auto &e : all) {
        const std::size_t size = encodedSize(e);
        if (bytes + size > kMaxFrame - 64) {
            replies.back().more = true;
            replies.emplace_back();
            replies.back().folder = root;
            bytes = encodedSize(replies.back());
        }
        bytes += size;
        replies.back().entries.push_back(std::move(e));
    }
    replies.back().truncated = truncated;
    return replies;
}

std::variant<FileData, ControlError> readFile(const ReadFile &request) {
    const Fd fd(::open(request.path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    if (fd.get() < 0) {
        return failed("cannot open", request.path);
    }
    struct stat st {};
    if (::fstat(fd.get(), &st) != 0) {
        return failed("cannot read", request.path);
    }
    if (!S_ISREG(st.st_mode)) {
        return notAFile(request.path);
    }
    FileData data;
    data.size = std::uint64_t(st.st_size);
    data.offset = request.offset;
    if (request.offset < data.size) {
        const auto want = std::size_t(std::min<std::uint64_t>(std::min<std::uint64_t>(request.length, kMaxFileChunk),
                                                              data.size - request.offset));
        data.data.resize(want);
        const auto got = ::pread(fd.get(), data.data.data(), want, off_t(request.offset));
        if (got < 0) {
            return failed("cannot read", request.path);
        }
        data.data.resize(std::size_t(got));
    }
    return data;
}

Upload::~Upload() {
    if (!staging.empty()) {
        ::unlink(staging.c_str());
    }
}

namespace {

// The mode a file created with 0644 would have had: the staging file is made 0600 by mkstemp.
mode_t createdMode() {
    static const mode_t mode = [] {
        const mode_t mask = ::umask(022);
        ::umask(mask);
        return mode_t(0644) & ~mask;
    }();
    return mode;
}

// `from` to `to` unless `to` exists, in one step: EEXIST when it does.
int renameNoReplace(const std::string &from, const std::string &to) {
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) {
        return 0;
    }
    if (errno != EINVAL && errno != ENOSYS) {
        return -1;
    }
#endif
    // A file system without it: a hard link fails when the name is taken.
    if (::link(from.c_str(), to.c_str()) != 0) {
        return -1;
    }
    ::unlink(from.c_str());
    return 0;
}

} // namespace

std::variant<FileWritten, ControlError> writeFile(const WriteFile &request, std::unique_ptr<Upload> &upload) {
    if (request.begin) {
        upload.reset(); // This connection's earlier upload, if it never ended: its own file goes.
        if (request.offset != 0) {
            return ControlError{ControlErrorCode::FileFailed, "a file starts at offset 0"};
        }
        struct stat st {};
        if (!request.overwrite && ::lstat(request.path.c_str(), &st) == 0) {
            return ControlError{ControlErrorCode::FileFailed, "exists"};
        }
        const auto slash = request.path.rfind('/');
        const std::string base = slash == std::string::npos ? std::string() : request.path.substr(slash + 1);
        if (slash == std::string::npos || base.empty()) {
            return notAFile(request.path);
        }
        std::string staging = request.path.substr(0, slash + 1) + "." +
                              std::string(protocol::utf8Prefix(base, 200)) + ".matterm-XXXXXX";
        const int fd = ::mkostemp(staging.data(), O_CLOEXEC);
        if (fd < 0) {
            return failed("cannot create", request.path);
        }
        auto fresh = std::make_unique<Upload>();
        fresh->path = request.path;
        fresh->staging = std::move(staging);
        fresh->fd = Fd(fd);
        fresh->overwrite = request.overwrite;
        if (::fchmod(fd, createdMode()) != 0) {
            return failed("cannot create", request.path); // `fresh` removes its file.
        }
        upload = std::move(fresh);
    }
    else if (!upload || upload->path != request.path) {
        // Nothing of this connection's to go on with: no other file is touched.
        return ControlError{ControlErrorCode::FileFailed, "no file is being sent to " +
                                                              std::string(protocol::utf8Prefix(request.path, 200))};
    }
    Upload &u = *upload;
    if (request.offset != u.next) {
        upload.reset();
        return ControlError{ControlErrorCode::FileFailed, "a piece out of order"};
    }
    std::size_t written = 0;
    while (written < request.data.size()) {
        const auto n = ::pwrite(u.fd.get(), request.data.data() + written, request.data.size() - written,
                                off_t(request.offset + written));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            auto error = failed("cannot write", u.path);
            upload.reset();
            return error;
        }
        written += std::size_t(n);
    }
    u.next += written;
    FileWritten reply;
    reply.size = u.next;
    if (request.end) {
        if (::fsync(u.fd.get()) != 0) {
            auto error = failed("cannot write", u.path);
            upload.reset();
            return error;
        }
        const int moved = u.overwrite ? ::rename(u.staging.c_str(), u.path.c_str())
                                      : renameNoReplace(u.staging, u.path);
        if (moved != 0) {
            const int why = errno;
            upload.reset();
            if (why == EEXIST) {
                return ControlError{ControlErrorCode::FileFailed, "exists"};
            }
            return failed("cannot put in place", request.path, why);
        }
        u.staging.clear(); // In place: nothing to remove.
        upload.reset();
        reply.done = true;
    }
    return reply;
}

} // namespace mtd
