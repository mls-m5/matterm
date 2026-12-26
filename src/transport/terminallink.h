#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string_view>

// What a terminal front end needs from wherever its terminal lives: a remote
// server (ClientSession), a local PTY, or a scripted simulator. The terminal
// model, parser, and renderer never see a transport.
class TerminalLink {
public:
    struct Events {
        // Terminal output bytes, in order. The receiver must have consumed
        // (parsed) them when the callback returns.
        std::function<void(std::string_view)> output;
        // The program ended. `code` is -1 when it was killed by a signal.
        std::function<void(int code, int signal)> exited;
        // The link is gone (error or lost connection); not sent after exited.
        std::function<void(std::string_view reason)> closed;
    };

    TerminalLink() = default;
    TerminalLink(const TerminalLink &) : TerminalLink() {}
    TerminalLink &operator=(const TerminalLink &) { return *this; }
    virtual ~TerminalLink() = default;

    // Tells this link from any other one, also from a later one that happens to get the
    // same address after this one is gone.
    std::uint64_t serial() const noexcept {
        return serial_;
    }

    virtual void setEvents(Events events) = 0;
    // Bytes for the program, exactly as InputEncoder produced them. False when
    // they cannot be accepted (not connected, closed).
    virtual bool sendInput(std::string_view bytes) = 0;
    virtual void resize(int columns,
                        int rows,
                        int pixelWidth = 0,
                        int pixelHeight = 0) = 0;
    // End the session.
    virtual void close() = 0;

private:
    inline static std::atomic<std::uint64_t> next_{1};
    std::uint64_t serial_ = next_.fetch_add(1, std::memory_order_relaxed);
};
