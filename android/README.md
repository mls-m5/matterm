# matterm on Android

The app (`app/mobile/main.cpp`, docs/ANDROID_PLAN.md phases 1 to 3) logs in to your computers over ssh
inside the app and shows the terminals of matterm's daemon there, so they live on the computer and the
phone only shows them. A side menu switches between them. When the connection is lost (the phone
slept, the network changed) the app connects again by itself and comes back to the same terminal,
getting only the output it missed.

## Using it

It starts with the list of computers, typed like a shell:

- `n` adds a computer, asking field by field (Enter keeps what is in brackets):
  - host (a name or an address; a name with å, ä, ö and the like works: it is kept as typed and
    connected to in the form DNS takes, `xn--...`), user, port;
  - **jump host**: `[user@]host[:port]` of a computer to go through (ssh's ProxyJump), `-` for none.
    The app logs in there as on the computer: its host key is asked about the first time, then the
    phone's key, else a password (and the app offers to authorize its key there too);
  - what to run: `t` the computer's terminals in tabs (the default), `m` matmux in one terminal, `s` a
    plain shell (no terminals that stay, no coming back);
  - **ports to forward**, as ssh's `-L` and `-R`, separated by spaces: `L8080:localhost:80` makes the
    phone's `localhost:8080` reach port 80 of the computer (open it in the phone's browser);
    `R9000:localhost:8000` makes the computer's port 9000 reach port 8000 of the phone. `-` for none.
    They work while the computer is connected.

  `e` edits one, `x` deletes one, a number connects.
- `k` shows this phone's public key and copies it, to paste where it is needed. The app makes an
  Ed25519 key the first time, in its own private storage.
- `i` takes a private key pasted in (OpenSSH format, no passphrase) instead of the app's own: paste it
  with the side menu's Paste. It is not shown.
- `p` opens a shell on the phone itself: Android's `/system/bin/sh` in the app's own folder, with the
  phone's own tools (toybox: `ls`, `ps`, `top`, `ping` ...), as the app sees the phone (its sandbox).
  `exit` goes back to the list. For a full Linux environment on the phone, Termux with its sshd
  (`pkg install openssh`, then `sshd`) can be added as a computer: `127.0.0.1`, port `8022`.
- `d` runs the pretend system (the demo).

Connecting the first time:

1. **The host key** is shown (SHA256 fingerprint) and asked about; after a yes it is kept in the app's
   own known_hosts. A changed key stops with a warning, unless you type `yes`.
2. **Logging in**: with the phone's key; when the computer does not take it, a password (not shown as
   you type), and then the app offers to add its key to `~/.ssh/authorized_keys` there, so no password
   is needed next time. Or put the key from `k` there yourself.
3. **matmux**: the app looks for it in `~/.local/share/matterm/bin`, then on `PATH`. When there is none
   and the computer is Linux x86_64, it offers to install its own copy of `matmux` and
   `matterm-daemon` there (the same place and names as `--daemon-install` and `tools/update-local.sh`).
4. The daemon starts there if it is not running (`matterm-daemon --ensure`, as `--daemon-host` does),
   and the most recently used terminal shows (a new one when there is none). With `m`, `matmux --last`
   runs instead (`Ctrl+B l` lists, `Ctrl+B d` leaves).

**The side menu** (≡ at the left of the row of extra keys, a swipe from the left edge, or Ctrl+Shift+M
on the desktop): the computer's terminals, most recently used first (tap one to show it), `+ New
terminal`, then Paste (the clipboard, as if typed), Rename this terminal (the name shows in every
list, also matmux's), End this terminal (a second tap ends its program), Disconnect (back to the list;
the terminals keep running). On the list of computers it pastes. Arrows and Enter work in it too;
Escape or a tap beside it closes it.

**Authorizing the phone's key:** after a password login (on the computer or the jump host) the app
offers to add its key to `~/.ssh/authorized_keys` there. Or copy the key with `k` and paste it in
yourself.

Escape (or Ctrl+C) stops a connection while it is being made. When the connection is lost, the app says
so and connects again at once, then after 2, 4, 8 ... up to 30 seconds (Enter: now, Escape: stop);
in tabs the same terminal is attached again from where its output stopped (the daemon sends only the
rest), with `m` `matmux --last` takes it over and shows it as it is now. Back from
the background, the app checks the connection at once (an answer within 4 seconds) instead of waiting
for its next keepalive (every 30 seconds while quiet).

The phone's interface:

- **Tap** the terminal: the keyboard comes up (again, if it was put away). A program that reads the
  mouse gets the tap as a click.
- **Drag** one finger: scrolls the history (in full-screen programs: arrow keys or wheel steps, as the
  mouse wheel does on the desktop). Lift it while it still moves and the scroll goes on, slowing
  down (src/frontend/fling.h); a touch stops it. Scrolled up, a ↓ at the bottom right goes back to
  the newest output.
- **Long press**: selects the word under the finger (drag on to extend it). Two handles under its
  first and last cell move them; the buttons above it copy it (Copy, then "Copied" shows a moment),
  or select the whole line (Line, also when it wraps: a long key), the word, or All. A tap elsewhere
  lets go.
- **Pinch**: a bigger or smaller font.
- **The rows of extra keys** at the bottom: ≡ (the side menu), Esc, Ctrl, Alt, Tab, the arrows, PgUp and
  PgDn; then Cmd (the palette), `| ~ / - _ $ \``, Home and End. Ctrl and Alt hold for the next key
  (shown reversed); a second tap lets go. Ctrl then `c` sends Ctrl+C.
- **The palette** (Cmd, or Ctrl+Shift+P on the desktop): type a few letters of what to do (the
  desktop palette's search: the letters in order, the best match first, the typed letters bold and
  underlined), Enter or a tap: show another terminal, the next or previous one, a new one, rename or
  end this one, paste, select or copy all text, scroll to the oldest or newest line, larger or smaller
  text, copy the phone's key, the side menu, the connection's messages, disconnect; on the list, connect to a computer. The side menu and the palette uncover
  themselves from the left as they open and close.
- **Files** (palette, terminals mode): *Fetch a file from the computer* lists the folder the terminal
  is in (and the folders under it) in the palette, found by typing; choosing a file asks Android
  where to save it. *Send a file to the computer* asks Android for the file, then which folder (the
  terminal's or one under it); a file that is there already is replaced only after a yes. Both go
  through the daemon (docs/PROTOCOL.md, 1.3.8), on the app's ssh connection.
- **A scroll record** (palette, for a bug report): *Record scrolling*, scroll as when it went wrong,
  then *Copy the scroll record*: the clipboard gets JSON with every finger event (its own time and
  place), what was scrolled by the finger and by a throw, and what each frame showed
  (src/frontend/scrollrecord.h).
- **In the background**: while a connection is up the phone shows a quiet notification ("Connected
  to …", with the forwarded ports), and Android keeps the app going behind other apps: a browser on
  the phone can use the forwarded ports, and the terminal is there when one comes back (tapping the
  notification). Disconnect removes it. From Android 13 the app asks once for leave to show
  notifications; without it the app is kept all the same (the notification is then only in the
  system's list of running apps).
- **Away for a while**: Android may still end the app (it wants the memory, or the app was swiped
  away from the recent apps). The app remembers the computer and the terminal it showed, and connects to them again when it starts;
  after Disconnect it starts on the list.
- **Updating matterm on the computer**: when connecting, a matterm older than the app's is replaced by
  the app's matmux and daemon (the new daemon takes the running terminals over, nothing ends). The copy
  an app installed (~/.local/share/matterm/bin) is updated without a question; a matterm the owner put
  there is replaced only after asking. Older daemons still running there are gathered into the new one
  too (their terminals move over), and old ones without terminals are stopped; the status lines say
  what was done. Only a daemon too old to hand over (before 1.3.6) that still has terminals is left,
  with the line that stops it.

## Trying it on the desktop

`matterm-mobile` is the same app as a desktop program (built when libssh's development files are
installed, apt `libssh-dev`); `--touch` gives it the phone's interface, `--data DIR` a folder of its
own and `--bundle DIR` the programs to install (`DIR/manifest`: "name link file" per line). Its
`--smoke-test` with `--type`, `--menu` and `--expect` steps drives it without a window. The ssh link itself is
tested end to end against an sshd of the test's own (`mobile_ssh_e2e` in ctest): a shell, the host
key, installing matmux, a lost connection, coming back with `--last`, the daemon's protocol through
ssh (listing, attaching, typing), ports forwarded both ways, and a computer that stops answering.

## Building the APK

`tools/android/build-apk.sh` builds `build-android/matterm.apk` with the SDK's own tools (no Gradle,
no Android Studio):

- CMake with the NDK for the C++: android/CMakeLists.txt builds SDL2 and SDL2_ttf, `tools/android/build-ssh.sh`
  libssh with its crypto library, all from git submodules in lib/android at pinned releases
  (`git submodule update --init --recursive lib/android` fetches them once; the build downloads
  nothing, as F-Droid wants);
- javac and d8 for SDL's Java activity and `MattermActivity`;
- aapt2 for the manifest, the icon and the assets (the font, the licenses, the programs to install);
- zipalign and apksigner.

A build signed with the debug key (the default) is **matterm dev**, package
`se.laserskold.matterm.dev`: it lives beside the real app (`se.laserskold.matterm`, what
`--keystore` and `--unsigned` build, F-Droid's), with its own computers, key and known hosts, so that
trying a new build never touches the app in daily use. `--real-package` gives a debug build the real
package (it then replaces a real app only if that one was signed with the same debug key).

Only `--crypto openssl` downloads a source (OpenSSL, checked against its SHA-256).

It needs:

- a JDK 17 (`javac`, `keytool`), CMake 3.23 or newer, python3, curl;
- the Android SDK in `$ANDROID_HOME` (default `~/Android/Sdk`) with these packages, installed with
  `cmdline-tools/latest/bin/sdkmanager`:
  `"platforms;android-35" "build-tools;35.0.0" "ndk;28.2.13676358" platform-tools`;
- the desktop build in `build/` (it is rebuilt first) for the static Linux x86_64 `matmux` and
  `matterm-daemon` the app can install; `--bundle-from DIR` takes them from elsewhere, `--no-bundle`
  leaves them out.

```sh
tools/android/build-apk.sh                    # arm64-v8a, for phones
tools/android/build-apk.sh --abi x86_64       # for an emulator on an x86_64 computer
tools/android/build-apk.sh --crypto openssl   # libssh on OpenSSL instead of mbedTLS
```

**The crypto library** is mbedTLS by default (`libssh.so` about 1.1 MB). `--crypto openssl` builds
libssh on OpenSSL 3.0 instead (as on most desktops; `libssh.so` about 4.2 MB, needs perl and make), should mbedTLS
not do. Both were built here; the APK carries their license texts in `assets/licenses`.

**Licenses:** libssh is LGPL-2.1 and is its own library in the APK (`libssh.so`), so it can be
replaced; mbedTLS is Apache-2.0 (or GPL-2.0-or-later), OpenSSL 3 Apache-2.0, SDL2 and SDL2_ttf zlib,
FreeType FTL, JetBrains Mono OFL.

The APK is signed with `~/.android/debug.keystore` (made when missing). A newer APK installs over an
older one only when both have the same key, so keep that file.

## Installing on a phone

Turn on developer options and USB debugging on the phone, connect it, then:

```sh
$ANDROID_HOME/platform-tools/adb install -r build-android/matterm.apk
```

Or copy the APK to the phone and open it there (Android asks to allow installing from that app).

## When it crashes

Android's log has the reason, with a stack trace for a crash in the C++ (USB debugging on, the phone
connected; `adb` is in the SDK's platform-tools, or `apt install adb`):

```sh
adb logcat -c                                         # empty the log
adb shell am start -n se.laserskold.matterm.dev/se.laserskold.matterm.MattermActivity  # matterm dev
sleep 5
adb logcat -d > crash.txt                             # the log since
grep -nE "AndroidRuntime|DEBUG|libc|SDL|matterm" crash.txt
```

A Java problem shows under `AndroidRuntime` (FATAL EXCEPTION). A native crash shows under `DEBUG`
(signal, backtrace with `libmain.so`, `libssh.so` or `libSDL2.so` and addresses); `ndk-stack` turns the
addresses into files and lines with the unstripped copies `build-apk.sh` keeps in
`build-android/symbols` (they must come from the same build as the APK):

```sh
$ANDROID_HOME/ndk/*/ndk-stack -sym build-android/symbols/arm64-v8a -i crash.txt
```

Characters JetBrains Mono lacks come first from the symbol fonts shipped beside it (Noto Sans Symbols
and Symbols 2: ⏵ ⏺ ⎿ ✓ ★ and the like, which Claude Code and others draw with), then from the phone's
own fonts (/system/fonts: symbols, maths, CJK,
other scripts), colour emoji too (FreeType with libpng), one cell wide for now.

When another window (the desktop, matmux) takes a terminal over, the app says so; Enter takes it back,
getting only what it wrote meanwhile.

## Not done yet

- Tried on the owner's phone, the desktop and in tests; there is no emulator here, so what is new is
  tried on the phone after it is built (lately: files with Android's picker, the background
  notification).
- The Back button: with the keyboard shown it hides the keyboard; without, it closes the app (SDL's
  default). The terminals stay on the computer.
- Keys typed while the app connects again are not sent (they would go to a dead connection).
- A local forward listens on the phone's 127.0.0.1 only; a remote one asks the computer for
  `localhost` (sshd's GatewayPorts decides what else).
- A network change is noticed by the keepalive or the next keys, not by Android's connectivity
  callback.
- The key is in the app's private storage, not in the Android Keystore.
- One terminal on the screen at a time (the side menu switches); no split panes on the phone.
- In the background the connection and its ports go on, but the window does not: a lost connection
  is made again, and files fetched or sent go on, only once the app is in front again. The phone's
  sleep (Doze, screen off for long) may still stop the network; the app takes no wake lock.
