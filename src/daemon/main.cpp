// matterm-daemon: keeps terminal sessions alive on a private Unix socket (docs/tasks/daemon.md).
#include "daemon.h"
#include "daemonclient.h"
#include "tidy.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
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
                     "--ensure: of every\n"
                     "                        older one (and stop old ones without terminals; "
                     "src/daemon/tidy.h)\n"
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
// Each line of `text` on stderr, as the daemon's.
void sayEach(const std::string &text) {
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        (void)std::fprintf(stderr, "matterm-daemon: %.*s\n", int(end - at), text.c_str() + at);
        at = end + 1;
    }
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
    std::vector<std::string> tidyNotes; // What --ensure --take-over did besides (stderr).
    if (takeOver && ensure && config.takeOverFrom.empty()) {
        // One daemon of this version for every terminal there is (src/daemon/tidy.h).
        std::vector<mtd::DaemonSeen> seen;
        for (const auto &socket : mtd::daemonSocketsIn(mtd::socketDirectory())) {
            std::string why;
            const auto info = frontend::probeDaemon(socket, why, 1000);
            if (!info)
                continue;
            mtd::DaemonSeen d;
            d.socket = socket;
            d.version = info->version;
            d.pid = info->welcome.pid;
            // Without a status (it did not say) it counts as busy: never stopped.
            d.sessions = info->status ? info->status->sessions : 1;
            // Its clients besides this probe (which the daemon counts too).
            d.clients = info->status ? (info->status->clients > 0 ? info->status->clients - 1 : 0) : 1;
            seen.push_back(std::move(d));
        }
        const auto plan = mtd::planTidy(std::move(seen), mtd::ownVersion());
        int stopped = 0;
        for (const auto &socket : plan.stop) {
            std::string why;
            const auto reply = frontend::askDaemon(socket, mtd::Shutdown{0}, why, 3000);
            const auto *done = reply ? std::get_if<mtd::ShutdownReply>(&*reply) : nullptr;
            stopped += done && done->done;
        }
        if (stopped > 0)
            tidyNotes.push_back("stopped " + std::to_string(stopped) + " old daemon" +
                                (stopped == 1 ? "" : "s") + " without terminals");
        for (const auto &d : plan.left)
            tidyNotes.push_back("an old daemon (" + mtd::toString(d.version) + ") on " + d.socket +
                                " still has " + std::to_string(d.sessions) +
                                " terminals; to end them: matmux --daemon-stop --daemon-socket " +
                                d.socket);
        if (!plan.use.empty()) {
            for (const auto &n : tidyNotes)
                sayEach(n);
            if (printSocket)
                (void)std::printf("%s\n", plan.use.c_str());
            return 0;
        }
        config.takeOverFrom = plan.takeOverFrom;
        config.alsoTakeOverFrom = plan.alsoTakeOver;
    }
    if (takeOver && !ensure && config.takeOverFrom.empty()) {
        // The newest daemon that answers.
        for (const auto &socket : mtd::daemonSocketsIn(mtd::socketDirectory())) {
            std::string why;
            const auto info = frontend::probeDaemon(socket, why, 1000);
            if (!info)
                continue;
            config.takeOverFrom = socket;
            break;
        }
        if (config.takeOverFrom.empty()) {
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
            char buf[4096];
            const auto n = ::read(ready[0], buf, sizeof buf - 1);
            if (n >= 1 && buf[0] == 0) {
                // "\0SOCKET\nNOTE": the socket to use, and what happened.
                const std::string text(buf + 1, std::size_t(n - 1));
                const auto line = text.find('\n');
                const std::string socket = text.substr(0, line);
                const std::string note =
                    line == std::string::npos ? std::string() : text.substr(line + 1);
                sayEach(note);
                if (printSocket) (void)std::printf("%s\n", socket.c_str());
                return 0;
            }
            if (n > 1) (void)std::fprintf(stderr, "matterm-daemon: %.*s\n", int(n - 1), buf + 1);
            return 1;
        }
        ::close(ready[0]);
        ::setsid();
    }
    const std::string takeOverFrom = config.takeOverFrom;
    const auto fallback = config; // Without the takeover, should it fail.
    auto d = std::make_unique<mtd::Daemon>(std::move(config));
    std::string error;
    std::string note;
    bool started = d->start(error);
    if (!started && takingOver && ensure) {
        // --ensure must give a daemon: the old one as it is when we can work
        // with it, else a new one next to it.
        const auto failed = "could not take over " + takeOverFrom + " (" + error + ")";
        std::string why;
        const auto info = frontend::probeDaemon(takeOverFrom, why, 1000);
        if (info && mtd::compatibility(mtd::ownVersion(), info->version) !=
                        mtd::Compatibility::Incompatible) {
            const std::string ok = std::string(1, '\0') + takeOverFrom + "\n" + failed +
                                   "; using it as it is";
            if (detach) {
                [[maybe_unused]] const auto w = ::write(ready[1], ok.data(), ok.size());
            }
            else {
                (void)std::fprintf(stderr, "matterm-daemon: %s\n", ok.c_str() + 1);
            }
            return 0;
        }
        auto plain = fallback;
        plain.takeOverFrom.clear();
        d = std::make_unique<mtd::Daemon>(std::move(plain));
        error.clear();
        started = d->start(error);
        note = failed + "; started a new daemon next to it";
    }
    if (!started) {
        if (detach) {
            const std::string msg = '\1' + error;
            [[maybe_unused]] const auto w = ::write(ready[1], msg.data(), msg.size());
        }
        else {
            (void)std::fprintf(stderr, "matterm-daemon: %s\n", error.c_str());
        }
        return 1;
    }
    if (takingOver && note.empty())
        note = "took over " + std::to_string(d->takenOver()) + " terminals from " +
               takeOverFrom +
               (fallback.alsoTakeOverFrom.empty()
                    ? std::string()
                    : " and " + std::to_string(fallback.alsoTakeOverFrom.size() -
                                               d->takeOverProblems().size()) +
                          " more daemons");
    for (const auto &p : d->takeOverProblems())
        tidyNotes.push_back(p);
    for (const auto &n : tidyNotes)
        note += (note.empty() ? "" : "\n") + n;
    if (!detach)
        sayEach(note);
    if (detach) {
        const std::string ok = std::string(1, '\0') + fallback.socketPath + "\n" + note;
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
    d->run();
    return 0;
}
