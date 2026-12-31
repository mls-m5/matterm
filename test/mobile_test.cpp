// The phone app's pure parts: the scripts it runs on a computer, the saved computers, and the
// list it starts with (src/mobile).
#include "mls-unit-test/unittest.h"
#include "computers.h"
#include "launcher.h"
#include "palette.h"

#include <cctype>
#include "remotescript.h"
#include "sidemenu.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <cstdio>
#include <string>

using namespace mobile;

namespace {
// A folder for a script's HOME, in the folder the test runs in.
std::string scratch(const std::string &name) {
    return (std::filesystem::current_path() / (name + "-" + std::to_string(getpid()))).string();
}

// Runs a script with sh, its output in `out`; for the scripts' quoting.
int sh(const std::string &command, std::string &out) {
    FILE *pipe = popen(command.c_str(), "r");
    if (!pipe) {
        return -1;
    }
    char buffer[256];
    while (fgets(buffer, sizeof buffer, pipe)) {
        out += buffer;
    }
    return pclose(pipe);
}

Computer sample() {
    Computer c;
    c.name = "work";
    c.host = "box.example";
    c.port = 2222;
    c.user = "me";
    c.jump = "gate@jump.example:22";
    return c;
}

std::string type(Launcher &launcher, const std::string &keys) {
    return launcher.input(keys).output;
}
} // namespace

namespace {
SideMenu tabsMenu() {
    SideMenu menu;
    SideMenu::Content c;
    c.title = "work";
    c.tabs = true;
    c.connected = true;
    c.active = true;
    c.terminals = {{"a", "vim", ""}, {"b", "build", "5m ago"}};
    c.current = "a";
    c.currentName = "vim";
    menu.set(c);
    menu.opened();
    return menu;
}
} // namespace

TEST_SUIT_BEGIN(Mobile)

TEST_CASE("shellQuote survives sh, quotes and all") {
    std::string out;
    EXPECT_EQ(sh("printf '%s' " + shellQuote("it's $HOME `x` \"q\""), out), 0);
    EXPECT_EQ(out, std::string("it's $HOME `x` \"q\""));
    out.clear();
    EXPECT_EQ(sh(viaSh("printf '%s' a'b'"), out), 0);
    EXPECT_EQ(out, std::string("ab"));
}

TEST_CASE("The probe's answer is its last line") {
    auto p = parseProbe("Welcome to the box\nprobe\tLinux x86_64\t/home/me/.local/share/matterm/bin/matmux\town\t"
                        "matterm-daemon 1.3.7+abc\n");
    EXPECT(p && p->matmux == "/home/me/.local/share/matterm/bin/matmux" && p->ownDaemon &&
           p->daemonVersion == "matterm-daemon 1.3.7+abc" && bundleRuns(*p));
    p = parseProbe("probe\tLinux x86_64\t\t\t\r\n");
    EXPECT(p && p->matmux.empty() && p->system == "Linux x86_64" && !p->ownDaemon && p->daemonVersion.empty());
    p = parseProbe("probe\tLinux aarch64\t/usr/bin/matmux\tother\tmatterm-daemon 1.3.8");
    EXPECT(p && !bundleRuns(*p) && !p->ownDaemon);
    EXPECT(!parseProbe("sh: syntax error"));
    EXPECT(!parseProbe("probe\tLinux x86_64"));
    EXPECT_EQ(std::string(lastLine("motd\r\nlast\r\n")), std::string("last"));
}

TEST_CASE("The probe finds an installed matmux first, then one on PATH, and its daemon's version") {
    const std::string home = scratch("mobile-test");
    std::string out;
    EXPECT_EQ(sh("HOME=" + home + " PATH=/usr/bin:/bin " + viaSh(probeScript()), out), 0);
    auto p = parseProbe(out);
    EXPECT(p && p->matmux.empty() && !p->system.empty());
    const std::string bin = home + "/.local/share/matterm/bin";
    out.clear();
    sh("mkdir -p " + bin + " && printf '#!/bin/sh\\n' > " + bin + "/matmux && chmod 700 " + bin + "/matmux", out);
    out.clear();
    EXPECT_EQ(sh("HOME=" + home + " PATH=/usr/bin:/bin " + viaSh(probeScript()), out), 0);
    p = parseProbe(out);
    EXPECT(p && p->matmux == bin + "/matmux" && p->daemonVersion.empty());
    out.clear();
    sh("printf '#!/bin/sh\\necho matterm-daemon 1.3.7+x\\n' > " + bin + "/matterm-daemon && chmod 700 " + bin +
           "/matterm-daemon",
       out);
    out.clear();
    EXPECT_EQ(sh("HOME=" + home + " PATH=/usr/bin:/bin " + viaSh(probeScript()), out), 0);
    p = parseProbe(out);
    EXPECT(p && p->ownDaemon && p->daemonVersion == "matterm-daemon 1.3.7+x");
    sh("rm -rf " + home, out);
}

TEST_CASE("The install script writes the versioned file and points the stable name at it") {
    const std::string home = scratch("mobile-install");
    std::string out;
    EXPECT_EQ(sh("echo program | HOME=" + home + " " + viaSh(installScript("matmux-1.3.7-abcd1234", "matmux")),
                 out),
              0);
    EXPECT_EQ(out, std::string("installed\n"));
    out.clear();
    sh("readlink " + home + "/.local/share/matterm/bin/matmux; cat " + home +
           "/.local/share/matterm/bin/matmux-1.3.7-abcd1234; stat -c %a " + home + "/.local/share/matterm/bin",
       out);
    EXPECT_EQ(out, std::string("matmux-1.3.7-abcd1234\nprogram\n700\n"));
    sh("rm -rf " + home, out);
}

TEST_CASE("The download script fetches a release, checks its sums and installs it as versioned names") {
    const std::string dir = scratch("mobile-download");
    std::filesystem::create_directories(dir + "/release/v0.1.0");
    std::filesystem::create_directories(dir + "/home");
    for (const std::string p : {"matmux", "matterm-daemon"}) {
        std::ofstream(dir + "/release/v0.1.0/" + p + "-linux-x86_64")
            << "#!/bin/sh\necho '" << p << " 1.3.7+abcd1234'\n";
    }
    std::string out;
    sh("cd " + dir + "/release/v0.1.0 && sha256sum matmux-linux-x86_64 matterm-daemon-linux-x86_64 > SHA256SUMS", out);
    const std::string base = "file://" + dir + "/release";
    out.clear();
    EXPECT_EQ(sh("HOME=" + dir + "/home " + viaSh(downloadScript(base, "0.1.0")), out), 0);
    EXPECT(out.find("installed") != std::string::npos);
    const std::string bin = dir + "/home/.local/share/matterm/bin";
    EXPECT(std::filesystem::is_symlink(bin + "/matmux") && std::filesystem::exists(bin + "/matmux-1.3.7-abcd1234"));
    EXPECT(std::filesystem::exists(bin + "/matterm-daemon-1.3.7-abcd1234"));
    // A program that does not match the sums is not installed.
    std::ofstream(dir + "/release/v0.1.0/matmux-linux-x86_64") << "#!/bin/sh\necho 'matmux 9.9.9+deadbeef'\n";
    out.clear();
    EXPECT(sh("HOME=" + dir + "/home " + viaSh(downloadScript(base, "0.1.0")), out) != 0);
    EXPECT(out.find("do not match") != std::string::npos);
    EXPECT(!std::filesystem::exists(bin + "/matmux-9.9.9-deadbeef"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("Only plain file names are installed") {
    EXPECT(safeFileName("matmux-1.3.7-abcd1234"));
    EXPECT(!safeFileName("../x"));
    EXPECT(!safeFileName(".hidden"));
    EXPECT(!safeFileName("a b"));
    EXPECT(!safeFileName(""));
}

TEST_CASE("Authorizing a key adds it once") {
    const std::string home = scratch("mobile-auth");
    const std::string key = "ssh-ed25519 AAAAC3Nza matterm-phone";
    std::string out;
    EXPECT_EQ(sh("HOME=" + home + " " + viaSh(authorizeKeyScript(key)), out), 0);
    EXPECT_EQ(sh("HOME=" + home + " " + viaSh(authorizeKeyScript(key)), out), 0);
    out.clear();
    sh("cat " + home + "/.ssh/authorized_keys", out);
    EXPECT_EQ(out, key + "\n");
    sh("rm -rf " + home, out);
}

TEST_CASE("matmux is started with --last when it knows it, else plainly") {
    const std::string dir = scratch("mobile-matmux");
    std::filesystem::create_directories(dir);
    // A new matmux names --last in its help; an old one does not. Both print what they got.
    std::ofstream(dir + "/new") << "#!/bin/sh\ncase \"$1\" in --help) echo 'usage: --last';; *) echo \"args:$*\";; esac\n";
    std::ofstream(dir + "/old") << "#!/bin/sh\ncase \"$1\" in --help) echo 'usage';; *) echo \"args:$*\";; esac\n";
    std::string out;
    sh("chmod +x " + dir + "/new " + dir + "/old", out);
    EXPECT_EQ(sh(matmuxCommand(dir + "/new"), out), 0);
    EXPECT_EQ(out, std::string("args:--last\n"));
    out.clear();
    EXPECT_EQ(sh(matmuxCommand(dir + "/old"), out), 0);
    EXPECT_EQ(out, std::string("args:\n"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("Computers survive the file, bad lines are skipped") {
    auto shell = sample();
    shell.name = "laptop";
    shell.jump.clear();
    shell.port = 22;
    shell.mode = Computer::Mode::Shell;
    const auto text = formatComputers({sample(), shell});
    const auto back = parseComputers(text + "garbage\nmatterm-computer-1\tx\t-bad\t22\tme\t\tmatmux\n");
    EXPECT_EQ(back.size(), std::size_t(2));
    EXPECT_EQ(back[0].destination(), std::string("me@box.example:2222"));
    EXPECT_EQ(back[0].jump, std::string("gate@jump.example:22"));
    EXPECT(back[1].mode == Computer::Mode::Shell);
    EXPECT_EQ(back[1].destination(), std::string("me@box.example"));
}

TEST_CASE("A computer with a bad field is not saved") {
    auto c = sample();
    EXPECT(computerProblem(c).empty());
    c.user = "-oProxyCommand=x";
    EXPECT(!computerProblem(c).empty());
    c = sample();
    c.host = "me@box";
    EXPECT(!computerProblem(c).empty());
    c = sample();
    c.jump = "a b";
    EXPECT(!computerProblem(c).empty());
    c = sample();
    c.host = "räksmörgås.se"; // Kept as typed; ssh gets xn--rksmrgs-5wao1o.se.
    c.jump = "me@smörgås.se:2222";
    EXPECT(computerProblem(c).empty());
}

TEST_CASE("The list shows the computers; a number connects") {
    Launcher launcher({sample()}, "ssh-ed25519 KEY");
    const auto screen = launcher.start().output;
    EXPECT(screen.find("work") != std::string::npos);
    EXPECT(screen.find("me@box.example:2222 via gate@jump.example:22") != std::string::npos);
    type(launcher, "1\r");
    const auto request = launcher.takeRequest();
    EXPECT(request && request->kind == Launcher::Request::Kind::Connect && request->index == 0);
    EXPECT(!launcher.takeRequest());
    type(launcher, "2\r");
    EXPECT(!launcher.takeRequest());
}

TEST_CASE("A new computer is asked for field by field, Enter keeping the default") {
    Launcher launcher({}, "KEY");
    launcher.start();
    EXPECT(type(launcher, "n\r").find("Host") != std::string::npos);
    EXPECT(type(launcher, "pc.lan\r").find("User") != std::string::npos);
    EXPECT(type(launcher, "bad user\r").find("A user name") != std::string::npos);
    type(launcher, "me\r");     // User.
    type(launcher, "\r");       // Port: 22.
    type(launcher, "\r");       // No jump host.
    type(launcher, "\r");       // Tabs.
    EXPECT(type(launcher, "L80\r").find("Each is L or R") != std::string::npos);
    type(launcher, "L8080:localhost:80 R9000:localhost:8000\r");
    const auto shown = type(launcher, "\r"); // Name: the host.
    EXPECT(shown.find("Saved pc.lan.") != std::string::npos);
    const auto request = launcher.takeRequest();
    EXPECT(request && request->kind == Launcher::Request::Kind::Save);
    EXPECT_EQ(launcher.computers().size(), std::size_t(1));
    EXPECT_EQ(launcher.computers()[0].destination(), std::string("me@pc.lan"));
    EXPECT(launcher.computers()[0].mode == Computer::Mode::Tabs);
    EXPECT_EQ(formatForwards(launcher.computers()[0].forwards),
              std::string("L8080:localhost:80 R9000:localhost:8000"));
}

TEST_CASE("Editing keeps what Enter keeps; - clears the jump host") {
    Launcher launcher({sample()}, "KEY");
    launcher.start();
    type(launcher, "e\r"); // One computer: edits it at once.
    type(launcher, "\r\r");     // Host, user kept.
    type(launcher, "22\r");     // Port.
    type(launcher, "-\r");      // No jump host.
    type(launcher, "s\r");      // A plain shell.
    type(launcher, "\r");       // No forwards.
    type(launcher, "\r");       // Name kept.
    EXPECT(launcher.takeRequest());
    const auto &c = launcher.computers()[0];
    EXPECT_EQ(c.destination(), std::string("me@box.example"));
    EXPECT(c.jump.empty());
    EXPECT(c.mode == Computer::Mode::Shell);
    EXPECT_EQ(c.name, std::string("work"));
}

TEST_CASE("Delete asks first; Escape cancels a form") {
    Launcher launcher({sample(), sample()}, "KEY");
    launcher.start();
    EXPECT(type(launcher, "x\r").find("Which number") != std::string::npos);
    EXPECT(type(launcher, "2\r").find("Delete work? y/n") != std::string::npos);
    type(launcher, "n\r");
    EXPECT_EQ(launcher.computers().size(), std::size_t(2));
    type(launcher, "x\r2\ry\r");
    EXPECT_EQ(launcher.computers().size(), std::size_t(1));
    type(launcher, "n\rnew.host\r");
    type(launcher, "\x1b");
    EXPECT_EQ(launcher.computers().size(), std::size_t(1));
}

TEST_CASE("Keys' escape sequences and Backspace are not typed") {
    Launcher launcher({sample()}, "KEY");
    launcher.start();
    type(launcher, "\x1b[A9\x7f");
    type(launcher, "1\r");
    const auto request = launcher.takeRequest();
    EXPECT(request && request->kind == Launcher::Request::Kind::Connect);
}

TEST_CASE("k shows this phone's key and copies it; d asks for the demo") {
    Launcher launcher({}, "ssh-ed25519 AAAA phone");
    launcher.start();
    EXPECT(type(launcher, "k\r").find("ssh-ed25519 AAAA phone") != std::string::npos);
    auto copy = launcher.takeRequest();
    EXPECT(copy && copy->kind == Launcher::Request::Kind::CopyKey);
    type(launcher, "\r");
    type(launcher, "d\r");
    const auto request = launcher.takeRequest();
    EXPECT(request && request->kind == Launcher::Request::Kind::Demo);
}

TEST_CASE("p opens a shell on the phone, when the app offers one") {
    Launcher with({}, "KEY", {}, true);
    EXPECT(with.start().output.find("a shell on this phone") != std::string::npos);
    type(with, "p\r");
    const auto request = with.takeRequest();
    EXPECT(request && request->kind == Launcher::Request::Kind::LocalShell);
    Launcher without({}, "KEY");
    EXPECT(without.start().output.find("a shell on this phone") == std::string::npos);
    type(without, "p\r");
    EXPECT(!without.takeRequest());
}

TEST_CASE("i takes a pasted private key, not shown, up to its END line") {
    Launcher launcher({}, "KEY");
    launcher.start();
    type(launcher, "i\r");
    const auto shown = type(launcher, "-----BEGIN OPENSSH PRIVATE KEY-----\rb3BlbnNzaC1rZXk\r");
    EXPECT(shown.find("b3Blbn") == std::string::npos);
    EXPECT(!launcher.takeRequest());
    type(launcher, "-----END OPENSSH PRIVATE KEY-----\r");
    const auto request = launcher.takeRequest();
    EXPECT(request && request->kind == Launcher::Request::Kind::ImportKey);
    EXPECT_EQ(request->text, std::string("-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXk\n"
                                         "-----END OPENSSH PRIVATE KEY-----\n"));
    type(launcher, "i\rhalf\r\x1b");
    EXPECT(!launcher.takeRequest());
}

TEST_CASE("Forwards are read and written as ssh's -L and -R") {
    const auto f = parseForwards("L8080:localhost:80, R 9000:10.0.0.2:22");
    EXPECT(f && f->size() == 2);
    EXPECT(!(*f)[0].remote && (*f)[0].listen == 8080 && (*f)[0].host == "localhost" && (*f)[0].port == 80);
    EXPECT((*f)[1].remote && (*f)[1].listen == 9000 && (*f)[1].host == "10.0.0.2" && (*f)[1].port == 22);
    EXPECT_EQ(formatForwards(*f), std::string("L8080:localhost:80 R9000:10.0.0.2:22"));
    EXPECT(!parseForwards("L8080:localhost"));
    EXPECT(!parseForwards("X1:a:2"));
    EXPECT(!parseForwards("L0:a:2"));
    EXPECT(!parseForwards("L1:-oX:2"));
    EXPECT(parseForwards("") && parseForwards("")->empty());
}

TEST_CASE("A version 1 file (no forwards) is still read") {
    const auto back = parseComputers("matterm-computer-1\tw\th\t22\tme\t\tmatmux\n");
    EXPECT_EQ(back.size(), std::size_t(1));
    EXPECT(back[0].mode == Computer::Mode::Matmux && back[0].forwards.empty());
}


TEST_CASE("A terminal that wrote something just now is marked with a symbol, not only a colour") {
    SideMenu menu;
    SideMenu::Content c;
    c.tabs = true;
    c.connected = true;
    c.terminals = {{"a", "vim", ""}, {"b", "build", "", true}, {"c", "logs", "", false}};
    c.current = "a";
    menu.set(c);
    menu.opened();
    const auto text = menu.drawing(30, 12);
    EXPECT(text.find("▶ vim") != std::string::npos);
    EXPECT(text.find("● build") != std::string::npos);
    EXPECT(text.find("● logs") == std::string::npos);
    EXPECT(text.find("logs") != std::string::npos);
    EXPECT(mobile::activityMark(true) == std::string("● "));
    EXPECT(mobile::activityMark(false).empty());
}

TEST_CASE("The side menu lists the terminals, the shown one marked, then the actions") {
    auto menu = tabsMenu();
    const auto text = menu.drawing(30, 12);
    EXPECT(text.find("▶ vim") != std::string::npos);
    EXPECT(text.find("build  5m ago") != std::string::npos);
    EXPECT(text.find("+ New terminal") != std::string::npos);
    EXPECT(text.find("Disconnect") != std::string::npos);
    auto choice = menu.tap(SideMenu::top + 1);
    EXPECT(choice && choice->action == SideMenu::Action::Switch && choice->id == "b");
    choice = menu.tap(SideMenu::top + 2);
    EXPECT(choice && choice->action == SideMenu::Action::New);
    EXPECT(!menu.tap(SideMenu::top + 3)); // The blank row.
    choice = menu.tap(-1);
    EXPECT(choice && choice->action == SideMenu::Action::Close);
}

TEST_CASE("Ending a terminal takes a second tap") {
    auto menu = tabsMenu();
    const int end = SideMenu::top + 6; // vim, build, new, blank, paste, rename, end.
    EXPECT(!menu.tap(end));
    EXPECT(menu.drawing(30, 12).find("Tap again to end it") != std::string::npos);
    const auto choice = menu.tap(end);
    EXPECT(choice && choice->action == SideMenu::Action::End);
}

TEST_CASE("Renaming edits the current name and Enter gives it") {
    auto menu = tabsMenu();
    EXPECT(!menu.tap(SideMenu::top + 5));
    EXPECT(menu.renaming());
    EXPECT(menu.drawing(30, 12).find("Name: vim_") != std::string::npos);
    menu.key("\x7f\x7f\x7f");
    menu.key("editor");
    const auto choice = menu.key("\r");
    EXPECT(choice && choice->action == SideMenu::Action::Rename && choice->id == "a" && choice->text == "editor");
    EXPECT(!menu.renaming());
}

TEST_CASE("Arrows move over the rows (not the blank one), Enter chooses, Escape closes") {
    auto menu = tabsMenu();
    menu.key("\x1b[B");
    menu.key("\x1b[B");
    menu.key("\x1b[B"); // Past the blank row to Paste.
    const auto choice = menu.key("\r");
    EXPECT(choice && choice->action == SideMenu::Action::Paste);
    const auto closed = menu.key("\x1b");
    EXPECT(closed && closed->action == SideMenu::Action::Close);
}

TEST_CASE("While connecting the menu can stop it and show what the connection said") {
    SideMenu menu;
    SideMenu::Content c;
    c.title = "work";
    c.tabs = true;
    c.active = true;
    c.messages = {"Connecting to me@work ...", "The daemon did not answer through ssh."};
    menu.set(c);
    menu.opened();
    auto text = menu.drawing(40, 10);
    EXPECT(text.find("Stop connecting") != std::string::npos);
    EXPECT(text.find("New terminal") == std::string::npos);
    EXPECT(!menu.tap(SideMenu::top + 1)); // Messages: shown in the menu.
    text = menu.drawing(40, 10);
    EXPECT(text.find("did not answer through ssh") != std::string::npos);
    const auto copy = menu.tap(5); // Copied, back.
    EXPECT(copy && copy->action == SideMenu::Action::CopyMessages);
    const auto stop = menu.tap(SideMenu::top + 2);
    EXPECT(stop && stop->action == SideMenu::Action::Disconnect);
}

TEST_CASE("Without a connection the menu only pastes") {
    SideMenu menu;
    SideMenu::Content c;
    c.title = "matterm";
    menu.set(c);
    menu.opened();
    const auto text = menu.drawing(30, 8);
    EXPECT(text.find("Paste") != std::string::npos);
    EXPECT(text.find("Disconnect") == std::string::npos);
    const auto choice = menu.tap(SideMenu::top);
    EXPECT(choice && choice->action == SideMenu::Action::Paste);
}

TEST_CASE("The palette finds commands by every typed word, Enter chooses the highlighted one") {
    Palette palette;
    palette.open({{"New terminal", "new"}, {"Show vim  2m ago", "switch:a"}, {"Show build", "switch:b"},
                  {"Paste", "paste"}});
    EXPECT_EQ(palette.matches().size(), std::size_t(4));
    palette.key("sh bu");
    EXPECT_EQ(palette.matches().size(), std::size_t(1));
    const auto drawn = palette.drawing(40, 6);
    std::string plain; // Without the escapes that mark the typed letters.
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        if (drawn[i] == '\x1b') {
            while (++i < drawn.size() && !std::isalpha(static_cast<unsigned char>(drawn[i])) ) {
            }
            continue;
        }
        plain += drawn[i];
    }
    EXPECT(plain.find("Show build") != std::string::npos);
    EXPECT(drawn.find("\x1b[1;4mS") != std::string::npos); // The typed letters stand out.
    const auto chosen = palette.key("\r");
    EXPECT(chosen && *chosen == "switch:b");
}

TEST_CASE("The palette searches as the desktop's does: letters in order, the best match first") {
    Palette palette;
    palette.open({{"Larger text", "larger"}, {"Scroll to the newest output", "newest"}, {"New terminal", "new"}});
    palette.key("nt");
    const auto found = palette.matches();
    EXPECT(!found.empty());
    EXPECT_EQ(found.front()->id, std::string("new")); // Both word starts: before "...newest output".
}

TEST_CASE("Arrows move the highlight; Backspace widens the search; a tap chooses its row") {
    Palette palette;
    palette.open({{"New terminal", "new"}, {"Paste", "paste"}, {"Larger text", "larger"}});
    palette.key("\x1b[B");
    auto chosen = palette.key("\r");
    EXPECT(chosen && *chosen == "paste");
    palette.open({{"New terminal", "new"}, {"Paste", "paste"}});
    palette.key("pas");
    EXPECT_EQ(palette.matches().size(), std::size_t(1));
    palette.key("\x7f\x7f\x7f");
    EXPECT_EQ(palette.matches().size(), std::size_t(2));
    chosen = palette.tap(2); // Row 0 is what is typed.
    EXPECT(chosen && *chosen == "paste");
    chosen = palette.tap(-1);
    EXPECT(chosen && *chosen == "close");
}

TEST_CASE("A command that asks takes words first; Escape goes back, then closes") {
    Palette palette;
    palette.open({{"Rename this terminal", "rename", "New name:", "vim"}});
    EXPECT(!palette.key("\r"));
    EXPECT(palette.drawing(40, 4).find("New name: vim_") != std::string::npos);
    palette.key("\x7f\x7f\x7f" "edit");
    const auto chosen = palette.key("\r");
    EXPECT(chosen && *chosen == "rename:edit");
    palette.open({{"End this terminal", "end", "Type yes to end it:"}});
    palette.key("\r");
    EXPECT(!palette.key("\x1b")); // Back to the list.
    const auto closed = palette.key("\x1b");
    EXPECT(closed && *closed == "close");
}

TEST_CASE("Text in cells: cut and padded by characters, typed letters marked, backspace by character") {
    using namespace mobile::text;
    EXPECT_EQ(cells("h\xc3\xa5r"), std::size_t(3));
    EXPECT_EQ(fit("h\xc3\xa5r", 5), std::string("h\xc3\xa5r  "));
    EXPECT_EQ(fit("h\xc3\xa5rlig", 2), std::string("h\xc3\xa5"));
    EXPECT_EQ(fit("ab", 2, {1}, "S"), std::string("a\x1b[1;4mb\x1b[0mS"));
    std::string line = "a\xc3\xa5";
    eraseLast(line);
    EXPECT_EQ(line, std::string("a"));
    eraseLast(line);
    eraseLast(line);
    EXPECT(line.empty());
}

TEST_SUIT_END
