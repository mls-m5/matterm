# Wide characters (parked, owner decided to wait, 2026-11-28)

Not started. The analysis, so that it can be picked up later.

## The problem
`TerminalModel` has no support for wide characters: `src/terminal/terminalmodel.h:12` says "One
code point per cell for now; no wide characters or text clusters", and `TerminalModel::write`
(`terminalmodel.cpp`) puts every code point in exactly one cell and moves the cursor one column.
A Japanese, Chinese or Korean character takes two columns in a real terminal and programs (neovim,
`ls`, tables) count on it, so everything after such a character is one column too early: text
and cursor are in the wrong place, wrapping, copy and tables break. Combining marks and
zero-width characters (variation selectors, joiners) also take a cell of their own and push the
text sideways, which also hits accented text written with combining marks.

Existing pieces to reuse (see "Reuse before writing" in `Agents.md`): `tty::cellWidth` in
`src/tty/width.h` (0, 1 or 2 columns, a compact table, "good enough for drawing") and the wide
handling in `src/tty/canvas.cpp` (`matmux --rendered`); neither is used by the model.
`FChar` is 12 bytes and the attribute bits 12..15 are free (`src/core/cellattributes.h`), so a
"wide" and a "continuation" flag need no growth.
The default font (JetBrains Mono) has no CJK glyphs: they come from the system font fallback
(Fontconfig, `MATTERM_SYSTEM_FONT_FALLBACK`, Linux only).

## Levels (rough size for one agent)
0. Zero width and combining marks do not take a column (an hour or two): drop them, or attach
   them to the previous cell later.
1. Wide cells, East Asian Wide and Fullwidth only (about a day, 800-1500 lines with tests):
   - model: two cells per wide character (first has the code point and a wide flag, second is a
     continuation); the cursor moves two columns; a wide character on the last column leaves it
     blank and goes to the next row (wrap rules); overwriting half of one blanks the other half;
     erase, insert and delete characters (ICH/DCH/ECH, EL/ED) and line clearing at the boundary;
   - reflow after a width change never splits a wide character (docs/SCROLLING_AND_REFLOW.md);
   - selection, copy mode and text extraction skip the continuation cell
     (`visibleText`, session text);
   - renderer: draw the glyph over two cells and clip it; check the fallback font for CJK;
   - users of the model: `tty::snapshot`, the cell drawing of `matmux --rendered`, the web client,
     session files.
   Risk: reflow and scrollback, and no screen to look at in the agent sandboxes.
2. Emoji, ZWJ sequences and text clusters (days, big): colour glyphs and a cluster model. Not now.
Ambiguous-width characters count as 1.

## Tests to write first
Model: writing wide characters at the start, middle and last column; overwriting each half;
ICH/DCH/ECH around one; resize narrower and wider with wide characters in soft-wrapped lines;
selection and copy text. Renderer/snapshot: a snapshot of a model with wide characters written
into a second model gives equal screens.
