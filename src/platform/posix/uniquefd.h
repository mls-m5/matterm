#pragma once

// A file descriptor that closes itself, and reading or writing all of a buffer: the few POSIX
// helpers the daemon, the PTY code, the session files and the phone app share. Header-only, so
// that any of them can use it without linking another library.

#include <cerrno>
#include <cstddef>
#include <poll.h>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace posix {

class UniqueFd {
public:
    UniqueFd() = default;
    explicit UniqueFd(int fd) noexcept
        : fd_(fd) {}
    ~UniqueFd() {
        reset();
    }
    UniqueFd(UniqueFd &&other) noexcept
        : fd_(other.release()) {}
    UniqueFd &operator=(UniqueFd &&other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }
    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;

    int get() const noexcept {
        return fd_;
    }
    explicit operator bool() const noexcept {
        return fd_ >= 0;
    }
    // Closes the one held, then holds `fd`.
    void reset(int fd = -1) noexcept {
        if (fd_ >= 0 && fd_ != fd) {
            ::close(fd_);
        }
        fd_ = fd;
    }
    // Gives the descriptor away (no longer closed here).
    int release() noexcept {
        return std::exchange(fd_, -1);
    }

private:
    int fd_ = -1;
};

// Writes all of `bytes`, again after EINTR; a non-blocking descriptor is waited for (briefly,
// each time) when it is full. False on an error.
inline bool writeAll(int fd, std::string_view bytes) {
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto n = ::write(fd, bytes.data() + done, bytes.size() - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN) {
                pollfd out{fd, POLLOUT, 0};
                ::poll(&out, 1, 100);
                continue;
            }
            return false;
        }
        done += std::size_t(n);
    }
    return true;
}

// Reads until `size` bytes are there or the end: the count read (less than `size` only at the
// end), or -1 on an error.
inline long readFull(int fd, char *data, std::size_t size) {
    std::size_t have = 0;
    while (have < size) {
        const auto n = ::read(fd, data + have, size - have);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            break;
        }
        have += std::size_t(n);
    }
    return long(have);
}

} // namespace posix
