# An Android app: ssh and coming back after sleep (plan)

Status: phases 1 to 3 built and in use on the owner's phone (android/README.md), with more since:
files to and from the computer, a notification that keeps the connection (and its forwarded ports)
going in the background, coming back to the same terminal after Android ended the app, and the
app updating matterm on the computer. Phase 4 has begun (several computers, F-Droid metadata). Written 2026-12-24 at the owner's request ("start planning an Android app
that supports ssh and reconnects when the phone has been asleep"). Facts marked *to verify* were not
checked against the libraries' documentation or a phone.

## 1. What goes wrong today

The phone uses Termux, `ssh -t ... matmux`, and the daemon on the computer keeps the terminals
(docs/REMOTE_DAEMON.md). When the phone sleeps:

- Android stops the app's network after a while (Doze); a NAT on the way forgets the TCP connection
  after some minutes. The ssh connection is dead, but neither end knows yet.
- On the computer, sshd and `matmux` keep running until a keepalive gives up. Until then the daemon
  sees the terminal as attached by that old client.
- On waking, Termux shows the old screen; typing does nothing until ssh times out (with
  `ServerAliveInterval 15`, `ServerAliveCountMax 2`: about 30 s). Then one logs in again, runs
  `matmux`, and picks the terminal from the list.

Keeping the connection alive through sleep (a foreground service and a wake lock) costs battery and
still fails when the network changes (Wi-Fi to mobile). The plan is the other way: **notice quickly
that the connection is gone, and come back to the same terminal in one step, getting only what was
missed.**

The daemon already does its part: a terminal keeps running with nobody attached, a new attach takes it
over from a stale client, and `Hello.resumeOffset` replays only the output after a given offset
(docs/PROTOCOL.md). Since `7ecbd9f`, `matmux --last` opens the most recently used terminal directly
(also when the stale client still holds it), and the list fits a 45-column screen.

## 2. Three ways

### A. Termux and a reconnect loop (no app; usable now)

A script that logs in again when ssh lost the connection, and stops when you left on purpose. ssh
exits with 255 when the connection failed and with the remote program's code otherwise, so:

```sh
#!/data/data/com.termux/files/usr/bin/sh
# ~/.shortcuts/matmux (Termux:Widget puts it on the home screen)
while :; do
    ssh -t -o ServerAliveInterval=15 -o ServerAliveCountMax=2 you@your-computer matmux --last
    [ $? -eq 255 ] || break   # Ctrl+B d or the program ended: done. 255: lost, again.
    echo "connection lost, again in 2 s (Ctrl+C stops)"; sleep 2
done
```

- Cost: minutes. Works with the jump host as configured in `~/.ssh/config`.
- Limits: the dead connection is still noticed only by the keepalive (up to ~30 s after waking);
  the whole replay comes again each time (`matmux` starts fresh); no extra-keys row beyond Termux's own.
- mosh (UDP, survives sleep and network changes by design) is an alternative carrier for the same
  `matmux --last`, but needs `mosh-server` on the computer and UDP ports reachable through the jump
  host. Not explored.

### B. The browser client as an installable web app (PWA)

The existing browser client (web/, `matterm-server`) with a manifest: an icon on the home screen, full
screen, no address bar. Reconnect is JavaScript and the WebSocket protocol already resumes.

- Cost: small in code.
- But it needs `matterm-server` reachable from the phone's networks with its login, which is a security
  surface of its own (docs/SECURITY_REVIEW.md, docs/SERVER_CONFIG.md). The browser also suspends
  background tabs, so the reconnect problem is the same, only in JavaScript.

### C. A native app built from matterm's own code (the real app)

matterm's frontend is C++ on SDL2, and SDL2 runs on Android (its `android-project`, NDK). The web build
already shows the core is portable. The app would be matterm itself:

- the same terminal model, renderer, tabs, panes, copy mode and touch handling (web client's
  docs/tasks/touch-gestures.md as the model);
- ssh inside the app (a library, below) instead of the `ssh` program, carrying the daemon protocol over
  a forwarded Unix socket exactly as `sshtunnel.h` does with OpenSSH on the desktop;
- reconnect that knows the protocol: per pane `Hello` with `resumeOffset`, so after sleep only the
  missed output comes.

Cost: the largest by far (an Android build, an ssh library, key storage, the soft keyboard).

**Recommendation:** A now, since it is a script and solves most of the daily annoyance. Then C, in the
phases below. B only if `matterm-server` gets exposed anyway for other reasons.

## 3. Plan for C

### Phase 1: matterm runs on the phone (no network)

Built 2026-12-24: android/DEVELOPING.md. The APK is made by `tools/android/build-apk.sh` with the SDK's own
tools instead of Gradle (no Gradle or plugin downloads, works offline once SDL is fetched); Gradle can
come later if Android Studio is wanted. The touch interface is the demo's `--touch` mode, so it runs on
the desktop too; the row of extra keys is `src/frontend/keybar.h`.

- Android build: NDK + SDL2 (+ SDL2_ttf) with the existing CMake; an APK with the bundled font.
  `arm64-v8a` first.
- Something to show without a server: the demo (src/fakeos) as the first screen.
- Input: the soft keyboard through `SDL_StartTextInput`, an extra-keys row (Esc, Ctrl, Alt, Tab,
  arrows, PgUp/PgDn), touch scroll and pinch zoom ported from the web client.
- Done when: it installs on the owner's phone, the demo runs, typing and scrolling work in portrait
  and landscape, rotation reflows.

### Phase 2: ssh to the computer's daemon

Built 2026-12-24 as planned: the app speaks the daemon's protocol through ssh. Each connection to the
daemon is a socket pair; the ssh connection's thread joins the other end to a `direct-streamlocal`
channel to the daemon's socket (src/mobile/sshlink.h), so the desktop's client code (ClientSession,
the control messages) runs unchanged on the GUI thread (src/mobile/daemonsession.h). A side menu
(src/mobile/sidemenu.h; the owner chose it over a strip of tabs or a bottom sheet) lists the
terminals; after a lost connection only the missed output comes. Two other ways remain per computer:
`matmux --last` in an ssh PTY, and a plain shell. Ports are forwarded both ways (L and R) per computer.
libssh 0.11 on mbedTLS 3.6 with threads (without them libssh's start fails and the first random number
crashes) or OpenSSL 3.0 (`--crypto openssl`); keys, host keys and installing matmux as planned. The
jump host is a session of the app's own with a direct-tcpip channel (libssh's ProxyJump thread did not
pass the answers back), so it logs in like the computer, password included. A password login offers to authorize the phone's key.


- An ssh library compiled with the NDK. Candidates (*to verify* each point):
  - **libssh** (LGPL-2.1, C): has Unix-socket forwarding (`ssh_channel_open_forward_unix`, the
    `direct-streamlocal` channel the desktop uses through OpenSSH) and reads ProxyJump from a config.
  - **libssh2** (BSD): smaller; whether it does `direct-streamlocal` and jumps is doubtful.
  - **OpenSSH as a bundled program** (as Termux does): the same code path as the desktop
    (`sshtunnel.h` spawns `ssh`), but a process to manage on Android.
- Connection, as on the desktop: run `matterm-daemon --ensure --print-socket` on the computer, then
  open a channel to that socket and speak the daemon protocol over it. Needs a transport for an ssh
  channel next to `UnixSocketChannel`.
- Keys: generated in the app (Ed25519), private key protected with the Android Keystore; the public
  key shown to copy into `authorized_keys`. Host key: trust on first use, the fingerprint shown, a
  changed key refused with a clear message.
- The jump host: the owner reaches the computer through one. Either the library's ProxyJump, or a
  second ssh session to the jump host with a `direct-tcpip` channel carrying the inner one.
- Done when: the app lists the terminals of the daemon (the same list as `matmux`, last used first),
  opens one, and tabs/panes work as on the desktop.

### Phase 3: coming back after sleep

Built 2026-12-24: back in the foreground the app probes the connection (a new channel must be answered
within 4 seconds; also every 30 seconds while quiet); a lost connection is connected again at once and
then with a growing pause, and the same terminal is attached again from its offset (with matmux,
`matmux --last` takes it over). Keys typed meanwhile are not
sent. Android's connectivity callback is not used.


- On returning to the foreground (`SDL_APP_DIDENTERFOREGROUND`) and on a network change
  (Android's connectivity callback, through JNI): probe the connection with a ping and a short
  deadline (about 1.5 s) instead of waiting for a keepalive.
- Dead: a new ssh session, then each pane attaches again with its `resumeOffset`. The daemon gives
  each terminal to the new connection even if the stale one still holds it. The panes show
  "reconnecting" meanwhile (`AutoReattach` already has the retry steps).
- Keys typed while reconnecting: kept in a small queue and sent after the attach (a password typed
  into a dead connection must not be lost silently), or refused with a visible note. Owner's choice.
- Done when: put the phone to sleep for 10 minutes with `top` running, wake it, and the pane is live
  again within a few seconds without touching anything, showing only the output it missed; the same
  after switching from Wi-Fi to mobile data. Tested by hand on the phone, and as a pure state machine
  in unit tests (like `AutoReattach`).

### Phase 4: daily use

- Several saved computers; the session list per computer; names (`e`) and ending (`x`) as in `matmux`.
- Settings (font size, colours) shared with the desktop's settings.json format.
- Distribution: a signed APK the owner sideloads; F-Droid next (the recipe is in android/fdroid,
  the steps in android/RELEASING.md); Play perhaps later.

## 4. Decisions for the owner

1. Start with A today? (Recommended: yes, it is a script.)
2. For C, which ssh library: libssh (recommended: it has the socket forwarding the design needs),
   libssh2, or a bundled OpenSSH.
3. Should the app also open a plain shell over ssh, without the daemon (a general ssh client), or only
   matterm-daemon terminals? Only daemon terminals keeps it small and gives the reconnect for free.
4. Keys typed while reconnecting: queue or refuse (phase 3).

### Decided (owner, 2026-12-24)

- ssh library: try **libssh** first.
- The app installs the daemon itself when the computer has none, as `--daemon-install` does from the
  desktop: the APK carries a static `matterm-daemon` and `matmux` for **Linux x86_64** (what the owner
  needs now; other architectures later) and copies them over the ssh connection.
- Daemon terminals are the main way. A plain ssh shell (no daemon) is cheap to add later as a fallback:
  an ssh PTY channel feeding a terminal view, but without the reconnect (the shell ends with the
  connection).

## 5. What cannot be tested here

The NDK (r28c), Java 17 and the SDK platform are in the development sandbox. An emulator is not: the
sandbox has no KVM, and there is no phone. Each phase therefore
ends with the owner trying it on the phone; the protocol and state machines get unit tests on the
desktop as usual.
