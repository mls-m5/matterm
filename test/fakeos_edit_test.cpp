#include "fakeos_harness.h"
#include "mls-unit-test/unittest.h"

#include <string>
#include <vector>

using fakeos_test::Pc;

namespace {
// A host that provides the editor and records what the system asks of it.
struct Host {
    struct Opened {
        std::string path, text, keymap;
    };
    std::vector<Opened> opened;
    int closed = 0;
};

fakeos::Config withEditor(Host &host, bool enabled = true) {
    fakeos::Config c;
    c.seed = 7;
    c.intro = false;
    if (enabled) {
        c.editor.open = [&host](const std::string &path, const std::string &text,
                                const std::string &keymap) {
            host.opened.push_back({path, text, keymap});
        };
        c.editor.close = [&host] { ++host.closed; };
    }
    return c;
}

const std::string kPrompt = "guest@matterm:~$";

std::string fileText(const Pc &pc, const std::string &path) {
    const auto *node = pc.sys.world().fs.find(path);
    return node ? node->data : std::string("<none>");
}
} // namespace

TEST_SUIT_BEGIN(FakeosEdit)

TEST_CASE("Without an editor the edit command does not exist") {
    Host host;
    Pc pc(withEditor(host, false));
    pc.run("edit notes.txt");
    EXPECT(pc.shows("command not found"));
    pc.run("clear");
    pc.run("ls /bin");
    EXPECT(!pc.shows("edit"));
    EXPECT(host.opened.empty());
}

TEST_CASE("edit opens the host's editor on the file's text") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("echo hello > notes.txt");
    pc.run("edit notes.txt");
    pc.advance(100);
    EXPECT_EQ(host.opened.size(), std::size_t(1));
    EXPECT_EQ(host.opened.at(0).path, std::string("/home/guest/notes.txt"));
    EXPECT_EQ(host.opened.at(0).text, std::string("hello\n"));
    EXPECT(pc.shows("Editing /home/guest/notes.txt"));
    EXPECT(pc.shows("Ctrl+Q"));
}

TEST_CASE("A save writes the file and closing returns to the prompt") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("edit plan.msp");
    pc.advance(100);
    EXPECT_EQ(host.opened.at(0).text, std::string());
    pc.apply(pc.sys.editorSaved("first\n"));
    EXPECT_EQ(fileText(pc, "/home/guest/plan.msp"), std::string("first\n"));
    pc.apply(pc.sys.editorClosed("second\n"));
    pc.advance(100);
    EXPECT_EQ(fileText(pc, "/home/guest/plan.msp"), std::string("second\n"));
    EXPECT_EQ(pc.last(), kPrompt);
    EXPECT_EQ(host.closed, 0); // The host closed it itself.
    pc.run("cat plan.msp");
    EXPECT(pc.shows("second"));
}

TEST_CASE("Closing an untouched new file creates nothing") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("edit fresh.txt");
    pc.advance(100);
    pc.apply(pc.sys.editorClosed(""));
    pc.advance(100);
    EXPECT_EQ(fileText(pc, "/home/guest/fresh.txt"), std::string("<none>"));
    EXPECT_EQ(pc.last(), kPrompt);
}

TEST_CASE("A file that cannot be written is said after closing") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("edit /etc/hostname");
    pc.advance(100);
    EXPECT_EQ(host.opened.size(), std::size_t(1));
    pc.apply(pc.sys.editorClosed("changed\n"));
    pc.advance(100);
    EXPECT(pc.shows("edit: cannot write '/etc/hostname'"));
    EXPECT(fileText(pc, "/etc/hostname") != std::string("changed\n"));
}

TEST_CASE("Directories and missing folders are refused before opening") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("edit /etc");
    EXPECT(pc.shows("edit: /etc: Is a directory"));
    pc.run("edit nowhere/file.txt");
    EXPECT(pc.shows("No such file or directory"));
    pc.run("edit");
    EXPECT(pc.shows("usage: edit FILE"));
    EXPECT(host.opened.empty());
}

TEST_CASE("An editor that cannot be shown ends the program with the reason") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("edit notes.txt");
    pc.advance(100);
    pc.apply(pc.sys.editorFailed("could not load medit"));
    pc.advance(100);
    EXPECT(pc.shows("the editor could not be shown: could not load medit"));
    EXPECT_EQ(pc.last(), kPrompt);
}

TEST_CASE("q in the terminal leaves and closes the editor") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("edit notes.txt");
    pc.advance(100);
    pc.type("q");
    pc.advance(100);
    EXPECT_EQ(host.closed, 1);
    EXPECT_EQ(pc.last(), kPrompt);
}

TEST_CASE("vim and vi open medit with vim's keys, nano without, and say so") {
    Host host;
    Pc pc(withEditor(host));
    pc.run("vim notes.txt");
    pc.advance(100);
    EXPECT_EQ(host.opened.size(), std::size_t(1));
    EXPECT_EQ(host.opened.at(0).keymap, std::string("vim"));
    pc.apply(pc.sys.editorClosed(""));
    pc.advance(100);
    EXPECT(pc.shows("There is no vim here: this is medit, with vim's keys"));
    pc.run("nano notes.txt");
    pc.advance(100);
    EXPECT_EQ(host.opened.size(), std::size_t(2));
    EXPECT_EQ(host.opened.at(1).keymap, std::string());
    EXPECT_EQ(host.opened.at(0).path, std::string("/home/guest/notes.txt"));
    pc.apply(pc.sys.editorClosed(""));
    pc.advance(100);
    pc.run("medit notes.txt");
    pc.advance(100);
    EXPECT_EQ(host.opened.size(), std::size_t(3));
    EXPECT_EQ(host.opened.at(2).keymap, std::string());
    Host none;
    Pc plain(withEditor(none, false));
    plain.run("medit notes.txt");
    EXPECT(plain.shows("command not found"));
    plain.run("vim notes.txt");
    EXPECT(plain.shows("There is no editor here"));
}

TEST_SUIT_END
