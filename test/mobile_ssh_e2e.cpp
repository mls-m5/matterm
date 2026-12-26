// The phone app's ssh link from end to end, against a real sshd of its own on 127.0.0.1 (only
// built when sshd and ssh-keygen are installed; it passes with a note when sshd cannot start):
//   1. a plain shell: the host key is asked about once, a command runs, `exit` ends it;
//   2. the second connection asks nothing (the key is known now);
//   3. matmux: missing, so the app's copy is installed after asking; a command in its terminal;
//   4. the connection dies (sshd and its sessions killed): lost() says so; with sshd back, a new
//      connection with `matmux --last` comes back to the same terminal, its output still there;
//   5. tabs: the daemon there over its protocol through ssh: listed, attached, typed into;
//   6. ports forwarded both ways reach an echo server;
//   8. through a jump host (the same sshd);
//   7. the computer stops answering without closing anything (sshd stopped, as when a phone's
//      network went away in its sleep): probe() finds out within seconds.
// The sessions get a HOME and XDG_RUNTIME_DIR inside the work folder, so nothing touches the
// user's own matterm. Usage: mobile_ssh_e2e WORKDIR MATMUX MATTERM-DAEMON
#include "clientsession.h"
#include "control.h"
#include "daemonsession.h"
#include "filesession.h"
#include <fcntl.h>
#include "sshlink.h"
#include "unixchannel.h"

#include <arpa/inet.h>
#include <libssh/libssh.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <pwd.h>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <vector>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

int failures = 0;
void check(bool ok, const std::string &what) {
    std::cout << (ok ? "pass  " : "FAIL  ") << what << "\n";
    if (!ok) {
        ++failures;
    }
}

std::string readAll(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

struct Sshd {
    pid_t pid = 0;
    fs::path config;
    int port = 0;
    bool start() {
        pid = fork();
        if (pid == 0) {
            setpgid(0, 0); // Its own group: killing it takes the sessions too.
            const std::string c = config.string();
            execl("/usr/sbin/sshd", "/usr/sbin/sshd", "-D", "-f", c.c_str(), "-o", ("Port=" + std::to_string(port)).c_str(),
                  static_cast<char *>(nullptr));
            _exit(127);
        }
        std::this_thread::sleep_for(500ms);
        int status = 0;
        return waitpid(pid, &status, WNOHANG) == 0;
    }
    // sshd and every process under it (the connections' sshd processes may leave its group),
    // as a computer that vanished: the connections die without a goodbye.
    void kill() {
        signal(SIGKILL);
        waitpid(pid, nullptr, 0);
        pid = 0;
    }
    void signal(int number) {
        if (pid <= 0) {
            return;
        }
        std::vector<pid_t> tree{pid};
        for (bool grew = true; grew;) {
            grew = false;
            for (const auto &entry : fs::directory_iterator("/proc")) {
                const pid_t child = std::atoi(entry.path().filename().c_str());
                if (child <= 0 || std::find(tree.begin(), tree.end(), child) != tree.end()) {
                    continue;
                }
                std::istringstream stat(readAll(entry.path() / "stat"));
                std::string skip;
                pid_t parent = 0;
                // pid (comm) state ppid; comm has no spaces for sshd and shells.
                stat >> skip >> skip >> skip >> parent;
                if (std::find(tree.begin(), tree.end(), parent) != tree.end()) {
                    tree.push_back(child);
                    grew = true;
                }
            }
        }
        for (const auto p : tree) {
            std::error_code error;
            const auto exe = fs::read_symlink("/proc/" + std::to_string(p) + "/exe", error);
            if (!error && exe.filename() == "sshd") {
                ::kill(p, number); // The daemon and matmux's terminals are not sshd: they stay.
            }
        }
    }
};

// One connection, driven like the app does: poll, answer questions, collect output.
struct Session {
    mobile::SshLink link;
    std::string output;
    std::vector<mobile::SshLink::Question::Kind> asked;
    std::optional<int> exited;
    std::optional<std::string> closed;
    std::function<std::string(const mobile::SshLink::Question &)> reply;

    Session(mobile::SshSetup setup, std::function<std::string(const mobile::SshLink::Question &)> answer)
        : link(std::move(setup), 100, 30), reply(std::move(answer)) {
        TerminalLink::Events events;
        events.output = [this](std::string_view bytes) { output.append(bytes); };
        events.exited = [this](int code, int) { exited = code; };
        events.closed = [this](std::string_view why) { closed = std::string(why); };
        link.setEvents(std::move(events));
        link.onQuestion = [this](const mobile::SshLink::Question &q) {
            asked.push_back(q.kind);
            link.answer(reply(q));
        };
        link.onStatus = [](const std::string &text) { std::cout << "      " << text << "\n"; };
    }
    // Polls until `done` or the time is up; true when done.
    bool until(const std::function<bool()> &done, std::chrono::milliseconds limit = 20s) {
        const auto end = std::chrono::steady_clock::now() + limit;
        while (std::chrono::steady_clock::now() < end) {
            link.poll();
            if (done()) {
                return true;
            }
            std::this_thread::sleep_for(10ms);
        }
        link.poll();
        return done();
    }
    bool sees(const std::string &text, std::chrono::milliseconds limit = 20s) {
        return until([&] { return output.find(text) != std::string::npos; }, limit);
    }
};

// Daemons started under `bin` (found by their executable), stopped at the end.
void stopDaemons(const fs::path &bin) {
    for (const auto &entry : fs::directory_iterator("/proc")) {
        std::error_code error;
        const auto exe = fs::read_symlink(entry.path() / "exe", error);
        if (!error && exe.parent_path() == bin) {
            ::kill(std::atoi(entry.path().filename().c_str()), SIGTERM);
        }
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 4) {
        std::cerr << "usage: mobile_ssh_e2e WORKDIR MATMUX MATTERM-DAEMON\n";
        return 2;
    }
    const fs::path work = fs::absolute(argv[1]);
    fs::remove_all(work);
    fs::create_directories(work / "home");
    fs::create_directories(work / "run");
    fs::create_directories(work / "app");
    fs::create_directories(work / "bundle");
    fs::permissions(work / "run", fs::perms::owner_all);
    const auto keygen = [&](const fs::path &file) {
        return std::system(("ssh-keygen -q -t ed25519 -N '' -f '" + file.string() + "'").c_str()) == 0;
    };
    if (!keygen(work / "host_key")) {
        std::cout << "ssh-keygen failed: skipped\n";
        return 0;
    }
    // The app's key, and the computer's authorized_keys allowing it.
    std::string error;
    const auto publicKey = mobile::ensureIdentity((work / "app/id_ed25519").string(), "test", error);
    check(!publicKey.empty() && publicKey.rfind("ssh-ed25519 ", 0) == 0, "the app makes an Ed25519 key");
    check((fs::status(work / "app/id_ed25519").permissions() & (fs::perms::group_all | fs::perms::others_all)) ==
              fs::perms::none,
          "only the owner can read the private key");
    std::ofstream(work / "authorized_keys") << publicKey << "\n";
    Sshd sshd;
    sshd.port = 20000 + int(getpid() % 20000);
    sshd.config = work / "sshd_config";
    std::ofstream(sshd.config) << "ListenAddress 127.0.0.1\nHostKey " << (work / "host_key").string()
                               << "\nAuthorizedKeysFile " << (work / "authorized_keys").string()
                               << "\nPidFile " << (work / "sshd.pid").string()
                               << "\nUsePAM no\nStrictModes no\nPasswordAuthentication no\n"
                                  "KbdInteractiveAuthentication no\nSetEnv HOME="
                               << (work / "home").string() << " XDG_RUNTIME_DIR=" << (work / "run").string()
                               << "\n";
    if (!sshd.start()) {
        std::cout << "sshd did not start (not allowed here?): skipped\n";
        return 0;
    }
    // The bundle the app would carry.
    fs::copy_file(argv[2], work / "bundle/matmux");
    fs::copy_file(argv[3], work / "bundle/matterm-daemon");
    std::ofstream(work / "bundle/manifest") << "matterm-daemon-test matterm-daemon matterm-daemon\n"
                                               "matmux-test matmux matmux\n";

    mobile::SshSetup setup;
    setup.computer.name = "here";
    setup.computer.host = "127.0.0.1";
    setup.computer.port = sshd.port;
    setup.computer.user = getpwuid(getuid())->pw_name;
    setup.computer.mode = mobile::Computer::Mode::Shell;
    setup.identity = (work / "app/id_ed25519").string();
    setup.knownHosts = (work / "app/known_hosts").string();
    setup.bundle = [&] {
        std::vector<mobile::SshSetup::Program> programs;
        programs.push_back({"matterm-daemon-test", "matterm-daemon", readAll(work / "bundle/matterm-daemon")});
        programs.push_back({"matmux-test", "matmux", readAll(work / "bundle/matmux")});
        return programs;
    };
    const auto yes = [](const mobile::SshLink::Question &) { return std::string("y"); };

    {
        Session s(setup, yes);
        check(s.until([&] { return s.link.connected(); }), "1. a shell connects");
        check(s.asked.size() == 1 && s.asked[0] == mobile::SshLink::Question::Kind::HostKey,
              "1. the unknown host key is asked about");
        s.link.sendInput("echo hi-$((1+2))\r");
        check(s.sees("hi-3"), "1. a command runs in the shell");
        s.link.sendInput("exit\r");
        check(s.until([&] { return s.exited.has_value(); }) && *s.exited == 0, "1. exit ends it with code 0");
        check(!s.link.lost(), "1. an exit is not a lost connection");
    }
    {
        Session s(setup, yes);
        check(s.until([&] { return s.link.connected(); }) && s.asked.empty(), "2. a known host asks nothing");
        s.link.close();
    }
    setup.computer.mode = mobile::Computer::Mode::Matmux;
    {
        Session s(setup, yes);
        check(s.until([&] { return s.link.connected(); }, 60s), "3. matmux starts");
        check(s.asked.size() == 1 && s.asked[0] == mobile::SshLink::Question::Kind::Install,
              "3. installing matmux is asked about");
        check(fs::is_symlink(work / "home/.local/share/matterm/bin/matmux") &&
                  fs::exists(work / "home/.local/share/matterm/bin/matterm-daemon-test"),
              "3. matmux and the daemon are installed with versioned names");
        std::this_thread::sleep_for(1s); // The new terminal's shell starts.
        s.link.sendInput("echo before-$((40+2))\r");
        check(s.sees("before-42"), "3. a command runs in matmux's terminal");
        sshd.kill();
        check(s.until([&] { return s.closed.has_value(); }, 40s) && s.link.lost(),
              "4. a dead connection is noticed as lost");
    }
    check(sshd.start(), "4. sshd is back");
    {
        Session s(setup, yes);
        check(s.until([&] { return s.link.connected(); }, 30s) && s.asked.empty(),
              "4. connecting again asks nothing (matmux is there)");
        check(s.sees("before-42"), "4. matmux --last shows the same terminal, its output kept");
        s.link.sendInput("echo after-$((50+5))\r");
        check(s.sees("after-55"), "4. and it takes commands");
        s.link.sendInput("\x02" "d"); // Ctrl+B d: matmux detaches and ends.
        check(s.until([&] { return s.exited.has_value(); }), "4. Ctrl+B d ends matmux, not as lost");
    }
    {
        // No copy in the app: the computer downloads the release (here a folder of the same
        // programs, through file:// as curl reads it), checked by its SHA256SUMS.
        const auto release = work / "release/v0.1.0";
        fs::create_directories(release);
        fs::copy_file(work / "bundle/matmux", release / "matmux-linux-x86_64");
        fs::copy_file(work / "bundle/matterm-daemon", release / "matterm-daemon-linux-x86_64");
        std::system(("cd '" + release.string() +
                     "' && sha256sum matmux-linux-x86_64 matterm-daemon-linux-x86_64 > SHA256SUMS")
                        .c_str());
        fs::remove_all(work / "home/.local/share/matterm/bin");
        auto downloading = setup;
        downloading.bundle = {};
        downloading.release = "0.1.0";
        downloading.releaseBase = "file://" + (work / "release").string();
        Session s(downloading, yes);
        check(s.until([&] { return s.link.connected(); }, 60s), "4b. without a bundle: matmux is downloaded and runs");
        check(s.asked.size() == 1 && s.asked[0] == mobile::SshLink::Question::Kind::Install,
              "4b. downloading is asked about");
        check(s.sees("after-55"), "4b. and it shows the same terminal");
        s.link.sendInput("\x02" "d");
        s.until([&] { return s.exited.has_value(); });
    }
    setup.computer.mode = mobile::Computer::Mode::Tabs;
    {
        Session s(setup, yes);
        std::string socket;
        s.link.onDaemon = [&](const std::string &path) { socket = path; };
        check(s.until([&] { return !socket.empty(); }, 30s) && socket.front() == '/',
              "5. tabs: the daemon there is ready, its socket known");
        // A control conversation through a stream: the terminal matmux made is listed.
        UnixSocketChannel control(s.link.openStream());
        std::optional<mtd::ControlReply> reply;
        bool welcomed = false;
        MessageChannel::Events events;
        events.opened = [&] {
            std::string bytes;
            mtd::encode(mtd::ControlRequest(mtd::ControlHello{}), bytes);
            control.send(bytes);
            bytes.clear();
            mtd::encode(mtd::ControlRequest(mtd::ListSessions{}), bytes);
            control.send(bytes);
        };
        events.message = [&](std::string_view bytes) {
            const auto decoded = mtd::decodeReply(bytes);
            if (decoded && !welcomed && std::holds_alternative<mtd::ControlWelcome>(*decoded)) {
                welcomed = true;
            }
            else if (decoded) {
                reply = *decoded;
            }
        };
        control.setEvents(std::move(events));
        check(s.until([&] {
            control.poll();
            return reply.has_value();
        }),
              "5. tabs: the daemon answers over the protocol");
        const auto *list = reply ? std::get_if<mtd::SessionList>(&*reply) : nullptr;
        check(list && list->sessions.size() == 1, "5. tabs: one terminal is listed");
        if (list && !list->sessions.empty()) {
            // Attached as a pane of the desktop app is: a ClientSession over a stream.
            UnixSocketChannel stream(s.link.openStream());
            ClientSession::Config config;
            const auto begin = std::chrono::steady_clock::now();
            config.clock = [begin] {
                return protocol::Time(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - begin));
            };
            config.extraFeatures = protocol::featureDaemon;
            config.sessionId = list->sessions[0].id;
            config.columns = 100;
            config.rows = 30;
            config.replay = true;
            std::string seen;
            config.resetForReplay = [&] { seen.clear(); };
            ClientSession terminal(stream, config);
            TerminalLink::Events out;
            out.output = [&](std::string_view bytes) { seen.append(bytes); };
            terminal.setEvents(std::move(out));
            const auto shows = [&](const std::string &text) {
                return s.until([&] {
                    stream.poll();
                    terminal.tick();
                    return seen.find(text) != std::string::npos;
                });
            };
            check(shows("after-55"), "5. tabs: attaching replays the terminal");
            terminal.sendInput("echo tabs-$((3+4))\r");
            check(shows("tabs-7"), "5. tabs: and it takes commands");
        }
        {
            // Files through the same connection (src/mobile/filesession.h): list, fetch, send.
            const auto folder = work / "home/files";
            fs::create_directories(folder / "sub");
            std::string big(300000, '\0');
            for (std::size_t i = 0; i < big.size(); ++i) {
                big[i] = char((i * 31 + i / 977) & 0xff);
            }
            std::ofstream(folder / "sub/big.bin", std::ios::binary) << big;
            mobile::FileSession files(s.link.openStream());
            std::optional<mobile::FileSession::Listing> listing;
            bool answered = false;
            files.list(folder.string(), [&](std::optional<mobile::FileSession::Listing> l, const std::string &) {
                listing = std::move(l);
                answered = true;
            });
            check(s.until([&] {
                files.poll();
                return answered;
            }) && listing && listing->entries.size() == 2,
                  "5b. files: the folder is listed over ssh");
            const auto fetched = work / "fetched.bin";
            std::string fileError = "unset";
            files.download((folder / "sub/big.bin").string(), ::open(fetched.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600),
                           {}, [&](const std::string &e) { fileError = e; });
            check(s.until([&] {
                files.poll();
                return fileError != "unset";
            }, 60s) && fileError.empty(),
                  "5b. files: a 300 kB file is fetched");
            std::ifstream in(fetched, std::ios::binary);
            const std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            check(got == big, "5b. files: exactly as it is there");
            fileError = "unset";
            files.upload(::open(fetched.c_str(), O_RDONLY), big.size(), (folder / "back.bin").string(), false, {},
                         [&](const std::string &e) { fileError = e; });
            check(s.until([&] {
                files.poll();
                return fileError != "unset";
            }, 60s) && fileError.empty() && fs::file_size(folder / "back.bin") == big.size(),
                  "5b. files: and sent back");
        }
        s.link.close();
    }
    {
        // The copy the app installed, but older than the app: updated without asking.
        const auto bin = work / "home/.local/share/matterm/bin";
        std::ofstream(bin / "matterm-daemon-old") << "#!/bin/sh\necho 'matterm-daemon 1.3.1+0ld'\n";
        fs::permissions(bin / "matterm-daemon-old", fs::perms::owner_all);
        fs::remove(bin / "matterm-daemon");
        fs::create_symlink("matterm-daemon-old", bin / "matterm-daemon");
        Session s(setup, yes);
        std::string socket;
        s.link.onDaemon = [&](const std::string &path) { socket = path; };
        check(s.until([&] { return !socket.empty(); }, 60s), "5c. an older daemon the app installed: connected");
        check(s.asked.empty(), "5c. updating the app's own copy asks nothing");
        check(fs::read_symlink(bin / "matterm-daemon") == "matterm-daemon-test", "5c. the app's daemon is in place again");
        s.link.close();
    }
    {
        // An echo server here stands for a web server on either side.
        const int server = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof address;
        ::bind(server, reinterpret_cast<sockaddr *>(&address), sizeof address);
        ::listen(server, 8);
        ::getsockname(server, reinterpret_cast<sockaddr *>(&address), &length);
        const int echoPort = ntohs(address.sin_port);
        std::thread([server] {
            while (true) {
                const int c = ::accept(server, nullptr, nullptr);
                if (c < 0) {
                    return;
                }
                char b[256];
                ssize_t n;
                while ((n = ::read(c, b, sizeof b)) > 0) {
                    ::write(c, b, std::size_t(n));
                }
                ::close(c);
            }
        }).detach();
        const int local = sshd.port + 1, remote = sshd.port + 2;
        auto forwarding = setup;
        forwarding.computer.mode = mobile::Computer::Mode::Shell;
        forwarding.computer.forwards = {{false, local, "127.0.0.1", echoPort}, {true, remote, "127.0.0.1", echoPort}};
        Session s(forwarding, yes);
        check(s.until([&] { return s.link.connected(); }, 30s), "6. forwards: connected");
        const auto echoes = [&](int port) {
            std::string got;
            std::thread client([&] {
                const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
                sockaddr_in to{};
                to.sin_family = AF_INET;
                to.sin_port = htons(std::uint16_t(port));
                to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                if (::connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0) {
                    ::write(fd, "ping", 4);
                    ::shutdown(fd, SHUT_WR);
                    char b[16];
                    ssize_t n;
                    while ((n = ::read(fd, b, sizeof b)) > 0) {
                        got.append(b, std::size_t(n));
                    }
                }
                ::close(fd);
            });
            s.until([&] { return false; }, 3s); // The connection's thread copies meanwhile.
            client.join();
            return got == "ping";
        };
        check(echoes(local), "6. forwards: L, the phone's port reaches the computer's side");
        check(echoes(remote), "6. forwards: R, the computer's port reaches the phone's side");
        s.link.close();
        ::shutdown(server, SHUT_RDWR);
        ::close(server);
    }
    {
        // The jump host is the same sshd: the app's key and known_hosts serve both.
        auto jumping = setup;
        jumping.computer.mode = mobile::Computer::Mode::Shell;
        jumping.computer.jump = jumping.computer.user + "@127.0.0.1:" + std::to_string(sshd.port);
        Session s(jumping, yes);
        check(s.until([&] { return s.link.connected() || s.closed; }, 30s) && s.link.connected(),
              "8. through a jump host: connected" + (s.closed ? " (closed: " + *s.closed + ")" : std::string()));
        s.link.sendInput("echo jumped-$((2*21))\r");
        check(s.sees("jumped-42"), "8. through a jump host: a command runs");
        s.link.close();
    }
    {
        // The daemon's start never answers (as when the connection died without a word just
        // after logging in, the phone waking on another network): given up as lost, not waited
        // on for good.
        const auto bin = work / "home/.local/share/matterm/bin";
        const auto real = fs::read_symlink(bin / "matterm-daemon");
        std::ofstream(bin / "matterm-daemon-silent")
            << "#!/bin/sh\ncase \"$*\" in *--ensure*) exec sleep 30;; esac\nexec \"" << (bin / real).string()
            << "\" \"$@\"\n";
        fs::permissions(bin / "matterm-daemon-silent", fs::perms::owner_all);
        fs::remove(bin / "matterm-daemon");
        fs::create_symlink("matterm-daemon-silent", bin / "matterm-daemon");
        auto silent = setup;
        silent.quiet = 3s;
        Session s(silent, yes);
        const auto began = std::chrono::steady_clock::now();
        check(s.until([&] { return s.closed.has_value(); }, 30s) && s.link.lost(),
              "8d. a daemon start that never answers: the connection counts as lost" +
                  (s.closed ? " (" + *s.closed + ")" : std::string()));
        check(std::chrono::steady_clock::now() - began < 20s, "8d. and that within seconds");
        fs::remove(bin / "matterm-daemon");
        fs::create_symlink(real, bin / "matterm-daemon");
    }
    for (const bool viaJump : {false, true}) {
        // The old connection is not gone but stalled (a phone asleep: nothing read from it) while
        // its terminal writes a lot; a new connection must still get to the daemon.
        const std::string name = viaJump ? "8c. via a jump host" : "8c. direct";
        auto tabs = setup;
        if (viaJump) {
            tabs.computer.jump = tabs.computer.user + "@127.0.0.1:" + std::to_string(sshd.port);
        }
        auto old = std::make_unique<Session>(tabs, yes);
        std::string socket;
        old->link.onDaemon = [&](const std::string &path) { socket = path; };
        check(old->until([&] { return !socket.empty(); }, 30s), name + ": the old connection is up");
        UnixSocketChannel stream(old->link.openStream());
        ClientSession::Config config;
        config.clock = mobile::daemonClock;
        config.extraFeatures = protocol::featureDaemon;
        config.columns = 100;
        config.rows = 30;
        config.replay = true;
        config.resetForReplay = [] {};
        ClientSession terminal(stream, config);
        std::string seen;
        TerminalLink::Events out;
        out.output = [&](std::string_view bytes) { seen.append(bytes); };
        terminal.setEvents(std::move(out));
        check(old->until([&] {
            stream.poll();
            terminal.tick();
            return terminal.state() == ClientSession::State::Running;
        }), name + ": a terminal attached");
        terminal.sendInput("yes flood-flood-flood-flood | head -c 20000000; echo\r");
        old->until([&] {
            stream.poll();
            terminal.tick();
            return seen.size() > 100000;
        });
        // From now on nothing reads the old connection.
        Session fresh(tabs, yes);
        std::string again;
        fresh.link.onDaemon = [&](const std::string &path) { again = path; };
        check(fresh.until([&] { return !again.empty() || fresh.closed; }, 40s) && !again.empty(),
              name + ": a new connection gets to the daemon while the old one is stalled" +
                  (fresh.closed ? " (closed: " + *fresh.closed + ")" : std::string()));
        fresh.link.close();
        terminal.sendInput("\x03");
        old->link.close();
    }
    for (int round = 1; round <= 3; ++round) {
        // Tabs through the jump host, again and again (as the app connects after a sleep).
        auto jumping = setup;
        jumping.computer.jump = jumping.computer.user + "@127.0.0.1:" + std::to_string(sshd.port);
        Session s(jumping, yes);
        std::string socket;
        s.link.onDaemon = [&](const std::string &path) { socket = path; };
        check(s.until([&] { return !socket.empty() || s.closed; }, 30s) && !socket.empty(),
              "8b. tabs through a jump host, round " + std::to_string(round) + ": the daemon is ready" +
                  (s.closed ? " (closed: " + *s.closed + ")" : std::string()));
        s.link.close();
    }
    {
        Session s(setup, yes);
        check(s.until([&] { return s.link.connected(); }, 30s), "7. connected again");
        sshd.signal(SIGSTOP);
        const auto asked = std::chrono::steady_clock::now();
        s.link.probe();
        check(s.until([&] { return s.closed.has_value(); }, 15s) && s.link.lost(),
              "7. probe() finds a silent computer lost");
        std::cout << "      after " << std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now() - asked).count()
                  << " ms\n";
    }
    sshd.kill();
    stopDaemons(fs::canonical(work / "home/.local/share/matterm/bin"));
    std::cout << (failures == 0 ? "SUCCESS" : "FAILED") << "\n";
    return failures == 0 ? 0 : 1;
}
