// matterm-daemon: keeps terminal sessions alive on a private Unix socket (docs/tasks/daemon.md).
#include "daemon.h"
#include "daemonclient.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <tuple>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
void usage() {
    (void)std::fputs("usage: matterm-daemon [--daemon-socket PATH] "
                     "[--idle-seconds N] [--daemonize] [--perf-log FILE]\n"
                     "  --perf-log FILE       append diagnostic metrics (or "
                     "MATTERM_PERF_LOG)\n"
                     "  --daemon-socket PATH  use PATH instead of "
                     "$XDG_RUNTIME_DIR/matterm/daemon-<version>.sock\n"
                     "  --idle-seconds N      exit after N seconds with no "
                     "sessions and no client (default 60, 0 = never)\n"
                     "  --daemonize           detach; the parent returns once "
                     "the socket is ready\n"
                     "  --ensure              like --daemonize, but do nothing "
                     "when a daemon already answers there\n"
                     "                        (without --daemon-socket: when a "
                     "compatible daemon runs in the socket folder)\n"
                     "  --take-over           take the terminals and sockets of the newest "
                     "running daemon\n"
                     "                        over (docs/tasks/daemon-handover.md); with "
                     "--ensure only of\n"
                     "                        an older one, else like --ensure\n"
                     "  --take-over-from PATH take over the daemon on PATH\n"
                     "  --version             print the control version\n"
                     "  --print-socket        print the socket path (after the "
                     "daemon is up, with --ensure/--daemonize)\n",
                     stderr);
}
// True when something accepts connections on `path` (for --ensure; the caller checks nothing else).
bool answers(const std::string &path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof address.sun_path) return false;
    std::memcpy(address.sun_path, path.data(), path.size());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    const bool ok = ::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0;
    ::close(fd);
    return ok;
}
// The newest daemon in the socket folder that this build can work with (a
// daemon of the same breaking version, whatever the name of its socket), or
// empty. For --ensure without a socket name: an older compatible daemon is
// reused instead of starting a second one next to it.
std::string compatibleSocket() {
    const auto mine = mtd::ownVersion();
    std::string best;
    mtd::Version bestVersion;
    for (const auto &socket : mtd::daemonSocketsIn(mtd::socketDirectory())) {
        std::string error;
        const auto info = frontend::probeDaemon(socket, error, 1000);
        if (!info || mtd::compatibility(mine, info->version) ==
                         mtd::Compatibility::Incompatible)
            continue;
        if (best.empty() || bestVersion.additive < info->version.additive) {
            best = socket;
            bestVersion = info->version;
        }
    }
    return best;
}
} // namespace

int main(int argc, char **argv) {
    auto config = mtd::defaultConfig();
    bool detach = false;
    bool ensure = false;
    bool printSocket = false;
    bool explicitSocket = false;
    bool takeOver = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--daemon-socket" && i + 1 < argc) {
            config.socketPath = argv[++i];
            config.privateDirectory = false;
            explicitSocket = true;
        }
        else if (a == "--idle-seconds" && i + 1 < argc) {
            char *end = nullptr;
            const long v = std::strtol(argv[++i], &end, 10);
            if (!end || *end || v < 0 || v > 86400) {
                usage();
                return 2;
            }
            config.idleExitSeconds = unsigned(v);
        }
        else if (a == "--perf-log" && i + 1 < argc) {
            config.perfLogPath = argv[++i];
        }
        else if (a == "--daemonize") {
            detach = true;
        }
        else if (a == "--ensure") {
            detach = true;
            ensure = true;
        }
        else if (a == "--take-over") {
            takeOver = true;
        }
        else if (a == "--take-over-from" && i + 1 < argc) {
            takeOver = true;
            config.takeOverFrom = argv[++i];
        }
        else if (a == "--version") {
            (void)std::printf("matterm-daemon %s\n",
                              mtd::toString(mtd::ownVersion()).c_str());
            return 0;
        }
        else if (a == "--print-socket") {
            printSocket = true;
        }
        else {
            usage();
            return a == "--help" ? 0 : 2;
        }
    }
    if (printSocket && !detach) {
        (void)std::printf("%s\n", config.socketPath.c_str());
        return 0;
    }
    if (takeOver && config.takeOverFrom.empty()) {
        // The newest daemon that answers. With --ensure only an older one is
        // taken over; one as new as we are is used as it is.
        const auto mine = mtd::ownVersion();
        for (const auto &socket : mtd::daemonSocketsIn(mtd::socketDirectory())) {
            std::string why;
            const auto info = frontend::probeDaemon(socket, why, 1000);
            if (!info)
                continue;
            const auto &v = info->version;
            const bool older = std::tie(v.format, v.breaking, v.additive) <
                               std::tie(mine.format, mine.breaking, mine.additive);
            if (ensure && !older) {
                if (printSocket)
                    (void)std::printf("%s\n", socket.c_str());
                return 0;
            }
            config.takeOverFrom = socket;
            break;
        }
        if (config.takeOverFrom.empty() && !ensure) {
            (void)std::fprintf(stderr, "matterm-daemon: no running daemon to take over\n");
            return 1;
        }
    }
    const bool takingOver = !config.takeOverFrom.empty();
    if (ensure && !explicitSocket && !takingOver) {
        if (const auto existing = compatibleSocket(); !existing.empty()) {
            if (printSocket)
                (void)std::printf("%s\n", existing.c_str());
            return 0;
        }
    }
    if (ensure && !takingOver && answers(config.socketPath)) {
        if (printSocket) (void)std::printf("%s\n", config.socketPath.c_str());
        return 0;
    }
    int ready[2] = {-1, -1};
    if (detach) {
        if (::pipe(ready) != 0) {
            std::perror("pipe");
            return 1;
        }
        const pid_t pid = ::fork();
        if (pid < 0) {
            std::perror("fork");
            return 1;
        }
        if (pid > 0) {
            // Parent: wait for the child to report; relay its error text.
            ::close(ready[1]);
            char buf[512];
            const auto n = ::read(ready[0], buf, sizeof buf - 1);
            if (n >= 1 && buf[0] == 0) {
                if (n > 1) (void)std::fprintf(stderr, "matterm-daemon: %.*s\n", int(n - 1), buf + 1);
                if (printSocket) (void)std::printf("%s\n", config.socketPath.c_str());
                return 0;
            }
            if (n > 1) (void)std::fprintf(stderr, "matterm-daemon: %.*s\n", int(n - 1), buf + 1);
            return 1;
        }
        ::close(ready[0]);
        ::setsid();
    }
    const std::string takeOverFrom = config.takeOverFrom;
    mtd::Daemon d(std::move(config));
    std::string error;
    if (!d.start(error)) {
        if (detach) {
            const std::string msg = '\1' + error;
            [[maybe_unused]] const auto w = ::write(ready[1], msg.data(), msg.size());
        }
        else {
            (void)std::fprintf(stderr, "matterm-daemon: %s\n", error.c_str());
        }
        return 1;
    }
    std::string note;
    if (takingOver)
        note = "took over " + std::to_string(d.takenOver()) + " terminals from " +
               takeOverFrom;
    if (!detach && !note.empty())
        (void)std::fprintf(stderr, "matterm-daemon: %s\n", note.c_str());
    if (detach) {
        const std::string ok = std::string(1, '\0') + note;
        [[maybe_unused]] const auto w = ::write(ready[1], ok.data(), ok.size());
        ::close(ready[1]);
        const int null = ::open("/dev/null", O_RDWR);
        if (null >= 0) {
            ::dup2(null, 0);
            ::dup2(null, 1);
            ::dup2(null, 2);
            if (null > 2) ::close(null);
        }
    }
    d.run();
    return 0;
}
