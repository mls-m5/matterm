#pragma once

// A terminal on another computer over ssh, inside the app (libssh; docs/ANDROID_PLAN.md phase 2):
// log in (this phone's key, else a password, then offer to authorize the key), check the host key
// against the app's own known_hosts (asking the first time), find matmux or install the app's copy,
// and run `matmux --last` (or a plain shell) in a PTY.
//
// One thread per connection owns the libssh session; everything it has to say goes through a queue
// that poll() empties on the GUI thread, where the TerminalLink events, status lines and questions
// are delivered. Nothing blocks the GUI thread.

#include "computers.h"
#include "terminallink.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mobile {

struct SshSetup {
    Computer computer;
    std::string identity;   // The app's private key file (made by ensureIdentity).
    std::string knownHosts; // The app's known_hosts file.
    // What the app can install on a computer without matmux (Linux x86_64): each program's file
    // name (versioned), the stable name to point at it, and its bytes. Read on the connection's
    // thread when needed.
    struct Program {
        std::string name, link, data;
    };
    std::function<std::vector<Program>()> bundle;
    // Without a bundle: the release (VERSION) to download from `releaseBase` onto the computer
    // (src/mobile/remotescript.h downloadScript); empty: none.
    std::string release;
    std::string releaseBase;
    // Install (or download) this app's programs even when the computer has a matmux: for a
    // computer whose matterm is older than the app (asked first, like any install). The new
    // daemon takes the old one's terminals over without ending them.
    bool reinstall = false;
};

class SshLink final : public TerminalLink {
public:
    struct Question {
        enum class Kind { HostKey, HostKeyChanged, Password, AuthorizeKey, Install };
        Kind kind = Kind::HostKey;
        std::string text;
        bool secret = false; // Typed without echo (a password).
    };

    SshLink(SshSetup setup, int columns, int rows);
    ~SshLink() override;
    SshLink(const SshLink &) = delete;
    SshLink &operator=(const SshLink &) = delete;

    void setEvents(Events events) override;
    bool sendInput(std::string_view bytes) override;
    void resize(int columns, int rows, int pixelWidth = 0, int pixelHeight = 0) override;
    void close() override;

    // GUI thread, every frame: delivers what the connection said.
    void poll();
    // Progress in words ("Connecting to ...").
    std::function<void(const std::string &)> onStatus;
    std::function<void(const Question &)> onQuestion;
    // The answer to the last question: "y", "n", "yes", a password; empty for no.
    void answer(std::string reply);
    // The PTY is open and the program runs.
    bool connected() const;
    // The connection was lost (not ended by the program or by close()): worth connecting again.
    bool lost() const;
    // Computer::Mode::Tabs: the daemon is ready (its socket path on the computer, for messages).
    std::function<void(const std::string &socket)> onDaemon;
    // A new connection to the daemon (after onDaemon): this end of a socket pair, which the
    // connection's thread joins to the daemon's socket over ssh. The caller owns it (give it to
    // UnixSocketChannel). -1 when there is no connection.
    int openStream();
    // Check soon that the connection still answers (after the phone slept), instead of waiting
    // for the next keepalive.
    void probe();
    // Something waits to be delivered.
    bool pending() const;

    struct Shared;

private:
    std::shared_ptr<Shared> shared_;
    Events events_;
};

// The public key line of the app's key ("ssh-ed25519 AAAA... comment"), making an Ed25519 key at
// `identity` when there is none. Empty, with `error` set, when that fails.
std::string ensureIdentity(const std::string &identity, const std::string &comment, std::string &error);

// The latest steps of the connections and libssh's warnings, one per line with its time (what
// Android's log gets too), for copying out of the app.
std::string recentTrace();

// The public key line of the private key in `file` (OpenSSH or PEM, no passphrase); empty, with
// `error` set, when it is not one.
std::string publicKeyOf(const std::string &file, const std::string &comment, std::string &error);

} // namespace mobile
