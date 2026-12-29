# matterm Implementation Checklist

This is the working plan. Check items only after implementation and tests.
The renderer, terminal model, and protocol/OS adapters remain separately usable.

## Pending audit follow-ups

- [x] Prevent file-upload collisions and unintended truncation: [implementation brief](docs/tasks/file-upload-isolation.md).
- [ ] Parked design question (owner decision pending, not an implementation task): [explicit sockets versus automatic daemon consolidation](docs/tasks/explicit-daemon-socket.md).

## 1. Boundaries and Existing Foundation

- [x] Direct cell drawing, bounded block-backed history, and borrowed row views.
- [x] SDL atlas rendering, cursor overlay, scrollbar, and fractional scrolling.
- [x] CPU terminal model with cursor, colors, erasure, wrapping, primary/alternate screens.
- [x] Keep matterm-render-demo and matterm-lib-demo as separate permanent clients (the name `matterm-demo` is reserved for the showcase, see docs/tasks/fakeos-demo.md).
- [x] Group common cells/storage/view state under src/core/.
- [x] Group graphical backends under src/render/.
- [x] Keep screen behavior under src/terminal/ and stream parsing under src/terminal/vt/.
- [x] Keep the UTF-8 decoder independent of the model and renderer.

## 2. First VT Stream Parser (Current Implementation Slice)

- [x] Incremental feed(bytes), preserving partial UTF-8 and escape sequences.
- [x] Explicit ground, escape, CSI, string, and discard states; no regex/line parsing.
- [x] Bounded parameters and control-string storage, with safe recovery.
- [x] CR/LF/BS/tab and ordinary Unicode text through the existing model.
- [x] CSI cursor positioning/movement and line/display erasure.
- [x] SGR reset, 16-color, indexed 256-color, and RGB foreground/background.
- [x] Cursor visibility and saved cursor handling.
- [x] Narrow, documented alternate-screen mode support, without claiming full DEC compatibility.
- [x] Bounded OSC title events; ignore clipboard and unsupported control strings safely.
- [x] Explicit reply channel for supported status queries, without a PTY dependency.
- [x] Tests comparing whole input with every split point and byte-at-a-time input.
- [x] Tests for malformed, unknown, oversized, cancelled, and truncated sequences.
- [x] Start a separate matterm application for VT/file input; keep both existing demos unchanged.
- [x] Document the exact supported subset and unsupported behavior in docs/VT.md.

## 3. Broader Terminal Semantics

- [x] Scrolling regions, insert/delete/erase characters and lines, reverse index.
- [x] Autowrap/origin/insert modes, inverse/conceal, DEC line graphics, RIS, and conservative primary DA.
- [x] Bold/italic atlas variants, underline/strike/faint/blink, configurable tab stops, and cursor shape/blink controls.
- [ ] Remaining attributes and broader conformance testing.
- [ ] Distinct DEC private mode semantics (47/1047/1048/1049), beyond the initial subset.
- [ ] Application keypad modes (application cursor and bracketed paste are implemented).
- [x] Local mouse drag selection and UTF-8 clipboard copy across scrollback, joining soft wraps.
- [x] Application mouse input: press/release including right-click, wheel, drag/motion, modifier override for local selection, and SGR reporting. DECSET 9/1000/1002/1003 tracking and 1005/1006/1015 encodings (`InputEncoder::mouse`, tests in `test/inputencoder_test.cpp`); the native app reports all three buttons with modifiers, the wheel and held/any motion in pane-relative cells, matches each release to its press when several buttons are held, and keeps the mouse local with Shift, in copy mode and while scrolled back (`src/frontend/mouseroute.h`, `test/mouseroute_test.cpp`). Not tried with real programs on a display.
- [x] Local right-click Copy/Paste menu and drag auto-scroll (word selection is implemented below). Native app only: a `ui::ContextMenu` layer at the pointer (Copy greyed out without a selection), and a selection held above or below its pane scrolls the scrollback; covered by `test/ui_test.cpp`, `test/workspaceview_test.cpp` and the tabs smoke test. The browser client (`web/`) is not changed. See `docs/SELECTION.md`.
- [x] Shared native/browser selection: Shift+click/drag preserves the anchor, Ctrl+Shift+A selects retained history plus screen, double/triple click selects words/logical lines, and dragging extends by whole units across soft wraps. CPU-only regression tests cover boundaries, scrollback, invalidation and the explicit 1 MiB copy limit; browser visual verification remains pending without Emscripten. See `docs/SELECTION.md`.
- [x] Bug: rows duplicated when the window is resized while a full-screen TUI such as Claude Code is running. Cause: a height shrink always pushed the top rows into the scrollback, even when the rows below the cursor were blank, so the program's redraw after SIGWINCH (cursor up, erase, reprint) printed its frame a second time. `TerminalModel::resize` now drops blank rows below the cursor first (xterm/VTE behavior); regression tests in `test/terminaloperations_test.cpp`. Remaining, not part of this fix: no reflow on width change, and a real recorded session has not been compared. Height growth now reveals saved primary rows (see the resize follow-up below).
- [x] fast-json (our own library, `lib/fast-json`) bugs found by the server config loader: the tokenizer hanging on negative numbers, truncated files and missing commas being accepted, `1.5` read as `1`. Fixed in the library with regression tests (plus valid arrays throwing `vector::_M_range_check` and non-inline specializations); the loader's workaround is removed. A trailing comma before `]` or `}` stays accepted, by decision.
- [x] Inconsistent blank cells (fixed: screens start with default-color cells): cells never written have an RGB-black background, while cells cleared through the parser use the default color. `blankRow` in `TerminalModel::resized` accepts both; unify them so themes and palette changes treat blank cells the same.
- [x] Owner requirement: narrowing the width must not lose information. Done 2026-11-22: the history and the primary screen above the cursor's line are reflowed (lazily for old rows); the cursor's own line is clipped on purpose so that a shell's prompt redraw leaves no copy (`setLiveReflow`), and the alternate screen is clipped (its programs redraw). See "Implemented" in [Scrolling and Reflow](docs/SCROLLING_AND_REFLOW.md).
- [x] Resize follow-ups from the duplication fix: width changes reflow now (above). If duplicated rows persist under Claude Code after narrowing, take a raw PTY recording during a resize (docs/PTY.md) before changing anything. Reflow design/risks: [Scrolling and Reflow](docs/SCROLLING_AND_REFLOW.md).
  - [x] Height growth pulls saved primary rows down before appending blanks, preserves the cursor/content and anchors a historical viewport; alternate growth remains blank-only. Exact shrink/grow and bounded-history tests cover both screens.
- [x] Smooth cursor animation (optional, `--smooth-cursor` / `?smooth[=ms]`; `CursorGlide` in src/core): glide the cursor between positions instead of jumping (render-side interpolation only; the model keeps exact cell positions; must be optional and cheap when idle).
- [ ] Typewriter output animation: optionally reveal newly arrived text one character at a time, only under defined conditions (for example small bursts or an explicit mode, never during bulk output). The delay schedule lives in its own buffer, separate from `TerminalModel`, so the model always holds the true state and the renderer decides what is revealed yet.
- [x] Ctrl+left click opens detected HTTP(S) links, with wrapped-row CPU detection/security tests, a 2048-byte cap, trimmed prose punctuation and a presentation-only hover underline/title. Native uses `SDL_OpenURL`, browser uses `window.open` with `noopener,noreferrer`; application mouse reporting takes precedence unless Shift is also held. No shell or OSC 8 support. Conservative ASCII URI policy and verification limits: `docs/LINKS.md` (browser/real-opener checks pending without Emscripten).
- [ ] Design and prototype a borderless SDL window with a custom title bar. Budget substantial GUI design and polish before rollout; keep native decorations as a fallback.
- [ ] Reproduce prompt and Pi panel color reports; see [Interaction and Compatibility](docs/INTERACTION_AND_COMPATIBILITY.md).
- [ ] Golden transcripts from real programs, fuzz/property tests, and compatibility fixtures.
  - [x] Bounded seeded codec/session, VT chunking/model-invariant, and server auth/config property tests in the normal suite; reject malformed JSON string encodings found by them. Recorded golden transcripts, coverage-guided fuzzing and broader compatibility fixtures remain open.
- [x] Use optional Fontconfig system font fallback on Linux for missing glyphs, including Braille.
- [x] Verify the Fontconfig-enabled build and Braille fallback with installed system fonts.
- [x] Reproduce and fix an SDL_ttf `Text has zero width` exit: U+00AD soft hyphen has nonempty glyph metrics but zero rendered text width with DejaVu/SDL_ttf 2.20.1. The atlas now measures the selected font/style before rasterizing and caches zero-width text as an empty glyph, preserving advance and other error propagation. Regression tests cover styles, caching and atlas failures. The exact trigger of the original session is unconfirmed; see `docs/tasks/zero-width-glyph.md`.
- [ ] Wide cells, combining clusters, shaping, and system font fallback on other platforms. Parked by the owner (2026-11-28): the analysis, levels and the tests to write first are in [docs/tasks/wide-characters.md](docs/tasks/wide-characters.md) (the model gives every code point one cell; Japanese text and combining marks misplace the cursor).

## 4. POSIX PTY Adapter (Implemented on Linux)

- [x] src/platform/posix/: isolated PtyProcess with start/read/write/resize/pollExit.
- [x] forkpty session, controlling-terminal, stdio setup, and pre-exec error reporting.
- [x] Nonblocking master I/O, partial writes, EAGAIN/EINTR, EOF/Linux EIO handling.
- [x] Bounded session read/write work and queued outgoing bytes.
- [x] Initial winsize and TIOCSWINSZ on cell-size changes; tty SIGWINCH delivery tested.
- [x] Child exit/reaping, descriptor cleanup, and explicit shutdown policy.
- [x] Preserve termios/foreground process-group semantics; Ctrl+C delivery tested.
- [x] Controlled-child tests plus an interactive bash command/exit test.

## 5. Terminal Application

- [x] Separate matterm executable using the same model/parser libraries (VT frontend only so far).
- [x] PtySession joins PTY output -> parser -> model -> renderer.
- [x] Keyboard/text/paste -> input encoder -> PTY; parser replies share the queued output path.
- [ ] Capability-appropriate TERM/terminfo; do not advertise xterm-256color prematurely.
- [x] Controlled tty/job-control/resize/exit tests, interactive bash command test, and end-to-end PTY rendering smoke.
- [x] Close the application window when its PTY session finishes.
- [x] Add display-independent `--help`/`-h`, document `--smooth-cursor` versus smooth history navigation, and reject silently ineffective cursor-animation options in non-PTY modes (handoff: `ONGOING.md`).
- [x] Opt-in raw PTY output recording for reproducible rendering diagnostics.
- [x] Optional integration fixtures for a real Python curses screen (DEC borders/input) and top.
- [ ] Broader full-screen/editor transcripts and interactive compatibility testing.
- [x] Keep dangerous OSC actions disabled; any future opt-in requires a security policy.

## Future Direction: Session Multiplexing (Do Not Implement Yet)

- [ ] Decouple terminal session ownership (PTY, model, and scrollback) from SDL windows and views so a live session can be moved without restarting its process.
- [ ] Support multiple independent terminal sessions in one window. Prototype tabs first; evaluate split panes and focus/keyboard navigation separately.
- [ ] Move a session to an existing or new window, preserving its process, screen, and scrollback. Define which view owns input and PTY sizing during a move.
- [ ] Decide what closing the last view means before implementing detach/reattach or persistence across application restarts. Start with moves between windows in one matterm process, not a full tmux replacement.

## Reported Scrolling Issues and Palette Design

- [ ] Reproduce and eliminate the reported blank area above the first row in
  both primary and alternate mode; check initial padding, viewport bounds, and
  fractional clipping separately rather than introducing intentional overscroll.
  CPU first-row/fractional-coverage probes pass in both modes; the reported gap
  is not reproduced and still needs a recording/geometry/screenshot (see
  [Scrolling and Reflow](docs/SCROLLING_AND_REFLOW.md)).
- [x] Empty terminal content must not allow scrolling. Distinguish allocated blank
  screen rows from retained scrollable history; test fresh, cleared, resized,
  alternate, and post-reset states. Do not discard intentional blank output lines.
  Scrollbars hide with no history; ED2 keeps saved lines and ED3 explicitly
  discards them without clearing the live screen.
- [x] Retain alternate-mode wheel input as application mouse reports when enabled,
  otherwise Up/Down keys, never primary history. CPU-model scroll calls remain
  no-ops on alternate; no input-handler change. Policy and limitations:
  [Scrolling and Reflow](docs/SCROLLING_AND_REFLOW.md).
- [x] Retain default/indexed/RGB color identity in terminal cells and resolve via caller-owned Palette during rendering.
- [ ] Define palette ownership, 16/256-color lookup, default foreground/background,
  theme changes affecting existing cells, inverse/faint rendering, and future OSC
  palette commands. Keep cell layout compact and the API backend-independent.
- [ ] Add palette and scroll-boundary regression tests before changing behavior.

Palette representation/rendering is implemented. Scroll fixes and persistent settings are still pending.

## Future Direction: Output to an Existing Terminal (Do Not Implement Yet)

The direct matrix/drawing API should eventually also support the reverse direction:
render a cell frame as ANSI/VT commands into an existing terminal, as a potential
ncurses alternative. This is a separate output backend/encoder, not the input parser.

- [ ] Design a terminal-output backend accepting the same cell/frame description.
- [ ] Capability-aware colors, cursor control, frame diffing, resize, and alternate-screen lifecycle.
- [ ] Explicit ownership/restoration of the host terminal's modes and input handling.
- [ ] Reuse common cell/style semantics where useful; do not force SDL or a PTY on this client.

Record this direction now, but defer implementation and API commitments until the
input/emulation path is established. Shared-memory/IPC adapters are also future work.

## Future Direction: Emscripten and Browser Clients (Do Not Implement Yet)

All application entry points should eventually support a callback-driven update
loop rather than relying on a blocking native while loop and stack-owned session.

- [ ] Separate initialization, input/update, rendering, and shutdown from main().
- [ ] Give session state an explicit lifetime across browser frame callbacks.
- [ ] Schedule redraws when cells, cursor, viewport, size, or atlas resources change.
- [ ] Request animation frames while scrolling; use timers for cursor blink.
- [ ] Avoid continuously redrawing idle frames; a sleeping native VSync loop is
  not the browser architecture. Pause/resume and cleanup must be explicit.
- [ ] Keep native PTY/ioctl code isolated from portable model/parser/renderer code.
- [ ] Validate SDL/font assets and chosen rendering APIs under Emscripten; do not
  claim the current programs already compile or run in a browser.

Two browser use cases should reuse the same libraries:

- [ ] Remote terminal (design: [Web Terminal](docs/WEB_TERMINAL.md)): a server owns a PTY/process, while a browser owns the parser,
  model, and renderer. Define binary terminal-data, resize, input, status/exit,
  and reconnection messages behind a transport interface (for example WebSocket).
- [ ] Plan authentication, authorization, TLS, origin checks, process isolation,
  backpressure, message bounds, and session cleanup before exposing remote shells.
- [ ] Local simulation: generate scripted/timed VT output entirely in the browser,
  without a server or shell, for company presentations, advertisements, and effects.
- [ ] Preserve direct-cell and terminal-model demos as examples for those clients.

Native PTY, remote transport, and simulated streams are alternative adapters;
none should become a dependency of direct cell rendering. These are recorded
future goals, not implementation in the current parser slice.

## Configuration, Measurements, and Independent Work

- [x] Document independent-repo task/handoff rules and candidate parallel tasks in docs/PARALLEL_WORK.md.
- [x] Inspect the local matperf API and document usage/caveats in its repository.
- [x] Record XDG text configuration, benchmark completion semantics, and deferred pipeline design in docs/SETTINGS_AND_PERFORMANCE.md.
- [x] Implement approved 12-byte color-reference layout and dark palette before parallel color consumers (docs/COLORS.md).
- [x] Allow a startup font-size override in the terminal application (`--font-size PIXELS`, default 18).
- [x] Typed JSON settings with validation and atomic saving; saves rewrite all known effective/default values in stable definition order, preserving unknown members afterwards.
- [x] Two-column settings TUI using the shared tty layer and palette search: `matterm --settings`, `matmux --settings`, and a new local palette tab even with a remote daemon. Immediate atomic saves, unfinished-edit cancellation and external-change conflict protection; PTY/native dummy tests cover the entry points.
- [x] Add shared deterministic workloads and first internal parser/model Release measurements (docs/BENCHMARKS.md).
- [x] Add POSIX stdout benchmark with separate write/DSR timings, bounded reply handling, and termios restoration tests.
- [ ] Collect comparable external samples in matterm and other emulators on a real display before optimizing.
- [ ] Review matperf concurrency before enabling optional coarse tracing.
- [x] Opt-in shared bounded performance statistics/writer and daemon pump, PTY, wire-frame, sampled window-pressure and CPU logging (`--perf-log` / `MATTERM_PERF_LOG`); existing Ping/Pong retained. Client instrumentation is separate; LAN/native neovim diagnosis still requires real measurements. See docs/CPU.md.
- [ ] Trial one isolated parallel task after agreeing on a base commit/API.

## Bundled Font

- [x] Pin unmodified JetBrains Mono Regular v2.304 and OFL 1.1 license by revision/hash.
- [x] Configure-time verified download, reusable cache, and explicit offline/opt-out options.
- [x] Relocatable assets/fonts next to all three executables, including installed license.
- [x] Optional font CLI override and default-font smoke tests from a different directory.
- [ ] Browser preloading and platform/distribution-specific packaging if needed.

## References

- Xterm control sequence reference: https://invisible-island.net/xterm/ctlseqs/ctlseqs.html
- Linux tty ioctls: https://man7.org/linux/man-pages/man4/tty_ioctl.4.html

These describe much more functionality than matterm currently implements.

## Later (owner's notes)

- [ ] Several terminals in one window (tabs/splits) is wanted. The plan is in
  docs/MULTI_TERMINAL.md (open questions at its end). It needs a design
  first: protocol channels per terminal vs. one connection per terminal, server
  session ownership, focus and input routing, resize per pane, what closing the
  last pane means. Plan this before building a settings UI.
- [ ] A settings UI (font size, palette, smooth cursor, ...) after the multi-terminal
  work, so settings can be per window or per terminal.
- [ ] Try running `matterm-server` in Termux on Android (Linux userland with PTYs;
  needs Boost and libsodium packages). The browser then connects to
  `http://localhost:8080` on the phone. Untested.
- [x] `trusted_proxy`: explicit peer trust and right-counted X-Forwarded-For
  hops, IPv6 /64 source keys and forwarded-client budget classification. The
  shared-lockout regression is enabled; spoofing/malformed/config tests pass.
  nginx/container runtime isolation still needs deployment verification (see
  docs/SECURITY_REVIEW.md and docs/SERVER_CONFIG.md).
- [ ] Kitty keyboard protocol (owner, 2026-11-30: later, if needed). Ctrl+Backspace sends ^H since
  2026-11-30 so that programs tell it from Ctrl+W, but ^H is also Ctrl+H: only a keyboard protocol
  separates all keys. At least flag 1 ("disambiguate", `CSI > 1 u` / `CSI < u`, query `CSI ? u`
  answered `CSI ? flags u`), a flag stack per screen (main/alternate), reset when the program
  ends or the screen is reset; keys then as `CSI code;mods u` (Ctrl+Backspace `CSI 127;5u`, Ctrl+W
  `CSI 119;5u`, Ctrl+H `CSI 104;5u`). Or xterm's modifyOtherKeys level 2 (`CSI > 4;2 m`,
  `CSI 27;mods;code ~`). Spec: https://sw.kovidgoyal.net/kitty/keyboard-protocol/
- [ ] Inline images in the terminal (Sixel, iTerm2 `OSC 1337 File=`, and the Kitty
  graphics protocol are the existing choices). Needs image cells in the model, a
  memory/size policy and a security decision (decoding untrusted images,
  scrollback cost); decide which protocol(s) first.
- [x] The demo (`matterm-demo`, docs/DEMO.md): the pretend Mattrix OS 6.0 Professional Edition (src/fakeos) with intro, shell, about fifty commands, programs found on disk (fire, plasma, crumble, less, top), easter eggs including a click egg and the Matrix sequence, paced output, a cursor that glides, a native window, `--tty` for a plain terminal, and a static web page that can be embedded in an iframe (`?embed`, `embed.js`). Remaining: browser end-to-end runs (`web/tools/e2e-demo.js`) are written but need a browser; apps beyond the demo (see below).
- [x] An editor in the browser window (docs/EDITOR.md): medit (its embed API) over a pane, built in with `MATTERM_MEDIT_DIR`. The demo's `edit FILE` covers the terminal until Ctrl+Q; the page's `matterm.openEditor(path, text, options)` makes a pane of its own (right, below or a new tab) with text/onChange/onSave/onClose/focus/close. Keys stay with the focused editor, clicks move the focus, the layout prefix works from inside it, it follows pane resizes. medit is a submodule (lib/medit) built in by default (`MATTERM_MEDIT=OFF` leaves it out); beside the terminal the framed window grows and splits in the middle, on a phone the editor gets its own tab. Remaining: a phone's touch keyboard in medit, a real server session with the layout keys.
- [x] The page's API for the demo (docs/PAGE_API.md), what the matsprak playground and the browser C++ compiler need: commands the page runs (`window.mattermHost`: arguments, directory and size, output, exit code, line input with Ctrl-D, Ctrl-C, resize; the rest of the command line runs after it), shared files (`matterm.writeFile/readFile/removeFile`, seed files, `reset`), `matterm.typeLine`, `matterm.size`, and Ctrl+click on `path:LINE:COLUMN` to the page's `openLocation` or matterm's editor. Each run belongs to its terminal. Remaining: key-by-key input without echo for full-screen programs; redirecting a host command's output.
- [ ] Web demo as a platform: static apps written against a small program interface,
  optional relay for chat/multi-user later (see docs/tasks/fakeos-demo.md).
  The fakeos demo became the new `matterm-demo`; the old demos are now `matterm-render-demo` and `matterm-lib-demo`.
- [ ] Animated text reveal: demo pacing first, then an opt-in renderer effect for the regular terminal. See docs/tasks/text-reveal-animation.md.
- [x] Mattrix OS as a separate terminal program (`mattrix`, see docs/FAKEOS.md; original note:): a standalone binary (e.g. `mattrix`) running the fakeos core in a regular terminal, building on `matterm-demo --tty`. Name it "Mattrix OS" in its own text so it is not confused with matterm (the emulator); web and native-window demos can say "powered by matterm". Renderer-only effects (smooth cursor, fades) need simpler tty fallbacks (256-colour steps). Distribution (install target, static binary) undecided.
- [ ] Session ideas after the tmux comparison (checkpoints, scrollback spill to disk, shell-integration marks): docs/MULTI_TERMINAL.md section 12. Not scheduled.
- [ ] Checkpoint on detach (owner, 2026-11-23: saved for later; he tries the replay changes first, which
  replay a full 4 MiB ring in ~0.2 s locally, docs/CPU.md "Replay"). Alternatives from agent2: (A) the
  daemon keeps a live VT model per session and serializes it on demand (exact, but always-on parse
  cost, 1-12 MB per session, an emulator in the daemon); (B) a checkpoint only at detach: the ring
  tail goes through a transient model, the serialized screen (+ up to ~1000 scrollback rows) is
  stored in memory with its ring offset, reattach applies it and replays from there (20-200 KB per
  session, nothing on disk, no steady cost; scrollback before the checkpoint is lost unless
  included); (C) do nothing. Agent2 recommends (B) only if slow links (ssh, 4 MiB at 1 MB/s = 4 s)
  matter, otherwise (C). Decide after real use over `--daemon-host`.
- [ ] Later, owner thinks about it (2026-11-23): the browser client as an installable web app (PWA:
  an icon on the phone's home screen, full screen, no address bar; little code, still needs a
  reachable server) and/or a thin Android app. For now the phone uses Termux with `matmux` over ssh.
  2026-12-24: the plan for an Android app with ssh and reconnect after sleep is docs/ANDROID_PLAN.md.
- [ ] Replay: measure, batch and checkpoint (owner's notes, 2026-11-23; docs/tasks/replay-performance.md).
  After a reattach the daemon's replay arrives in one large batch and the pane visibly scrolls
  through it while it is processed. Ideas: (1) measure start-up and reattach time (restoring a
  session with many panes, a long replay; `MATTERM_LOOP_STATS=1`, docs/CPU.md); (2) pause drawing
  while a large batch is applied and draw once when it is done; batch the work when many panes
  are restored at once; (3) a checkpoint when a terminal is detached (docs/MULTI_TERMINAL.md section 12,
  idea 1) so a reattach does not replay the whole ring. Relates to `matmux`, where each drawn
  frame also costs terminal output. Measure first; the owner decides the checkpoint design.
- [ ] Faster stdout for the C++ code that prints (owner's note, 2026-11-23; not measured): where the
  program writes through `std::cout`, try `std::ios::sync_with_stdio(false)` (no syncing with C
  stdio) and see whether output gets faster. Only worth it where `std::cout` is used on a hot path;
  the terminal drawing layer writes with `write(2)` (`ttyterm::writeAll`) and is not affected.
- [ ] Start a web server from the command palette (owner's wish, 2026-11-22; not designed; postponed 2026-11-23 in favour of `--attach-tty`, docs/tasks/attach-tty.md, which reaches the phone without a server or port; owner leaned to the server being started where the daemon runs, loopback only, ssh forward). The
  palette gets an action that starts `matterm-server` for the running window. When the window
  works over ssh (`--daemon-host`), a second action also opens a port on the computer you are
  sitting at (forwarded to the remote machine), so a browser here reaches the terminals there.
  It must also be possible to connect directly to the computer that runs the daemon (without the
  forward). Open questions for the owner before building: which process runs the server (the
  window, the daemon, a separate `matterm-server`) and who stops it; password and Origin handling
  for a server started this way; bind address (loopback only vs LAN); which sessions are visible
  (only shared ones, as with `--expose-local-sessions`); how the ssh forward is reused or
  extended (`src/frontend/sshtunnel.h`); direct connection and TLS. Constraints already decided:
  sharing is remote code execution, so private by default, explicit action, ssh forward or LAN
  only; the repository is public, so no deployment instructions or secrets in it.
- [ ] Borderless window: shadow and rounded corners are dropped for now (owner, 2026-11-22). On GNOME
  Wayland with SDL 2.30 the owner's `.tmp/alphatest` (surface, software renderer, accelerated renderer
  with GL alpha 8, with `wl_surface.set_opaque_region(NULL)` and a bare OpenGL window with an alpha config) never showed transparency; SDL 3 was
  ruled out as too much work (renderer, audio, SDL_ttf, the Emscripten build). The own frame is now the default (`--system-frame` for the system one); the csd experiment contract was deleted. The system frame (libdecor with a plugin) gives shadow and rounded corners. To check later
  with the owner: a larger drag area on the strip for moving the window.
