#pragma once

// The phone app's side of the daemon's protocol (docs/PROTOCOL.md "Local daemon") over streams the
// ssh connection carries (SshLink::openStream): one control question at a time, and a terminal as
// the desktop's panes attach to one (a ClientSession). Everything runs on the GUI thread, polled
// every frame; nothing blocks.

#include "clientsession.h"
#include "control.h"
#include "unixchannel.h"
#include "version.h"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace mobile {

inline protocol::Time daemonClock() {
    static const auto begin = std::chrono::steady_clock::now();
    return protocol::Time(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin));
}

// ControlHello, one request, its reply (nothing when the stream ended first).
class ControlCall {
public:
    using Done = std::function<void(std::optional<mtd::ControlReply>, const mtd::ControlWelcome &)>;

    ControlCall(int fd, mtd::ControlRequest request, Done done)
        : channel_(fd), done_(std::move(done)) {
        MessageChannel::Events events;
        events.opened = [this, request] {
            std::string bytes;
            mtd::encode(mtd::ControlRequest(mtd::ControlHello{}), bytes);
            channel_.send(bytes);
            bytes.clear();
            mtd::encode(request, bytes);
            channel_.send(bytes);
        };
        events.message = [this](std::string_view bytes) {
            const auto reply = mtd::decodeReply(bytes);
            if (reply && !welcomed_ && std::holds_alternative<mtd::ControlWelcome>(*reply)) {
                welcomed_ = true;
                welcome_ = std::get<mtd::ControlWelcome>(*reply);
            }
            else {
                finish(reply);
            }
        };
        events.closed = [this](int) { finish(std::nullopt); };
        channel_.setEvents(std::move(events));
    }

    void poll() {
        if (!finished_) {
            channel_.poll();
        }
    }
    bool finished() const {
        return finished_;
    }

private:
    void finish(std::optional<mtd::ControlReply> reply) {
        if (finished_) {
            return;
        }
        finished_ = true;
        channel_.close(1000);
        if (done_) {
            done_(std::move(reply), welcome_);
        }
    }

    UnixSocketChannel channel_;
    Done done_;
    bool welcomed_ = false;
    bool finished_ = false;
    mtd::ControlWelcome welcome_;
};

// One terminal of the daemon (a new one when `id` is empty), from `resumeOffset` on: after a lost
// connection only what was missed comes. `reset` is called before a full replay.
class DaemonTerminal final : public TerminalLink {
public:
    DaemonTerminal(int fd, const std::string &id, std::uint64_t resumeOffset, int columns, int rows,
                   std::function<void()> reset)
        : channel_(fd), session_(channel_, config(id, resumeOffset, columns, rows, std::move(reset))) {}

    void setEvents(Events events) override {
        session_.setEvents(std::move(events));
    }
    bool sendInput(std::string_view bytes) override {
        return session_.sendInput(bytes);
    }
    void resize(int columns, int rows, int pixelWidth = 0, int pixelHeight = 0) override {
        session_.resize(columns, rows, pixelWidth, pixelHeight);
    }
    // Ends the terminal in the daemon.
    void close() override {
        session_.close();
        channel_.poll();
    }
    // Leaves the terminal running; only this connection ends.
    void detach() {
        channel_.close(1000);
        channel_.poll();
    }
    void tick() {
        channel_.poll();
        session_.tick();
    }
    std::optional<protocol::Time> nextDeadline() const {
        return session_.nextDeadline();
    }
    // The daemon's id for it (empty until its Welcome).
    const std::string &id() const {
        return session_.sessionId();
    }
    std::uint64_t receivedOffset() const {
        return session_.receivedOffset();
    }
    bool running() const {
        return session_.state() == ClientSession::State::Running;
    }

private:
    static ClientSession::Config config(const std::string &id, std::uint64_t resumeOffset, int columns, int rows,
                                        std::function<void()> reset) {
        ClientSession::Config c;
        c.clock = daemonClock;
        c.extraFeatures = protocol::featureDaemon;
        c.replay = true;
        c.sessionId = id;
        c.resumeOffset = id.empty() ? 0 : resumeOffset;
        c.columns = columns;
        c.rows = rows;
        c.resetForReplay = std::move(reset);
        return c;
    }

    UnixSocketChannel channel_;
    ClientSession session_;
};

// "5m", "2h", "3d": how long ago, short.
inline std::string shortAge(std::uint64_t ms) {
    const auto s = ms / 1000;
    if (s < 60) {
        return std::to_string(s) + "s";
    }
    if (s < 3600) {
        return std::to_string(s / 60) + "m";
    }
    if (s < 86400) {
        return std::to_string(s / 3600) + "h";
    }
    return std::to_string(s / 86400) + "d";
}

} // namespace mobile
