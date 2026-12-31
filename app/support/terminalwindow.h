#pragma once

// One terminal in a window: the model, the parser, the renderer, keys, mouse, selection and, with
// touchUi, the phone's interface (the row of extra keys, finger scroll, long press to select,
// pinch to zoom). What runs in it is a TerminalWindowHost: the demo's pretend system, or the
// Android app's computers and ssh connections. Needs SDL and SDL_ttf; runs on the GUI thread.

#include "terminallink.h"

#include <optional>
#include <string>
#include <string_view>

class TerminalModel;

struct TerminalWindowConfig {
    std::string title = "matterm";
    std::string font;
    int fontSize = 18; // Pixels; with touchUi, density-independent pixels (160 per inch).
    bool touchUi = false;
    bool smoothCursor = true;
    bool hidden = false; // A smoke test: no window shown.
    int width = 960, height = 640; // The window's first size (a phone's is the screen's).
};

// What the host can do with the window's terminal.
class TerminalScreen {
public:
    virtual ~TerminalScreen() = default;
    // Bytes as if the program had written them (messages of the host's own).
    virtual void print(std::string_view bytes) = 0;
    virtual int columns() const = 0;
    virtual int rows() const = 0;
    virtual const TerminalModel &model() const = 0;
    // Draws a frame now (smoke tests).
    virtual void draw() = 0;
    // Gives a new link from the host the terminal's size and the events, as the event loop does
    // after every tick (smoke tests that tick themselves).
    virtual void sync() = 0;
    // Pastes the clipboard as if typed (bracketed when the program asked for it), through
    // TerminalWindowHost::input first.
    virtual void paste() = 0;
    // Forgets everything shown: screen, history, modes and colours (another terminal comes).
    virtual void reset() = 0;
    // A bigger (positive) or smaller font, in steps as a pinch makes them.
    virtual void zoom(int steps) = 0;
    // A short note over the terminal for a moment ("Copied").
    virtual void note(const std::string &text) = 0;
    // Selects all the text (screen and history), with the handles and Copy, as the selection's All.
    virtual void selectAll() {}
    // Copies all the text to the clipboard, saying whether it worked.
    virtual void copyAll() {}
    // Scrolls to the oldest line (-1) or back to the newest output (+1).
    virtual void scrollTo(int end) { (void)end; }
    // A record of touch scrolling for a bug report (src/frontend/scrollrecord.h): started afresh
    // or stopped; copied to the clipboard as JSON.
    virtual void recordScroll(bool on) { (void)on; }
    virtual bool recordingScroll() const { return false; }
    virtual void copyScrollRecord() {}
};

class TerminalWindowHost {
public:
    virtual ~TerminalWindowHost() = default;
    // The window is open and its size known.
    virtual void start(TerminalScreen &screen) = 0;
    // Where the keys go now; may be another link after tick() (the window then gives it the
    // terminal's size and its events). Null: nowhere.
    virtual TerminalLink *link() = 0;
    // Every frame, before drawing. A link's events arrive from here; a host must not destroy the
    // link whose callback is running, so it switches links here, not in exited() or closed().
    virtual void tick() = 0;
    // Something moves: draw again at once instead of idling.
    virtual bool animating() const = 0;
    virtual bool running() const = 0;
    virtual int exitCode() const {
        return 0;
    }
    // The current link's program ended, or the link is gone.
    virtual void exited(int code) = 0;
    virtual void closed(std::string_view reason) = 0;
    // Whether the terminal's answers to queries (cursor position, colours) go to the program now.
    // Not while old output is replayed: its programs asked long ago, and an answer now would be
    // typed into whatever runs there ("2R10;rgb:..." on the screen).
    virtual bool answerQueries() const {
        return true;
    }
    // Keys before they reach the link (a question the host asks); true when taken.
    virtual bool input(std::string_view) {
        return false;
    }
    // The side menu: ≡ in the row of extra keys, a swipe from the left edge, or Ctrl+Shift+M.
    virtual void menu() {}
    // The palette: Cmd in the row of extra keys, or Ctrl+Shift+P. Drawn as the overlay too.
    virtual void palette() {}
    // What to draw over the left of the terminal while the menu is open (null: nothing; the last
    // model shown must stay valid while it covers itself up, a sixth of a second), and a
    // tap on it (its column and row) or beside it (-1, -1). Keys go to input() meanwhile.
    virtual const TerminalModel *overlay() const {
        return nullptr;
    }
    virtual void overlayTap(int /*column*/, int /*row*/) {}
    // matterm's own note about the terminal shown ("connecting again ..."): drawn over it for a
    // while, never into it, so the program's screen and cursor stay as it left them.
    virtual std::optional<std::string> notice() const {
        return std::nullopt;
    }
    // A phone's app went to the background, or came back.
    virtual void appState(bool /*foreground*/) {}
    // With TerminalWindowConfig::hidden: run instead of the event loop; the result is the exit
    // code. Nothing: the loop runs as usual.
    virtual std::optional<int> smoke(TerminalScreen &) {
        return std::nullopt;
    }
};

// Runs until the host stops running or the window is closed; returns host.exitCode(). Throws
// std::runtime_error when SDL, the window or the font fails.
int runTerminalWindow(const TerminalWindowConfig &config, TerminalWindowHost &host);
