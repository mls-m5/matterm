#pragma once

// Handing a daemon's terminals over to a newer daemon (docs/tasks/daemon-handover.md,
// docs/PROTOCOL.md "Handover"). After HandOver/HandOverReady on a control connection, the
// connection carries records: u32 length (little endian, type and payload) | u8 type | payload,
// with descriptors attached (SCM_RIGHTS) to the record they belong to. The format has its own
// version, independent of the control version, because it is what two daemons of different
// versions must both understand; it changes almost never. Unknown record types are skipped.
#include "protocoltime.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mtd::handover {

constexpr std::uint16_t kVersion = 1;
constexpr std::size_t kMaxRecord = (1u << 20) + 4096; // Replay data up to 1 MiB per record.
constexpr std::size_t kMaxReplayData = 1u << 20;
constexpr std::size_t kMaxFds = 4;

enum class Type : std::uint8_t {
    Begin = 0x01,
    Listener = 0x02,
    Terminal = 0x03,
    Replay = 0x04,
    End = 0x05,
    Taken = 0x06,
};

using Deadline = std::chrono::steady_clock::time_point;

// Descriptors received with a record; closed with it unless taken (take()).
class Fds {
public:
    Fds() = default;
    ~Fds() { closeAll(); }
    Fds(Fds &&o) noexcept : fds_(std::move(o.fds_)) { o.fds_.clear(); }
    Fds &operator=(Fds &&o) noexcept;
    Fds(const Fds &) = delete;
    Fds &operator=(const Fds &) = delete;
    void push(int fd) { fds_.push_back(fd); }
    std::size_t size() const { return fds_.size(); }
    // The descriptor at `i`, now the caller's (-1 when there is none).
    int take(std::size_t i);
    void closeAll();

private:
    std::vector<int> fds_;
};

struct Record {
    std::uint8_t type = 0;
    std::string payload;
    Fds fds;
};

// Blocking until `deadline` on a blocking or nonblocking stream socket.
bool send(int socket, Type type, std::string_view payload, const std::vector<int> &fds,
          Deadline deadline, std::string &error);
// Nullopt at the end of the stream (error empty) or on a failure (error set).
std::optional<Record> receive(int socket, Deadline deadline, std::string &error);

struct Begin {
    std::uint32_t pid = 0;
    std::string version; // The giver's version text, for messages.
    std::uint32_t terminals = 0;
};
struct Listener {
    std::string socketPath; // fds: the listening socket, the lock file.
};
struct Terminal {
    std::string id, name;
    bool shared = false;
    std::uint32_t pid = 0;
    std::uint64_t ringEnd = 0;     // The offset after the last output byte.
    std::uint64_t replayStart = 0; // The first retained byte (== ringEnd: none).
    std::string input;             // Accepted, not yet written to the PTY.
    // fds: the PTY master, then the pidfd when there is one.
};
struct Replay {
    std::string id;
    std::uint64_t offset = 0;
    protocol::Time timestamp{};
    std::string bytes;
};

std::string encode(const Begin &);
std::string encode(const Listener &);
std::string encode(const Terminal &);
std::string encode(const Replay &);
std::optional<Begin> decodeBegin(std::string_view);
std::optional<Listener> decodeListener(std::string_view);
std::optional<Terminal> decodeTerminal(std::string_view);
std::optional<Replay> decodeReplay(std::string_view);

} // namespace mtd::handover
