#pragma once
#include "ptyprocess.h"
#include "serversession.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace server {
struct ProcessConfig {
    std::vector<std::string> arguments{"/bin/sh"};
    std::vector<std::string> environmentAllowList{
        "HOME", "USER", "LOGNAME", "PATH", "LANG", "LC_ALL", "LC_CTYPE"};
    std::string workingDirectory; // Empty: inherited.
    std::vector<std::string> extraEnvironment; // "NAME=value" added to the
                                               // child (e.g. MATTERM_SESSION).
    std::chrono::milliseconds terminationGrace{500};
    std::chrono::milliseconds terminationDrainTimeout{1000};
};
class PtySessionHost : public protocol::SessionHost {
public:
    using Send = std::function<void(std::string)>;
    using Close = std::function<void(int)>;
    PtySessionHost(ProcessConfig config, Send send, Close close);
    ~PtySessionHost() override;
    void send(std::string bytes) override;
    void closeTransport(int code) override;
    bool startProcess(std::uint16_t columns, std::uint16_t rows) override;
    bool writeInput(std::string_view bytes) override;
    void resizeProcess(std::uint16_t columns,
                       std::uint16_t rows,
                       std::uint16_t pixelWidth,
                       std::uint16_t pixelHeight) override;
    void terminateProcess() override;
    // Bounded nonblocking I/O. Reports exit only after EOF, never just waitpid.
    void pump(protocol::ServerSession &session, protocol::Time now);
    struct ProcessEvents {
        std::function<void(std::string_view)> output;
        std::function<void(int code, int signal, bool drained)> exited;
    };
    // Registry-owned processes may drain into a replay ring without any
    // attached protocol session. Budget and callbacks are still bounded.
    void pump(std::size_t budget,
              protocol::Time now,
              const ProcessEvents &events);
    // True once the process is reaped and its end was reported (or abandoned).
    bool finished() const noexcept {
        return finished_;
    }
    // The started process and the terminal's foreground process group (0 when unknown).
    int childPid() const noexcept {
        return process_ ? process_->childPid() : 0;
    }
    int foregroundProcessGroup() const noexcept {
        return process_ ? process_->foregroundProcessGroup() : 0;
    }
    // Handing the program over to another daemon (docs/tasks/daemon-handover.md).
    struct HandOff {
        int master = -1; // Ours: send a copy, do not close.
        int pidfd = -1;  // A new one for the receiver: the caller closes it.
        int pid = 0;
        std::string input; // Accepted from the client, not yet written.
    };
    // Nothing while the program is not running or is being ended.
    std::optional<HandOff> handOff() const;
    // After the handover: let go of the program without signalling it.
    void release() noexcept;
    // A program handed over by another daemon, with the input it had queued.
    void adopt(std::unique_ptr<PtyProcess> process, std::string input);

private:
    // HUP the group now and SIGKILL it after the grace period. The leader stays
    // unreaped until then, so the group id cannot be reused underneath us.
    void beginCleanup(protocol::Time now);

    ProcessConfig config_;
    Send send_;
    Close close_;
    std::unique_ptr<PtyProcess> process_;
    std::string input_;
    std::optional<protocol::Time> killAt_;
    // Set only when the session asked for termination: bounds the wait for PTY
    // EOF, which never comes if the output window is full and nobody acks.
    std::optional<protocol::Time> drainBy_;
    bool killed_ = false;
    bool finished_ = false;
};
} // namespace server
