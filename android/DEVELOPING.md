# matterm on Android: building and inner workings

For developers. How to use the app is in [README.md](README.md); publishing it in
[RELEASING.md](RELEASING.md); the plan behind it in docs/ANDROID_PLAN.md.

The app is `app/mobile/main.cpp` (with `app/mobile/filetransfers.*` and `app/mobile/android.*`), on
the ssh link in `src/mobile/` and the desktop's terminal window (`app/support/terminalwindow.*`).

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

## How the parts work

- **Connecting**: the app runs one script on the computer that finds matmux, its daemon's version and
  the system (`src/mobile/remotescript.h`), installs or updates matmux and matterm-daemon in
  `~/.local/share/matterm/bin` when needed. Updates are automatic when the selected matmux is in
  that directory, regardless of whether the mobile app, desktop installer or `tools/update-local.sh`
  put it there. The probe checks matmux's path, not installer provenance. A matmux outside that
  directory, or no matmux, requires confirmation before installing the app's copy in the shared
  directory. It then starts the daemon with `matterm-daemon --ensure --take-over --print-socket`. That
  gathers older daemons' terminals into the new daemon and stops old ones without terminals
  (`src/daemon/tidy.h`, docs/tasks/daemon-handover.md); its stderr lines show as status lines.
- **Coming back**: when the connection is lost the app connects again at once, then after 2, 4, 8 ...
  up to 30 seconds; the terminal is attached again from where its output stopped (the daemon sends
  only the rest). Back from the background the app checks the connection at once. A resume file in
  the app's data remembers the computer and terminal for when Android ended the app.
- **Files**: the daemon's file messages (docs/PROTOCOL.md, control 1.3.8) on a control connection of
  their own through the ssh link (`src/mobile/filesession.h`); Android's file picker hands the app a
  file descriptor (`MattermActivity.pickDocument`).
- **The background**: `ConnectionService`, a foreground service with a notification, keeps the
  process alive while connected; the connection itself runs on the ssh link's own thread.
- **Scrolling**: fractional rows drawn at whole pixels; a throw from the finger's own event times
  (`src/frontend/fling.h`). SDL's renderer rescales finger events by its viewport of the moment,
  from the thread that sends them, while the window draws with other viewports: the window keeps
  each finger's position in an event filter that runs first (`keepFingerPosition` in
  `app/support/terminalwindow.cpp`; the whole story in docs/SDL2_TOUCH_VIEWPORT_RACE.md). The scroll record's format is described in
  `src/frontend/scrollrecord.h` (its "A" rows are Android's own MotionEvents, from `MattermSurface`).
- **Fonts**: characters JetBrains Mono lacks come first from the Noto symbol fonts shipped beside it,
  then from the phone's own fonts (/system/fonts), colour emoji too, one cell wide for now.
- **Limits**: a local forward listens on the phone's 127.0.0.1 only; a remote one asks the computer
  for `localhost` (sshd's GatewayPorts decides what else). A network change is noticed by the
  keepalive (every 30 seconds while quiet) or the next keys, not by Android's connectivity
  callback. The key is in the app's private storage, not the Android Keystore. Doze (screen off for
  long) may still stop the network; the app takes no wake lock.
