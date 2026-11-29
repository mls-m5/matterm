#include "daemoncli.h"

#include "daemonadmin.h"

#include "daemonconnect.h"

#include <algorithm>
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
