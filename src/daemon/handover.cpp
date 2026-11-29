#include "handover.h"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace mtd::handover {
namespace {

int remainingMs(Deadline deadline) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    return left.count() <= 0 ? 0 : int(std::min<long long>(left.count(), 60000));
}

bool wait(int socket, short events, Deadline deadline, std::string &error) {
    for (;;) {
        pollfd p{socket, events, 0};
        const int ms = remainingMs(deadline);
        const int n = ::poll(&p, 1, ms);
        if (n > 0)
            return true;
        if (n < 0 && errno == EINTR)
            continue;
        error = n == 0 ? "timed out" : std::string("poll: ") + std::strerror(errno);
        return false;
    }
}

// Writes all of `data`; the descriptors go with its first byte.
bool sendAll(int socket, std::string_view data, const std::vector<int> &fds, Deadline deadline,
             std::string &error) {
    bool fdsSent = fds.empty();
    while (!data.empty()) {
        if (!wait(socket, POLLOUT, deadline, error))
            return false;
        iovec io{const_cast<char *>(data.data()), data.size()};
        msghdr msg{};
        msg.msg_iov = &io;
        msg.msg_iovlen = 1;
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxFds)]{};
        if (!fdsSent) {
            msg.msg_control = control;
            msg.msg_controllen = CMSG_SPACE(sizeof(int) * fds.size());
            cmsghdr *c = CMSG_FIRSTHDR(&msg);
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            c->cmsg_len = CMSG_LEN(sizeof(int) * fds.size());
            std::memcpy(CMSG_DATA(c), fds.data(), sizeof(int) * fds.size());
        }
        const ssize_t n = ::sendmsg(socket, &msg, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            error = std::string("send: ") + std::strerror(errno);
            return false;
        }
        fdsSent = true;
        data.remove_prefix(std::size_t(n));
    }
    return true;
}

// Reads exactly `size` bytes into `out`; descriptors that come with them are added to `fds`.
// False with an empty error at a clean end before the first byte.
bool receiveAll(int socket, char *out, std::size_t size, Fds &fds, Deadline deadline,
                std::string &error) {
    std::size_t got = 0;
    while (got < size) {
        if (!wait(socket, POLLIN, deadline, error))
            return false;
        iovec io{out + got, size - got};
        msghdr msg{};
        msg.msg_iov = &io;
        msg.msg_iovlen = 1;
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxFds)]{};
        msg.msg_control = control;
        msg.msg_controllen = sizeof control;
        const ssize_t n = ::recvmsg(socket, &msg, MSG_CMSG_CLOEXEC);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            error = std::string("receive: ") + std::strerror(errno);
            return false;
        }
        for (cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
                const std::size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                for (std::size_t i = 0; i < count; ++i) {
                    int fd = -1;
                    std::memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof fd);
                    fds.push(fd);
                }
            }
        }
        if (msg.msg_flags & MSG_CTRUNC) {
            error = "too many descriptors";
            return false;
        }
        if (n == 0) {
            if (got != 0)
                error = "the stream ended inside a record";
            return false;
        }
        got += std::size_t(n);
    }
    return true;
}

class Out {
public:
    void u8(std::uint8_t v) { s_.push_back(char(v)); }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i)
            s_.push_back(char((v >> (8 * i)) & 0xff));
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i)
            s_.push_back(char((v >> (8 * i)) & 0xff));
    }
    void str(std::string_view v) {
        u32(std::uint32_t(v.size()));
        s_.append(v);
    }
    std::string take() { return std::move(s_); }

private:
    std::string s_;
};

class In {
public:
    explicit In(std::string_view s) : s_(s) {}
    std::uint8_t u8() { return std::uint8_t(take(1)[0]); }
    std::uint32_t u32() {
        const auto b = take(4);
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= std::uint32_t(std::uint8_t(b[i])) << (8 * i);
        return v;
    }
    std::uint64_t u64() {
        const auto b = take(8);
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
            v |= std::uint64_t(std::uint8_t(b[i])) << (8 * i);
        return v;
    }
    std::string str(std::size_t max) {
        const auto n = u32();
        if (n > max) {
            ok_ = false;
            return {};
        }
        return std::string(take(n));
    }
    // Fields added by a later version 1 come after ours: they are ignored.
    bool ok() const { return ok_; }

private:
    std::string_view take(std::size_t n) {
        static const char zeros[8] = {};
        if (!ok_ || s_.size() < n) {
            ok_ = false;
            return std::string_view(zeros, n <= 8 ? n : 0);
        }
        const auto r = s_.substr(0, n);
        s_.remove_prefix(n);
        return r;
    }
    std::string_view s_;
    bool ok_ = true;
};

} // namespace

Fds &Fds::operator=(Fds &&o) noexcept {
    if (this != &o) {
        closeAll();
        fds_ = std::move(o.fds_);
        o.fds_.clear();
    }
    return *this;
}
int Fds::take(std::size_t i) {
    if (i >= fds_.size())
        return -1;
    const int fd = fds_[i];
    fds_[i] = -1;
    return fd;
}
void Fds::closeAll() {
    for (const int fd : fds_)
        if (fd >= 0)
            ::close(fd);
    fds_.clear();
}

bool send(int socket, Type type, std::string_view payload, const std::vector<int> &fds,
          Deadline deadline, std::string &error) {
    if (payload.size() + 1 > kMaxRecord || fds.size() > kMaxFds) {
        error = "record too large";
        return false;
    }
    std::string header;
    const auto n = std::uint32_t(payload.size() + 1);
    for (int i = 0; i < 4; ++i)
        header.push_back(char((n >> (8 * i)) & 0xff));
    header.push_back(char(type));
    // The header carries the descriptors, so that the receiver gets them with the record.
    return sendAll(socket, header, fds, deadline, error) &&
           sendAll(socket, payload, {}, deadline, error);
}

std::optional<Record> receive(int socket, Deadline deadline, std::string &error) {
    Record record;
    char header[5];
    if (!receiveAll(socket, header, sizeof header, record.fds, deadline, error))
        return std::nullopt;
    std::uint32_t n = 0;
    for (int i = 0; i < 4; ++i)
        n |= std::uint32_t(std::uint8_t(header[i])) << (8 * i);
    if (n == 0 || n > kMaxRecord) {
        error = "bad record length";
        return std::nullopt;
    }
    record.type = std::uint8_t(header[4]);
    record.payload.resize(n - 1);
    if (n > 1 && !receiveAll(socket, record.payload.data(), n - 1, record.fds, deadline, error)) {
        if (error.empty())
            error = "the stream ended inside a record";
        return std::nullopt;
    }
    return record;
}

std::string encode(const Begin &m) {
    Out o;
    o.u32(m.pid);
    o.str(m.version);
    o.u32(m.terminals);
    return o.take();
}
std::string encode(const Listener &m) {
    Out o;
    o.str(m.socketPath);
    return o.take();
}
std::string encode(const Terminal &m) {
    Out o;
    o.str(m.id);
    o.str(m.name);
    o.u8(m.shared ? 1 : 0);
    o.u32(m.pid);
    o.u64(m.ringEnd);
    o.u64(m.replayStart);
    o.str(m.input);
    return o.take();
}
std::string encode(const Replay &m) {
    Out o;
    o.str(m.id);
    o.u64(m.offset);
    o.u64(std::uint64_t(m.timestamp.count()));
    o.str(m.bytes);
    return o.take();
}
std::optional<Begin> decodeBegin(std::string_view s) {
    In i(s);
    Begin m;
    m.pid = i.u32();
    m.version = i.str(256);
    m.terminals = i.u32();
    return i.ok() ? std::optional(m) : std::nullopt;
}
std::optional<Listener> decodeListener(std::string_view s) {
    In i(s);
    Listener m;
    m.socketPath = i.str(4096);
    return i.ok() ? std::optional(m) : std::nullopt;
}
std::optional<Terminal> decodeTerminal(std::string_view s) {
    In i(s);
    Terminal m;
    m.id = i.str(64);
    m.name = i.str(256);
    m.shared = i.u8() != 0;
    m.pid = i.u32();
    m.ringEnd = i.u64();
    m.replayStart = i.u64();
    m.input = i.str(1u << 20);
    if (!i.ok() || m.replayStart > m.ringEnd)
        return std::nullopt;
    return m;
}
std::optional<Replay> decodeReplay(std::string_view s) {
    In i(s);
    Replay m;
    m.id = i.str(64);
    m.offset = i.u64();
    m.timestamp = protocol::Time(std::int64_t(i.u64()));
    m.bytes = i.str(kMaxReplayData);
    return i.ok() ? std::optional(m) : std::nullopt;
}

} // namespace mtd::handover
