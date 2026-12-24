# matterm: full overview

The complete guide that used to be the README: demos, the native terminal, building, tests, library use, the cell buffer and terminal model, rendering and performance, and the browser terminal. The short project README is [../README.md](../README.md).

A reusable cell-grid renderer, working toward a terminal emulator. The standalone
`matterm-render-demo` demonstrates the library and will remain available independently
of the future terminal application. `matterm-lib-demo` separately demonstrates
the CPU-only terminal model, including primary/alternate screens.
`TerminalMemory` supplies a borrowed row view through `RenderFrame` to
`SdlBackend`, which draws cell backgrounds and atlas glyphs in separate indexed
geometry batches. SDL2_ttf rasterizes glyphs on cache misses. On Linux, the
separate `matterm` program builds a terminal emulator on these libraries (see
[Native Terminal](#native-terminal-separate-matterm-program)).

Startup prints a matterm ASCII banner and opens a static welcome screen with
colored text and foreground/background gradients. Nothing streams automatically.
The demo retains up to 256 rows in reusable 16-row blocks. Controls:

- Mouse wheel or Up/Down scroll smoothly through history; Page Up/Down scroll by
  a page. Fractional wheel input is preserved for trackpads.
- Home jumps to the oldest retained page; End follows new output.
- S or Space starts/stops numbered output (one row every 100 ms).
- B appends a burst of 300 rows to exercise wraparound and eviction.
- R stops output and restores the welcome screen at the current window size.
- Tab cycles cursor shapes.
- A simple scrollbar on the right indicates the visible fraction and position;
  it is not clickable or draggable yet.
- The cursor blinks only at the live bottom. Reading history stays anchored as
  new rows arrive, until the viewed rows are evicted.
- Resize adjusts the visible row count and clips/fills stored row widths without
  reflow. Clipped text is not restored when widening again.
- Escape or closing the window exits. The title shows pause and scroll state.

## Mattrix OS (`mattrix`)

`mattrix` is the pretend operating system of `matterm-demo` as a program for the terminal it is started from: `./build/mattrix [--no-intro] [--no-reveal] [--cmd TEXT] [--seed N]`. It needs only the fakeos core and POSIX (no SDL, no renderer), is built by default (`-DMATTERM_BUILD_MATTRIX=OFF` skips it) and installed to `bin/` by `cmake --install`. It also runs in matterm (`matterm -- ./build/mattrix`), which gives it truecolor. It calls itself Mattrix OS, not matterm. See [FAKEOS.md](FAKEOS.md).

## Chat (`chatd`, `mattrix-chat`)

`chatd` is a chat server (Boost.Beast, one thread): one room, short plain-text messages, kept only in RAM, strict input checks in layers, moderation from its own console. `mattrix-chat` is the terminal client: `chatd --origin http://localhost:8080 --test-tcp 127.0.0.1:8098`, then `mattrix-chat --tcp 127.0.0.1:8098 --name ada`. The text and the room rules live in a pure library (`src/chat`, no I/O), tested with fuzz, and the same client runs inside Mattrix OS (the `chat` command appears only when a host gives it a server). Design, protocol, security layers, local test runs and a Podman setup: [CHAT.md](CHAT.md), `deploy/chatd/`. Built by default when Boost is found (`-DMATTERM_BUILD_CHATD=OFF` skips it).

## Terminal Model Demo

`matterm-lib-demo` uses the model's direct API, not escape sequences:

- Type text (SDL UTF-8 input is converted to UTF-32 in the demo).
- Enter writes CR LF; arrows move the cursor; Home/End move within the row.
- F2 switches primary/alternate buffers. Returning restores primary text, cursor,
  colors, history, and scroll position. Re-entering alternate starts a fresh screen.
- F3 generates 40 lines; only the primary screen accumulates scrollback.
- F4 erases the active screen; F5 resets the entire demo.
- Wheel / Page Up/Down scroll; Ctrl+Home/End selects oldest history/live output.
- Escape exits. This is not a shell or a complete editor/terminal emulator.

## Native Terminal (Separate `matterm` Program)

Both existing demos keep their behavior. On Linux, `matterm` now starts an
interactive shell through a real PTY by default (`$SHELL -i`, or `/bin/sh -i`).
Use `-- COMMAND ARG...` to run a specific program without implicit shell quoting.
The native PTY starts before SDL workers and is resized after font metrics are known.

```sh
./build/matterm /path/to/font.ttf
./build/matterm /path/to/font.ttf -- /bin/bash --noprofile --norc -i
./build/matterm /path/to/font.ttf --showcase
./build/matterm --help
./build/matterm --smooth-cursor -- /bin/bash -i
```

`--smooth-cursor` enables optional cursor gliding in native PTY mode (off by
default). Put it before `-- COMMAND`; it is not supported with `--input` or
`--showcase`. History navigation already uses smooth fractional-row scrolling,
without a flag. There is no `--smooth-scroll` option, and live program output
still advances by whole rows. Cursor animation and smooth history navigation
are separate features.

Tabs and panes (native): one tab at start. Ctrl+Shift+T opens a tab, Ctrl+Shift+W
closes it, Ctrl+PgUp/PgDn, Ctrl+(Shift+)Tab or Alt+1..9 switch, Ctrl+Shift+E / Ctrl+Shift+O split side
by side / stacked, Alt+Shift+arrows move the focus, Alt+Shift+W closes a pane,
Alt+Shift+E evens out the splits. Click a tab or a pane; drag a divider (Shift snaps
to whole cells; a program is told its size only when a whole cell is gained or lost).
Drag a tab along the strip to move it, or onto a pane of the shown tab to put that tab's
panes in the pane's place (the terminal that was there gets a tab of its own).
A hidden tab keeps its programs running; a pane closes when its program exits and
the window when the last one does. Closing a pane or tab hangs up its program (SIGHUP,
SIGKILL after 100 ms). Design: [Tabs plan](TABS_PLAN.md).

In native terminal mode, Escape/function keys go to the program. Ctrl+C and Ctrl+D
are tty input, not GUI shortcuts. Close the window or press Ctrl+Shift+Q to quit.
Shift+Page Up/Down and Ctrl+Shift+Home/End navigate scrollback; ordinary navigation
keys go to the program. Ctrl+Shift+V pastes with control filtering and negotiated
bracketed paste. Drag with the left mouse button to select text (including
scrollback), Shift+click to extend from the existing anchor, or Ctrl+Shift+A to
select all retained history and screen rows. Double click selects a word;
triple click selects a logical line, including soft wraps. Drag after either to
extend by whole words/lines. Ctrl+Shift+C copies, joining soft-wrapped rows and
retaining explicit line breaks. Copies over 1 MiB fail explicitly, without
truncation. Resize, screen switches, and eviction of a selected row clear the
selection. See [Selection](SELECTION.md) for word boundaries and details.
Ctrl+left click opens detected HTTP(S) links; Ctrl-hover underlines the link and
shows its target in the title. With application mouse reporting, add Shift for
local link handling. See [Links](LINKS.md) for the security policy.
The window closes once the child exits and its PTY output is drained. In
an interactive shell, Ctrl+D at an empty prompt normally exits that shell.

TERM defaults to `xterm-256color` (color prompts, mouse, focus, application keypad,
OSC 4 palette changes); `--term NAME` overrides it. Programs that enable mouse
reporting (for example `vim` with `:set mouse=a`) receive clicks, drags, and the
wheel; hold Shift to select text locally instead. An inactive window shows a
hollow, non-blinking cursor. The native
application sets `COLORTERM=truecolor` for its child. If a container does not
inherit it, pass `--env COLORTERM` to Podman when starting the interactive process.
Compatibility is still incomplete: do not assume full xterm/Vim support or advertise richer
capabilities blindly. Use `--showcase` for the built-in VT stream, or `--input FILE`
for regular-file playback. Use `--record-output FILE` to capture raw native PTY
output for debugging; see [docs/PTY.md](PTY.md) for limits and privacy notes.

```sh
printf '\033[31mHello from VT\033[0m\r\n' > /tmp/matterm.vt
./build/matterm /path/to/font.ttf --input /tmp/matterm.vt
```

Wheel/Page Up/Down and Home/End navigate history; Space pauses file playback;
Escape exits. Without `--input`, it displays a parsed startup showcase. Supported
commands, bounds, callbacks, and limitations are documented in [docs/VT.md](VT.md).
Native PTY/session and GUI integration are implemented, including parser replies,
keyboard input, resize, process cleanup, and bounded I/O. See [docs/PTY.md](PTY.md) and
[ROADMAP.md](../ROADMAP.md).

## Build and Run

Requires CMake 3.23+, a C++17 compiler (C++20 for the planned web server), SDL2 2.0.18+, SDL2_ttf 2.0.18+, and a
TrueType support. JetBrains Mono Regular v2.304 is downloaded and bundled by
default with its SIL OFL 1.1 license. No manual font lookup is needed.

On Debian/Ubuntu, install `libsdl2-dev`, `libsdl2-ttf-dev`, and optionally
`libfontconfig-dev` and `fonts-dejavu-core` for system glyph fallback (including
Braille). See [docs/FONTS.md](FONTS.md).

```sh
git submodule update --init
cmake -S . -B build
cmake --build build
./build/matterm-render-demo
./build/matterm-lib-demo
./build/matterm
```

Set the terminal application's font size at launch with `./build/matterm --font-size 12`.
`--font-size` accepts nominal font sizes from 1 to 128 in renderer pixels
(default: 18), not desktop points or glyph height. It also works with a custom
font path and must appear before `-- COMMAND`. See [docs/FONTS.md](FONTS.md)
for how this compares with GNOME Terminal's point sizes.

Font arguments in the examples are optional with the bundled build. Assets live
in `assets/fonts/` next to the executable, including the license. See
[docs/FONTS.md](FONTS.md) for licensing, pinned hashes, offline builds,
`MATTERM_BUNDLE_FONT=OFF`, and relocatable installation.

The project is named `matterm`; both demos remain separate clients of the library.
The separate `matterm` frontend does not replace either demo.

The demo requests an accelerated SDL renderer with VSync and prints the selected
backend. It no longer creates its own OpenGL context. The atlas has fixed capacity
and reports an error if full; it does not evict glyphs yet.

## Tests

Tests use the `mls-unit-test` submodule. Configure with `-DBUILD_TESTING=OFF` for
an application-only build. To enable font-dependent atlas/backend tests and a
headless rendering smoke tests for both demos, supply a font file:

```sh
cmake -S . -B build \
  -DTEST_FONT_FILE=/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf
cmake --build build
ctest --test-dir build --output-on-failure
```

When bundling is enabled, an empty `TEST_FONT_FILE` uses the downloaded font and
adds no-font-argument smoke tests. Without bundling or `TEST_FONT_FILE`, CTest runs
the font-independent cell view, cell buffer,
terminal memory, terminal model, UTF-8 decoder, VT parser, scroll viewport, and
demo content tests. History tests cover
exact-capacity eviction, block and
ring boundaries, aliased input, resize, clear, and repeated wraps against a
reference queue. Viewport tests cover fractional offsets, animation convergence,
frame-rate independence, and anchoring during output/eviction. Backend tests verify
history views, cell colors, cursor shapes, fractional clipping, scrollbar geometry,
cell updates, and complete-frame clearing using framebuffer readback.
Model tests cover wrapping, controls, erasure, bounded history, resize, and screen
isolation. Smoke tests use SDL's dummy video driver and software renderer; the
terminal demo verifies rendered primary/alternate separation and restoration.
They do not validate accelerated GPU performance or visual quality on a real
display. VT tests compare whole streams with every split point, one-byte chunks,
and deterministic arbitrary bytes. The separate frontend smoke test renders
fragmented VT input and checks alternate-screen pixel restoration. Terminal
text-input regression checks also exercise ASCII and Swedish UTF-8 through the
demo's actual input helper. They can also be run directly:

```sh
SDL_VIDEODRIVER=dummy ./build/matterm-render-demo /path/to/font.ttf --smoke-test
SDL_VIDEODRIVER=dummy ./build/matterm-lib-demo /path/to/font.ttf --smoke-test
SDL_VIDEODRIVER=dummy ./build/matterm /path/to/font.ttf --smoke-test
```

## Library and Applications

The build-tree CMake target `matterm::renderer` provides cell buffers, history,
viewport state, the atlas, and the SDL backend. A client can link it after adding
this project with `add_subdirectory`:

```cmake
add_subdirectory(path/to/matterm matterm-build)
target_link_libraries(my-app PRIVATE matterm::renderer)
```

`demo/main.cpp` shows SDL/SDL_ttf initialization, backend ownership, and rendering
borrowed cell memory. Demo-specific artwork and generated output live under
`demo/`, not in the reusable renderer. `demo/terminalmain.cpp` adds the CPU-only
`matterm::terminal` target and demonstrates the same rendering API with a terminal
model. Clients may use either level. `matterm::vt` is an optional incremental
UTF-8/VT subset feeding the same model, not a requirement for direct cell drawing. There is no
installed CMake package yet.

For a library-only build, disable the demo and tests:

```sh
cmake -S . -B build/lib-only -DMATTERM_BUILD_DEMO=OFF -DMATTERM_BUILD_APP=OFF -DBUILD_TESTING=OFF
cmake --build build/lib-only
```

The `matterm` application connects model/parser libraries to `matterm::session`
on Linux. `matterm::pty` and the session adapter are separately linkable; disable
native support with `-DMATTERM_ENABLE_PTY=OFF` for portable builds. Without native
support, the app defaults to the VT showcase. A standalone memory viewer could also
feed cell views into it. Currently views borrow memory in the same process;
attaching to shared memory or another process will need an explicit adapter and
synchronization protocol, not raw cross-process pointers.

## CPU Cell Buffer

`CellBuffer` provides cell-coordinate text placement, clearing, checked cell
access, and resize preserving the top-left intersection. Draws clip without
wrapping or interpreting terminal control characters. Input can be formatted
`FStringView` cells or UTF-32 text with foreground/background colors; it does not
decode UTF-8 or handle wide characters yet.

`CellGridView` borrows row descriptors and supports non-adjacent rows. A
CellBuffer's views reflect cell edits and remain valid until resize or destruction.
CellBuffer remains available for scratch surfaces; the demo now reads terminal
memory directly instead of copying the visible cells into a separate buffer.

## Terminal Memory

`TerminalMemory` stores fixed-width rows in a bounded, block-backed ring.
Capacity includes all retained rows, both visible and historical. Storage is
allocated upfront; append reuses a row slot and never shifts surviving cells.
Each block stores contiguous cells. A partial last block allows exact capacities
that are not multiples of the block size.

`append()` clips/pads a row, `row(0)` reads the oldest retained row, and
`view(first, count)` builds only visible row descriptors without copying cells.
Borrowed views expire on the next `view()` call, mutation, or destruction.
`clear()` reuses storage. `resizeColumns()` explicitly reallocates and copies
retained cells, without text reflow; ordinary appends do not allocate row storage.
The demo owns scroll position separately from the stored history.

This is row storage; terminal behavior is provided by the separate model below.
There is no text cluster pool yet.

## Terminal Model Library

`matterm::terminal` provides `TerminalModel`; `matterm::utf8` independently
provides `Utf8Decoder`, without SDL dependencies or a required GUI loop. Its UTF-32 `write()` handles CR, LF, backspace, and 8-column tabs;
printable characters wrap only when another character follows the last column.
LF preserves the column, so use `U"\r\n"` to start a new line at column zero.

Cursor placement, colors, inclusive line/display erasure, and primary/alternate
screen switching are direct API operations. Primary capacity is screen height
plus the requested scrollback limit. Alternate capacity is exactly screen height.
Each buffer has its own cursor, colors, pending wrap, and scroll viewport.

`resize()` requires positive dimensions. Width clips/pads without reflow; height
shrink keeps bottom rows (primary top rows become history), while growth adds
blank rows below. Both buffers resize together with strong exception safety.
`frame(cellHeight)` borrows the active cells for rendering; blink timing remains
with the caller. Screen mutations and subsequent frames invalidate borrowed views.

`Utf8Decoder` incrementally converts UTF-8 byte chunks, preserves split characters,
and replaces malformed input with U+FFFD. `finish()` flushes a truncated prefix.
The terminal demo uses it instead of platform-dependent SDL/iconv conversions.
It is Unicode decoding only, not a VT parser.

Use the separate `VtParser` for ANSI/VT byte streams, not UTF-32 `write()`.
The supported VT subset is limited; the Linux PTY is a separate optional adapter.
Scrolling margins, origin/autowrap/insert modes, character/line insertion and
deletion, region scrolling, and reverse index are available through the model and
VT layer. Full-screen scrolls retain primary history; partial-region edits do not.
Width/height resize resets margins and origin mode to the full screen.
Custom tab stops, bold/italic, underline/strike, faint/blinking text, and cursor
shape/blink controls are implemented. FChar remains 12 bytes. Wide characters,
combining clusters, and full DEC mode rules are not implemented; currently one
code point occupies one cell. Palettes retain default/indexed/RGB identity in the same 12-byte cell. The native
terminal uses a Tango/GNOME-inspired dark default. Set RenderFrame.palette to a
caller-owned Palette to recolor existing indexed/default cells; literal RGB artwork
stays unchanged. See docs/COLORS.md for exact offsets/flags and compatibility.
Persistent settings and reported scroll-boundary issues remain tracked in ROADMAP.md.

## Rendering Boundary

`RenderFrame` borrows the cell view and carries `CursorState`. `RenderBackend`
exposes `render(frame)` and `present()`. `SdlBackend` owns the SDL renderer and
atlas; the GUI loop owns the backend and keeps its window alive until after the
backend is destroyed. Frame views are not retained after rendering.

The SDL backend renders at the drawable's pixel resolution and reports cell
pixel metrics and how many whole cells fit. It redraws the complete frame,
including clearing areas outside the grid. Cursor blinking belongs to the app;
the backend only draws the supplied state, without changing stored cells.

`ScrollViewport` separates the desired and displayed offsets in fractional rows,
using frame-rate-independent easing. `RenderFrame` supplies a negative pixel
offset, an extra partially visible row, text clip height, and scrollbar proportions.
The SDL backend clips text/cursor drawing and reserves a 12-pixel scrollbar strip
when requested; `columns(true)` accounts for that strip. The demo uses a whole-cell
text height, leaving any remainder pixels below the text clear. Live output still
advances by whole rows; smooth animation currently applies to user navigation.

The alternate screen is available to library clients as well as the terminal
demo. The renderer has no terminal mode logic: the model supplies the active view
and hides the alternate screen's scrollbar. The demo keeps equal column counts
in both modes so hiding the sidebar does not itself resize the primary screen.
Full-screen/editor compatibility still needs broader VT support; having a PTY and
alternate screen alone does not imply complete Vim compatibility.

## Performance Baseline

Build with `-DMATTERM_BUILD_BENCHMARKS=ON` in Release mode for
`matterm-parser-bench` (no I/O) and `matterm-terminal-bench` (portable POSIX stdout
workload with optional DSR processing barrier). See [docs/BENCHMARKS.md](BENCHMARKS.md)
for commands, initial measurements, and what write/processing times do **not**
measure about display completion. matperf tracing remains off pending review.

## Design and Roadmap

See [ROADMAP.md](../ROADMAP.md) for the implementation checklist, parser/PTY stages,
and deferred terminal-output, Emscripten, remote-browser, and simulated-browser
client ideas. Source layers are `src/core/`
(cells/storage), `src/render/` (graphics), and `src/terminal/` with `vt/` for stream
parsing. Both existing demos remain independent of the future `matterm` app.

## Terminal in the Browser

The same terminal model, parser and renderer also run in a browser, talking to a
server that owns the PTY:

- [web/README.md](../web/README.md): the WebAssembly client (Emscripten), login page,
  input, HiDPI, and headless-browser checks.
- [docs/SERVER.md](SERVER.md) and [docs/SERVER_CONFIG.md](SERVER_CONFIG.md):
  `matterm-server` (Boost.Beast + libsodium, `-DMATTERM_BUILD_SERVER=ON`), its
  login, rate limiting, lifecycle, and JSON configuration.
- [docs/PROTOCOL.md](PROTOCOL.md): the wire format;
  [docs/SIMULATOR.md](SIMULATOR.md): the in-browser simulator
  (`index.html?demo`); [docs/WEB_TERMINAL.md](WEB_TERMINAL.md): the design,
  threat model and deployment plan. Keep the server on loopback until TLS is set
  up; the Podman files in `deploy/` are provisional and untested.

`lib/fast-json` is a git submodule (`git submodule update --init`) used by the
server's configuration loader.

See [DESIGN.md](../DESIGN.md) for ownership, cell layout, scrollback storage, backend
boundaries, and planned milestones. The current atlas is deliberately SDL-specific;
a future OpenGL implementation can reveal which parts are worth sharing.
