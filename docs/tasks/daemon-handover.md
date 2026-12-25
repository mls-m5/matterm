# Handing a daemon's terminals over to a newer daemon

Status: implemented 2026-11-29 (control 1.3.6, handover version 1). The format is in docs/PROTOCOL.md
section 12, "HandOver". Open: automatic takeover over ssh and from the window (see the end).

## The problem

The programs in the daemon (shells, Claude Code, editors) live as long as the
daemon process. A fix in the daemon only takes effect when the daemon is
restarted, and a restart ends every terminal. A daemon of another breaking
version cannot be used by a newer client at all, so today a second daemon is
started next to the old one and the old terminals are reachable only with an
old client.

Goal: a newer `matterm-daemon` takes over the terminals of the running one
without the programs noticing. The terminals keep their ids, names, shared
marks and replay, and the clients attach again by themselves.

Not goals: surviving a daemon crash (that would need a holder process per
terminal, alternative 2 of the discussion; the owner has not seen crashes),
exit codes of handed-over programs (unused; reported as unknown), moving
terminals between computers or users.

## The idea

A process cannot be moved, but it does not have to be: what the daemon owns is
the PTY master descriptor. Descriptors can be sent to another process over a
Unix socket (`SCM_RIGHTS`), as nginx and HAProxy do for upgrades without
downtime. The old daemon sends the new one, over its own socket:

- per terminal: the PTY master, a pidfd of the program (`pidfd_open`; it names
  that exact process, so a reused pid can never be signalled by mistake), the
  id, name, shared mark, size, the replay ring with its offsets, and input not
  yet written to the PTY;
- its listening socket and its lock file, so that the old socket path keeps
  answering (now served by the new daemon) and no third daemon can take it.

Then it closes its client connections and exits without signalling anything.
The programs keep running: they are in their own sessions (forkpty), and when
the old daemon exits they are re-parented to init/the user's subreaper.

## The handover format, and its version

The handover is the one place where two daemons of different versions must
understand each other, so it gets its own number that changes almost never:
`handover version` 1. It is independent of format.breaking.additive.

1. On a control connection (frozen ControlHello), the new daemon sends
   `HandOver{minVersion, maxVersion}` (control type 0x4d). It belongs to the
   frozen part, like GetStatus and Shutdown: a daemon of any breaking version
   must accept it. A daemon that does not know it answers BadMessage (all
   daemons before 1.3.6): such a daemon cannot hand over, it has to be stopped
   once more as before.
2. The old daemon answers `HandOverReady{version}` (0xcc) or a ControlError
   (Busy while a shutdown is pending, or no common version). From there on the
   connection carries handover records, not control frames.
3. Records: `u32 length (LE) | u8 type | payload`, descriptors attached with
   `SCM_RIGHTS` to the record they belong to. Strings are `u32 length | bytes`,
   integers LE. Types (version 1):
   - `0x01 Begin`: u32 sender pid, string sender version text, u32 terminals.
   - `0x02 Listener`: string socket path; fds: listening socket, lock file.
   - `0x03 Terminal`: string id, string name, u8 shared, u32 pid, u64 ring
     end, u64 replay start, string pending input; fds: PTY master, pidfd (or
     only the master when the kernel has no pidfd). The size is not sent: the
     next client sets it as after any attach.
   - `0x04 Replay`: string id, u64 offset, i64 timestamp (ms), bytes; as many
     as needed, in order (a ring is up to 4 MiB; records are at most 1 MiB).
   - `0x05 End`.
   Unknown record types are skipped by length, so version 1 can grow
   compatibly.
4. The new daemon answers one record `0x06 Taken` when it has adopted
   everything, or closes the connection. Only after Taken does the old daemon
   let go; before it, any failure (timeout 15 s, a bad record, the new daemon
   gone) makes the old daemon continue as if nothing happened.

## The old daemon (giver)

- On HandOver: refuse while a shutdown is pending. Freeze: stop accepting,
  stop the pump, so that no PTY is read or written any more (the bytes stay in
  the kernel buffer and are read by the new daemon). Write pending input that
  fits. Send the records blocking (poll with deadlines) on the connection's
  native descriptor.
- Live terminals only: closing, ended or not started entries are not sent and
  end with the old daemon as before.
- On Taken: release the PTYs without signalling (PtyProcess::release), close
  the client connections (clients see a lost connection and attach again), do
  not unlink the socket and do not touch the lock (both belong to the new
  daemon now), exit with reason HandedOver.
- On failure: unfreeze (accept, pump) and log nothing to the terminals.

## The new daemon (taker)

- `matterm-daemon --take-over` (the newest daemon that answers in the socket
  folder) or `--take-over-from SOCKET`: before binding, connect to the old
  daemon, receive everything, adopt, answer Taken. Then bind its own socket
  (when it differs from the old one) and also serve the inherited listener.
  `--ensure --take-over` takes over a running daemon only when it is older
  (lower format.breaking.additive); otherwise it behaves as `--ensure`.
- Adopting a terminal: PtyProcess::adopt(master, pid, pidfd) – the program is
  not our child, so no waitpid: the end is seen on the pidfd (readable) and as
  EOF on the PTY; signals to the program go through the pidfd, to its group
  with kill(-pgid) as before. Exit status unknown (-1, 0).
- SessionRegistry::adopt rebuilds an entry: same id, name, shared mark, a
  replay ring restored with the same offsets (ReplayRing::restore), pending
  input queued. A client resumes with its old offset exactly as after a lost
  connection.

## Clients

- A daemon pane (window) and matmux (passthrough and --rendered) attach again
  by themselves when the connection is lost (not when taken over by another
  window, not when the program ended): after 150, 500, 1500 and 3000 ms
  (src/frontend/autoreattach.h), then the existing "press Enter" note, or for
  passthrough matmux "connection lost". This also helps any short break.
- `matmux --daemon-upgrade`: starts the daemon next to it with `--take-over`
  and reports how many terminals moved. `--daemon-list` shows a daemon once
  even when it answers on several sockets.
- Over ssh: the forward points at a socket path that keeps answering, and a
  reconnect runs `--ensure` again, which finds the new daemon.

## Risks and limits

- The group signal `kill(-pgid)` after the leader is gone: the leader is not
  ours, so it cannot be held unreaped. A process group id cannot be reused
  while any member lives; the window is the time between the last member's end
  and our signal. The leader's end is seen on the pidfd and the group is hung
  up at once, as today.
- Kernels without pidfd (< 5.3): the master only; the end is seen as PTY EOF.
- Tombstones (exit status of terminals that ended while detached) are not
  handed over.
- A crash of the new daemon after Taken loses the terminals, as a crash does
  today.

## Tests (written first, in the normal suite, no waiting)

1. PtyProcess: release + adopt in the same test process: the program keeps
   running, input and output pass, terminate ends it, the end is seen.
2. ReplayRing restore keeps offsets; read and safeStart as before.
3. Records: encode/decode round trip, truncated and unknown records, fds over
   a socketpair.
4. Registry: export a live session and adopt it in a second registry: same id,
   resume from an offset replays the same bytes, input reaches the program.
5. Daemon e2e: daemon A (faked older version) with two terminals, one
   attached client; daemon B `--take-over`: B lists both with the same ids and
   names, A has exited, the old socket path answers, the client attaches again
   and its program still answers; a refused handover (A in shutdown) leaves A
   serving.

## Done, and what is open

Done: PtyProcess::release/adopt (pidfd), ReplayRing::restoreAt, registry
handOffs/releaseHandedOver/adopt, handover.h/.cpp (records over SCM_RIGHTS),
HandOver/HandOverReady (control 1.3.6), giver and taker in the daemon,
`--take-over`, `--take-over-from`, `matmux --daemon-upgrade` (also with
--daemon-host), automatic reattach, `--daemon-list`/`--daemon-stop`/stray
notice count a daemon on several sockets once. Tests: test/daemonhandover_test.cpp
(records with descriptors, release/adopt, takeover to a new and to the same
socket, a broken-off handover, no daemon to take, across processes), and a run
by hand: a matmux passthrough client attached during `matmux --daemon-upgrade`
saw its program's output continue without a gap.

Decided 2026-11-29 (owner): upgrades are automatic. A newer program takes an
older daemon over by itself (daemonchoice.h `upgrade`, locally; over ssh the
tunnel's `--ensure --take-over`, retried without the option when the daemon
there is too old to know it, exit status 2). `--ensure --take-over` falls back
to the old daemon as it is when the takeover fails and it is compatible, else
starts one next to it. An older program and a newer daemon: compatible, used
with a complaint ("update it"); incompatible, refused with "use a newer
matterm or matmux" and no second daemon. Builds of the same version are not
upgraded by themselves (which is newer cannot be told from the hash):
`matmux --daemon-upgrade`.

Added 2026-12-25 (owner: "make it upgrade by itself"): `--ensure --take-over`
gathers every daemon there into one (src/daemon/tidy.h, planTidy). Older
daemons that can hand over all give their terminals to the new daemon
(DaemonConfig::alsoTakeOverFrom, each on its own: one that fails keeps serving);
a daemon of this very version is taken over too when old ones are to be gathered
into it; older daemons without terminals are stopped. Left alone: a newer
daemon (and then the old ones too), and an old daemon that cannot hand over but
has terminals (said on stderr, with the `matmux --daemon-stop` line). The phone
app shows these lines. Tests: test/daemontidy_test.cpp (the plan),
daemonhandover_test.cpp (two daemons into one), daemonversion_test.cpp (the
binary with three old daemons).

Open:
- Daemons before 1.3.6 cannot hand over: with terminals they have to be stopped
  once more (an empty one is stopped by itself).
- The window could get an "Upgrade daemon" palette entry (the same as
  `matmux --daemon-upgrade`).
