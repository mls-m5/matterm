#pragma once

// A matterm-daemon on another computer, reached through OpenSSH's Unix-socket forwarding
// (docs/REMOTE_DAEMON.md): the daemon's socket there is forwarded to a private socket here, and the
// native app uses that socket exactly like its own daemon's. Nothing of matterm runs on the wire:
// ssh carries the daemon's framing (docs/PROTOCOL.md "Local daemon") as it is.
//
//   1. `ssh host matterm-daemon --ensure --print-socket`: starts the daemon there if it is not
//      running and says where its socket is (the path depends on the remote $XDG_RUNTIME_DIR).
//   2. `ssh -N -L LOCAL:REMOTE host` in the background, LOCAL inside a 0700 directory of ours.
//   3. Wait until LOCAL accepts connections (that is, the remote daemon answered through the
//      tunnel), watching the ssh process meanwhile.
//
// The ssh of step 2 is a ControlMaster with its control socket in the same private directory, so
// that ports can be forwarded through it later without logging in again (`ssh -O forward`,
// "Forward port..." in the palette, portforward.h).
//
// Who is who: the daemon checks SO_PEERCRED of what connects to it. Through the tunnel that is
// sshd's child running as the account you logged in as, so the daemon accepts exactly the
// account it belongs to. Our side checks the same of the local socket (UnixSocketChannel): the
// peer is our own ssh process; the 0700 directory keeps other local users away from it.
//
// Blocking calls, for startup; the tunnel object lives as long as the window does.
#include "daemonclient.h"
#include "daemoninstall.h"
#include "graphicsforward.h"
#include "portforward.h"
#include "sha256.h"
#include "sshphase.h"
#include "sshhost.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <set>
#include <spawn.h>
#include <string>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace frontend {

// Where matterm-daemon comes from on the other computer.
//   Never   the one on its PATH (`matterm-daemon`), as it is.
//   Auto    that one; if it is not there, offer to copy ours (asks, see `confirm`).
//   Always  our own copy, content-named under ~/.local/share/matterm/bin/ (copied when missing).
enum class DaemonInstall { Never, Auto, Always };

struct SshTunnelOptions {
    std::string host;                    // [user@]host as ssh reads it (ssh_config applies).
    std::vector<std::string> sshArguments; // Extra ssh arguments, before ours (ssh keeps the first value of an option).
    std::string ssh = "ssh";             // The ssh program.
    std::string remoteDaemon = "matterm-daemon"; // How the remote shell finds the daemon.
    std::string remoteSocket;            // Empty: the remote default ($XDG_RUNTIME_DIR/matterm/daemon.sock).
    int timeoutMs = 20000;               // Remote startup + forwarding readiness, excluding installation.
    DaemonInstall install = DaemonInstall::Never;
    bool assumeYes = false; // --yes: copy without asking.
    // Asked before the first copy (nothing is copied when it says no or is not
    // set and assumeYes is not).
    std::function<bool(const std::string &question)> confirm;
    std::function<void(const std::string &line)>
        progress; // Messages while copying.
    SshPhaseCallback
        timing; // Optional static phase IDs only; no SSH/auth/output data.
    std::string
        localDaemon; // The file to copy; empty: the daemon beside this program.
    std::string waypipe = "waypipe"; // The waypipe program here (Graphics: Wayland).
    std::string localAttach; // matmux to copy with it; empty: the one
                             // beside the daemon file.
    std::string installDirectory;        // On the other computer, absolute; empty: $HOME/.local/share/matterm/bin.
    int installTimeoutMs = 180000;       // For copying and checking.
};

// True when the file is a statically linked ELF executable (no interpreter): it runs on any Linux of
// the same architecture, which is what makes copying it to another computer sensible.
inline bool isStaticElf(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    unsigned char header[64];
    if (!in.read(reinterpret_cast<char *>(header), sizeof header) || std::memcmp(header, "\177ELF", 4) != 0 ||
        header[4] != 2 /* 64-bit */ || header[5] != 1 /* little endian */) {
        return false;
    }
    std::uint64_t phoff = 0;
    std::uint16_t phentsize = 0, phnum = 0;
    std::memcpy(&phoff, header + 32, 8);
    std::memcpy(&phentsize, header + 54, 2);
    std::memcpy(&phnum, header + 56, 2);
    for (std::uint16_t i = 0; i < phnum; ++i) {
        unsigned char entry[8];
        in.seekg(std::streamoff(phoff + std::uint64_t(i) * phentsize));
        if (!in.read(reinterpret_cast<char *>(entry), sizeof entry)) {
            return false;
        }
        std::uint32_t type = 0;
        std::memcpy(&type, entry, 4);
        if (type == 3 /* PT_INTERP */ || type == 2 /* PT_DYNAMIC */) {
            return false;
        }
    }
    return true;
}

// What may be handed to the remote shell or to ssh as a name: no spaces, quotes, `$`, `;` and so on,
// and not starting with '-' (it would be an option).
inline bool safeSshWord(const std::string &s, bool allowSlash) {
    if (!allowSlash) return safeSshHost(s);
    if (s.empty() || s.size() > 1024 || s.front() == '-') {
        return false;
    }
    for (const char c : s) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                           c == '.' || c == '_' || c == '-' || c == '+' || c == '@' || c == ':' || c == '%' ||
                           c == '[' || c == ']' || c == '=' || c == ',' || (allowSlash && c == '/');
        if (!plain) {
            return false;
        }
    }
    return true;
}

class SshTunnel {
public:
    // Where matmux is on the other computer: on its PATH, or the copy
    // in our install folder; if there is none, ours is copied first when
    // `install` allows (and asks as for the daemon).
    static bool remoteAttachPath(const SshTunnelOptions &options,
                                 std::string &path,
                                 std::string &error) {
        if (!safeSshWord(options.host, false)) {
            error = "--daemon-host: not a host name ssh can be given safely";
            return false;
        }
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(options.timeoutMs);
        const std::string standard =
            "\"${HOME}/.local/share/matterm/bin/matmux\"";
        const std::string find = "command -v matmux || { [ -x " +
                                 standard + " ] && echo " + standard + "; }";
        const auto look = [&]() {
            std::vector<std::string> arguments = baseArguments(options);
            arguments.insert(arguments.end(),
                             {"--", options.host, "sh -c '" + find + "'"});
            std::string output, why;
            int status = 0;
            if (!runCapture(options.ssh,
                            arguments,
                            deadline,
                            output,
                            why,
                            {},
                            &status) &&
                status != 1) {
                error = "ssh " + options.host + ": " + why;
                return false;
            }
            path = lastLine(output);
            return true;
        };
        if (options.install != DaemonInstall::Always) {
            if (!look()) {
                return false;
            }
            if (!path.empty() && path.front() == '/') {
                return safeSshWord(path, true);
            }
            if (path == "matmux") {
                return true;
            }
            if (options.install == DaemonInstall::Never) {
                error = options.host + " has no matmux "
                                       "(--daemon-install copies one there)";
                return false;
            }
        }
        std::string daemonPath;
        if (!installRemote(options, daemonPath, error)) {
            return false;
        }
        path = daemonPath.substr(0, daemonPath.rfind('/')) + "/matmux";
        return true;
    }

    // Runs `matmux ARGS` on the other computer with this program's
    // terminal and returns its exit status (-1 with `error` when it could not
    // be run). `args` are plain words (checked).
    static int runRemoteAttach(const SshTunnelOptions &options,
                               const std::vector<std::string> &args,
                               std::string &error) {
        std::string path;
        if (!remoteAttachPath(options, path, error)) {
            return -1;
        }
        std::string command = path;
        for (const auto &arg : args) {
            if (!safeSshWord(
                    "x" + arg,
                    true)) { // (A leading dash is fine after the program.)
                error =
                    "not a word the remote shell can be given safely: " + arg;
                return -1;
            }
            command += " " + arg;
        }
        std::vector<std::string> arguments = {options.ssh};
        arguments.insert(arguments.end(),
                         options.sshArguments.begin(),
                         options.sshArguments.end());
        if (::isatty(0)) {
            arguments.push_back(
                "-t"); // So that the questions and the full screen reach us.
        }
        arguments.insert(
            arguments.end(),
            {"-o", "ConnectTimeout=10", "--", options.host, command});
        auto argv = pointers(arguments);
        pid_t pid = 0;
        const int rc = ::posix_spawnp(
            &pid, options.ssh.c_str(), nullptr, nullptr, argv.data(), environ);
        if (rc != 0) {
            error = "cannot start " + options.ssh + ": " + std::strerror(rc);
            return -1;
        }
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0) {
            if (errno != EINTR) {
                error = "cannot wait for ssh";
                return -1;
            }
        }
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    // Null with `error` set when the tunnel could not be made.
    static std::unique_ptr<SshTunnel> open(const SshTunnelOptions &options,
                                           std::string &error) {
        SshPhaseScope startup(options.timing, SshPhase::Startup);
        if (!safeSshWord(options.host, false)) {
            error = "--daemon-host: not a host name ssh can be given safely";
            return nullptr;
        }
        if (!safeSshWord(options.remoteDaemon, true) ||
            (!options.remoteSocket.empty() &&
             (!safeSshWord(options.remoteSocket, true) ||
              options.remoteSocket.front() != '/'))) {
            error = "--daemon-host: the remote daemon or socket name has "
                    "characters the remote shell would read";
            return nullptr;
        }
        auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(options.timeoutMs);
        auto tunnel = std::unique_ptr<SshTunnel>(new SshTunnel());
        tunnel->options_ = options;
        // 1. Where is the socket, and is the daemon there?
        std::vector<std::string> ask;
        std::string output;
        std::string daemonPath = options.remoteDaemon;
        int status = 0;
        if (options.install == DaemonInstall::Always) {
            if (!installRemote(options, daemonPath, error)) {
                return nullptr;
            }
            // Upload/confirmation have their own installation budget. Begin
            // startup readiness only after that independently bounded work.
            deadline = std::chrono::steady_clock::now() +
                       std::chrono::milliseconds(options.timeoutMs);
        }
        ask = commandArguments(options, daemonPath);
        bool ensured = runPhaseCapture(options,
                                       SshPhase::RemoteEnsure,
                                       options.ssh,
                                       ask,
                                       deadline,
                                       output,
                                       error,
                                       {},
                                       &status);
        if (!ensured && status == 2) {
            // A daemon there from before --take-over: its usage error.
            error.clear();
            output.clear();
            ensured = runPhaseCapture(options,
                                      SshPhase::RemoteEnsure,
                                      options.ssh,
                                      commandArguments(options, daemonPath, false),
                                      deadline,
                                      output,
                                      error,
                                      {},
                                      &status);
        }
        if (!ensured) {
            const bool missing =
                status == 127 || error.find("not found") != std::string::npos ||
                error.find("No such file") != std::string::npos;
            if (options.install == DaemonInstall::Auto && missing) {
                // Not on its PATH: our own copy, if the owner agrees.
                if (!installRemote(options, daemonPath, error)) {
                    return nullptr;
                }
                deadline = std::chrono::steady_clock::now() +
                           std::chrono::milliseconds(options.timeoutMs);
                ask = commandArguments(options, daemonPath);
                error.clear();
                output.clear();
                if (!runPhaseCapture(options,
                                     SshPhase::RemoteEnsure,
                                     options.ssh,
                                     ask,
                                     deadline,
                                     output,
                                     error,
                                     {},
                                     &status)) {
                    error = "ssh " + options.host + ": " + error;
                    return nullptr;
                }
            }
            else {
                error = "ssh " + options.host + ": " + error +
                        (missing ? " (matterm-daemon is not on its PATH: "
                                   "--daemon-install copies one there)"
                                 : "");
                return nullptr;
            }
        }
        const auto remote = lastLine(output);
        if (remote.empty() || remote.front() != '/' ||
            !safeSshWord(remote, true)) {
            error = "ssh " + options.host +
                    ": the remote matterm-daemon did not say where its socket "
                    "is (is "
                    "matterm-daemon installed there and on PATH?)";
            return nullptr;
        }
        // 2. The private place for our end.
        if (!tunnel->makeDirectory(error)) {
            return nullptr;
        }
        tunnel->remote_ = remote;
        tunnel->daemonPath_ = daemonPath;
        if (!tunnel->startForward(deadline, nullptr, error)) {
            return nullptr;
        }
        startup.succeeded();
        return tunnel;
    }

    // Starts the connection again after it ended (or is stuck): the old ssh is
    // stopped, the remote daemon is asked where its socket is (it is started
    // there if it is gone), the forward is made again at the same local socket,
    // so a DaemonLink attaches to it as before. Blocks up to `timeoutMs`: run
    // it off the UI thread (TunnelReconnector does). `cancel` set from another
    // thread ends the wait early. The daemon is never copied again here; a copy
    // that disappeared is an error.
    bool reconnect(std::string &error,
                   const std::atomic<bool> *cancel = nullptr) {
        stopProcess();
        ::unlink(socket_.c_str());
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(options_.timeoutMs);
        std::string output;
        int status = 0;
        bool ensured = runCapture(options_.ssh,
                                  commandArguments(options_, daemonPath_),
                                  deadline,
                                  output,
                                  error,
                                  {},
                                  &status,
                                  cancel);
        if (!ensured && status == 2) { // Before --take-over: without it.
            error.clear();
            output.clear();
            ensured = runCapture(options_.ssh,
                                 commandArguments(options_, daemonPath_, false),
                                 deadline,
                                 output,
                                 error,
                                 {},
                                 &status,
                                 cancel);
        }
        if (!ensured) {
            error = "ssh " + options_.host + ": " + error;
            return false;
        }
        const auto remote = lastLine(output);
        if (remote.empty() || remote.front() != '/' ||
            !safeSshWord(remote, true)) {
            error =
                "ssh " + options_.host +
                ": the remote matterm-daemon did not say where its socket is";
            return false;
        }
        remote_ = remote;
        if (!startForward(deadline, cancel, error))
            return false;
        restoreForwards();
        restoreGraphics();
        return true;
    }

    // Opens a display of `kind` on the other computer (graphicsforward.h), through the running
    // ssh (no new login). Kept over reconnects (its value may change then). Blocks up to 15 s.
    bool startGraphics(GraphicsKind kind, GraphicsDisplay &display, std::string &error) {
        if (!alive()) {
            error = "not connected to " + options_.host;
            return false;
        }
        stopGraphics(kind);
        auto &slot = graphicsSlot(kind);
        const bool ok = kind == GraphicsKind::X11 ? startX11(slot, error) : startWayland(slot, error);
        if (!ok) {
            stopSlot(slot);
            return false;
        }
        display = slot.display;
        std::lock_guard lock(mutex_);
        slot.on = true;
        return true;
    }
    void stopGraphics(GraphicsKind kind) {
        auto &slot = graphicsSlot(kind);
        {
            std::lock_guard lock(mutex_);
            slot.on = false;
        }
        stopSlot(slot);
    }
    // The displays that are open now.
    std::vector<GraphicsDisplay> graphics() const {
        std::lock_guard lock(mutex_);
        std::vector<GraphicsDisplay> out;
        for (const auto *slot : {&x11_, &wayland_})
            if (slot->on)
                out.push_back(slot->display);
        return out;
    }

    // Makes port `f.remote` on the other computer reachable at 127.0.0.1:`f.local` here, through
    // the running ssh (no new login). Kept over reconnects. Blocks briefly (a local exchange with
    // the ssh process).
    bool addPortForward(const PortForward &f, std::string &error) {
        if (!muxForward("forward", f, error))
            return false;
        std::lock_guard lock(mutex_);
        forwards_.push_back(f);
        return true;
    }
    // Closes the forward at local port `local`; false when there is none.
    bool removePortForward(int local, std::string &error) {
        std::optional<PortForward> found;
        {
            std::lock_guard lock(mutex_);
            for (auto it = forwards_.begin(); it != forwards_.end(); ++it) {
                if (it->local == local) {
                    found = *it;
                    forwards_.erase(it);
                    break;
                }
            }
        }
        if (!found) {
            error = "no port is forwarded at " + std::to_string(local);
            return false;
        }
        // A tunnel that is down has nothing to cancel; the forward is simply not restored.
        if (alive() && !muxForward("cancel", *found, error))
            return false;
        return true;
    }
    std::vector<PortForward> portForwards() const {
        std::lock_guard lock(mutex_);
        return forwards_;
    }
    // Forwards that could not be made again after a reconnect (dropped), with the reason; taken
    // once.
    std::vector<std::string> takeForwardNotes() {
        std::lock_guard lock(mutex_);
        return std::exchange(forwardNotes_, {});
    }

    ~SshTunnel() {
        stopSlot(x11_);
        stopSlot(wayland_);
        stopProcess();
        if (!socket_.empty()) {
            ::unlink(socket_.c_str());
        }
        if (!control_.empty()) {
            ::unlink(control_.c_str());
        }
        if (!errorFile_.empty()) {
            ::unlink(errorFile_.c_str());
        }
        if (!directory_.empty()) {
            ::rmdir(directory_.c_str());
        }
    }
    SshTunnel(const SshTunnel &) = delete;
    SshTunnel &operator=(const SshTunnel &) = delete;

    // The local socket to use as the daemon socket.
    const std::string &socketPath() const noexcept {
        return socket_;
    }
    // The socket's path on the other computer.
    const std::string &remoteSocketPath() const noexcept {
        return remote_;
    }
    // The ssh process (diagnostics, tests).
    pid_t processId() const noexcept {
        std::lock_guard lock(mutex_);
        return pid_;
    }
    // False once the ssh process has ended (the connection to the other computer is gone).
    bool alive() {
        std::lock_guard lock(mutex_);
        if (pid_ <= 0) {
            return false;
        }
        int status = 0;
        if (::waitpid(pid_, &status, WNOHANG) == 0) {
            return true;
        }
        pid_ = -1;
        return false;
    }

private:
    SshTunnel() = default;

    // Stops the ssh process of the forward, if any (TERM, then KILL), and reaps
    // it.
    void stopProcess() {
        pid_t pid = -1;
        {
            std::lock_guard lock(mutex_);
            pid = pid_;
            pid_ = -1;
        }
        if (pid <= 0) {
            return;
        }
        ::kill(pid, SIGTERM);
        int status = 0;
        for (int i = 0; i < 100 && ::waitpid(pid, &status, WNOHANG) == 0; ++i) {
            ::usleep(20000);
        }
        if (::waitpid(pid, &status, WNOHANG) == 0) {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
        }
        // A master that was killed leaves its control socket; the next one could not make its own.
        if (!control_.empty())
            ::unlink(control_.c_str());
    }

    // `ssh -S CONTROL -O forward|cancel -L SPEC host`: asks the running master.
    bool muxForward(const char *what, const PortForward &f, std::string &error) {
        if (!alive()) {
            error = "not connected to " + options_.host;
            return false;
        }
        return muxCall({"-O", what, "-L", forwardSpec(f)}, error);
    }

    // A process of ours with its input and output: an ssh session through the master, or waypipe.
    struct Session {
        pid_t pid = -1;
        int in = -1, out = -1; // Our ends: its input (closed: it ends), its output.
    };
    struct GraphicsSlot {
        bool on = false; // Guarded by mutex_.
        GraphicsDisplay display;
        Session session;      // The ssh session that holds the display open there.
        pid_t waypipe = -1;   // waypipe client here (Wayland).
        std::string local, remote; // The forwarded socket here and there (Wayland).
    };
    GraphicsSlot &graphicsSlot(GraphicsKind kind) {
        return kind == GraphicsKind::X11 ? x11_ : wayland_;
    }

    static void endProcess(pid_t pid, int graceMs) {
        if (pid <= 0)
            return;
        int status = 0;
        for (int waited = 0; waited < graceMs && ::waitpid(pid, &status, WNOHANG) == 0; waited += 20)
            ::usleep(20000);
        if (::waitpid(pid, &status, WNOHANG) == 0) {
            ::kill(pid, SIGTERM);
            for (int i = 0; i < 50 && ::waitpid(pid, &status, WNOHANG) == 0; ++i)
                ::usleep(20000);
            if (::waitpid(pid, &status, WNOHANG) == 0) {
                ::kill(pid, SIGKILL);
                ::waitpid(pid, &status, 0);
            }
        }
    }
    static void endSession(Session &s) {
        if (s.in >= 0)
            ::close(s.in); // The end of its input ends `cat` there, and with it the session.
        s.in = -1;
        endProcess(s.pid, 1000);
        s.pid = -1;
        if (s.out >= 0)
            ::close(s.out);
        s.out = -1;
    }
    void stopSlot(GraphicsSlot &slot) {
        endSession(slot.session);
        if (!slot.remote.empty() && alive()) {
            std::string ignored;
            muxCall({"-O", "cancel", "-R", slot.remote + ":" + slot.local}, ignored);
        }
        slot.remote.clear();
        if (slot.waypipe > 0) {
            ::kill(slot.waypipe, SIGTERM);
            endProcess(slot.waypipe, 0);
        }
        slot.waypipe = -1;
        if (!slot.local.empty())
            ::unlink(slot.local.c_str());
        slot.local.clear();
    }

    // `ssh -S CONTROL ARGS -- host` and waits for it.
    bool muxCall(std::vector<std::string> extra, std::string &error) {
        std::vector<std::string> arguments = baseArguments(options_);
        arguments.insert(arguments.end(), {"-S", control_});
        arguments.insert(arguments.end(), extra.begin(), extra.end());
        arguments.insert(arguments.end(), {"--", options_.host});
        std::string output;
        if (!runCapture(options_.ssh, arguments,
                        std::chrono::steady_clock::now() + std::chrono::milliseconds(5000),
                        output, error)) {
            error = "ssh " + options_.host + ": " + error;
            return false;
        }
        return true;
    }

    // Starts `program arguments` with a pipe for its input and one for its output, stderr to
    // `errorFile`.
    static bool spawnSession(const std::string &program, std::vector<std::string> arguments,
                             const std::string &errorFile, Session &s, std::string &error) {
        int in[2], out[2];
        if (::pipe2(in, O_CLOEXEC) != 0) {
            error = "pipe failed";
            return false;
        }
        if (::pipe2(out, O_CLOEXEC) != 0) {
            ::close(in[0]);
            ::close(in[1]);
            error = "pipe failed";
            return false;
        }
        arguments.insert(arguments.begin(), program);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, in[0], 0);
        posix_spawn_file_actions_adddup2(&actions, out[1], 1);
        posix_spawn_file_actions_addopen(&actions, 2, errorFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        auto argv = pointers(arguments);
        pid_t pid = -1;
        const int rc = ::posix_spawnp(&pid, program.c_str(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        ::close(in[0]);
        ::close(out[1]);
        if (rc != 0) {
            ::close(in[1]);
            ::close(out[0]);
            error = "cannot start " + program + ": " + std::strerror(rc);
            return false;
        }
        s.pid = pid;
        s.in = in[1];
        s.out = out[0];
        return true;
    }

    // Reads the session's output until every key in `keys` was said (or `stop` was), up to the
    // deadline.
    static bool readAnswer(Session &s, const std::vector<std::string> &keys, const char *stop,
                           std::map<std::string, std::string> &answer, std::string &error) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        std::string text;
        for (;;) {
            answer = parseSessionAnswer(text);
            if (stop && answer.count(stop))
                return true;
            bool all = true;
            for (const auto &k : keys)
                all = all && answer.count(k);
            if (all)
                return true;
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0) {
                error = "no answer in time";
                return false;
            }
            pollfd p{s.out, POLLIN, 0};
            const int n = ::poll(&p, 1, int(left.count()));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                continue;
            char buffer[1024];
            const auto got = ::read(s.out, buffer, sizeof buffer);
            if (got <= 0) {
                error = "the session ended";
                return false;
            }
            text.append(buffer, std::size_t(got));
        }
    }

    std::string fileDiagnostics(const std::string &path) const {
        std::string text;
        if (const int fd = ::open(path.c_str(), O_RDONLY); fd >= 0) {
            char buffer[1024];
            const auto n = ::read(fd, buffer, sizeof buffer - 1);
            ::close(fd);
            if (n > 0)
                text.assign(buffer, std::size_t(n));
        }
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        for (auto &c : text)
            if (c == '\n' || c == '\r')
                c = ' ';
        return text.empty() ? std::string() : " (" + text + ")";
    }

    // X11: a session with X11 forwarding through the master (-X; the master was started with
    // ForwardX11, which ssh's master needs for its sessions to get it).
    bool startX11(GraphicsSlot &slot, std::string &error) {
        const char *here = std::getenv("DISPLAY");
        if (!here || !*here) {
            error = "there is no X display here (DISPLAY is not set; on Wayland it comes with XWayland)";
            return false;
        }
        const std::string errors = directory_ + "/x11.err";
        std::vector<std::string> arguments = baseArguments(options_);
        arguments.insert(arguments.end(), {"-S", control_, "-X", "-T", "--", options_.host,
                                           "sh -c '" + x11SessionCommand() + "'"});
        if (!spawnSession(options_.ssh, arguments, errors, slot.session, error))
            return false;
        std::map<std::string, std::string> answer;
        if (!readAnswer(slot.session, {"DISPLAY"}, nullptr, answer, error)) {
            error = "ssh " + options_.host + ": " + error + fileDiagnostics(errors);
            return false;
        }
        const auto value = answer["DISPLAY"];
        if (value.empty()) {
            error = options_.host + " did not open an X11 display (it needs xauth and X11Forwarding yes "
                    "in sshd_config)" + fileDiagnostics(errors);
            return false;
        }
        slot.display = {GraphicsKind::X11, value};
        return true;
    }

    // Wayland: waypipe client here on a socket in our directory, that socket forwarded to one
    // beside the daemon's socket there, waypipe server there on it.
    bool startWayland(GraphicsSlot &slot, std::string &error) {
        const char *here = std::getenv("WAYLAND_DISPLAY");
        if (!here || !*here) {
            error = "there is no Wayland display here (WAYLAND_DISPLAY is not set)";
            return false;
        }
        const auto slash = remote_.rfind('/');
        if (slash == std::string::npos || slash == 0) {
            error = "no folder for the display socket on " + options_.host;
            return false;
        }
        std::string tag;
        {
            std::ifstream random("/dev/urandom", std::ios::binary);
            unsigned char bytes[6] = {};
            random.read(reinterpret_cast<char *>(bytes), sizeof bytes);
            static const char hex[] = "0123456789abcdef";
            for (const unsigned char b : bytes) {
                tag += hex[b >> 4];
                tag += hex[b & 15];
            }
        }
        slot.local = directory_ + "/w.sock";
        slot.remote = remote_.substr(0, slash) + "/waypipe-" + tag + ".sock";
        ::unlink(slot.local.c_str());
        const std::string clientErrors = directory_ + "/waypipe.err";
        Session client;
        if (!spawnSession(options_.waypipe, {"--socket", slot.local, "client"}, clientErrors, client, error)) {
            error = "waypipe is not installed here (" + error + ")";
            slot.remote.clear();
            return false;
        }
        ::close(client.in);
        ::close(client.out);
        slot.waypipe = client.pid;
        // Ready when its socket is there.
        for (int i = 0;; ++i) {
            struct stat st {};
            if (::stat(slot.local.c_str(), &st) == 0 && S_ISSOCK(st.st_mode))
                break;
            int status = 0;
            if (::waitpid(slot.waypipe, &status, WNOHANG) == slot.waypipe) {
                slot.waypipe = -1;
                error = "waypipe here ended at once" + fileDiagnostics(clientErrors);
                slot.remote.clear();
                return false;
            }
            if (i >= 250) {
                error = "waypipe here did not make its socket";
                slot.remote.clear();
                return false;
            }
            ::usleep(20000);
        }
        if (!muxCall({"-O", "forward", "-R", slot.remote + ":" + slot.local}, error)) {
            slot.remote.clear();
            return false;
        }
        const std::string errors = directory_ + "/wayland.err";
        std::vector<std::string> arguments = baseArguments(options_);
        arguments.insert(arguments.end(), {"-S", control_, "-T", "--", options_.host,
                                           "sh -c '" + waylandSessionCommand(slot.remote) + "'"});
        if (!spawnSession(options_.ssh, arguments, errors, slot.session, error))
            return false;
        std::map<std::string, std::string> answer;
        if (!readAnswer(slot.session, {"WAYLAND", "RUNTIME"}, "NOWAYPIPE", answer, error)) {
            error = "ssh " + options_.host + ": " + error + fileDiagnostics(errors);
            return false;
        }
        if (answer.count("NOWAYPIPE")) {
            error = "waypipe is not installed on " + options_.host;
            return false;
        }
        const auto value = waylandDisplayPath(answer["WAYLAND"], answer["RUNTIME"]);
        if (value.empty()) {
            error = "waypipe on " + options_.host + " did not open a display" + fileDiagnostics(errors);
            return false;
        }
        slot.display = {GraphicsKind::Wayland, value};
        return true;
    }

    // After a reconnect the sessions are gone with the old master: opened again; one that cannot
    // be is closed and said.
    void restoreGraphics() {
        for (auto *slot : {&x11_, &wayland_}) {
            bool on;
            {
                std::lock_guard lock(mutex_);
                on = slot->on;
                slot->on = false;
            }
            const auto kind = slot->display.kind;
            stopSlot(*slot);
            if (!on)
                continue;
            std::string why;
            const bool ok = kind == GraphicsKind::X11 ? startX11(*slot, why) : startWayland(*slot, why);
            std::lock_guard lock(mutex_);
            if (ok) {
                slot->on = true;
            }
            else {
                forwardNotes_.push_back(std::string(graphicsName(kind)) + " graphics are closed (" + why + ")");
            }
        }
    }

    // After a reconnect the new master has none of the forwards: made again; those that fail are
    // dropped and said once (takeForwardNotes).
    void restoreForwards() {
        std::vector<PortForward> wanted;
        {
            std::lock_guard lock(mutex_);
            wanted.swap(forwards_);
        }
        for (const auto &f : wanted) {
            std::string why;
            if (muxForward("forward", f, why)) {
                std::lock_guard lock(mutex_);
                forwards_.push_back(f);
            }
            else {
                std::lock_guard lock(mutex_);
                forwardNotes_.push_back("localhost:" + std::to_string(f.local) +
                                        " is no longer forwarded (" + why + ")");
            }
        }
    }

    // `ssh -N -L local:remote host`, then wait until the remote daemon answers
    // through it.
    bool startForward(std::chrono::steady_clock::time_point deadline,
                      const std::atomic<bool> *cancel,
                      std::string &error) {
        SshPhaseScope phase(options_.timing, SshPhase::ForwardSocket);
        std::vector<std::string> forward = baseArguments(options_);
        forward.insert(forward.end(),
                       {"-N",
                        // Our own master: ports are forwarded through it later. The user's own
                        // ControlMaster/ControlPath do not apply to it (-M and -S override them);
                        // no ControlPersist, so it ends with the window.
                        "-M",
                        "-S",
                        control_,
                        "-o",
                        "ControlPersist=no",
                        // Its sessions get X11 only when the master has it (Graphics: X11). Trusted:
                        // untrusted X11 breaks many programs and its cookie expires after 20 min.
                        // Nothing is forwarded until a session asks.
                        "-o",
                        "ForwardX11=yes",
                        "-o",
                        "ForwardX11Trusted=yes",
                        "-o",
                        "ExitOnForwardFailure=yes",
                        "-o",
                        "StreamLocalBindUnlink=yes",
                        "-o",
                        "ServerAliveInterval=15",
                        "-o",
                        "ServerAliveCountMax=3",
                        "-L",
                        socket_ + ":" + remote_,
                        "--",
                        options_.host});
        if (!spawn(options_.ssh, forward, error)) {
            return false;
        }
        while (true) {
            if (daemonRunning(socket_)) {
                phase.succeeded();
                return true;
            }
            if (!alive()) {
                error = "ssh " + options_.host + ": the tunnel ended" +
                        diagnostics();
                return false;
            }
            if (cancel && cancel->load()) {
                error = "cancelled";
                return false;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                error =
                    "ssh " + options_.host +
                    ": the remote daemon did not answer through the tunnel" +
                    diagnostics();
                return false;
            }
            ::usleep(50000);
        }
    }

    // `ssh ... -- host DAEMON --ensure [--take-over] --print-socket [--daemon-socket PATH]`.
    // --take-over: a daemon there that is older than this one gives its
    // terminals to it (docs/tasks/daemon-handover.md).
    static std::vector<std::string> commandArguments(const SshTunnelOptions &options, const std::string &daemon,
                                                     bool takeOver = true) {
        std::vector<std::string> ask = baseArguments(options);
        ask.push_back("--");
        ask.push_back(options.host);
        ask.push_back(daemon);
        ask.push_back("--ensure");
        if (takeOver)
            ask.push_back("--take-over");
        ask.push_back("--print-socket");
        if (!options.remoteSocket.empty()) {
            ask.push_back("--daemon-socket");
            ask.push_back(options.remoteSocket);
        }
        return ask;
    }

    // Copies our matterm-daemon, and matmux with it, to the other
    // computer when they are not there yet, says where the daemon is (`path`,
    // absolute) and removes old versions of both (only files named like ours,
    // never one that runs, the newest older version stays as a fallback). The
    // files are named after what they are
    // (matterm-daemon-<format>.<breaking>.<additive>-<hash8>): a new version is
    // a new file, one that runs is never replaced, and a copy that is there is
    // the right one.
    static bool installRemote(const SshTunnelOptions &options,
                              std::string &path,
                              std::string &error) {
        SshPhaseScope phase(options.timing, SshPhase::Installation);
        std::string daemonName;
        if (!installRemoteProgram(options,
                                  "matterm-daemon",
                                  options.localDaemon,
                                  true,
                                  path,
                                  daemonName,
                                  error)) {
            return false;
        }
        const auto say = [&](const std::string &line) {
            if (options.progress) {
                options.progress(line);
            }
        };
        std::string attachLocal = options.localAttach;
        if (attachLocal.empty()) {
            const auto slash = options.localDaemon.rfind('/');
            const std::string beside =
                slash == std::string::npos
                    ? std::string()
                    : options.localDaemon.substr(0, slash + 1) +
                          "matmux";
            attachLocal = !beside.empty() && ::access(beside.c_str(), X_OK) == 0
                              ? beside
                              : std::string();
        }
        std::string attachPath, attachName, attachError;
        if (installRemoteProgram(options,
                                 "matmux",
                                 attachLocal,
                                 false,
                                 attachPath,
                                 attachName,
                                 attachError)) {
            linkCurrent(options,
                        path.substr(0, path.rfind('/')),
                        {{"matterm-daemon", daemonName},
                         {"matmux", attachName}});
            cleanupRemote(options,
                          path.substr(0, path.rfind('/')),
                          {daemonName, attachName});
        }
        else {
            say("note: matmux was not copied (" + attachError + ")");
            linkCurrent(options,
                        path.substr(0, path.rfind('/')),
                        {{"matterm-daemon", daemonName}});
            cleanupRemote(
                options, path.substr(0, path.rfind('/')), {daemonName});
        }
        phase.succeeded();
        return true;
    }

    // The names a person can type: matterm-daemon and matmux in the
    // install folder point at the versions just installed
    // (`ssh -t host ~/.local/share/matterm/bin/matmux` always works).
    static void linkCurrent(
        const SshTunnelOptions &options,
        const std::string &directory,
        const std::vector<std::pair<std::string, std::string>> &links) {
        if (!safeSshWord(directory, true)) {
            return;
        }
        std::string command = "cd \"" + directory + "\"";
        for (const auto &[link, target] : links) {
            if (!parseInstalledName(target)) {
                return;
            }
            command += " && ln -sfn " + target + " " + link;
        }
        std::vector<std::string> arguments = baseArguments(options);
        arguments.insert(arguments.end(),
                         {"--", options.host, "sh -c '" + command + "'"});
        std::string output, error;
        (void)runPhaseCapture(
            options,
            SshPhase::InstallLinks,
            options.ssh,
            arguments,
            std::chrono::steady_clock::now() +
                std::chrono::milliseconds(options.installTimeoutMs),
            output,
            error);
    }

    // Removes the old versions in `directory` on the other computer; says what
    // it removed.
    static void cleanupRemote(const SshTunnelOptions &options,
                              const std::string &directory,
                              const std::set<std::string> &current) {
        const auto say = [&](const std::string &line) {
            if (options.progress) {
                options.progress(line);
            }
        };
        if (!safeSshWord(directory, true)) {
            return;
        }
        const auto deadline =
            std::chrono::steady_clock::now() +
            std::chrono::milliseconds(options.installTimeoutMs);
        // Which of our files are there, and does a process run each (Linux:
        // /proc/*/exe).
        const std::string list =
            "cd \"" + directory +
            "\" 2>/dev/null && D=$(pwd -P) && [ -d /proc/self ] && for f in "
            "matterm-daemon-* matmux-*; do "
            "[ -f \"$f\" ] || continue; r=0; for p in /proc/[0-9]*/exe; do "
            "[ \"$(readlink \"$p\" 2>/dev/null)\" = \"$D/$f\" ] && { r=1; "
            "break; }; done; echo \"$f $r\"; done";
        std::vector<std::string> arguments = baseArguments(options);
        arguments.insert(arguments.end(),
                         {"--", options.host, "sh -c '" + list + "'"});
        std::string output, error;
        if (!runPhaseCapture(options,
                             SshPhase::InstallCleanup,
                             options.ssh,
                             arguments,
                             deadline,
                             output,
                             error)) {
            return; // Cleaning up is a courtesy; the install worked.
        }
        const auto remove =
            filesToRemove(parseInstalledListing(output), current);
        if (remove.empty()) {
            return;
        }
        std::string command = "cd \"" + directory + "\" && rm -f --";
        for (const auto &name : remove) {
            command += " " + name; // Only names that parseInstalledName()
                                   // accepted: [a-z0-9.-].
        }
        arguments = baseArguments(options);
        arguments.insert(arguments.end(),
                         {"--", options.host, "sh -c '" + command + "'"});
        output.clear();
        if (runPhaseCapture(options,
                            SshPhase::InstallCleanup,
                            options.ssh,
                            arguments,
                            deadline,
                            output,
                            error)) {
            for (const auto &name : remove) {
                say("removed the old " + name + " from " + options.host);
            }
        }
    }

    // One program: its file beside this program (or `localOverride`), copied to
    // the other computer under a name that carries its version. `askFirst`:
    // this is the one the question is about.
    static bool installRemoteProgram(const SshTunnelOptions &options,
                                     const std::string &program,
                                     const std::string &localOverride,
                                     bool askFirst,
                                     std::string &path,
                                     std::string &installedFileName,
                                     std::string &error) {
        const auto say = [&](const std::string &line) {
            if (options.progress) {
                options.progress(line);
            }
        };
        // Our file: beside this program, else on PATH.
        std::string local =
            localOverride.empty() ? siblingExecutable(program) : localOverride;
        if (local.empty()) {
            error = "cannot find our own " + program +
                    " to copy (looked beside this program and on PATH)";
            return false;
        }
        if (local.find('/') == std::string::npos) {
            const char *searchPath = std::getenv("PATH");
            std::string rest = searchPath ? searchPath : "";
            std::string found;
            for (std::size_t from = 0; from <= rest.size();) {
                const auto colon = rest.find(':', from);
                const auto dir = rest.substr(from, colon == std::string::npos ? std::string::npos : colon - from);
                if (!dir.empty() && ::access((dir + "/" + local).c_str(), X_OK) == 0) {
                    found = dir + "/" + local;
                    break;
                }
                if (colon == std::string::npos) {
                    break;
                }
                from = colon + 1;
            }
            if (found.empty()) {
                error = "cannot find our own " + program +
                        " to copy (looked beside this program and on PATH)";
                return false;
            }
            local = found;
        }
        std::string hash;
        std::uint64_t size = 0;
        {
            std::ifstream in(local, std::ios::binary);
            if (!in) {
                error = "cannot read " + local;
                return false;
            }
            Sha256 sha;
            char buffer[65536];
            while (in.read(buffer, sizeof buffer) || in.gcount() > 0) {
                sha.update(buffer, std::size_t(in.gcount()));
                size += std::uint64_t(in.gcount());
            }
            hash = sha.hex();
        }
        if (!isStaticElf(local)) {
            say("note: " + local + " is not a static binary; it needs the libraries it was built with on " +
                options.host + " (build with -DMATTERM_STATIC_DAEMON=ON to copy one that needs nothing)");
        }
        // What the file says it is: `<program> --version` prints "<program>
        // F.B.A+hash".
        std::string name =
            program + "-" +
            hash.substr(0, 24); // Fallback: a build that cannot say.
        {
            std::string versionText, versionError;
            const auto versionDeadline = std::chrono::steady_clock::now() +
                                         std::chrono::milliseconds(5000);
            if (runPhaseCapture(options,
                                SshPhase::LocalIdentity,
                                local,
                                {"--version"},
                                versionDeadline,
                                versionText,
                                versionError)) {
                if (auto version = mtd::findVersionInText(versionText)) {
                    if (version->hash.size() < 8 ||
                        version->hash == "unknown" ||
                        version->hash.find("dirty") != std::string::npos) {
                        // Not built from a commit (no git, or changes since):
                        // the content stands in for it.
                        version->hash = hash;
                    }
                    name = installedName(program, *version);
                }
            }
        }
        installedFileName = name;
        const std::string directory = options.installDirectory.empty() ? "\"${HOME}/.local/share/matterm/bin\""
                                                                       : options.installDirectory;
        if (!options.installDirectory.empty() &&
            (options.installDirectory.front() != '/' || !safeSshWord(options.installDirectory, true))) {
            error = "--daemon-install: the install directory is not a safe absolute path";
            return false;
        }
        struct utsname here {};
        ::uname(&here);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options.installTimeoutMs);
        // One round trip: what and where is it, and is our version there?
        const std::string probe = "umask 077; uname -sm; d=" + directory +
                                  "; mkdir -p \"$d\" && echo \"$d\" && if [ -x \"$d/" + name +
                                  "\" ]; then echo present; else echo missing; fi";
        std::vector<std::string> arguments = baseArguments(options);
        arguments.insert(arguments.end(), {"--", options.host, "sh -c '" + probe + "'"});
        std::string output;
        if (!runPhaseCapture(options, SshPhase::RemoteInspection, options.ssh,
                             arguments, deadline, output, error)) {
            error = "ssh " + options.host + ": " + error;
            return false;
        }
        std::vector<std::string> lines;
        for (std::size_t from = 0; from < output.size();) {
            auto end = output.find('\n', from);
            if (end == std::string::npos) {
                end = output.size();
            }
            auto line = output.substr(from, end - from);
            while (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(line);
            from = end + 1;
        }
        if (lines.size() < 3) {
            error = "ssh " + options.host + ": unexpected answer from the other computer while preparing the copy";
            return false;
        }
        const std::string remoteMachine = lines[lines.size() - 3];
        const std::string remoteDirectory = lines[lines.size() - 2];
        const std::string state = lines[lines.size() - 1];
        const std::string localMachine = std::string(here.sysname) + " " + here.machine;
        if (remoteMachine != localMachine) {
            error = options.host + " is \"" + remoteMachine + "\" and this " +
                    program + " is for \"" + localMachine +
                    "\": it cannot run there. Build " + program + " on " +
                    options.host +
                    " (docs/REMOTE_DAEMON.md) and put it on its PATH";
            return false;
        }
        if (remoteDirectory.empty() || remoteDirectory.front() != '/' || !safeSshWord(remoteDirectory, true)) {
            error = options.host + ": the folder for " + program + " there (" +
                    remoteDirectory +
                    ") has characters that cannot be handled safely";
            return false;
        }
        path = remoteDirectory + "/" + name;
        if (state == "present") {
            return true;
        }
        if (state != "missing") {
            error = "ssh " + options.host + ": unexpected answer while checking for a copy";
            return false;
        }
        if (!options.assumeYes && askFirst) {
            const std::string question =
                options.host +
                " has no matterm-daemon of this version. Copy ours (" +
                std::to_string((size + 1023) / 1024) + " KiB, " +
                remoteDirectory + "/" + name +
                ") and start it there? (matmux is copied with it.)";
            SshPhaseScope confirmation(options.timing, SshPhase::Confirmation);
            if (!options.confirm || !options.confirm(question)) {
                error = program + " is not installed on " + options.host +
                        " and the copy was not confirmed (--yes copies without "
                        "asking)";
                return false;
            }
            confirmation.succeeded();
        }
        say("copying " + program + " to " + options.host + ":" + path + " ...");
        // Temporary file in the same folder, checked (size, SHA-256 when
        // sha256sum exists, and that it runs at all), then renamed: nobody ever
        // sees half a file under the final name.
        const std::string copy =
            "umask 077; d=\"" + remoteDirectory + "\"; t=\"$d/." + program +
            ".$$\"; "
            "if cat > \"$t\" && chmod 0700 \"$t\" && [ \"$(wc -c < \"$t\")\" "
            "-eq " +
            std::to_string(size) +
            " ] && { s=$(sha256sum \"$t\" 2>/dev/null | cut -d\" \" -f1); [ -z "
            "\"$s\" ] || [ \"$s\" = " +
            hash +
            " ]; } && \"$t\" --version >/dev/null && mv -f \"$t\" \"$d/" +
            name +
            "\"; then echo installed; else rm -f \"$t\"; echo failed; exit 1; "
            "fi";
        arguments = baseArguments(options);
        arguments.insert(arguments.end(), {"--", options.host, "sh -c '" + copy + "'"});
        output.clear();
        std::string copyError;
        if (!runPhaseCapture(options, SshPhase::Upload, options.ssh,
                             arguments, deadline, output, copyError, local)) {
            std::string hint;
            if (copyError.find("Exec format error") != std::string::npos) {
                hint = " (wrong architecture or format for " + options.host + ")";
            }
            else if (copyError.find("Permission denied") != std::string::npos) {
                hint = " (is " + remoteDirectory + " mounted noexec, or not writable?)";
            }
            else if (copyError.find("No such file") != std::string::npos ||
                     copyError.find("not found") != std::string::npos ||
                     copyError.find("cannot open shared object") !=
                         std::string::npos) {
                hint = " (a dynamically linked daemon needs its libraries "
                       "there: build with -DMATTERM_STATIC_DAEMON=ON)";
            }
            error = "copying " + program + " to " + options.host +
                    " failed: " + copyError + hint;
            return false;
        }
        if (lastLine(output) != "installed") {
            error = "copying " + program + " to " + options.host +
                    " failed (the copy did not check out)";
            return false;
        }
        say(program + " installed on " + options.host);
        return true;
    }

    static std::vector<std::string> baseArguments(const SshTunnelOptions &o) {
        std::vector<std::string> a = o.sshArguments;
        // No questions: this runs without a terminal as often as with one. Given first, a user's own
        // -o BatchMode=no wins (ssh keeps the first value of an option).
        // Compression: terminal output (a replay after attaching, a program redrawing) shrinks several
        // times; zlib costs microseconds per packet, so typing is not slowed.
        a.insert(a.end(), {"-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "Compression=yes"});
        return a;
    }
    static std::string lastLine(const std::string &text) {
        auto end = text.find_last_not_of(" \r\n\t");
        if (end == std::string::npos) {
            return {};
        }
        const auto begin = text.find_last_of('\n', end);
        return text.substr(begin == std::string::npos ? 0 : begin + 1, end - (begin == std::string::npos ? 0 : begin + 1) + 1);
    }

    static std::vector<char *> pointers(std::vector<std::string> &strings) {
        std::vector<char *> argv;
        for (auto &s : strings) {
            argv.push_back(s.data());
        }
        argv.push_back(nullptr);
        return argv;
    }

    static bool runPhaseCapture(const SshTunnelOptions &options, SshPhase phase,
                                const std::string &program,
                                std::vector<std::string> arguments,
                                std::chrono::steady_clock::time_point deadline,
                                std::string &out, std::string &error,
                                const std::string &stdinFile = {},
                                int *exitStatus = nullptr) {
        SshPhaseScope timing(options.timing, phase);
        const bool ok = runCapture(program,
                                   std::move(arguments),
                                   deadline,
                                   out,
                                   error,
                                   stdinFile,
                                   exitStatus);
        if (ok)
            timing.succeeded();
        return ok;
    }

    // Runs `program arguments`, collects stdout (stderr is kept for the error
    // text).
    static bool runCapture(const std::string &program,
                           std::vector<std::string> arguments,
                           std::chrono::steady_clock::time_point deadline,
                           std::string &out,
                           std::string &error,
                           const std::string &stdinFile = {},
                           int *exitStatus = nullptr,
                           const std::atomic<bool> *cancel = nullptr) {
        arguments.insert(arguments.begin(), program);
        int outPipe[2], errPipe[2];
        if (::pipe(outPipe) != 0) {
            error = "pipe failed";
            return false;
        }
        if (::pipe(errPipe) != 0) {
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            error = "pipe failed";
            return false;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, outPipe[1], 1);
        posix_spawn_file_actions_adddup2(&actions, errPipe[1], 2);
        posix_spawn_file_actions_addopen(&actions, 0, stdinFile.empty() ? "/dev/null" : stdinFile.c_str(), O_RDONLY, 0);
        for (const int fd : {outPipe[0], outPipe[1], errPipe[0], errPipe[1]}) {
            posix_spawn_file_actions_addclose(&actions, fd);
        }
        auto argv = pointers(arguments);
        pid_t pid = 0;
        const int rc = ::posix_spawnp(&pid, program.c_str(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        ::close(outPipe[1]);
        ::close(errPipe[1]);
        if (rc != 0) {
            ::close(outPipe[0]);
            ::close(errPipe[0]);
            error = "cannot start " + program + ": " + std::strerror(rc);
            return false;
        }
        std::string err;
        bool outOpen = true, errOpen = true;
        bool timedOut = false;
        bool cancelled = false;
        while (outOpen || errOpen) {
            if (cancel && cancel->load()) {
                cancelled = true;
                break;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0) {
                timedOut = true;
                break;
            }
            pollfd fds[2] = {{outPipe[0], short(outOpen ? POLLIN : 0), 0}, {errPipe[0], short(errOpen ? POLLIN : 0), 0}};
            if (::poll(fds, 2, int(std::min<long long>(left.count(), 200))) < 0 && errno != EINTR) {
                break;
            }
            for (int i = 0; i < 2; ++i) {
                if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) {
                    continue;
                }
                char buffer[1024];
                const auto n = ::read(fds[i].fd, buffer, sizeof buffer);
                std::string &target = i == 0 ? out : err;
                if (n > 0) {
                    if (target.size() < 65536) {
                        target.append(buffer, std::size_t(n));
                    }
                }
                else if (n == 0 || errno != EINTR) {
                    (i == 0 ? outOpen : errOpen) = false;
                }
            }
        }
        ::close(outPipe[0]);
        ::close(errPipe[0]);
        if (timedOut || cancelled) {
            ::kill(pid, SIGKILL);
        }
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        if (exitStatus) {
            *exitStatus = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        if (cancelled) {
            error = "cancelled";
            return false;
        }
        if (timedOut) {
            error = "no answer in time";
            return false;
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            while (!err.empty() && (err.back() == '\n' || err.back() == '\r')) {
                err.pop_back();
            }
            error = err.empty() ? "failed (exit status " + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1) + ")" : err;
            return false;
        }
        return true;
    }

    bool makeDirectory(std::string &error) {
        const char *runtime = std::getenv("XDG_RUNTIME_DIR");
        std::string base = runtime && *runtime == '/' ? std::string(runtime) : std::string("/tmp");
        std::string pattern = base + "/matterm-ssh-XXXXXX";
        std::vector<char> buffer(pattern.begin(), pattern.end());
        buffer.push_back('\0');
        if (!::mkdtemp(buffer.data())) {
            error = "cannot make a private directory in " + base + ": " + std::strerror(errno);
            return false;
        }
        directory_ = buffer.data(); // mkdtemp: owner only (0700).
        socket_ = directory_ + "/d.sock";
        control_ = directory_ + "/c"; // ssh adds ".<16 characters>" while it creates it.
        errorFile_ = directory_ + "/ssh.err";
        if (socket_.size() >= sizeof(sockaddr_un::sun_path)) {
            error = "the path of the local socket is too long (" + socket_ + "); set XDG_RUNTIME_DIR to something shorter";
            return false;
        }
        return true;
    }

    bool spawn(const std::string &program, std::vector<std::string> arguments, std::string &error) {
        arguments.insert(arguments.begin(), program);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, 2, errorFile_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        auto argv = pointers(arguments);
        pid_t pid = -1;
        const int rc = ::posix_spawnp(
            &pid, program.c_str(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        {
            std::lock_guard lock(mutex_);
            pid_ = rc == 0 ? pid : -1;
        }
        if (rc != 0) {
            error = "cannot start " + program + ": " + std::strerror(rc);
            return false;
        }
        return true;
    }

    std::string diagnostics() const {
        std::string text;
        if (const int fd = ::open(errorFile_.c_str(), O_RDONLY); fd >= 0) {
            char buffer[1024];
            const auto n = ::read(fd, buffer, sizeof buffer - 1);
            ::close(fd);
            if (n > 0) {
                text.assign(buffer, std::size_t(n));
            }
        }
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
            text.pop_back();
        }
        return text.empty() ? std::string() : ": " + text;
    }

    mutable std::mutex
        mutex_; // pid_: the UI thread asks alive() while a worker reconnects.
    pid_t pid_ = -1;
    std::vector<PortForward> forwards_;     // Guarded by mutex_ (reconnect runs on a worker).
    std::vector<std::string> forwardNotes_; // Same.
    GraphicsSlot x11_, wayland_{false, {GraphicsKind::Wayland, {}}, {}, -1, {}, {}};
    SshTunnelOptions options_;
    std::string directory_, socket_, control_, errorFile_, remote_, daemonPath_;
};

// When and how often to try again after the connection ended: attempt i waits
// delaysMs[i] (the last value repeats) after the loss or the previous failure;
// after maxAttempts failures it gives up (a pane then says so and waits for the
// user).
struct ReconnectPolicy {
    std::vector<int> delaysMs = {0, 1000, 2000, 5000, 10000, 30000};
    int maxAttempts = 8;
    int delayFor(int attempt) const {
        if (delaysMs.empty() || attempt < 0) {
            return 0;
        }
        return delaysMs[std::min<std::size_t>(std::size_t(attempt),
                                              delaysMs.size() - 1)];
    }
};

// Keeps a SshTunnel connected: notices that its ssh ended, restarts it with
// backoff on a worker thread (tick() never blocks, the ssh calls take seconds),
// tells the owner what happened. The tunnel must outlive this object; the
// destructor cancels a running attempt and waits for it.
//
// Not thread safe: the owner calls everything from one thread (the UI thread).
// `nowMs` is any steady clock in milliseconds.
class TunnelReconnector {
public:
    enum class State {
        Connected,  // The tunnel's ssh runs.
        Waiting,    // Lost; the next attempt is due at some time.
        Connecting, // An attempt is running on the worker thread.
        GivenUp,    // maxAttempts failed: only retryNow() goes on.
    };
    enum class Event { None, Lost, Reconnected, GaveUp };

    explicit TunnelReconnector(SshTunnel &tunnel, ReconnectPolicy policy = {})
        : tunnel_(tunnel)
        , policy_(std::move(policy)) {}
    ~TunnelReconnector() {
        cancel_ = true;
        if (worker_.joinable()) {
            worker_.join();
        }
    }
    TunnelReconnector(const TunnelReconnector &) = delete;
    TunnelReconnector &operator=(const TunnelReconnector &) = delete;

    // Call every round of the main loop. Returns something to tell the user,
    // once per change.
    Event tick(std::uint64_t nowMs) {
        switch (state_) {
        case State::Connected:
            if (!tunnel_.alive()) {
                state_ = State::Waiting;
                attempt_ = 0;
                dueMs_ = nowMs + std::uint64_t(policy_.delayFor(0));
                return Event::Lost;
            }
            break;
        case State::Waiting:
            if (nowMs >= dueMs_) {
                start();
            }
            break;
        case State::Connecting:
            if (done_.load(std::memory_order_acquire)) {
                worker_.join();
                if (ok_) {
                    state_ = State::Connected;
                    attempt_ = 0;
                    error_.clear();
                    return Event::Reconnected;
                }
                error_ = workerError_;
                if (++attempt_ >= policy_.maxAttempts) {
                    state_ = State::GivenUp;
                    return Event::GaveUp;
                }
                state_ = State::Waiting;
                dueMs_ = nowMs + std::uint64_t(policy_.delayFor(attempt_));
            }
            break;
        case State::GivenUp:
            break;
        }
        return Event::None;
    }

    // The user asks for it (palette "Reconnect", Enter in a disconnected pane):
    // at once, with the attempts counted from zero. Also when the tunnel looks
    // alive: its ssh is then replaced (a link that hangs is not seen by
    // anything else). False when an attempt is already running.
    bool retryNow(std::uint64_t nowMs) {
        if (state_ == State::Connecting) {
            return false;
        }
        attempt_ = 0;
        dueMs_ = nowMs;
        start();
        return true;
    }

    State state() const noexcept {
        return state_;
    }
    int attempt()
        const noexcept { // Failed attempts since the connection was lost.
        return attempt_;
    }
    const std::string &lastError() const noexcept {
        return error_;
    }
    // When tick() has something to do by itself (a due attempt); empty while
    // connected or given up.
    std::optional<std::uint64_t> dueMs() const noexcept {
        return state_ == State::Waiting ? std::optional<std::uint64_t>(dueMs_)
                                        : std::nullopt;
    }

private:
    void start() {
        state_ = State::Connecting;
        done_ = false;
        ok_ = false;
        workerError_.clear();
        worker_ = std::thread([this] {
            std::string error;
            ok_ = tunnel_.reconnect(error, &cancel_);
            workerError_ = std::move(error);
            done_.store(true, std::memory_order_release);
        });
    }

    SshTunnel &tunnel_;
    ReconnectPolicy policy_;
    State state_ = State::Connected;
    int attempt_ = 0;
    std::uint64_t dueMs_ = 0;
    std::string error_;
    std::thread worker_;
    std::atomic<bool> done_{false};
    std::atomic<bool> cancel_{false};
    bool ok_ = false; // Written by the worker before done_, read after it.
    std::string workerError_; // Same.
};

} // namespace frontend
