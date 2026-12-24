#pragma once
#include "ptysessionhost.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace server {
struct RegistryConfig {
    bool persistentSessions = false;
    std::size_t replayBufferBytes = 0;
    std::size_t replayTotalBytes = 64u << 20;
    unsigned maxSessions = 16;
    unsigned maxDetachedSessions = 16;
    protocol::Time detachedTimeout{3600000}; // 0: a detached session never expires
    // Feature bits this host offers besides Replay (a client gets those it asked for).
    // The local daemon sets its "daemon" bit here; the web server leaves it 0.
    std::uint32_t extraFeatures = 0;
};
// Single io_context-thread owner. Authentication/Origin checks happen in the
// HTTP layer before any call to attach. All ids belong to the single owner.
class SessionRegistry {
public:
    struct Transport {
        std::function<void(std::string)> send;
        std::function<void(int)> close;
        // HTTP layer lease callbacks; CPU-only users may leave these empty.
        // transfer is true only for a same-login live attachment replacement.
        std::function<bool(bool transfer)> admit;
        std::function<void()> release;
        std::uint64_t authGeneration = 0;
    };
    struct Attachment {
        std::string id;
        std::uint64_t generation = 0;
    };
    SessionRegistry(RegistryConfig config,
                    ProcessConfig process,
                    protocol::SessionConfig protocolConfig);
    ~SessionRegistry();
    std::optional<Attachment> attach(const protocol::Hello &hello,
                                     Transport transport,
                                     protocol::Time now);
    void onMessage(const Attachment &, std::string_view, protocol::Time now);
    void detach(const Attachment &, protocol::Time now);
    void fail(const Attachment &, protocol::Time now);
    struct TickMetrics {
        std::uint64_t ptyBytes = 0; // Fresh PTY reads only, never replay bytes.
        std::uint64_t windowBlockedSessions =
            0; // Running sessions with zero output budget.
    };
    // Optional metrics are reset per tick; the default path adds no clocks.
    void tick(protocol::Time now, TickMetrics *metrics = nullptr);
    std::optional<protocol::Time> nextDeadline() const;
    void closeAll(protocol::Time now);
    // What a control client may know about a session. No terminal contents.
    struct Info {
        std::string id;
        bool attached = false;
        bool shared = false;      // The owner marked it as visible to the web server (docs/TABS_PLAN.md s11).
        std::uint64_t outputEnd = 0; // Absolute offset of the end of the replay ring.
        std::string name;            // Given by the owner (daemon: SetName); empty: none.
    };
    std::vector<Info> list() const;
    // Pure retained-output inspection. Never attaches, pumps, acknowledges,
    // changes a generation, or performs VT work. Missing/ending IDs => null.
    struct OutputState {
        Info info;
        std::uint64_t oldest = 0;
        std::optional<protocol::Time> newestOutput;
        protocol::Time detachedAt{}; // When a client last left (or it started).
    };
    static constexpr std::size_t kMaxOutputRead = 16u << 10;
    std::optional<OutputState> outputState(const std::string &id) const;
    std::optional<std::string> readOutput(const std::string &id,
                                          std::uint64_t offset,
                                          std::size_t limit) const;
    // Marks a live session shared or private. False for an unknown or ending session.
    bool setShared(const std::string &id, bool shared);
    // Names a live session (the caller validated the text). False for an unknown or ending one.
    bool setName(const std::string &id, const std::string &name);
    // Ends a session's program as a client's Close does (hang up, kill after
    // the grace) and forgets the session when it is gone; an attached client
    // sees the program end. False for an unknown or ending one.
    bool end(const std::string &id, protocol::Time now);
    // Starts a persistent session nobody is attached to yet (the client then attaches
    // with Hello{sessionId}). `workingDirectory` empty: the daemon's own. Nullopt when the
    // registry is full, cannot persist sessions, or the process did not start.
    std::optional<std::string> create(
        const std::string &workingDirectory,
        std::uint16_t columns,
        std::uint16_t rows,
        protocol::Time now,
        const std::vector<std::string> &command = {},
        const std::string &name = {});
    // Process ids of a live session, for asking /proc what it runs.
    struct ProcessIds {
        int shell = 0;
        int foreground = 0;
    };
    std::optional<ProcessIds> processIds(const std::string &id) const;
    // Handing the terminals over to another daemon (docs/tasks/daemon-handover.md).
    struct HandOffSession {
        std::string id, name;
        bool shared = false;
        PtySessionHost::HandOff process; // The caller closes process.pidfd.
        std::uint64_t ringEnd = 0;
    };
    // The persistent sessions whose program runs and is not being ended.
    std::vector<HandOffSession> handOffs() const;
    // The retained output of one of them, oldest first.
    void forEachReplayChunk(
        const std::string &id,
        const std::function<void(std::uint64_t offset,
                                 protocol::Time timestamp,
                                 std::string_view bytes)> &f) const;
    // After the handover: the sessions in `ids` let go of their programs
    // without a signal and are forgotten; their clients are disconnected.
    void releaseHandedOver(const std::vector<std::string> &ids);
    // The receiving side: a session handed over, detached, whose output
    // continues at `replayStart` (appendReplay then adds the retained chunks
    // in order, finishAdopt checks they reach `ringEnd`). False when the id is
    // taken or invalid, or the registry is full.
    bool adopt(const std::string &id,
               const std::string &name,
               bool shared,
               std::unique_ptr<PtyProcess> process,
               std::string input,
               std::uint64_t replayStart,
               protocol::Time now);
    bool appendReplay(const std::string &id,
                      std::uint64_t offset,
                      protocol::Time timestamp,
                      std::string_view bytes);
    void finishAdopt(const std::string &id, std::uint64_t ringEnd);
    std::size_t size() const;
    std::size_t detachedSize() const;
    std::size_t replayCost() const;
    std::size_t tombstoneSize() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace server
