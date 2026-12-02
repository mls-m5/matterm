# Fuzz targets

| Target | What it feeds |
| --- | --- |
| `chatroom_fuzz` | `ChatRoom` (a scripted room: connections, frames, time, operator commands) and, with the same frames, `parseServerLine` and `ChatClient` as if a hostile server had sent them |
| `chatd_ws_fuzz` | chatd over loopback sockets: raw bytes, bytes after a correct upgrade request, correctly framed WebSocket messages |

Each is a `LLVMFuzzerTestOneInput`. They are built two ways:

* **As ordinary tests** (always): linked with `standalone_main.cpp`, which
  makes a fixed number of inputs from a seed and the target's tokens. CTest
  names `chat_fuzz_room` and `chat_fuzz_ws`. Run more by hand:
  `build/test/chatroom_fuzz 2000000 7` (inputs, seed). A file name instead of
  a number runs that file, to repeat a finding.
* **With libFuzzer** (clang, `-DMATTERM_FUZZ=ON`, which also turns the
  sanitizers on): coverage-guided, for as long as you let it run:
  `build-fuzz/test/chatroom_fuzz -max_total_time=600 corpus/`.
  The weekly workflow `.github/workflows/chat-sanitize.yml` does both.

A finding is a crash, a sanitizer report, or one of the target's own checks
(`abort` with a line that says which promise was broken).
