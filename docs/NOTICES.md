# matterm's own messages over a terminal

matterm says things about a terminal: it lost its connection, it is reconnecting, another
window took it, the server keeps no terminals, a name was given. Such text is **never written
into a terminal whose program may go on**. Written into it, it moved the program's cursor and
scrolled its screen; after a reconnect the program's output continued from where it stopped,
on a screen that was no longer what the program believed (a stalled Claude Code session came
back garbled). On the phone, losing the connection also left the alternate screen and turned
the mouse modes off.

Instead (`src/frontend/notice.h`):

- `Notices` keeps the shown note and a log of the last 100. A passing note is shown for six
  seconds; a lasting one (disconnected, taken over, "Connecting again ...") until the terminal
  is live again.
- `NoticeOverlay` draws the shown note over a frame's top right, one to three rows, in reverse
  video and bold (contrast, not colour). It replaces the frame's rows with copies; the model
  is not touched.
- `TerminalView::note()` and the view's own state changes go to its `Notices`. Only when the
  program has ended (`State::Exited`) is the line written into the terminal, where it stays in
  the history. `TerminalView::writeLine()` writes into the terminal on purpose, for one that has
  just started (a restored session's "was running: make"), whose shell draws after it.

Where it is drawn:

- **Desktop** (`app/ptyfrontend.cpp`): each pane's note over the pane; the window's own
  messages (`notify`: refusals, names, errors) over the focused pane, besides the title and
  stderr. The palette's **Messages...** lists them, newest first; choosing one copies them all.
- **Browser** (`web/main.cpp`): each pane's note over the pane.
- **Phone** (`app/mobile/main.cpp`, `TerminalWindowHost::notice()`): while a terminal is shown,
  or will be shown again after a reconnect, status lines go over it; while only the connection
  is shown they are printed as before. The side menu's Messages keeps them all.

Tests: `test/notice_test.cpp` (the model and cursor are unchanged by a note and by a lost
connection, a reattach takes a lasting note away, an ended program still gets its line, the
overlay's place and reverse video, wrapping), `test/terminalview_test.cpp`, and the desktop's
layout smoke test (a note leaves a live daemon terminal alone; Messages... opens).
