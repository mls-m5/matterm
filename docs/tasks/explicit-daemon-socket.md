# Honor an explicit daemon socket during automatic upgrades

Status: pending implementation. Recorded for the owner to implement after the repository audit.
No daemon-selection code has been changed. Automatic upgrades are intentional and must remain.

## Problem and evidence

`src/daemon/main.cpp` sets `explicitSocket` when parsing `--daemon-socket PATH`.
The ordinary `--ensure` discovery path respects this distinction, but the earlier
`--ensure --take-over` path does not: it scans `daemonSocketsIn(socketDirectory())`,
builds a global tidy plan, executes its shutdowns, and may immediately return
`plan.use` instead of the requested socket.

The global takeover path existed in `7f63c9e`, became part of automatic remote
startup in `0fc3c82`, and remains in the consolidation introduced by `3e561ab`.
This is not solely a regression introduced by the latest consolidation commit.

Example: a current daemon is listening on the default socket. A caller requests:

```sh
matterm-daemon --ensure --take-over --print-socket --daemon-socket /path/to/isolated.sock
```

The current code can return the default daemon's socket instead, or include
unrelated daemons in a consolidation/shutdown plan. The selected isolated instance
is not necessarily the instance the caller receives.

The remote path is also relevant: `SshTunnel::commandArguments()` passes
`--ensure --take-over` together with `--daemon-socket` when `remoteSocket` is set.

## Intended behavior

An explicit socket selects an instance, not a hint about where any daemon may run.

- When `--daemon-socket PATH` is supplied, use/check that endpoint. If an upgrade
  is needed and supported, upgrade that instance without collecting or stopping
  unrelated daemons from the default socket directory.
- If that endpoint is absent, start the requested instance, or report a targeted
  startup error. Do not silently substitute another running instance.
- Preserve the requested endpoint through handover, including its listening alias
  when the upgraded daemon also needs a versioned socket. Keep existing terminal
  IDs and programs running.
- For a successful `--print-socket`, return the endpoint for the requested instance,
  not an unrelated daemon selected by global discovery.
- Keep the existing automatic upgrade/consolidation behavior when no explicit
  socket is supplied. Do not turn automatic upgrades into confirmation prompts.
- Preserve the separately explicit `--take-over-from SOURCE` contract. Check its
  interaction with an explicit destination rather than making it a global scan.
- Check upgrade-failure fallback paths too: they must not redirect an explicitly
  selected instance to an unrelated one.

A small selection-policy change may be sufficient; avoid a broad daemon or SSH
refactor. Do not fix the separate newer-daemon/tidy-stop-list issue incidentally.

## Relevant files

- `src/daemon/main.cpp`: argument parsing, selection, tidy execution and fallback.
- `src/daemon/tidy.h`: global consolidation planner, if a policy boundary is needed.
- `src/frontend/sshtunnel.h`: remote ensure arguments and returned socket handling.
- `src/frontend/daemonchoice.h`: related local explicit-socket selection behavior.
- `test/daemonversion_test.cpp`, `test/daemontidy_test.cpp`,
  `test/daemonchoice_test.cpp`, `test/sshtunnel_test.cpp`: existing coverage.
- `docs/REMOTE_DAEMON.md`, `docs/tasks/daemon-handover.md`: clarify selection semantics
  if needed, without changing the owner-approved automatic-upgrade policy.

## Acceptance tests

- [ ] With a default daemon running, ensuring a different explicit socket starts
      or uses that instance and reports its endpoint, not the default one.
- [ ] An already running explicit instance is retained or upgraded as appropriate;
      unrelated default-directory daemons are not stopped or migrated.
- [ ] An explicit instance outside the default socket directory is handled too.
- [ ] A supported upgrade preserves the explicit endpoint and existing terminal IDs.
- [ ] Upgrade/startup failure produces the documented targeted error/fallback, never
      an unrelated instance. Unrelated terminals remain attached and running.
- [ ] The no-explicit-socket automatic consolidation path still works.
- [ ] Fake-SSH coverage verifies that a supplied remote socket survives ensure and
      handover selection, not just that the CLI argument was passed.

Start with a failing selection regression. Use private runtime directories and
throwaway test daemons; do not restart or migrate the owner's live daemon.
