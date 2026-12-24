#!/bin/sh
# Builds matterm for Android into an APK (android/README.md), with the SDK's own tools and no
# Gradle: CMake with the NDK for the native code, javac and d8 for SDL's Java activity, aapt2
# for the manifest and the assets, then zipalign and apksigner.
#   tools/android/build-apk.sh [--abi ABI]... [--build DIR] [--release]
#   --abi ABI     arm64-v8a (the default; phones), x86_64 (an emulator); may be repeated
#   --build DIR   the build folder (default: build-android)
#   --release     an optimized build without debug info (default: RelWithDebInfo, stripped in the APK)
# Needs: ANDROID_HOME (or ~/Android/Sdk) with platforms;android-35, build-tools;35.0.0 and an
# NDK (ANDROID_NDK_HOME, else the newest in $ANDROID_HOME/ndk); a JDK 17 (javac, keytool);
# cmake; python3. Downloads the pinned SDL2 and SDL2_ttf source releases once.
# Signs with ~/.android/debug.keystore (made when missing), so a newer APK installs over an older.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
build=$root/build-android
abis=
config=RelWithDebInfo
while [ $# -gt 0 ]; do
    case "$1" in
        --abi) abis="$abis ${2:?--abi needs an ABI}"; shift 2 ;;
        --build) build=${2:?--build needs a directory}; shift 2 ;;
        --release) config=Release; shift ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1 (try --help)" >&2; exit 2 ;;
    esac
done
[ -n "$abis" ] || abis=arm64-v8a
case "$build" in /*) ;; *) build=$(pwd)/$build ;; esac

sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}}
platform=$sdk/platforms/android-35/android.jar
tools=$sdk/build-tools/35.0.0
ndk=${ANDROID_NDK_HOME:-$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -n 1)}
for need in "$platform" "$tools/aapt2" "$tools/d8" "$tools/zipalign" "$tools/apksigner" \
            "$ndk/build/cmake/android.toolchain.cmake"; do
    [ -e "$need" ] || { echo "missing: $need (see android/README.md)" >&2; exit 1; }
done
min_sdk=24
target_sdk=35

# Pinned sources, checked against their SHA-256.
deps=$build/_deps
mkdir -p "$deps"
fetch() { # name url sha256
    if [ ! -d "$deps/$1" ]; then
        archive=$deps/$1.tar.gz
        if [ ! -f "$archive" ] || ! echo "$3  $archive" | sha256sum -c --status; then
            echo "downloading $1"
            curl -sSLf -o "$archive.download" "$2"
            echo "$3  $archive.download" | sha256sum -c --status ||
                { rm -f "$archive.download"; echo "checksum mismatch: $2" >&2; exit 1; }
            mv "$archive.download" "$archive"
        fi
        rm -rf "$deps/$1.unpack"
        mkdir "$deps/$1.unpack"
        tar xzf "$archive" -C "$deps/$1.unpack"
        mv "$deps/$1.unpack/$1" "$deps/$1"
        rmdir "$deps/$1.unpack"
    fi
}
fetch SDL2-2.30.9 \
    https://github.com/libsdl-org/SDL/releases/download/release-2.30.9/SDL2-2.30.9.tar.gz \
    24b574f71c87a763f50704bbb630cbe38298d544a1f890f099a4696b1d6beba4
fetch SDL2_ttf-2.22.0 \
    https://github.com/libsdl-org/SDL_ttf/releases/download/release-2.22.0/SDL2_ttf-2.22.0.tar.gz \
    d48cbd1ce475b9e178206bf3b72d56b66d84d44f64ac05803328396234d67723
sdl=$deps/SDL2-2.30.9

# Native code, per ABI.
stage=$build/apk
rm -rf "$stage"
mkdir -p "$stage/lib" "$stage/assets"
strip=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip
for abi in $abis; do
    out=$build/$abi
    cmake -S "$root/android" -B "$out" -DCMAKE_BUILD_TYPE=$config \
        -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-$min_sdk \
        -DMATTERM_SDL2_SOURCE="$sdl" -DMATTERM_SDL2_TTF_SOURCE="$deps/SDL2_ttf-2.22.0" \
        -DMATTERM_FONT_CACHE_DIR="$deps/jetbrains-mono-2.304" >/dev/null
    cmake --build "$out" --target SDL2 matterm-demo -j"$(nproc 2>/dev/null || echo 4)"
    mkdir -p "$stage/lib/$abi"
    "$strip" -o "$stage/lib/$abi/libSDL2.so" "$out/SDL2/libSDL2.so"
    "$strip" -o "$stage/lib/$abi/libmain.so" "$out/matterm/libmain.so"
    # The font, read through SDL_RWFromFile from the APK's assets (app/support/fontpath.cpp).
    cp -r "$out/matterm/assets/." "$stage/assets/"
done

# SDL's activity and ours, as Java 8 class files for d8.
mkdir -p "$stage/classes"
find "$sdl/android-project/app/src/main/java" "$root/android/java" -name '*.java' > "$stage/sources.txt"
javac -nowarn -encoding UTF-8 --release 8 -classpath "$platform" -d "$stage/classes" @"$stage/sources.txt" 2>&1 |
    grep -v '^warning: \[options\]\|^Note: \|^[0-9]* warnings\?$' >&2 || true
[ -f "$stage/classes/io/github/mls_m5/matterm/MattermActivity.class" ] || { echo "javac failed" >&2; exit 1; }
"$tools/d8" --release --min-api $min_sdk --lib "$platform" --output "$stage" \
    $(find "$stage/classes" -name '*.class')

# The manifest, the resources and the assets; then the code and libraries added.
version_code=$(git -C "$root" rev-list --count HEAD 2>/dev/null || echo 1)
version_name=$(git -C "$root" rev-parse --short=8 HEAD 2>/dev/null || echo unknown)
# The icon, drawn for each screen density: whole for Android 7, the letters alone for the
# adaptive icon (android/res/mipmap-anydpi-v26) from Android 8.
cp -r "$root/android/res" "$stage/res"
for density in mdpi:48 hdpi:72 xhdpi:96 xxhdpi:144 xxxhdpi:192; do
    mkdir -p "$stage/res/mipmap-${density%:*}"
    python3 -I "$root/tools/icon/matterm-icon.py" png "${density#*:}" \
        "$stage/res/mipmap-${density%:*}/ic_launcher.png"
    python3 -I "$root/tools/icon/matterm-icon.py" foreground $(( ${density#*:} * 9 / 4 )) \
        "$stage/res/mipmap-${density%:*}/ic_launcher_foreground.png"
done
"$tools/aapt2" compile --dir "$stage/res" -o "$stage/res.zip"
"$tools/aapt2" link -o "$stage/unsigned.apk" -I "$platform" \
    --manifest "$root/android/AndroidManifest.xml" \
    --min-sdk-version $min_sdk --target-sdk-version $target_sdk \
    --version-code "$version_code" --version-name "$version_name" \
    -A "$stage/assets" "$stage/res.zip"
python3 -I - "$stage" <<'EOF'
import os, sys, zipfile
stage = sys.argv[1]
with zipfile.ZipFile(os.path.join(stage, "unsigned.apk"), "a", zipfile.ZIP_DEFLATED) as apk:
    apk.write(os.path.join(stage, "classes.dex"), "classes.dex")
    for folder, _, files in os.walk(os.path.join(stage, "lib")):
        for name in sorted(files):
            path = os.path.join(folder, name)
            apk.write(path, os.path.relpath(path, stage))
EOF

keystore=$HOME/.android/debug.keystore
if [ ! -f "$keystore" ]; then
    mkdir -p "$HOME/.android"
    keytool -genkeypair -keystore "$keystore" -storepass android -keypass android \
        -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
fi
"$tools/zipalign" -f -p 4 "$stage/unsigned.apk" "$stage/aligned.apk"
"$tools/apksigner" sign --ks "$keystore" --ks-pass pass:android --key-pass pass:android \
    --out "$build/matterm.apk" "$stage/aligned.apk"
echo "$build/matterm.apk ($version_name, $(du -h "$build/matterm.apk" | cut -f1); install: adb install -r $build/matterm.apk)"
