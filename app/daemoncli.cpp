#include "daemoncli.h"

#include "daemonadmin.h"

#include "daemonconnect.h"
#include "terminaljson.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <spawn.h>
#include <sys/wait.h>

namespace {
std::vector<std::string> socketsOf(const DaemonOptions &daemon) {
    if (!daemon.socketPath.empty()) {
        return {daemon.socketPath};
    }
    return frontend::findDaemonSockets(frontend::daemonSocketDirs());
}
} // namespace

namespace {
// The daemon list or stop of another computer: matmux there does it
// (copied first with
// --daemon-install), with this terminal.
int viaRemoteAttach(const DaemonOptions &daemon,
                    std::vector<std::string> args) {
    frontend::SshTunnelOptions options;
    options.host = daemon.host;
    options.sshArguments = daemon.sshArguments;
    options.install = daemon.installAlways ? frontend::DaemonInstall::Always
                                           : frontend::DaemonInstall::Auto;
    options.assumeYes = daemon.assumeYes;
    options.progress = [](const std::string &line) {
        std::cerr << "matterm: " << line << "\n";
    };
    options.confirm = askOnTerminal;
    if (!daemon.socketPath.empty()) { // A socket of the other computer.
        args.push_back("--daemon-socket");
        args.push_back(daemon.socketPath);
    }
    std::string error;
    const int code = frontend::SshTunnel::runRemoteAttach(options, args, error);
    if (code < 0) {
        std::cerr << "matterm: " << error << "\n";
        return 1;
    }
    return code;
}
} // namespace

int runDaemonUpgrade(const DaemonOptions &daemon) {
    if (!daemon.host.empty()) {
        return viaRemoteAttach(daemon, {"--daemon-upgrade"});
    }
    // The daemon next to this program takes the terminals of the running one
    // over (docs/tasks/daemon-handover.md); the programs keep running.
    const std::string executable = frontend::daemonExecutable();
    std::vector<std::string> args = {executable, "--daemonize"};
    if (!daemon.socketPath.empty()) {
        args.push_back("--take-over-from");
        args.push_back(daemon.socketPath);
    }
    else {
        args.push_back("--take-over");
    }
    std::vector<char *> argv;
    for (auto &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    pid_t pid = 0;
    const int rc = ::posix_spawnp(&pid, executable.c_str(), nullptr, nullptr, argv.data(), environ);
    if (rc != 0) {
        std::cerr << "matmux: cannot start " << executable << ": " << std::strerror(rc) << "\n";
        return 1;
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    // The daemon says what it took over (or why it could not) on stderr.
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

int runDaemonList(const DaemonOptions &daemon) {
    if (!daemon.host.empty()) {
        return viaRemoteAttach(daemon, {"--daemon-list"});
    }
    const auto entries =
        frontend::listDaemons(socketsOf(daemon), frontend::realProbe());
    std::cout << frontend::formatDaemonList(entries);
    return 0;
}

int runDaemonStop(const DaemonOptions &daemon) {
    if (!daemon.host.empty()) {
        return viaRemoteAttach(daemon, {"--daemon-stop"});
    }
    const auto sockets = socketsOf(daemon);
    if (sockets.empty()) {
        std::cout << "No daemon found.\n";
        return 0;
    }
    if (sockets.size() > 1) {
        // One daemon on several sockets (it took the others over) is one daemon.
        const auto entries = frontend::listDaemons(sockets, frontend::realProbe());
        std::vector<std::uint32_t> pids;
        for (const auto &e : entries)
            if (e.pid == 0 || std::find(pids.begin(), pids.end(), e.pid) == pids.end())
                pids.push_back(e.pid);
        if (pids.size() == 1 && pids.front() != 0) {
            const auto result = frontend::stopDaemon(
                sockets.front(), frontend::realStopTools(askOnTerminal));
            std::cout << result.message << "\n";
            return result.stopped ? 0 : 1;
        }
    }
    if (sockets.size() > 1) {
        std::cout << frontend::formatDaemonList(
                         frontend::listDaemons(sockets, frontend::realProbe()))
                  << "Several daemons run: name the one to stop with "
                     "--daemon-socket SOCKET.\n";
        return 1;
    }
    const auto result = frontend::stopDaemon(
        sockets.front(), frontend::realStopTools(askOnTerminal));
    std::cout << result.message << "\n";
    return result.stopped ? 0 : 1;
}

namespace {
// The daemon to ask, chosen as the other commands choose it (an older one may be upgraded);
// started only when `start`. Empty with the reason on stderr when there is none to be had.
std::string scriptDaemon(const DaemonOptions &daemonIn, bool start) {
    DaemonOptions daemon = daemonIn;
    if (const auto error = selectDaemon(daemon, false, start); !error.empty()) {
        std::cerr << "matmux: " << error << "\n";
        return {};
    }
    return frontend::daemonSocket(daemon.socketPath);
}

// The terminals (with `details`: pid, folder and command, where the daemon has them). No daemon
// running: none. False (and the reason) when the daemon could not be asked.
bool scriptTerminals(const std::string &socket, std::vector<frontend::ScriptTerminal> &out, std::string &error,
                     bool details = true) {
    out.clear();
    if (!frontend::daemonRunning(socket)) {
        return true;
    }
    mtd::ControlWelcome welcome;
    welcome.version = 0;
    const auto reply = frontend::askDaemon(socket, mtd::ListSessions{}, error, 3000, &welcome);
    const auto *listed = reply ? std::get_if<mtd::SessionList>(&*reply) : nullptr;
    if (!listed) {
        if (error.empty()) {
            error = "unexpected answer from the daemon";
        }
        return false;
    }
    for (const auto &entry : listed->sessions) {
        frontend::ScriptTerminal t;
        t.id = entry.id;
        t.name = entry.name;
        t.attached = entry.attached;
        out.push_back(std::move(t));
    }
    const auto version = mtd::versionFromWelcome(welcome.build, welcome.version);
    if (!details || version.additive < 5) { // GetSessionDetails is 1.3.5.
        return true;
    }
    for (std::size_t at = 0; at < out.size();) {
        mtd::GetSessionDetails ask;
        for (std::size_t i = at; i < out.size() && ask.ids.size() < mtd::kMaxDetailIds; ++i) {
            ask.ids.push_back(out[i].id);
        }
        ask.includePid = version.additive >= 9; // Older: refused.
        std::string why;
        const auto answer = frontend::askDaemon(socket, ask, why, 3000);
        const auto *rows = answer ? std::get_if<mtd::SessionDetails>(&*answer) : nullptr;
        if (!rows || rows->processedCount == 0) {
            break; // The list stands without them.
        }
        for (const auto &row : rows->rows) {
            for (auto &t : out) {
                if (t.id == row.id) {
                    t.pid = row.pid;
                    t.cwd = row.cwd;
                    t.command = row.command;
                }
            }
        }
        at += rows->processedCount;
    }
    return true;
}

bool remoteRefused(const DaemonOptions &daemon, const char *what) {
    if (daemon.host.empty()) {
        return false;
    }
    std::cerr << "matmux: " << what << " is for this computer's daemon; on another one run it there (ssh HOST matmux "
              << what << " ...)\n";
    return true;
}
} // namespace

int runNewDetached(const DaemonOptions &daemon, const std::string &cwdIn) {
    if (remoteRefused(daemon, "--detached")) {
        return 2;
    }
    const std::string &name = daemon.attachName;
    if (!name.empty() && !mtd::validTerminalName(name)) {
        std::cerr << "matmux: not a valid name (at most 64 bytes, no control characters): " << name << "\n";
        return 2;
    }
    if (daemon.attachCommand.size() > mtd::kMaxArguments) {
        std::cerr << "matmux: at most " << mtd::kMaxArguments << " words in the command\n";
        return 2;
    }
    for (const auto &word : daemon.attachCommand) {
        if (word.size() > mtd::kMaxArgument) {
            std::cerr << "matmux: a word of the command is longer than " << mtd::kMaxArgument << " bytes\n";
            return 2;
        }
    }
    // The folder, absolute (the daemon ignores one that does not exist: refused here instead).
    std::string cwd;
    {
        char resolved[PATH_MAX];
        const std::string wanted = cwdIn.empty() ? "." : cwdIn;
        if (!::realpath(wanted.c_str(), resolved) || ::access(resolved, X_OK) != 0) {
            std::cerr << "matmux: no such folder: " << wanted << "\n";
            return 1;
        }
        struct stat info {};
        if (::stat(resolved, &info) != 0 || !S_ISDIR(info.st_mode)) {
            std::cerr << "matmux: not a folder: " << wanted << "\n";
            return 1;
        }
        cwd = resolved;
    }
    const auto socket = scriptDaemon(daemon, true);
    if (socket.empty()) {
        return 1;
    }
    std::vector<frontend::ScriptTerminal> terminals;
    std::string error;
    if (!scriptTerminals(socket, terminals, error, false)) {
        std::cerr << "matmux: cannot ask the daemon: " << error << "\n";
        return 1;
    }
    if (!name.empty()) {
        for (const auto &t : terminals) {
            if (t.name == name) {
                std::cerr << "matmux: a terminal called " << name << " already runs\n";
                return 1;
            }
        }
    }
    mtd::CreateTerminal request;
    request.cwd = cwd;
    request.command = daemon.attachCommand;
    request.name = name;
    winsize size{};
    const bool sized = ::ioctl(1, TIOCGWINSZ, &size) == 0 && size.ws_col > 0 && size.ws_row > 0;
    request.columns = sized ? size.ws_col : 80; // The first client to attach sets its own.
    request.rows = sized ? size.ws_row : 24;
    const auto id = frontend::createTerminal(socket, request, error);
    if (!id) {
        std::cerr << "matmux: the daemon could not start the terminal: " << error << "\n";
        return 1;
    }
    // A program that could not start (not found) ends at once: said, not taken for running.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    if (scriptTerminals(socket, terminals, error, false) &&
        std::none_of(terminals.begin(), terminals.end(), [&](const auto &t) { return t.id == *id; })) {
        std::cerr << "matmux: the program ended at once (not found, or it failed)\n";
        return 1;
    }
    return 0;
}

int runTerminalList(const DaemonOptions &daemon, bool json) {
    if (remoteRefused(daemon, "--list")) {
        return 2;
    }
    const auto socket = scriptDaemon(daemon, false);
    if (socket.empty()) {
        return 1;
    }
    std::vector<frontend::ScriptTerminal> terminals;
    std::string error;
    if (!scriptTerminals(socket, terminals, error, json)) {
        std::cerr << "matmux: cannot ask the daemon: " << error << "\n";
        return 1;
    }
    std::cout << (json ? frontend::terminalsJson(terminals) : frontend::terminalNames(terminals));
    return 0;
}

int runTerminalKill(const DaemonOptions &daemon, const std::string &name) {
    if (remoteRefused(daemon, "--kill")) {
        return 2;
    }
    const auto socket = scriptDaemon(daemon, false);
    if (socket.empty()) {
        return 1;
    }
    std::vector<frontend::ScriptTerminal> terminals;
    std::string error;
    if (!scriptTerminals(socket, terminals, error, false)) {
        std::cerr << "matmux: cannot ask the daemon: " << error << "\n";
        return 1;
    }
    std::vector<std::string> ids;
    for (const auto &t : terminals) {
        if (t.name == name || t.id == name) {
            ids.push_back(t.id);
        }
    }
    if (ids.empty()) {
        std::cerr << "matmux: no terminal is called " << name << "\n";
        return 1;
    }
    for (const auto &id : ids) {
        if (!frontend::endSession(socket, id, error) && error.find("older") != std::string::npos) {
            std::cerr << "matmux: " << error << "\n";
            return 1;
        }
    }
    // Hung up, killed after a short grace: gone within seconds.
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < until) {
        if (scriptTerminals(socket, terminals, error, false) &&
            std::none_of(terminals.begin(), terminals.end(), [&](const auto &t) {
                return std::find(ids.begin(), ids.end(), t.id) != ids.end();
            })) {
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::cerr << "matmux: " << name << " still runs after 10 s\n";
    return 1;
}
