# Daemon checkpoints: reconnect from a screen, not from 4 MiB of output

Status: design and harness (2026-12-31). Owner's wish (2026-12-30): the daemon keeps its own
screen state so a reconnect does not replay up to 4 MiB of raw output per terminal; on by
default, can be turned off; many tests, recorded sessions that must end the same after a
reconnect. Steps 1-2 of docs/tasks/replay-performance.md (measure, batch) were done on
2026-11-23 (docs/CPU.md "Replay"): locally the replay now takes 0.17 s for 3 MiB; over a slow
link the bytes themselves are the cost (compression since 2026-12-29 helps, but a full ring
still crosses the link and is parsed).

## What a client gets today

Attach with `resumeOffset = 0` (a new window, the phone, matmux): the daemon sends its ring from
the oldest newline-aligned position, up to `replay_buffer_bytes` (4 MiB) per terminal, and then
live output. The client parses all of it. A reconnect with a nonzero offset (the client kept its
model) sends only what was missed, and needs nothing new.

## The idea

The daemon keeps a **shadow terminal** per terminal (the same TerminalModel and VtParser the
clients use). On an attach from zero it sends a **checkpoint**, bytes that recreate the shadow's
state in a fresh client (screen, attributes, cursor, modes, a bounded scrollback), and then only
the output after the checkpoint's offset. The client feeds the checkpoint to its normal parser;
nothing else changes for it.

## The harness (done first): test/checkpoint_equivalence_test.cpp

For each recording and many cut points k (about 40 per recording, 670 in all): client A reads
the whole stream; client B reads the checkpoint of a model that had read [0, k), then [k, end).
Both then read a probe that exposes state the screen does not show yet. Compared: every screen
cell (code point, colours with their kinds, attributes), the cursor, the alternate screen, the
scroll region and origin mode, the input modes, the newest history rows with their soft-wrap
flags. The checkpoint today is `tty::snapshot` (matmux's passthrough snapshot), the starting
point.

Results with `tty::snapshot` as it is:

| recording | result |
|---|---|
| shell log, claude-like (bench/claudelike.py's load), editor (alternate screen, scroll region, insert/delete lines, mouse, bracketed paste), top-like, progress bar and wide characters, resizes mid-stream | identical at every cut |
| cursor shape, cursor hidden, scroll region, origin mode | identical |
| the pen in force (SGR set, no text yet) | colours differ |
| a pending wrap (a line exactly as wide as the terminal) | text differs |
| tab stops, the DEC line-drawing set, a saved cursor (DECSC), autowrap off, insert mode | text/cursor differ |
| the primary screen behind the alternate screen | differs after the program leaves |
| 8 random streams of program vocabulary | 1 identical; the rest show the items above in combination, and one shows history differences (to be traced) |

So the realistic sessions already end identical; what is missing is state the parser keeps and
the model does not expose, plus the primary screen while the alternate one is shown. The harness
stays as the gate: every category that is identical must stay so, and each item above becomes a
must-match category when the checkpoint learns it.

## Decisions for the owner

1. **A VT parser in the daemon.** docs/PROTOCOL.md §11.3 says "No server VT parser or mode
   scanner is added" (agreed for the browser server's replay). Checkpoints need one. Proposal:
   allow it in matterm-daemon only, as an option that is on by default
   (`checkpoints = true`), off for anyone who wants the old guarantee. The browser server keeps
   its raw replay for now.
2. **Checkpoint format.**
   - (a, recommended) **VT bytes**, `tty::snapshot` extended with what the harness shows is
     missing: clients feed them to the parser they have; one serializer, tested by the harness;
     the client needs only a protocol change, not a new model format.
   - (b) a binary dump of model and parser state: exact by construction, but a versioned format
     that every client (desktop, phone, matmux, a future browser) must read, and that must change
     with every model change.
3. **When the shadow is fed.**
   - (a) continuously, as output is read: always exact, also when the ring has lost its oldest
     bytes (an editor open for days), but a parse on the output path of every terminal, attached
     or not.
   - (b, recommended) **lazily, off the output path**: the shadow lags behind and is brought up to
     date from the ring when a client attaches, and in the background while no client is
     attached (a few times a second at most, in bounded slices). Output and input latency do not
     change; an attach parses at most what came since the last catch-up (locally the parser does
     3 MiB in about 0.05 s, docs/CPU.md). Limit: when the ring evicts bytes the shadow has not
     read yet, the shadow restarts from the oldest safe line, exactly as today's replay does.
4. **How much scrollback a checkpoint carries.** Proposal: the newest 2000 rows (a client's own
   scrollback default is 1000 rows in the browser, more on the desktop); the shadow keeps the
   same. Memory: 2000 rows of 200 columns are about 4.8 MB per terminal at 12 bytes a cell,
   comparable to the 4 MiB ring; at 80 columns about 2 MB. A cap on the total across terminals,
   as for rings.
5. **Protocol.** A new feature bit `Checkpoint` (daemon protocol additive, and the browser
   protocol later). Attach from zero with it negotiated: Welcome(startOffset = checkpoint
   offset, flags 0x03 resumed|reset), then one or more `Checkpoint{u64 offset, bytes}` messages
   (not counted in offsets or acks, bounded like output windows), then Output from that offset.
   Without the bit (older phone apps, older matmux) the raw replay as today. A reconnect with a
   nonzero offset is unchanged.
6. **Turning it off.** Daemon: `checkpoints = false` in its configuration (and a command-line
   flag). Client: a setting that does not ask for the bit (desktop settings file, phone
   settings), for comparing or for a bug.

## What has to be built (after the decisions)

1. `VtParser::atRest()`: the parser is between sequences and UTF-8 characters (a checkpoint is
   taken only then; until then the shadow keeps reading).
2. State export for what the harness shows missing: the pen (SGR in force), pending wrap,
   autowrap and insert mode, tab stops, G0-G3 and the shift state, the saved cursor of each
   screen, and the primary screen and its history while the alternate screen is shown; the
   title and changed palette entries (OSC 0/2, 4, 10-12) as the client's TerminalView keeps them.
3. The checkpoint serializer (tty::snapshot extended, or a sibling in src/terminal), its
   categories one by one into the harness's must-match set; then randomized streams must be
   identical at every cut.
4. Shadow terminals in the daemon registry (fed lazily, bounded), the protocol messages, the
   client side in ClientSession/DaemonLink (desktop, phone, matmux), the options.
5. Measure: matterm-replay-bench and bench/replay-measure.py with and without checkpoints, local
   and through fakessh; memory per terminal; the CPU of the background catch-up while a program
   writes a lot. Into docs/CPU.md.

More recordings for the harness: real sessions of vim, htop, mc, less and Claude Code (the owner
can record with `matterm --record` or the daemon's ring; they stay out of the repository if they
hold anything private), added as files under test/recordings/ once there is a reader for them.
