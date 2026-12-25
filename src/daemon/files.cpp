#include "files.h"

#include "framing.h"
#include "message.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mtd {
namespace {

// Folders a listing does not go into: hidden ones (.git, .cache) and the usual heaps of
// dependencies. They are still listed themselves, so that one can be chosen.
bool skipInside(const std::string &name) {
    return name.front() == '.' || name == "node_modules";
}

ControlError failed(const std::string &what, const std::string &path, int error = errno) {
    std::string reason = what + " " + path + ": " + std::strerror(error);
    if (reason.size() > 250) {
        reason = what + " ...: " + std::strerror(error);
    }
    return {ControlErrorCode::FileFailed, reason};
}

class Fd {
public:
    explicit Fd(int fd)
        : fd_(fd) {}
    ~Fd() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    int get() const {
        return fd_;
    }

private:
    int fd_;
};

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
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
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
            if (all.size() >= kMaxListedFiles) {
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
    std::size_t bytes = 1 + 1 + 2 + root.size() + 1 + 2;
    for (auto &e : all) {
        const std::size_t size = 2 + e.path.size() + 1 + 8;
        if (bytes + size > kMaxFrame - 64) {
            replies.back().more = true;
            replies.emplace_back();
            replies.back().folder = root;
            bytes = 1 + 1 + 2 + root.size() + 1 + 2;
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
        return ControlError{ControlErrorCode::FileFailed, request.path.substr(0, 200) + " is not a file"};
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

std::variant<FileWritten, ControlError> writeFile(const WriteFile &request) {
    const std::string part = request.path + ".matterm-part";
    struct stat st {};
    const auto exists = [&] {
        return ::lstat(request.path.c_str(), &st) == 0;
    };
    if (request.begin && !request.overwrite && exists()) {
        return ControlError{ControlErrorCode::FileFailed, "exists"};
    }
    const int flags = O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | (request.begin ? O_CREAT | O_TRUNC : 0);
    const Fd fd(::open(part.c_str(), flags, 0644));
    if (fd.get() < 0) {
        return failed(request.begin ? "cannot create" : "cannot write", part);
    }
    if (::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return ControlError{ControlErrorCode::FileFailed, part.substr(0, 200) + " is not a file"};
    }
    std::size_t written = 0;
    while (written < request.data.size()) {
        const auto n = ::pwrite(fd.get(), request.data.data() + written, request.data.size() - written,
                                off_t(request.offset + written));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return failed("cannot write", part);
        }
        written += std::size_t(n);
    }
    if (::fstat(fd.get(), &st) != 0) {
        return failed("cannot write", part);
    }
    FileWritten reply;
    reply.size = std::uint64_t(st.st_size);
    if (request.end) {
        if (::fsync(fd.get()) != 0) {
            return failed("cannot write", part);
        }
        struct stat other {};
        if (!request.overwrite && ::lstat(request.path.c_str(), &other) == 0) {
            return ControlError{ControlErrorCode::FileFailed, "exists"};
        }
        if (::rename(part.c_str(), request.path.c_str()) != 0) {
            return failed("cannot put in place", request.path);
        }
        reply.done = true;
    }
    return reply;
}

} // namespace mtd
