// Host commands (HostCommandLink, docs/FAKEOS.md "Host commands"): commands an
// embedding host runs outside the pretend system, and the files it adds.
#include "fakeos_harness.h"
#include "mls-unit-test/unittest.h"
#include "scriptedprogram.h"

#include <string>
#include <vector>

using fakeos_test::Pc;

namespace {
// Records what the system asks of the host.
struct Host {
    std::vector<std::vector<std::string>> started;
    std::vector<std::string> cwds;
    int interrupts = 0;
    int resets = 0;
    std::vector<std::string> input; // what input() got; "<eof>" for the end
    std::vector<std::pair<int, int>> sizes;
};

fakeos::Config withHost(Host &host) {
    fakeos::Config c;
    c.intro = false;
    c.host.commands = {{"compile", "build a program", "/usr/local/bin"},
                       {"tool", "a tool in /opt", "/opt/tools/bin"}};
    c.host.start = [&host](const std::vector<std::string> &args,
                           const std::string &cwd,
                           int columns,
                           int rows) {
        host.started.push_back(args);
        host.cwds.push_back(cwd);
        host.sizes.push_back({columns, rows});
    };
    c.host.resize = [&host](int columns, int rows) {
        host.sizes.push_back({columns, rows});
    };
    c.host.interrupt = [&host] { ++host.interrupts; };
    c.host.reset = [&host] { ++host.resets; };
    c.host.input = [&host](const std::string &text, bool eof) {
        host.input.push_back(eof ? "<eof>" : text);
    };
    c.files = {{"examples/hello.txt", "hello world\n"},
               {"/home/guest/top.txt", "top\n"}};
    return c;
}

const std::string kPrompt = "guest@matterm:~$";
} // namespace

TEST_SUIT_BEGIN(FakeosHostCommands)

TEST_CASE("A host command is a file in the PATH that names the host program") {
    Host host;
    Pc pc(withHost(host));
    pc.run("which compile");
    EXPECT(pc.shows("/usr/local/bin/compile"));
    pc.run("cat /usr/local/bin/compile");
    EXPECT(pc.shows("#!builtin host compile"));
    pc.run("ls /opt/tools/bin");
    EXPECT(pc.shows("tool"));
}

TEST_CASE("Running it calls start with the arguments and the directory") {
    Host host;
    Pc pc(withHost(host));
    pc.run("cd examples");
    pc.run("compile --run hello.txt");
    pc.advance(10);
    EXPECT_EQ(host.started.size(), 1u);
    EXPECT(host.started[0] ==
           (std::vector<std::string>{"compile", "--run", "hello.txt"}));
    EXPECT_EQ(host.cwds[0], std::string("/home/guest/examples"));
}

TEST_CASE("Output is shown until the exit, which sets the status") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(10);
    pc.apply(pc.sys.hostOutput("line one\nline "));
    pc.apply(pc.sys.hostOutput("two"));
    EXPECT(pc.shows("line one\nline two"));
    EXPECT(pc.last() != kPrompt);
    pc.apply(pc.sys.hostExit(3));
    pc.advance(10);
    EXPECT(pc.last() == kPrompt);
    pc.run("echo $?");
    EXPECT(pc.shows("\n3\n"));
}

TEST_CASE("Ctrl-C asks the host to stop once; the exit still ends it") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(10);
    pc.type("\x03");
    pc.type("\x03");
    EXPECT_EQ(host.interrupts, 1);
    EXPECT(pc.shows("^C"));
    pc.apply(pc.sys.hostExit(130));
    pc.advance(10);
    EXPECT(pc.last() == kPrompt);
}

TEST_CASE("Typed keys are ignored until the host asks for input") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(10);
    pc.type("early\r");
    EXPECT(host.input.empty());
    EXPECT(!pc.shows("early"));
}

TEST_CASE("With input on, a typed line is echoed and sent with its newline") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(10);
    pc.apply(pc.sys.hostInput(true));
    pc.advance(10);
    pc.type("42\r");
    EXPECT_EQ(host.input.size(), 1u);
    EXPECT_EQ(host.input[0], std::string("42\n"));
    EXPECT(pc.shows("42"));
    pc.type("7\r");
    EXPECT_EQ(host.input.size(), 2u);
    EXPECT_EQ(host.input[1], std::string("7\n"));
}

TEST_CASE("Backspace edits the line before it is sent, also across UTF-8") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(10);
    pc.apply(pc.sys.hostInput(true));
    pc.advance(10);
    pc.type("ab\xc3\xa5");
    pc.type("\x7f");
    pc.type("c\r");
    EXPECT_EQ(host.input.size(), 1u);
    EXPECT_EQ(host.input[0], std::string("abc\n"));
}

TEST_CASE("Ctrl-D sends the partial line, then on an empty line the end") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(10);
    pc.apply(pc.sys.hostInput(true));
    pc.advance(10);
    pc.type("part");
    pc.type("\x04");
    pc.type("\x04");
    EXPECT_EQ(host.input.size(), 2u);
    EXPECT_EQ(host.input[0], std::string("part"));
    EXPECT_EQ(host.input[1], std::string("<eof>"));
    pc.type("more\r");
    EXPECT_EQ(host.input.size(), 2u); // no input after the end
}

TEST_CASE("Input off stops taking lines; Ctrl-C still interrupts") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(10);
    pc.apply(pc.sys.hostInput(true));
    pc.advance(10);
    pc.apply(pc.sys.hostInput(false));
    pc.advance(10);
    pc.type("x\r");
    EXPECT(host.input.empty());
    pc.type("\x03");
    EXPECT_EQ(host.interrupts, 1);
}

TEST_CASE("Input events without a running host command are ignored") {
    Host host;
    Pc pc(withHost(host));
    pc.apply(pc.sys.hostInput(true));
    pc.type("ls\r");
    EXPECT(host.input.empty());
}

TEST_CASE("Events without a running host command are ignored") {
    Host host;
    Pc pc(withHost(host));
    pc.apply(pc.sys.hostOutput("stray"));
    pc.apply(pc.sys.hostExit(1));
    EXPECT(!pc.shows("stray"));
    EXPECT(pc.last() == kPrompt);
}

TEST_CASE("The scripted adapter queues host events for the next tick") {
    Host host;
    fakeos::ScriptedProgram program(withHost(host));
    program.start();
    program.tick(protocol::Time(1));
    program.input("compile\r");
    program.tick(protocol::Time(2));
    EXPECT_EQ(host.started.size(), 1u);
    program.post(fakeos::ScriptedProgram::Event::HostOutput, "queued text\n");
    program.post(fakeos::ScriptedProgram::Event::HostExit, "0");
    EXPECT(program.nextDeadline() == protocol::Time{});
    const auto reaction = program.tick(protocol::Time(3));
    EXPECT(reaction.output.find("queued text") != std::string::npos);
    EXPECT(!program.system().inProgram());
}

TEST_CASE("The host types a line at the prompt, longer than the terminal") {
    Host host;
    fakeos::ScriptedProgram program(withHost(host));
    program.start();
    program.tick(protocol::Time(1));
    const std::string path(200, 'x');
    program.post(fakeos::ScriptedProgram::Event::HostLine, "compile " + path);
    program.tick(protocol::Time(2));
    program.tick(protocol::Time(3));
    EXPECT_EQ(host.started.size(), 1u);
    EXPECT(host.started.size() == 1u && host.started[0].size() == 2u &&
           host.started[0][1] == path);
    // While the command runs, another line is ignored.
    program.post(fakeos::ScriptedProgram::Event::HostLine, "compile again");
    program.tick(protocol::Time(4));
    EXPECT_EQ(host.started.size(), 1u);
}

TEST_CASE("Host files are in the home directory and owned by the user") {
    Host host;
    Pc pc(withHost(host));
    pc.run("cat examples/hello.txt top.txt");
    EXPECT(pc.shows("hello world\ntop"));
    pc.run("rm examples/hello.txt && echo removed");
    EXPECT(pc.shows("removed"));
    pc.run("reset");
    pc.advance(10);
    pc.run("cat examples/hello.txt");
    EXPECT(pc.shows("hello world"));
}

TEST_CASE("help and man list the host commands") {
    Host host;
    Pc pc(withHost(host));
    pc.run("help");
    EXPECT(pc.shows("compile  build a program"));
    pc.run("clear");
    pc.run("man tool");
    EXPECT(pc.shows("tool - a tool in /opt"));
}

TEST_CASE("Without a start callback the commands do not appear") {
    fakeos::Config c;
    c.intro = false;
    c.host.commands = {{"compile", "build a program"}};
    Pc pc(c);
    pc.run("help");
    EXPECT(!pc.shows("Commands of this page"));
    pc.run("clear");
    pc.run("compile");
    pc.advance(10);
    EXPECT(pc.shows("compile: command not found"));
}

TEST_CASE("The host writes files as the user, creating the directories") {
    Host host;
    Pc pc(withHost(host));
    using Error = fakeos::VirtualFs::Error;
    EXPECT(pc.sys.hostWrite("notes/new/a.txt", "saved\n") == Error::None);
    EXPECT(pc.sys.hostWrite("examples/hello.txt", "changed\n") == Error::None);
    pc.run("cat notes/new/a.txt examples/hello.txt");
    EXPECT(pc.shows("saved\nchanged"));
    pc.run("ls -l notes");
    EXPECT(pc.shows("guest"));
    EXPECT(pc.sys.hostWrite("/etc/passwd", "x") == Error::Permission);
    EXPECT(pc.sys.hostWrite("/etc/new/file", "x") == Error::Permission);
    EXPECT(pc.sys.hostWrite("big", std::string(300u << 10, 'x')) ==
           Error::TooBig);
}

TEST_CASE("The host removes files and whole directories as the user") {
    Host host;
    Pc pc(withHost(host));
    using Error = fakeos::VirtualFs::Error;
    EXPECT(pc.sys.hostRemove("examples") == Error::None);
    EXPECT(pc.sys.files().find("/home/guest/examples") == nullptr);
    EXPECT(pc.sys.hostRemove("examples") == Error::NotFound);
    EXPECT(pc.sys.hostRemove("/etc/passwd") == Error::Permission);
}

TEST_CASE("reset tells the host after the first state is back") {
    Host host;
    Pc pc(withHost(host));
    EXPECT_EQ(host.resets, 0);
    EXPECT(pc.sys.hostWrite("examples/hello.txt", "changed\n") ==
           fakeos::VirtualFs::Error::None);
    pc.run("reset");
    pc.advance(10);
    EXPECT_EQ(host.resets, 1);
    pc.run("cat examples/hello.txt");
    EXPECT(pc.shows("hello world"));
}

TEST_CASE("A host command learns the terminal's size at start and on resize") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile");
    pc.advance(50);
    EXPECT_EQ(host.sizes.size(), 1u);
    EXPECT(host.sizes.at(0) == std::make_pair(80, 24));
    pc.apply(pc.sys.input("")); // nothing
    pc.sys.resize(100, 30);
    EXPECT_EQ(host.sizes.size(), 2u);
    EXPECT(host.sizes.at(1) == std::make_pair(100, 30));
    pc.apply(pc.sys.hostExit(0));
    pc.sys.resize(90, 20); // Not running any more: not told.
    EXPECT_EQ(host.sizes.size(), 2u);
}

TEST_CASE("A key typed right after the host's exit reaches the shell") {
    Host host;
    fakeos::ScriptedProgram program(withHost(host));
    program.start();
    program.tick(protocol::Time(0));
    std::string seen = program.input("compile\r").output;
    program.tick(protocol::Time(100));
    program.post(fakeos::ScriptedProgram::Event::HostExit, "0");
    // No tick in between: the exit is handled before the key.
    seen += program.input("echo after\r").output;
    seen += program.tick(protocol::Time(200)).output;
    EXPECT(seen.find("after\r\n") != std::string::npos);
}

TEST_CASE("The rest of the line runs after a host command, with its status") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile && echo never; echo status=$? || echo or");
    pc.advance(50);
    pc.apply(pc.sys.hostOutput("built\n"));
    pc.apply(pc.sys.hostExit(3));
    pc.advance(50);
    EXPECT(pc.shows("built"));
    EXPECT(pc.shows("status=3"));
    EXPECT(!pc.shows("\nnever\n"));
    EXPECT(!pc.shows("\nor\n"));
    EXPECT(pc.shows("\nstatus=3\n"));
    EXPECT_EQ(pc.last(), kPrompt);
}

TEST_CASE("Two host commands on one line run one after the other") {
    Host host;
    Pc pc(withHost(host));
    pc.run("compile one; compile two");
    pc.advance(50);
    EXPECT_EQ(host.started.size(), 1u);
    pc.apply(pc.sys.hostExit(0));
    pc.advance(50);
    EXPECT_EQ(host.started.size(), 2u);
    EXPECT(host.started.at(1).at(1) == "two");
    pc.apply(pc.sys.hostExit(0));
    pc.advance(50);
    EXPECT_EQ(pc.last(), kPrompt);
}

TEST_CASE("A file the host makes executable runs as a host command") {
    Host host;
    Pc pc(withHost(host));
    using Error = fakeos::VirtualFs::Error;
    EXPECT(pc.sys.hostWrite("a.out", "#!builtin host compile --run a.out\n") == Error::None);
    pc.run("./a.out");
    pc.advance(10);
    EXPECT(pc.shows("Permission denied"));
    EXPECT(pc.sys.hostChmod("a.out", 0755) == Error::None);
    pc.run("./a.out one");
    pc.advance(10);
    EXPECT_EQ(host.started.size(), 1u);
    EXPECT_EQ(host.started.front().size(), 4u);
    EXPECT_EQ(host.started.front()[1], std::string("--run"));
    EXPECT_EQ(host.started.front()[3], std::string("one"));
    EXPECT(pc.sys.hostChmod("/etc/passwd", 0777) == Error::Permission);
    EXPECT(pc.sys.hostChmod("missing", 0755) == Error::NotFound);
}

TEST_CASE("Host command names may have a plus, not a space or a slash") {
    Host host;
    auto c = withHost(host);
    c.host.commands = {{"c++", "a compiler"}, {"bad name", "no"}, {"a/b", "no"}};
    Pc pc(c);
    pc.run("c++ -O2 main.cpp");
    pc.advance(10);
    EXPECT_EQ(host.started.size(), 1u);
    EXPECT_EQ(host.started.front().front(), std::string("c++"));
    EXPECT_EQ(host.started.front()[1], std::string("-O2"));
    pc.run("ls /usr/local/bin");
    EXPECT(!pc.shows("bad name"));
}

TEST_CASE("chmod in the shell: octal and symbolic, only the owner's files") {
    Host host;
    Pc pc(withHost(host));
    pc.run("echo 'echo hi' > s.sh");
    pc.run("chmod +x s.sh");
    EXPECT_EQ(pc.sys.world().fs.find("/home/guest/s.sh")->mode, std::uint16_t(0755));
    pc.run("chmod go-rx s.sh");
    EXPECT_EQ(pc.sys.world().fs.find("/home/guest/s.sh")->mode, std::uint16_t(0700));
    pc.run("chmod 640 s.sh");
    EXPECT_EQ(pc.sys.world().fs.find("/home/guest/s.sh")->mode, std::uint16_t(0640));
    pc.run("chmod u=rwx,o=r s.sh");
    EXPECT_EQ(pc.sys.world().fs.find("/home/guest/s.sh")->mode, std::uint16_t(0744));
    pc.run("chmod 777 /etc/passwd");
    EXPECT(pc.shows("chmod: changing permissions of '/etc/passwd'"));
    pc.run("chmod q+z s.sh");
    EXPECT(pc.shows("chmod: invalid mode: 'q+z'"));
    pc.run("chmod 755 nothing");
    EXPECT(pc.shows("cannot access 'nothing'"));
}

TEST_SUIT_END
