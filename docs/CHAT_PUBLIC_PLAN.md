# Chat: before the room is open to everybody (review and plan)

A second pass over the chat server (`src/chat/`, `src/chatd/`, `deploy/chatd/`,
the demo's bridge in `web/login.js`) after the first real visitors, with one
question: what has to be true before the address is given to strangers. The
first pass is [CHAT_REVIEW.md](CHAT_REVIEW.md); its threat model still holds.

Section 1 is what this pass found and fixed. Section 2 is the plan: larger
changes, each with alternatives and a recommendation; **each item says what
was built since** ("Built:") and what is still open. The owner's rule for all
of it: the room is not watched, and must work that way. Section 3 is a
checklist for the server itself, which no test here can do.

## What "hacked" can mean here

| Risk | How likely | What limits it today |
| --- | --- | --- |
| Someone runs code on the host through chatd | low | Small strict parser, fixed limits on every size, fuzz tests; a static binary alone in an empty image, not root, no capabilities, read-only, no volume, 128 MiB. A hole in chatd gives an attacker that container and nothing in it. |
| Someone uses the chat to reach **other services on the same host** | low, but the cost is high | chatd holds no secrets. Since this pass the proxy examples no longer hand it the host's cookies. The other services (a shell server, most of all) are the real prize: see 2.6. |
| Someone attacks **visitors** through the chat (escape sequences, fake output, look-alike names) | low | Every byte is checked on the server and again in the client; names are ASCII and compared by skeleton. Links: see 2.5. |
| Someone makes the room **unusable** (fills it, spams it, gets others banned) | **high** once the address is public | Per-source caps and budgets. Enough for a bored person with one address, not for someone with twenty: see 2.1. |
| Someone posts things you do not want on your server | **high** | Nothing unattended: see 2.2. |
| The home connection is flooded | medium | Nothing in this code can help: see 2.7. |

So the work that is left is mostly about abuse and operation, not about memory
safety.

## 1. Found and fixed in this pass

1. **"The room is full" for a cap that was per address.** Three connections
   from one source made the fourth say `the room is full`. Each cap now says
   itself (`too many connections from your address`, `the room is busy`). When
   the visitor is *not* one of three, the usual cause is the proxy: see 3.1.
   chatd now warns when a request with `X-Forwarded-For` comes from another
   address than the one `--trust-proxy` names, and says which address to give.
2. **A dropped connection could stay for ever (denial of service).** When the
   room dropped a WebSocket connection that did not read (backlog over the
   limit), the server asked politely for a close and waited behind the write
   that was stuck. A peer that never read but kept sending pings held the
   socket, a queue of at least 64 KiB and a file descriptor for as long as it
   liked, and the room no longer counted it, so no cap applied. Now the socket
   is closed 3 s after the room let go, whatever the peer does. Test:
   `chatd_security`, "A connection the room dropped is gone from the server too".
3. **The accept loop spun when no descriptor was left.** A failed `accept`
   was retried at once, so a server out of descriptors used a whole core. It
   now waits 200 ms.
4. **Connection ids could collide** after 2^32 connections (a new session
   would replace a live one in the table). Ids in use and 0 are skipped.
5. **`SIGPIPE` could end chatd** when the console's reader went away. Ignored.
6. **The demo's bridge (`web/login.js`)** handed any text frame to the
   terminal, whatever its size, and a socket that had been closed could still
   deliver into the next chat. Frames over 2048 characters close the socket;
   a closed or replaced socket is silent. (A hostile server is only reached
   through a `?chat=` link, and the visitor is asked first.)
7. **The proxy examples forwarded `Cookie` and `Authorization` to chatd.**
   chatd never reads them, but they belong to the other services of the same
   host name. Both examples now remove them.

Looked at and found sound: the line parser and the text rules (strict UTF-8,
allowed characters, sizes), `X-Forwarded-For` handling, the Origin check, the
handshake and pending limits, the bounded tables, the operator console's
output, use of connections after `drop()` inside the room.

## 2. Plan, and what has been built of it

### 2.1 Somebody with many addresses fills the room

The room has 64 seats, 3 per source, and 16 places for connections that have
not said hello. About 22 addresses fill every seat for as long as they like;
about 20 that reconnect in a loop keep the hello places busy, and then nobody
can join. An IPv6 customer often has a /56 or /48, which is 256 or 65536 of
our /64 sources. The operator's `lock` does not help: it locks the attacker in.

| | Alternative | Cost |
| --- | --- | --- |
| A | **Seats go to people who talk.** A member who has typed nothing for N minutes is the first to be removed when the room is full and somebody new arrives; hello places are per source (2) as well as global. | small, in `ChatRoom`, pure and testable |
| B | **Wider IPv6 groups when under pressure**: count /56 (or /48) as one source when one such range holds more than a few sources. | small to medium |
| C | **A cost to join**: a proof-of-work answer in `hello` (the client computes for a second), or a question a script cannot answer. | medium; a protocol change, and every client (web, `mattrix-chat`) must follow |

Recommendation: **A, then B**. They cost honest visitors nothing. C only if
the room is attacked in practice.

**Built: A and B.** In a full room a newcomer gets the seat of a member who
has never posted (the one here longest, nobody newer than 30 s), else of the
one whose last post is oldest if it is over 10 minutes old; a room of people
who talk is full (`RoomConfig::seatGrace`, `seatHold`). One source holds at
most two connections that have not said hello. B is a fixed cap, not one that
reacts to pressure: at most 8 connections from one IPv6 /48
(`--max-per-network`). To reach a silent newcomer before they post, an attacker
now needs some hundreds of sources in many /48s instead of twenty. Not built: C.

### 2.2 Nobody is watching the room

The only tool is the console on the server (`podman attach`). Unattended, the
room has silent limits and nothing else; a message lives up to 45 minutes.

| | Alternative | Cost |
| --- | --- | --- |
| A | **Open only when watched**: the room starts locked; `unlock` when you are there, an automatic `lock` after N hours. Visitors see "the room is closed for now". | small |
| B | **Members can hide what they see**: `/hide NAME` in the client (local only, no server change), so one pest cannot spoil it for everybody. | small, client only |
| C | **A remote operator**: the console over a Unix socket, reached through ssh from a phone, plus a line to the operator when the room goes from empty to occupied. | medium |
| D | **Word lists and automatic removal.** | medium, never right, and it must be kept up |

Recommendation: **A and B first, C when the room is used.** Not D.

**Decided: the room is never watched, so not A.** **Built: B**, `/hide NAME`
(and `/unhide`, `/hide` alone lists): the person's live text, messages and
coming and going are no longer shown in that client, a rename does not bring
them back, nobody is told. What an unwatched room still has: the silent limits
(rates, violations, short bans), the 45 minute life of a message
(`--ttl-minutes` makes it shorter), text only, and each visitor's own `/hide`.
What it does not have: anybody who removes a message for everybody. Open: C,
if that is ever wanted.

### 2.3 The limits are compiled in

`maxPerSource` (3), `maxConnections` (64) and the rest of `RoomConfig` cannot
be changed without a build. A family, an office or a campus behind one address
gets three seats and one shared message budget, and one member's ban hits all.

Alternatives: keep 3; raise to 6; flags (`--max-per-source`,
`--max-connections`, `--ttl-minutes`). Recommendation: **flags**, default
unchanged, and the compose file passes them from variables.

**Built:** `--max-connections`, `--max-per-source`, `--max-per-network`,
`--ttl-minutes`; compose variables `CHAT_MAX_CONNECTIONS`,
`CHAT_MAX_PER_SOURCE`, `CHAT_MAX_PER_NETWORK`, `CHAT_TTL_MINUTES`.

### 2.4 Mistakes that are not attacks count as violations

Asking for a name that is taken is a violation; five in a minute ban the whole
address for five minutes. With names compared by skeleton, an honest person
can hit this by trying variations. Alternatives: leave it; do not count
`name-taken`; count it at half weight. Recommendation: **do not count it**
(the 5 s hello deadline bounds that loop before a join, the 10 s between renames after it), and make
automatic bans hit the connection's source only for repeated protocol errors.

**Built:** a taken name (at hello or at a rename) is no violation; a refused
rename uses up the rename. Other violations are as before.

### 2.5 Links in messages

Text is plain, but a terminal that finds URLs makes them clickable, and the
demo opens links (see LINKS.md). A visitor can post a link that looks like the
site's own. Alternatives: leave it; never linkify chat output; show the host
of a link before it is opened. Recommendation: **check what the demo does
with a URL inside chat output and, if it is clickable, show the host first**
(the terminal's rule, not the chat's).

### 2.6 What else lives on the same host

If the chat shares a machine, a proxy and a host name with a service that
gives a shell, the chat's proxy configuration is part of that service's
attack surface (limits, logs, TLS settings, a mistake in a `location`).

| | Alternative |
| --- | --- |
| A | Same host name, a path (today). Simplest; one certificate. |
| B | **Its own host name** (`chat.` something) on the same machine: separate cookies by construction, separate limits and logs, and it can move later without touching the page. |
| C | Its own small machine (a cheap virtual server). Also solves 2.7. |

Recommendation: **B now, C if the room becomes popular.** The address in the
demo is then a build setting, not a constant in `web/main.cpp`.

**Built:** the address is `-DMATTERM_CHAT_URL=wss://host/path` in the web
build, taken by the Pages workflow from the repository variable
`MATTERM_CHAT_URL`; the source and the example proxy files name no real host.
**For the owner:** set that variable before the next Pages build (without it
the demo has no chat, and the workflow warns), and the host name itself (DNS,
certificate, a `server` block of its own) is work on the server.

### 2.7 Floods that no program on the server can stop

A server on a home connection shows that connection's address to everybody,
and a flood takes the whole household offline. Alternatives: accept it; a
proxy service in front that carries WebSocket (then `--trust-proxy` must
accept that service's address ranges and its own header, which chatd cannot
do today: one exact address only); a small rented server (2.6 C).
Recommendation: **decide together with 2.6**; if a proxy service is chosen,
"trusted proxy ranges" is a medium change in `ProxySource` with its own tests.

### 2.8 Seeing what happens without keeping addresses

chatd logs nothing, by design. For an open room the operator still wants to
know that it is alive and whether it is being abused. Plan: a line of counters
to stderr every N minutes (connections, joined, refused by each cap, bans,
violations; **no names, no addresses, no text**), and the same numbers in
`stats`. Small.

### 2.9 Test under sanitizers, and fuzz the two parsers that face the network

`MATTERM_SANITIZE` exists but the chat tests do not run under it in CI. Run
once by hand in this pass (`chat`, `chatd`, `chatd_security`, the `chat_fix_*`
suites): no report from chatd or the room; one dangling pointer in a test
(`chatd_test`, fixed). Two things to know for the CI job: with GCC 12 on a
recent kernel a sanitized program sometimes dies at startup before any test
runs (address-space randomization; lower `vm.mmap_rnd_bits` or use a newer
compiler), and the soak test's memory bound does not hold under the
sanitizer's own bookkeeping, so it stays out of that job. Plan:
a CI job that builds the chat targets with address and undefined-behavior
sanitizers and runs `ctest -R chat`; a fuzz target for `parseClientLine` plus
`ChatRoom::line`, and one that feeds bytes to a `WsSession` over a socket
pair. Medium. This is the item that speaks to "run code on the host".

**Built:** `test/fuzz/` (README there): `chatroom_fuzz` (the room, both
parsers and the client, with the room's promises checked after every step)
and `chatd_ws_fuzz` (chatd over loopback: raw bytes, bytes after a correct
upgrade, correctly framed messages). Both run as ordinary tests with a
seed-driven driver (`chat_fuzz_room`, `chat_fuzz_ws`) and were run here under
the sanitizers without a finding. `.github/workflows/chat-sanitize.yml` runs
the chat tests under the sanitizers and both targets under libFuzzer for five
minutes each, weekly and when the chat changes. **Unverified:** the libFuzzer
build and the workflow itself (no clang runtime here); the first run on
GitHub will tell.

### 2.10 Keeping it patched

The image is built from a floating Debian tag and links Boost and glibc
statically: a fix in either reaches chatd only when the image is rebuilt.
Plan: rebuild on a schedule (monthly) and on security notices for Boost.Beast
and nginx; note the Boost version in the image's labels. Small, operational.

### What is left

1. Section 3 (the checklist), on the server.
2. The repository variable `MATTERM_CHAT_URL`, and a first run of the
   `chat-sanitize` workflow.
3. 2.6 and 2.7 as one decision (own host name; where the server stands).
4. 2.5 (links), 2.8 (counters) and 2.10 (rebuilds): not started.

## 3. Checklist on the server (cannot be tested here)

1. **The proxy address.** Connect once from a phone on mobile data and once
   from home; `list` on the console must show two different, real addresses.
   If both show the same internal address, `CHAT_PROXY_IP` is wrong: chatd's
   log (`podman logs chatd`) names the address to use.
2. **chatd is reachable through the proxy only**: from another machine, the
   chat port itself must refuse; only 443 answers.
3. **The container is what the compose file says**: `podman inspect chatd`
   shows read-only, no capabilities, user 65532, the memory and process
   limits, and no mounts.
4. **`nginx -t`** passes with the example's limits, and a request to any other
   path gives 404.
5. **The Origin list** has the pages that use the chat and nothing else.
6. **Updates**: the host installs security updates by itself; the image has a
   rebuild date you know.
7. **Logs**: the proxy's access log for the chat is off, and its error log is
   rotated (addresses live there).
