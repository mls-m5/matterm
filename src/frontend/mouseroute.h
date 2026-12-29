#pragma once

// Who handles the mouse over a pane of the desktop window: the program in it
// (a report, InputEncoder::mouse) or matterm itself (selection, scrollback, the
// right-click menu). No SDL here, so the rules are tested on their own
// (test/mouseroute_test.cpp); app/ptyfrontend.cpp applies them.
#include "inputencoder.h"
#include "terminalmodes.h"
#include "ui/dialogs.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace frontend {

// The program gets the mouse when it asked for it (DECSET 9, 1000, 1002,
// 1003), unless Shift is held (the local override, as in xterm), the pane is
// in copy mode (the mouse is matterm's there), or the view is scrolled back
// (the rows shown are history the program does not see, so a report would name
// the wrong row).
inline bool programTakesMouse(const TerminalModes &modes,
                              bool shift,
                              bool copyMode,
                              bool scrolledBack) {
    return modes.mouseTracking != TerminalModes::MouseTracking::Off && !shift &&
           !copyMode && !scrolledBack;
}

// The buttons whose press the program was told about, so that each press gets
// its release and drag motion names a button that is still down (another one
// may have been released first).
class MouseCapture {
public:
    using Button = InputEncoder::MouseEvent::Button;

    // Only Left, Middle and Right are held; other buttons are ignored.
    void press(Button button) {
        held_ |= bit(button);
    }
    // True when the program got the press of this button: send the release.
    bool release(Button button) {
        const unsigned b = bit(button);
        const bool had = (held_ & b) != 0;
        held_ &= ~b;
        return had;
    }
    bool captured() const {
        return held_ != 0;
    }
    // The button that drag motion reports: the first held of Left, Middle,
    // Right; None when nothing is held (motion of DECSET 1003).
    Button held() const {
        if (held_ & bit(Button::Left)) {
            return Button::Left;
        }
        if (held_ & bit(Button::Middle)) {
            return Button::Middle;
        }
        if (held_ & bit(Button::Right)) {
            return Button::Right;
        }
        return Button::None;
    }
    void reset() {
        held_ = 0;
    }

private:
    static unsigned bit(Button button) {
        switch (button) {
        case Button::Left:
            return 1;
        case Button::Middle:
            return 2;
        case Button::Right:
            return 4;
        default:
            return 0;
        }
    }
    unsigned held_ = 0;
};

// Drag auto-scroll: a selection dragged above or below the text of a pane
// scrolls the scrollback by this many rows each kDragScrollIntervalMs.
// `y` is the pointer relative to the top of the text, `height` the text's
// height in pixels. Positive: towards the history (the pointer is above),
// negative: towards the newest rows (below), 0 inside. One row a step just
// outside, more the further out, at most kDragScrollMaxRows.
inline constexpr int kDragScrollIntervalMs = 50;
inline constexpr int kDragScrollMaxRows = 8;
inline int dragScrollRows(double y, double height, int cellHeight) {
    if (cellHeight <= 0 || height <= 0) {
        return 0;
    }
    const auto rows = [&](double outside) {
        return std::min(kDragScrollMaxRows, 1 + int(outside / cellHeight));
    };
    if (y < 0) {
        return rows(-y);
    }
    if (y >= height) {
        return -rows(y - height);
    }
    return 0;
}

// The right-click menu of a pane whose program does not take the mouse (or
// with Shift): Copy, only with a selection, and Paste. It opens with its corner
// at `x`, `y` (window pixels); the owner (app/ptyfrontend.cpp) runs the
// actions.
namespace menuaction {
inline constexpr const char *copy = "pane.menu.copy";
inline constexpr const char *paste = "pane.menu.paste";
} // namespace menuaction
inline std::unique_ptr<ui::ContextMenu> paneMenu(bool canCopy, int x, int y) {
    return std::make_unique<ui::ContextMenu>(
        std::vector<ui::ContextMenu::Item>{{"Copy", menuaction::copy, canCopy},
                                           {"Paste", menuaction::paste, true}},
        ui::Layer::Anchor{x, y});
}

} // namespace frontend
