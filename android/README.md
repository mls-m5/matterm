# matterm on Android

Phase 1 of docs/ANDROID_PLAN.md: the pretend system (src/fakeos, the same as `matterm-demo`) as an
Android app, with the phone's way of using a terminal:

- **Tap** the terminal: the keyboard comes up (again, if it was put away). A program that reads the
  mouse gets the tap as a click.
- **Drag** one finger: scrolls the history (in full-screen programs: arrow keys or wheel steps, as the
  mouse wheel does on the desktop).
- **Long press**, then drag: selects from the word under the finger; lifting the finger copies it.
- **Pinch**: a bigger or smaller font.
- **The row of extra keys** at the bottom: Esc, Ctrl, Alt, Tab, the arrows, PgUp and PgDn. Ctrl and Alt
  hold for the next key (shown reversed); a second tap lets go. Ctrl then `c` sends Ctrl+C.

The same interface runs on the desktop with `matterm-demo --touch`, which is how it is tried without a
phone. There is no ssh yet (phase 2).

## Building

`tools/android/build-apk.sh` builds `build-android/matterm.apk` with the SDK's own tools (no Gradle,
no Android Studio): CMake with the NDK for the C++ (android/CMakeLists.txt builds SDL2 and SDL2_ttf
from their pinned source releases, downloaded once), javac and d8 for SDL's Java activity, aapt2 for the
manifest and the font, then zipalign and apksigner.

It needs:

- a JDK 17 (`javac`, `keytool`), CMake 3.23 or newer, python3, curl;
- the Android SDK in `$ANDROID_HOME` (default `~/Android/Sdk`) with these packages, installed with
  `cmdline-tools/latest/bin/sdkmanager`:
  `"platforms;android-35" "build-tools;35.0.0" "ndk;28.2.13676358" platform-tools`.

```sh
tools/android/build-apk.sh                    # arm64-v8a, for phones
tools/android/build-apk.sh --abi x86_64       # for an emulator on an x86_64 computer
```

The APK is signed with `~/.android/debug.keystore` (made when missing). A newer APK installs over an
older one only when both have the same key, so keep that file.

## Installing on a phone

Turn on developer options and USB debugging on the phone, connect it, then:

```sh
$ANDROID_HOME/platform-tools/adb install -r build-android/matterm.apk
```

Or copy the APK to the phone and open it there (Android asks to allow installing from that app).

## Not done yet

- Tried only on the desktop (`--touch`) and as a built, signed APK; not yet on a phone or an emulator.
  Things a phone may show differently: the font size (12 density-independent pixels) and coming back
  from the background.
- The keyboard and the system bars: from Android 15 an app draws under them and `adjustResize` no
  longer shrinks the window, so `MattermActivity` pads SDL's layout by what they cover (window insets);
  the terminal and the extra keys then stay above the keyboard.
- The Back button: with the keyboard shown it hides the keyboard; without, it closes the app (SDL's
  default).
- No icon of its own.
