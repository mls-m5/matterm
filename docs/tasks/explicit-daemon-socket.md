# Design question: explicit sockets versus automatic daemon consolidation

Status: parked for the owner's decision. **Not an approved implementation task or a
confirmed requirements violation.** No daemon-selection code has been changed.

The owner has not previously decided how an explicit socket should interact with
automatic consolidation. The audit and the first version of this document treated
instance isolation as an established requirement; that was the reviewer's assumption,
not a confirmed owner requirement. Do not implement that proposal without a decision.
Automatic upgrades are intentional; this question does not reopen that decision.

## Observed behavior

A socket is the local endpoint through which a client talks to a daemon, usually a
Unix socket file. Normal use chooses it automatically.

`src/daemon/main.cpp` sets `explicitSocket` when parsing `--daemon-socket PATH`.
The ordinary `--ensure` discovery path respects this distinction, but the earlier
`--ensure --take-over` path scans `daemonSocketsIn(socketDirectory())`, builds a
global tidy plan, executes its shutdowns, and may return `plan.use` instead of the
supplied socket.

For example, with a current daemon already on the default socket:

```sh
matterm-daemon --ensure --take-over --print-socket --daemon-socket /path/to/test.sock
```

can return the default daemon's endpoint rather than start/use an instance on
`/path/to/test.sock`. Other discovered daemons may also be included in consolidation.
This observation alone does not establish that the behavior is unwanted.

The global takeover path existed in `7f63c9e`, became part of automatic remote
startup in `0fc3c82`, and remains in the consolidation introduced by `3e561ab`.
The remote path is relevant too: `SshTunnel::commandArguments()` passes
`--ensure --take-over` together with `--daemon-socket` when `remoteSocket` is set.

## Options to consider, not requirements

1. **Explicit instance:** treat a supplied socket as selecting an isolated instance.
   Automatic upgrades would apply to that instance, leaving others separate. This
   is useful for independent test daemons, but adds an exception to consolidation.
2. **Consolidation first:** allow automatic consolidation to choose a common daemon
   even when a socket is supplied. This may match the owner's normal workflow;
   document what the socket argument means in that combination and what is returned.
3. **Distinguish the two explicitly:** retain automatic selection for normal use and
   define a separate way to request isolation, if a real use case warrants it.

Before choosing, clarify whether separate instances are needed, what `--print-socket`
should report, and how explicit source/destination paths and upgrade-failure fallback
should behave. Any eventual tests should follow that decision, not assume option 1.

## Relevant files for a future decision

- `src/daemon/main.cpp`: argument parsing, selection, tidy execution and fallback.
- `src/daemon/tidy.h`: global consolidation planner.
- `src/frontend/sshtunnel.h`: remote ensure arguments and returned socket handling.
- `src/frontend/daemonchoice.h`: related local selection behavior.
- `test/daemonversion_test.cpp`, `test/daemontidy_test.cpp`,
  `test/daemonchoice_test.cpp`, `test/sshtunnel_test.cpp`: existing coverage.
- `docs/REMOTE_DAEMON.md`, `docs/tasks/daemon-handover.md`: existing public behavior
  and owner-approved automatic-upgrade policy.

The filename is retained so the roadmap link remains stable. No implementation or
changes to running daemons are authorized by this design note.
