# matterm on Android

The app (`app/mobile/main.cpp`, docs/ANDROID_PLAN.md phases 1 to 3) logs in to your computers over ssh
inside the app and runs `matmux` there, so the terminals live on the computer and the phone only shows
them. When the connection is lost (the phone slept, the network changed) the app connects again by
itself and comes back to the same terminal.

## Using it

It starts with the list of computers, typed like a shell:

- `n` adds a computer: host (a name or an address), user, port, a jump host (`[user@]host[:port]`, or
  none) and what to run: `m` matmux (the default) or `s` a plain shell (no terminals that stay, no
  coming back). `e` edits one, `x` deletes one, a number connects.
- `k` shows this phone's public key. The app makes an Ed25519 key the first time, in its own private
  storage.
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
4. `matmux --last` runs: the most recently used terminal, or a new one. matmux's list (`Ctrl+B l`),
   names and new terminals work as in any terminal. `Ctrl+B d` leaves matmux: back to the list, the
   terminals keep running.

Escape (or Ctrl+C) stops a connection while it is being made. When the connection is lost, the app says
so and connects again at once, then after 2, 4, 8 ... up to 30 seconds (Enter: now, Escape: stop);
`matmux --last` takes the terminal over from the stale connection and shows it as it is now. Back from
the background, the app checks the connection at once (an answer within 4 seconds) instead of waiting
for its next keepalive (every 30 seconds while quiet).

The phone's interface:

- **Tap** the terminal: the keyboard comes up (again, if it was put away). A program that reads the
  mouse gets the tap as a click.
- **Drag** one finger: scrolls the history (in full-screen programs: arrow keys or wheel steps, as the
  mouse wheel does on the desktop).
- **Long press**, then drag: selects from the word under the finger; lifting the finger copies it.
- **Pinch**: a bigger or smaller font.
- **The row of extra keys** at the bottom: Esc, Ctrl, Alt, Tab, the arrows, PgUp and PgDn. Ctrl and Alt
  hold for the next key (shown reversed); a second tap lets go. Ctrl then `c` sends Ctrl+C.

## Trying it on the desktop

`matterm-mobile` is the same app as a desktop program (built when libssh's development files are
installed, apt `libssh-dev`); `--touch` gives it the phone's interface, `--data DIR` a folder of its
own and `--bundle DIR` the programs to install (`DIR/manifest`: "name link file" per line). Its
`--smoke-test` with `--type` and `--expect` steps drives it without a window. The ssh link itself is
tested end to end against an sshd of the test's own (`mobile_ssh_e2e` in ctest): a shell, the host
key, installing matmux, a lost connection, coming back with `--last`, and a computer that stops
answering.

## Building the APK

`tools/android/build-apk.sh` builds `build-android/matterm.apk` with the SDK's own tools (no Gradle,
no Android Studio):

- CMake with the NDK for the C++: android/CMakeLists.txt builds SDL2 and SDL2_ttf from their pinned
  source releases, `tools/android/build-ssh.sh` builds libssh with its crypto library;
- javac and d8 for SDL's Java activity and `MattermActivity`;
- aapt2 for the manifest, the icon and the assets (the font, the licenses, the programs to install);
- zipalign and apksigner.

The sources are downloaded once and checked against their SHA-256.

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

## Not done yet

- Tried on the desktop and in tests, not yet on a phone or an emulator (there is none here).
- The keyboard and the system bars: from Android 15 an app draws under them and `adjustResize` no
  longer shrinks the window, so `MattermActivity` pads SDL's layout by what they cover (window insets);
  the terminal and the extra keys then stay above the keyboard.
- The Back button: with the keyboard shown it hides the keyboard; without, it closes the app (SDL's
  default). The terminals stay on the computer.
- Keys typed while the app connects again are not sent (they would go to a dead connection).
- A network change is noticed by the keepalive or the next keys, not by Android's connectivity
  callback.
- The key is in the app's private storage, not in the Android Keystore.
- One terminal on the phone at a time; matmux switches between them (no tabs or panes in the app).
- If Android ends the app in the background, it starts again at the list; the terminal is still there
  (choose the computer: `--last`).
