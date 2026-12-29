#include "mls-unit-test/unittest.h"
#include "mouseroute.h"
#include "terminalmodel.h"
#include "vtparser.h"

#include <string>

using namespace frontend;
using Button = InputEncoder::MouseEvent::Button;

TEST_SUIT_BEGIN(MouseRoute)

TEST_CASE(
    "The program takes the mouse only when it asked and nothing overrides it") {
    TerminalModel model(10, 2);
    VtParser parser(model);
    EXPECT(!programTakesMouse(parser.modes(), false, false, false));
    for (const char *mode : {"9", "1000", "1002", "1003"}) {
        parser.feed(std::string("\x1b[?") + mode + "h");
        EXPECT(programTakesMouse(parser.modes(), false, false, false));
        // Shift (local selection), copy mode, a view scrolled back.
        EXPECT(!programTakesMouse(parser.modes(), true, false, false));
        EXPECT(!programTakesMouse(parser.modes(), false, true, false));
        EXPECT(!programTakesMouse(parser.modes(), false, false, true));
        parser.feed(std::string("\x1b[?") + mode + "l");
        EXPECT(!programTakesMouse(parser.modes(), false, false, false));
    }
}

TEST_CASE(
    "Each press the program got gets its release, drag names a held button") {
    MouseCapture capture;
    EXPECT(!capture.captured());
    EXPECT(capture.held() == Button::None);
    EXPECT(!capture.release(Button::Left)); // Never pressed for the program.

    capture.press(Button::Left);
    capture.press(Button::Right);
    EXPECT(capture.captured());
    EXPECT(capture.held() == Button::Left);
    // Right is let go first: Left is still down and still captured.
    EXPECT(capture.release(Button::Right));
    EXPECT(capture.captured());
    EXPECT(capture.held() == Button::Left);
    EXPECT(!capture.release(Button::Right)); // Only once.
    EXPECT(capture.release(Button::Left));
    EXPECT(!capture.captured());

    capture.press(Button::Middle);
    EXPECT(capture.held() == Button::Middle);
    capture.press(Button::WheelUp); // Not a held button.
    capture.reset();
    EXPECT(!capture.captured());
    EXPECT(!capture.release(Button::Middle));
}

TEST_CASE("Drag auto-scroll goes towards the pointer, faster further out") {
    const double height = 10 * 16;
    EXPECT_EQ(dragScrollRows(0, height, 16), 0);
    EXPECT_EQ(dragScrollRows(height - 1, height, 16), 0);
    // Just above: into the history; further out: faster.
    EXPECT_EQ(dragScrollRows(-1, height, 16), 1);
    EXPECT_EQ(dragScrollRows(-16 * 2, height, 16), 3);
    // Just below: towards the newest rows.
    EXPECT_EQ(dragScrollRows(height, height, 16), -1);
    EXPECT_EQ(dragScrollRows(height + 40, height, 16), -3);
    EXPECT_EQ(dragScrollRows(-100000, height, 16), kDragScrollMaxRows);
    EXPECT_EQ(dragScrollRows(height + 100000, height, 16), -kDragScrollMaxRows);
    EXPECT_EQ(dragScrollRows(-5, height, 0), 0); // No geometry yet.
    EXPECT_EQ(dragScrollRows(-5, 0, 16), 0);
}

TEST_CASE("The pane menu offers Copy only with a selection, Paste always") {
    auto without = paneMenu(false, 10, 20);
    EXPECT(without->anchor() && without->anchor()->x == 10 &&
           without->anchor()->y == 20);
    const auto size = without->wanted(80, 24);
    without->resize(size.columns, size.rows);
    EXPECT(without->click(2, 1).action.empty()); // Copy is disabled.
    EXPECT(without->click(2, 2).action == menuaction::paste);
    auto with = paneMenu(true, 0, 0);
    with->resize(size.columns, size.rows);
    EXPECT(with->click(2, 1).action == menuaction::copy);
}

TEST_SUIT_END
