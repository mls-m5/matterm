// Handing a daemon's terminals over to a newer daemon (docs/tasks/daemon-handover.md).
#include "daemonfixture.h"
#include "handover.h"
#include "mls-unit-test/unittest.h"
#include "ptyprocess.h"

#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>

namespace {
std::optional<mtd::SessionList> sessions(const std::string &path) {
    auto c = controlClient(path);
    if (!c || !c->sendControl(mtd::ListSessions{}))
        return std::nullopt;
    const auto r = c->controlReply();
    if (r && std::holds_alternative<mtd::SessionList>(*r))
        return std::get<mtd::SessionList>(*r);
    return std::nullopt;
}
const mtd::SessionEntry *find(const mtd::SessionList &list, const std::string &id) {
    for (const auto &s : list.sessions)
        if (s.id == id)
            return &s;
    return nullptr;
}
bool joinWithin(Running &r, int ms) {
    for (int i = 0; i < ms / 10; ++i) {
        if (r.d->reason() != mtd::ExitReason::None) {
            r.join();
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }
    return false;
}
// A terminal in `r` with a name, attached by `client`, that has printed "before".
std::string terminalWithOutput(Running &r, DaemonClient &client) {
    auto ctl = controlClient(r.path);
    if (!ctl)
        return {};
    const auto id = createSession(*ctl, "/");
    if (!id || !ctl->sendControl(mtd::SetName{*id, "editor"}) || !ctl->controlReply())
        return {};
    if (!attach(client, *id))
        return {};
    client.send(protocol::Input{"echo before-$((40+2))\n"});
    if (!client.outputContains("before-42"))
        return {};
    return *id;
}
} // namespace

TEST_SUIT_BEGIN(DaemonHandover)

TEST_CASE("Records carry their payload and descriptors, unknown types are readable") {
    int pair[2];
    EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    int pipeFds[2];
    EXPECT_EQ(::pipe(pipeFds), 0);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    std::string error;
    mtd::handover::Terminal t;
    t.id = std::string(32, 'a');
    t.name = "editor";
    t.shared = true;
    t.pid = 1234;
    t.ringEnd = 99;
    t.replayStart = 50;
    t.input = "ls\n";
    EXPECT(mtd::handover::send(pair[0], mtd::handover::Type(0x7f), "future", {}, deadline, error));
    EXPECT(mtd::handover::send(pair[0], mtd::handover::Type::Terminal, mtd::handover::encode(t),
                               {pipeFds[0], pipeFds[1]}, deadline, error));
    EXPECT(mtd::handover::send(pair[0], mtd::handover::Type::End, {}, {}, deadline, error));
    ::close(pipeFds[0]);
    ::close(pipeFds[1]);
    ::close(pair[0]);
    auto unknown = mtd::handover::receive(pair[1], deadline, error);
    EXPECT(unknown.has_value());
    EXPECT_EQ(int(unknown->type), 0x7f);
    EXPECT_EQ(unknown->payload, std::string("future"));
    auto record = mtd::handover::receive(pair[1], deadline, error);
    EXPECT(record.has_value());
    EXPECT_EQ(record->fds.size(), std::size_t(2));
    const auto back = mtd::handover::decodeTerminal(record->payload);
    EXPECT(back.has_value());
    EXPECT_EQ(back->name, std::string("editor"));
    EXPECT(back->shared);
    EXPECT_EQ(back->pid, 1234u);
    EXPECT_EQ(back->ringEnd, 99u);
    EXPECT_EQ(back->replayStart, 50u);
    EXPECT_EQ(back->input, std::string("ls\n"));
    // The descriptors work: the write end reaches the read end.
    const int readEnd = record->fds.take(0), writeEnd = record->fds.take(1);
    EXPECT_EQ(::write(writeEnd, "x", 1), ssize_t(1));
    char c = 0;
    EXPECT_EQ(::read(readEnd, &c, 1), ssize_t(1));
    EXPECT_EQ(c, 'x');
    ::close(readEnd);
    ::close(writeEnd);
    const auto end = mtd::handover::receive(pair[1], deadline, error);
    EXPECT(end.has_value());
    EXPECT_EQ(int(end->type), int(mtd::handover::Type::End));
    EXPECT(!mtd::handover::receive(pair[1], deadline, error).has_value());
    EXPECT(error.empty()); // A clean end.
    // Truncated payloads are refused.
    const auto full = mtd::handover::encode(t);
    EXPECT(!mtd::handover::decodeTerminal(std::string_view(full).substr(0, full.size() - 1)));
    ::close(pair[1]);
}

TEST_CASE("A released program keeps running and an adopted one is driven and ended") {
    auto original = std::make_unique<PtyProcess>(std::vector<std::string>{"/bin/sh"}, 80, 24);
    const int pid = original->childPid();
    const int master = ::fcntl(original->nativeHandle(), F_DUPFD_CLOEXEC, 0);
    const int pidfd = original->openPidfd();
    EXPECT(pid > 0);
    EXPECT(pidfd >= 0);
    original->release();
    original.reset(); // Neither signals nor reaps.
    EXPECT_EQ(::kill(pid, 0), 0);
    auto adopted = PtyProcess::adopt(master, pid, pidfd);
    EXPECT(!adopted->peekExit());
    const std::string command = "echo adopted-$((6*7))\n";
    std::size_t written = 0;
    std::string output;
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (output.find("adopted-42") == std::string::npos &&
           std::chrono::steady_clock::now() < deadline) {
        if (written < command.size())
            written += adopted->write(std::string_view(command).substr(written));
        char buffer[512];
        const auto r = adopted->read(buffer, sizeof buffer);
        output.append(buffer, r.count);
        std::this_thread::sleep_for(5ms);
    }
    EXPECT(output.find("adopted-42") != std::string::npos);
    adopted->terminate();
    EXPECT(adopted->pollExit().has_value());
    // It was our child after all (same test process): reap it here.
    int status = 0;
    EXPECT_EQ(::waitpid(pid, &status, 0), pid);
}

TEST_CASE("A newer daemon takes the terminals over: same ids, names and replay, the old socket "
          "answers, the programs keep running") {
    Running old;
    EXPECT(old.started);
    DaemonClient first(old.path);
    const auto id = terminalWithOutput(old, first);
    EXPECT(!id.empty());
    const std::string newPath = old.dir + "/new.sock";
    Running fresh(60, std::nullopt, old.dir, [&](mtd::DaemonConfig &c) {
        c.socketPath = newPath;
        c.takeOverFrom = old.path;
    });
    fresh.ownsDir = false;
    EXPECT(fresh.started);
    EXPECT_EQ(fresh.startError, std::string());
    EXPECT_EQ(fresh.d->takenOver(), std::size_t(1));
    EXPECT(joinWithin(old, kPatience));
    EXPECT(old.d->reason() == mtd::ExitReason::HandedOver);
    EXPECT(first.atEof()); // The client is let go and attaches again.
    for (const auto &path : {old.path, newPath}) {
        const auto list = sessions(path);
        EXPECT(list.has_value());
        const auto *entry = list ? find(*list, id) : nullptr;
        EXPECT(entry != nullptr);
        EXPECT_EQ((entry ? entry->name : std::string()), std::string("editor"));
    }
    // Resuming at the old offset: the same program, nothing lost or repeated.
    DaemonClient again(old.path);
    const auto welcome = attach(again, id, first.output.size());
    EXPECT(welcome.has_value());
    EXPECT(welcome && (welcome->flags & protocol::welcomeResumed));
    EXPECT(welcome && !(welcome->flags & protocol::welcomeOutputLost));
    again.send(protocol::Input{"echo after-$((50+5))\n"});
    EXPECT(again.outputContains("after-55"));
    EXPECT(again.output.find("before-42") == std::string::npos);
    // From the start: the replay the old daemon held.
    DaemonClient replay(newPath);
    EXPECT(attach(replay, id).has_value());
    EXPECT(replay.outputContains("before-42"));
    EXPECT(replay.outputContains("after-55"));
}

TEST_CASE("A daemon of the same version takes over the same socket") {
    Running old;
    EXPECT(old.started);
    DaemonClient first(old.path);
    const auto id = terminalWithOutput(old, first);
    EXPECT(!id.empty());
    Running fresh(60, std::nullopt, old.dir, [&](mtd::DaemonConfig &c) {
        c.socketPath = old.path;
        c.takeOverFrom = old.path;
    });
    fresh.ownsDir = false;
    EXPECT(fresh.started);
    EXPECT(joinWithin(old, kPatience));
    DaemonClient again(old.path);
    EXPECT(attach(again, id, first.output.size()).has_value());
    again.send(protocol::Input{"echo same-$((1+1))\n"});
    EXPECT(again.outputContains("same-2"));
    // The new daemon owns the name: a third one cannot start there.
    Running third(60, std::nullopt, old.dir, [&](mtd::DaemonConfig &c) { c.socketPath = old.path; });
    third.ownsDir = false;
    EXPECT(!third.started);
}

TEST_CASE("A new daemon gathers the terminals of two daemons; one that is gone is only reported") {
    Running a;
    EXPECT(a.started);
    DaemonClient firstA(a.path);
    const auto idA = terminalWithOutput(a, firstA);
    const std::string bPath = a.dir + "/b.sock";
    Running b(60, std::nullopt, a.dir, [&](mtd::DaemonConfig &c) { c.socketPath = bPath; });
    b.ownsDir = false;
    b.path = bPath;
    EXPECT(b.started);
    DaemonClient firstB(b.path);
    const auto idB = terminalWithOutput(b, firstB);
    EXPECT(!idA.empty() && !idB.empty());
    const std::string newPath = a.dir + "/new.sock";
    Running fresh(60, std::nullopt, a.dir, [&](mtd::DaemonConfig &c) {
        c.socketPath = newPath;
        c.takeOverFrom = a.path;
        c.alsoTakeOverFrom = {b.path, a.dir + "/none.sock"};
    });
    fresh.ownsDir = false;
    EXPECT(fresh.started);
    EXPECT_EQ(fresh.d->takenOver(), std::size_t(2));
    EXPECT_EQ(fresh.d->takeOverProblems().size(), std::size_t(1));
    EXPECT(joinWithin(a, kPatience));
    EXPECT(joinWithin(b, kPatience));
    for (const auto &path : {newPath, a.path, b.path}) { // Every old socket answers, for both.
        const auto list = sessions(path);
        EXPECT(list && find(*list, idA) && find(*list, idB));
    }
}

TEST_CASE("A handover that breaks off leaves the old daemon serving its terminals") {
    Running old;
    EXPECT(old.started);
    DaemonClient first(old.path);
    const auto id = terminalWithOutput(old, first);
    EXPECT(!id.empty());
    {
        auto taker = controlClient(old.path);
        EXPECT(taker != nullptr);
        EXPECT(taker->sendControl(mtd::HandOver{1, 1}));
        const auto ready = taker->controlReply();
        EXPECT(ready && std::holds_alternative<mtd::HandOverReady>(*ready));
        // Gone before Taken.
    }
    std::this_thread::sleep_for(100ms);
    EXPECT(old.d->reason() == mtd::ExitReason::None);
    first.send(protocol::Input{"echo still-$((3*3))\n"});
    EXPECT(first.outputContains("still-9"));
    const auto list = sessions(old.path);
    EXPECT(list && find(*list, id));
}

TEST_CASE("Taking over a daemon that cannot hand over fails and changes nothing") {
    Running old;
    EXPECT(old.started);
    Running fresh(60, std::nullopt, old.dir, [&](mtd::DaemonConfig &c) {
        c.socketPath = old.dir + "/new.sock";
        c.takeOverFrom = old.dir + "/nobody.sock";
    });
    fresh.ownsDir = false;
    EXPECT(!fresh.started);
    EXPECT(fresh.startError.find("no daemon to take over") != std::string::npos);
    EXPECT(sessions(old.path).has_value());
}
TEST_CASE("Across processes: the old daemon exits, its programs live on with the new one") {
    std::string t = (std::filesystem::temp_directory_path() / "mtdXXXXXX").string();
    const std::string dir = ::mkdtemp(t.data());
    const std::string oldPath = dir + "/old.sock";
    const pid_t child = ::fork();
    if (child == 0) {
        auto config = mtd::defaultConfig();
        config.socketPath = oldPath;
        config.privateDirectory = false;
        config.process.arguments = {"/bin/sh"};
        mtd::Daemon d(std::move(config));
        std::string error;
        if (!d.start(error))
            ::_exit(2);
        d.run();
        ::_exit(d.reason() == mtd::ExitReason::HandedOver ? 0 : 1);
    }
    for (int i = 0; i < 500 && !sessions(oldPath); ++i)
        std::this_thread::sleep_for(10ms);
    std::string id;
    std::size_t seen = 0;
    {
        Running probe; // Only for terminalWithOutput's signature: a path.
        probe.stop();
        probe.path = oldPath;
        DaemonClient first(oldPath);
        id = terminalWithOutput(probe, first);
        seen = first.output.size();
    }
    EXPECT(!id.empty());
    {
        Running fresh(60, std::nullopt, dir, [&](mtd::DaemonConfig &c) {
            c.socketPath = dir + "/new.sock";
            c.takeOverFrom = oldPath;
        });
        fresh.ownsDir = false;
        EXPECT(fresh.started);
        int status = -1;
        EXPECT_EQ(::waitpid(child, &status, 0), child);
        EXPECT(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        DaemonClient again(oldPath);
        EXPECT(attach(again, id, seen).has_value());
        again.send(protocol::Input{"echo orphan-$((7*6))\n"});
        EXPECT(again.outputContains("orphan-42"));
        // Ending it from the new daemon ends the program (it is not its child).
        auto ctl = controlClient(dir + "/new.sock");
        EXPECT(ctl && ctl->sendControl(mtd::EndSession{id}));
        EXPECT(again.atEof());
        for (int i = 0; i < 200 && sessions(dir + "/new.sock") && !sessions(dir + "/new.sock")->sessions.empty(); ++i)
            std::this_thread::sleep_for(10ms);
        EXPECT(sessions(dir + "/new.sock") && sessions(dir + "/new.sock")->sessions.empty());
    }
    std::filesystem::remove_all(dir);
}

TEST_SUIT_END
