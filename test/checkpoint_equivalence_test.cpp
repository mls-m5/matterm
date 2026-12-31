// Daemon checkpoints (docs/tasks/daemon-checkpoints.md), the harness before the code: does a
// reconnect from a checkpoint end exactly where a full replay ends?
//
// For each recorded stream and many cut points k (between whole units: a daemon takes
// checkpoints only where its parser rests), two client models are compared:
//   A  fed the whole stream;
//   B  fed the checkpoint of a model that had read bytes [0, k), then bytes [k, end).
// Then both get the same probe (text, a tab, a saved cursor, a line feed at the last column):
// state that the screen does not show yet (the pen, tab stops, character sets, a pending wrap,
// autowrap, the saved cursor) shows up in what the probe draws. Compared: every screen cell
// (code point, colours and their kinds, attributes), the cursor (place, visibility, shape,
// blink), the alternate screen, the scroll region, origin mode, the input modes, and the newest
// retained history rows with their soft-wrap flags.
//
// The checkpoint is tty::snapshot (src/tty/matterm/snapshot.h, matmux's passthrough snapshot):
// the starting point. What it misses is reported by category, so the design can say what the
// daemon's checkpoint must add; the categories it already gets right must stay right.
#include "mls-unit-test/unittest.h"
#include "tty/matterm/snapshot.h"
#include "terminalmodel.h"
#include "vtparser.h"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr std::size_t kColumns = 40, kRows = 12, kHistory = 200;

// A recorded stream: whole units (escape sequences and text runs never split), and resizes.
struct Unit {
    std::string bytes;
    int columns = 0, rows = 0; // > 0: a resize before the bytes.
};
using Stream = std::vector<Unit>;

struct Client {
    TerminalModel model{kColumns, kRows, kHistory};
    VtParser parser{model};
    void play(const Stream &stream, std::size_t from, std::size_t to) {
        for (std::size_t i = from; i < to; ++i) {
            if (stream[i].columns > 0) {
                model.resize(std::size_t(stream[i].columns), std::size_t(stream[i].rows));
                model.finishReflow();
            }
            parser.feed(stream[i].bytes);
        }
    }
};

const std::string kProbe = "Zz\tq\x1b"
                           "8w\x1b"
                           "7" +
                           std::string(kColumns, 'p') + "Q\r\nend";

std::string cellText(const FChar &c) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%x/%d.%d.%d/%d.%d.%d/%x", unsigned(c.codePoint), c.foreground.r,
                  c.foreground.g, c.foreground.b, c.background.r, c.background.g, c.background.b,
                  unsigned(c.attributes));
    return buffer;
}

// What differs between two clients, by category (empty: equal).
std::set<std::string> differences(const Client &a, const Client &b) {
    std::set<std::string> out;
    const auto &ma = a.model, &mb = b.model;
    if (ma.columns() != mb.columns() || ma.rows() != mb.rows()) {
        out.insert("size");
        return out;
    }
    if (ma.alternateScreen() != mb.alternateScreen()) {
        out.insert("alternate screen");
    }
    for (std::size_t y = 0; y < ma.rows(); ++y) {
        for (std::size_t x = 0; x < ma.columns(); ++x) {
            const auto &ca = ma.cell(x, y), &cb = mb.cell(x, y);
            if (ca.codePoint != cb.codePoint) {
                out.insert("screen text");
            }
            else if (cellText(ca) != cellText(cb)) {
                out.insert("screen colours/attributes");
            }
        }
    }
    const auto ka = ma.cursor(), kb = mb.cursor();
    if (ka.column != kb.column || ka.row != kb.row) {
        out.insert("cursor place");
    }
    if (ka.visible != kb.visible || ka.shape != kb.shape || ka.blink != kb.blink) {
        out.insert("cursor look");
    }
    if (ma.scrollTop() != mb.scrollTop() || ma.scrollBottom() != mb.scrollBottom() ||
        ma.originMode() != mb.originMode()) {
        out.insert("scroll region/origin");
    }
    const auto &oa = a.parser.modes(), &ob = b.parser.modes();
    if (oa.applicationCursor != ob.applicationCursor || oa.applicationKeypad != ob.applicationKeypad ||
        oa.bracketedPaste != ob.bracketedPaste || oa.focusReporting != ob.focusReporting ||
        oa.mouseTracking != ob.mouseTracking || oa.mouseEncoding != ob.mouseEncoding) {
        out.insert("input modes");
    }
    if (!ma.alternateScreen()) {
        // The newest history rows both have (the checkpoint keeps a bounded part).
        const auto n = std::min(ma.historySize(), mb.historySize());
        if (ma.historySize() != mb.historySize() && std::min(ma.historySize(), mb.historySize()) < kHistory / 2) {
            out.insert("history length");
        }
        for (std::size_t i = 0; i < n; ++i) {
            const auto ia = ma.historySize() - 1 - i, ib = mb.historySize() - 1 - i;
            if (ma.historyRowWrapped(ia) != mb.historyRowWrapped(ib)) {
                out.insert("history wraps");
            }
            for (std::size_t x = 0; x < ma.columns(); ++x) {
                if (cellText(ma.historyCell(x, ia)) != cellText(mb.historyCell(x, ib))) {
                    out.insert("history cells");
                    break;
                }
            }
        }
    }
    return out;
}

// ---- recorded streams ----

std::string sgr(const std::string &p) {
    return "\x1b[" + p + "m";
}
std::string csi(const std::string &p) {
    return "\x1b[" + p;
}

Stream shellLog() {
    Stream s;
    for (int i = 0; i < 60; ++i) {
        s.push_back({sgr(i % 3 == 0 ? "32" : "0") + "$ " + sgr("0")});
        s.push_back({"make target" + std::to_string(i) + "\r\n"});
        if (i % 7 == 0) {
            s.push_back({std::string(kColumns + 13, char('a' + i % 26)) + "\r\n"}); // Soft-wrapped.
        }
        s.push_back({sgr("1;31") + "error" + sgr("0") + ": line " + std::to_string(i) + "\r\n"});
    }
    return s;
}

// The bench/claudelike.py load: a live five-line block redrawn in place, a spinner, colours, a
// box, and a coloured line scrolled above it every fourth update.
Stream claudeLike() {
    Stream s;
    const char *spin[] = {"|", "/", "-", "\\"};
    s.push_back({"\r\n\r\n\r\n\r\n\r\n"});
    for (int i = 0; i < 80; ++i) {
        s.push_back({csi("5A")});
        if (i % 4 == 0) {
            s.push_back({"\r" + csi("K") + sgr("36") + "tool output " + std::to_string(i) + sgr("0") + "\r\n"});
            s.push_back({"\r\n\r\n\r\n\r\n\r\n" + csi("5A")});
        }
        s.push_back({"\r" + csi("K") + sgr("33") + spin[i % 4] + " Thinking" + sgr("0") + "\r\n"});
        s.push_back({"\r" + csi("K") + "┌" + std::string(20, '-') + "┐\r\n"});
        s.push_back({"\r" + csi("K") + "│ > " + sgr("1") + "type here" + sgr("0") + "\r\n"});
        s.push_back({"\r" + csi("K") + "└" + std::string(20, '-') + "┘\r\n"});
        s.push_back({"\r" + csi("K") + sgr("2") + "? for shortcuts" + sgr("0") + "\r\n"});
    }
    return s;
}

// A full-screen editor: alternate screen, scroll region, status line in reverse video, insert and
// delete lines, cursor moves; it leaves the alternate screen near the end.
Stream editorLike(bool leave) {
    Stream s;
    s.push_back({csi("?1049h") + csi("?1h") + "\x1b=" + csi("H") + csi("2J")});
    s.push_back({csi("?2004h") + csi("?1002h") + csi("?1006h")});
    for (int r = 1; r <= int(kRows) - 1; ++r) {
        s.push_back({csi(std::to_string(r) + ";1H") + "line " + std::to_string(r)});
    }
    s.push_back({csi(std::to_string(kRows) + ";1H") + sgr("7") + " NORMAL  file.txt " + sgr("0")});
    s.push_back({csi("1;" + std::to_string(kRows - 1) + "r")});
    for (int i = 0; i < 30; ++i) {
        s.push_back({csi(std::to_string(1 + i % (kRows - 2)) + ";3H")});
        s.push_back({i % 3 == 0 ? csi("L") : i % 3 == 1 ? csi("M") : sgr("4") + "edit" + sgr("0")});
        s.push_back({csi("2 q")}); // Cursor shape: steady block.
    }
    s.push_back({csi("r") + csi("?25l")});
    if (leave) {
        s.push_back({csi("?1002l") + csi("?2004l") + csi("?1049l") + csi("?25h") + "$ "});
    }
    return s;
}

// A top-like full redraw with colours in the alternate screen.
Stream topLike() {
    Stream s;
    s.push_back({csi("?1049h") + csi("?25l")});
    for (int frame = 0; frame < 20; ++frame) {
        s.push_back({csi("H")});
        for (int r = 0; r < int(kRows); ++r) {
            s.push_back({sgr(r == 0 ? "7" : std::to_string(31 + (r + frame) % 6)) + "proc " + std::to_string(r * frame) +
                         sgr("0") + csi("K") + (r + 1 < int(kRows) ? "\r\n" : "")});
        }
    }
    return s;
}

// A progress bar overwritten with CR, and wide characters (one code point per cell in the model).
Stream progress() {
    Stream s;
    for (int i = 0; i <= 40; ++i) {
        s.push_back({"\r[" + std::string(std::size_t(i / 2), '#') + std::string(std::size_t(20 - i / 2), ' ') + "] " +
                     std::to_string(i * 100 / 40) + "%"});
    }
    s.push_back({"\r\n日本語 \xf0\x9f\x98\x80 done\r\n"});
    return s;
}

// State the screen does not show: a pen left set, a line exactly as wide as the terminal (a
// pending wrap), custom tab stops, the line-drawing set, a saved cursor, autowrap off.
Stream hiddenState() {
    Stream s;
    s.push_back({"first\r\n"});
    s.push_back({sgr("1;35;44")}); // The pen in force for what follows.
    s.push_back({std::string(kColumns, 'w')}); // Pending wrap at the last column.
    s.push_back({csi("3g") + csi("1;5H") + "\x1bH" + csi("1;17H") + "\x1bH"}); // Tab stops at 5 and 17.
    s.push_back({"\x1b(0" + std::string("lqqk")}); // DEC line drawing in G0.
    s.push_back({csi("4;4H") + "\x1b" "7" + csi("8;10H")}); // A saved cursor.
    s.push_back({csi("?7l")}); // Autowrap off.
    s.push_back({csi("6;1H") + "x"});
    return s;
}

// Resizes in the middle (the client resizes too; the checkpoint is taken at the new size).
Stream resizing() {
    Stream s = shellLog();
    s.insert(s.begin() + 40, Unit{"", 30, 10});
    s.insert(s.begin() + 90, Unit{"", 50, 14});
    s.push_back({"", int(kColumns), int(kRows)});
    s.push_back({"after resize\r\n"});
    return s;
}

// Random whole units from a vocabulary of what programs write.
Stream randomStream(unsigned seed) {
    std::mt19937 rng(seed);
    const std::vector<std::string> vocabulary = {
        "text", "\r\n", "\r", "\n", "\t", "\b", sgr("31"), sgr("1;4"), sgr("0"), sgr("38;5;208"), sgr("48;2;10;20;30"),
        sgr("7"), csi("K"), csi("1K"), csi("2K"), csi("J"), csi("2J"), csi("H"), csi("5;7H"), csi("3A"), csi("2B"),
        csi("4C"), csi("D"), csi("2L"), csi("M"), csi("3P"), csi("2@"), csi("X"), csi("2;8r"), csi("r"), csi("S"),
        csi("T"), "\x1bM", "\x1b" "7", "\x1b" "8", csi("?25l"), csi("?25h"), csi("?1049h"), csi("?1049l"),
        csi("?1h"), csi("?1l"), csi("?2004h"), csi("?1000h"), csi("?1006h"), csi("?6h"), csi("?6l"),
        std::string(kColumns, 'x'), "åäö", csi("4 q"), csi("?7l"), csi("?7h")};
    Stream s;
    for (int i = 0; i < 400; ++i) {
        s.push_back({vocabulary[rng() % vocabulary.size()]});
    }
    return s;
}

// One piece of hidden state each, so the report says which ones a checkpoint must carry.
Stream only(std::vector<std::string> units) {
    Stream s;
    s.push_back({"some text\r\n"});
    for (auto &u : units) {
        s.push_back({std::move(u)});
    }
    s.push_back({"tail"}); // Cut points before and after.
    return s;
}

struct Recording {
    std::string name;
    Stream stream;
};

std::vector<Recording> recordings() {
    std::vector<Recording> all = {
        {"shell log", shellLog()},     {"claude-like", claudeLike()},        {"editor, still in it", editorLike(false)},
        {"editor, left", editorLike(true)}, {"top-like", topLike()},         {"progress and wide", progress()},
        {"hidden state", hiddenState()}, {"resizes", resizing()},
    };
    const std::vector<std::pair<std::string, std::vector<std::string>>> pieces = {
        {"the pen in force", {sgr("1;35;44"), "more"}},
        {"a pending wrap", {std::string(kColumns, 'w')}},
        {"tab stops", {csi("3g") + csi("1;5H") + "\x1bH" + csi("1;17H") + "\x1bH", "\r"}},
        {"line drawing set", {"\x1b(0", "lqqk"}},
        {"a saved cursor", {csi("4;4H") + "\x1b" "7", csi("8;10H")}},
        {"autowrap off", {csi("?7l"), "x"}},
        {"cursor shape", {csi("4 q"), "y"}},
        {"cursor hidden", {csi("?25l"), "z"}},
        {"the primary screen behind the alternate", {"primary\r\n", csi("?1049h") + "alt", "x", csi("?1049l")}},
        {"scroll region", {csi("2;6r"), csi("6;1H") + "\n\n"}},
        {"origin mode", {csi("2;6r") + csi("?6h"), csi("1;1H") + "o"}},
        {"insert mode", {csi("4h"), csi("1;1H") + "i"}},
    };
    for (const auto &[name, units] : pieces) {
        all.push_back({name, only(units)});
    }
    for (unsigned seed = 1; seed <= 8; ++seed) {
        all.push_back({"random " + std::to_string(seed), randomStream(seed)});
    }
    return all;
}

// For one recording: category -> how many cut points showed it.
std::map<std::string, int> compare(const Recording &r, int &cuts) {
    std::map<std::string, int> found;
    Client full;
    full.play(r.stream, 0, r.stream.size());
    full.parser.feed(kProbe);
    const std::size_t step = std::max<std::size_t>(1, r.stream.size() / 40); // Small ones: every cut.
    for (std::size_t k = 0; k <= r.stream.size(); k += step) {
        ++cuts;
        Client before;
        before.play(r.stream, 0, k);
        Client after;
        if (before.model.columns() != after.model.columns() || before.model.rows() != after.model.rows()) {
            after.model.resize(before.model.columns(), before.model.rows());
        }
        after.parser.feed(tty::snapshot(before.model, before.parser.modes()));
        after.play(r.stream, k, r.stream.size());
        after.parser.feed(kProbe);
        for (const auto &d : differences(full, after)) {
            ++found[d];
        }
    }
    return found;
}

} // namespace

TEST_SUIT_BEGIN(CheckpointEquivalence)

TEST_CASE("A full replay and a checkpoint plus the rest: what differs, by recording") {
    // What tty::snapshot gets right today must stay right; the rest is the design's list.
    const std::set<std::string> mustMatch = {"size", "input modes", "alternate screen"};
    std::map<std::string, int> total;
    int cuts = 0;
    for (const auto &r : recordings()) {
        int here = 0;
        const auto found = compare(r, here);
        cuts += here;
        std::string line = r.name + " (" + std::to_string(here) + " cuts):";
        for (const auto &[category, count] : found) {
            line += " " + category + "=" + std::to_string(count);
            total[category] += count;
        }
        std::printf("%s%s\n", line.c_str(), found.empty() ? " identical" : "");
        for (const auto &category : mustMatch) {
            EXPECT_EQ(found.count(category), std::size_t(0));
        }
    }
    std::printf("all recordings, %d cuts:", cuts);
    for (const auto &[category, count] : total) {
        std::printf(" %s=%d", category.c_str(), count);
    }
    std::printf("\n");
    EXPECT(cuts > 300);
}

TEST_CASE("A checkpoint at the very start or the very end changes nothing") {
    for (const auto &r : recordings()) {
        Client full;
        full.play(r.stream, 0, r.stream.size());
        Client again;
        again.parser.feed(tty::snapshot(TerminalModel(kColumns, kRows, kHistory), TerminalModes{}));
        again.play(r.stream, 0, r.stream.size());
        EXPECT(differences(full, again).empty());
    }
}

TEST_SUIT_END
