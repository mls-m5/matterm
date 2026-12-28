# Isolate file uploads and prevent unintended truncation

Status: done. The upload is owned by its control connection (`mtd::Upload` in
`src/daemon/files.h`), staged in a `mkostemp` file beside the destination and published with
`renameat2(RENAME_NOREPLACE)` (a hard link where that is missing) unless overwrite is set. No
protocol change: the client already sends one upload at a time per connection and closes the
connection on cancel or error. Tests: `test/daemonfiles_test.cpp`.

## Problem and evidence

`src/daemon/files.cpp`, `writeFile()`, currently stages every upload to
`request.path + ".matterm-part"`. A `begin` request opens that path with
`O_CREAT | O_TRUNC`. The destination's overwrite check does not protect the staging file.
Introduced in `05c8068`.

Consequences:

- Two clients uploading to the same destination share a staging file. A second `begin`
  truncates the first upload; subsequent chunks can mix the two files' contents.
  Processing individual requests serially does not isolate a multipart transfer.
- An unrelated existing file named `<destination>.matterm-part` is truncated without
  confirmation, even when `overwrite` is false and the destination does not exist.

Example: A begins with `AAAA`; B begins with `BBBB`; A writes `CCCC` at offset 4 and
finishes. A can publish `BBBBCCCC` instead of `AAAACCCC`.

## Proposed approach

Use a unique, exclusively created staging file for each upload, in the destination's
parent directory. A random suffix is appropriate: use an existing POSIX primitive such
as `mkstemp`/`mkostemp`, rather than a custom random-name generator. Randomness reduces
collisions; exclusive creation is what prevents an existing file from being truncated.
Do not generate a random name and then open it with `O_TRUNC`.

A different filename alone is not enough. Keep daemon-side ownership of the transfer:

1. On `begin`, create the staging file and retain its descriptor, destination, overwrite
   choice and transfer state.
2. Associate later chunks and finalization with that same transfer. A connection-owned
   upload state may suffice if only one upload is allowed per control connection;
   otherwise use an explicit transfer ID. Do not recover ownership from the destination
   name or accept arbitrary staging paths supplied by the client.
3. Reject an unknown transfer or a second conflicting `begin` without truncating another
   transfer. Never fall back to the old shared staging filename.
4. On completion, flush and publish only that transfer's staging file. Keeping it on the
   same filesystem allows atomic publication.
5. Preserve overwrite semantics: when `overwrite` is false, a destination created by
   another upload or process before publication must not be replaced. A separate
   `lstat` followed by ordinary `rename` is not an atomic no-replace operation.
6. Define disconnect/cancel/failure handling. Remove only files demonstrably owned by
   that transfer; do not sweep up preexisting `.matterm-part` files. Update the documented
   partial-upload behavior if it changes.

If a protocol change is needed, document its version/compatibility behavior. An older
client must not silently use the unsafe shared-file path. Do not otherwise change the
user-facing overwrite choice, introduce new upload restrictions, or refactor unrelated
file-listing and download code as part of this fix.

## Relevant files

- `src/daemon/files.cpp` and `src/daemon/files.h`: staging and file operations.
- `src/daemon/daemon.cpp`: control-connection ownership, dispatch and disconnect cleanup.
- `src/daemon/control.h` and `src/daemon/control.cpp`: wire messages, if changed.
- `src/mobile/filesession.h`: multipart upload client and its cancellation contract.
- `test/daemonfiles_test.cpp`, `test/filesession_test.cpp`: existing regression coverage.
- `docs/PROTOCOL.md`: protocol changes, if any.

## Acceptance tests

- [x] Interleave two clients' uploads to the same destination; no bytes cross between
      transfers. With overwrite disabled, at most one publishes, and the other reports
      the destination conflict without altering the published file.
- [x] A preexisting `<destination>.matterm-part` remains byte-for-byte unchanged.
- [x] Uploads to different destinations remain independent.
- [x] A destination created after `begin` is preserved when overwrite is disabled.
- [x] Explicit overwrite still replaces the destination with the complete intended file.
- [x] Disconnect, cancel, invalid transfer references and repeated `begin` requests cannot
      modify or remove another transfer's staging file or unrelated files.
- [x] Empty files and uploads spanning several chunks still complete correctly.

Start with regression tests for the shared-file collision and unintended truncation.
Use private temporary directories and test daemons, not the owner's live daemon or files.
