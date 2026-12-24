#include "mls-unit-test/unittest.h"
#include "keybar.h"
#include "terminalmodel.h"
#include "vtparser.h"

using frontend::Keybar;
using Key = Keybar::Key;

namespace {
std::string rowText(const TerminalModel &model, std::size_t row) {
    std::string text;
    for (std::size_t x = 0; x < model.columns(); ++x) {
        const auto c = model.cell(x, row).codePoint;
        text += c < 128 ? char(c) : '*';
    }
    return text;
}
bool inverse(const TerminalModel &model, std::size_t x, std::size_t y) {
    return hasAttribute(model.cell(x, y).attributes, CellAttribute::Inverse);
}
} // namespace

TEST_SUIT_BEGIN(Keybar)

TEST_CASE("Columns are shared out evenly, the first keys taking the leftovers") {
    EXPECT_EQ(Keybar::keyStart(0, 58), 0);
    EXPECT_EQ(Keybar::keyStart(1, 58), 6); // 5 each, 3 left over.
    EXPECT_EQ(Keybar::keyStart(3, 58), 18);
    EXPECT_EQ(Keybar::keyStart(4, 58), 23);
    EXPECT_EQ(Keybar::keyStart(11, 58), 58);
    EXPECT(Keybar::keyAt(0, 58) == Key::Menu);
    EXPECT(Keybar::keyAt(5, 58) == Key::Menu);
    EXPECT(Keybar::keyAt(6, 58) == Key::Escape);
    EXPECT(Keybar::keyAt(57, 58) == Key::PageDown);
    EXPECT(!Keybar::keyAt(58, 58));
    EXPECT(!Keybar::keyAt(-1, 58));
    EXPECT(!Keybar::keyAt(3, 10)); // Too narrow for a key each.
}

TEST_CASE("The menu key sends nothing (the app opens its menu)") {
    Keybar bar;
    TerminalModes modes;
    EXPECT(bar.press(Key::Menu, modes).empty());
}

TEST_CASE("Keys send what the keyboard's keys send") {
    Keybar bar;
    TerminalModes modes;
    EXPECT_EQ(bar.press(Key::Escape, modes), std::string("\x1b"));
    EXPECT_EQ(bar.press(Key::Tab, modes), std::string("\t"));
    EXPECT_EQ(bar.press(Key::Up, modes), std::string("\x1b[A"));
    modes.applicationCursor = true;
    EXPECT_EQ(bar.press(Key::Up, modes), std::string("\x1bOA"));
    EXPECT_EQ(bar.press(Key::PageDown, modes), std::string("\x1b[6~"));
}

TEST_CASE("Ctrl latches for the next text and then lets go") {
    Keybar bar;
    TerminalModes modes;
    EXPECT(bar.press(Key::Ctrl, modes).empty());
    EXPECT(bar.latched(Key::Ctrl));
    EXPECT_EQ(bar.text("c"), std::string("\x03"));
    EXPECT(!bar.latched(Key::Ctrl));
    EXPECT_EQ(bar.text("c"), std::string("c"));
}

TEST_CASE("A second tap lets a modifier go") {
    Keybar bar;
    TerminalModes modes;
    bar.press(Key::Alt, modes);
    bar.press(Key::Alt, modes);
    EXPECT(!bar.latched(Key::Alt));
    EXPECT_EQ(bar.text("x"), std::string("x"));
}

TEST_CASE("Alt puts Escape before text, and both modifiers reach a bar key") {
    Keybar bar;
    TerminalModes modes;
    bar.press(Key::Alt, modes);
    EXPECT_EQ(bar.text("x"), std::string("\x1bx"));
    bar.press(Key::Ctrl, modes);
    EXPECT_EQ(bar.press(Key::Right, modes), std::string("\x1b[1;5C"));
    EXPECT(!bar.latched(Key::Ctrl));
}

TEST_CASE("Ctrl with text that has no control code sends the text") {
    Keybar bar;
    TerminalModes modes;
    bar.press(Key::Ctrl, modes);
    EXPECT_EQ(bar.text("å"), std::string("å"));
    EXPECT(!bar.latched(Key::Ctrl));
}

TEST_CASE("The drawing puts the labels in the middle row, latched keys reversed") {
    Keybar bar;
    TerminalModes modes;
    bar.press(Key::Ctrl, modes);
    TerminalModel model(55, Keybar::rows, 0);
    VtParser parser(model);
    parser.feed(bar.drawing(55));
    EXPECT_EQ(rowText(model, 0), std::string(55, ' '));
    EXPECT_EQ(rowText(model, 1),
              std::string("  *   Esc Ctrl  Alt  Tab   *    *    *    *  PgUp PgDn "));
    EXPECT_EQ(rowText(model, 2), std::string(55, ' '));
    EXPECT(!model.cursor().visible);
    EXPECT(inverse(model, 10, 0));
    EXPECT(inverse(model, 12, 1));
    EXPECT(!inverse(model, 9, 1));
    EXPECT(!inverse(model, 15, 2));
}

TEST_SUIT_END
