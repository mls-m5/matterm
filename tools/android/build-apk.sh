#!/bin/sh
# Builds matterm for Android into an APK (android/DEVELOPING.md), with the SDK's own tools and no
# Gradle: CMake with the NDK for the native code, javac and d8 for SDL's Java activity, aapt2
# for the manifest and the assets, then zipalign and apksigner.
#   tools/android/build-apk.sh [--abi ABI]... [--build DIR] [--release] [--crypto NAME]
#                              [--bundle-from DIR | --no-bundle] [--unsigned | --keystore FILE]
#   --abi ABI          arm64-v8a (the default; phones), x86_64 (an emulator); may be repeated
#   --build DIR        the build folder (default: build-android)
#   --release          an optimized build without debug info (default: RelWithDebInfo, stripped)
#   --crypto NAME      libssh's crypto: mbedtls (default, small) or openssl
#   --bundle-from DIR  where the static Linux x86_64 matmux and matterm-daemon the app installs on a
#                      computer without them are (default: built here from this checkout, in
#                      BUILD/linux-x86_64: needs g++, libsodium-dev and libc6-dev on x86_64 Linux)
#   --no-bundle        none: the app then downloads them from the GitHub release of its version
#   --unsigned         no signature (F-Droid signs): BUILD/matterm-unsigned.apk
#   --keystore FILE    sign with this keystore (MATTERM_KEYSTORE_PASSWORD, MATTERM_KEY_ALIAS;
#                      default: ~/.android/debug.keystore, made when missing)
#   --real-package     a build signed with the debug key is "matterm dev"
#                      (se.laserskold.matterm.dev), so that it lives beside the real app with
#                      data of its own; this gives it the real package instead. --unsigned and
#                      --keystore builds always have the real one.
# Needs: ANDROID_HOME (or ~/Android/Sdk) with platforms;android-35, build-tools;35.0.0 and an
# NDK (ANDROID_NDK_HOME, else the newest in $ANDROID_HOME/ndk); a JDK 17 (javac, keytool);
# cmake; python3; the submodules in lib/android; for --crypto openssl also perl, make and curl.
# The version is VERSION's (android/AndroidManifest.xml must say the same, for F-Droid).
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
build=$root/build-android
abis=
config=RelWithDebInfo
crypto=mbedtls
bundle_from=
bundle=build
signing=debug
real_package=no
keystore=$HOME/.android/debug.keystore
while [ $# -gt 0 ]; do
    case "$1" in
        --abi) abis="$abis ${2:?--abi needs an ABI}"; shift 2 ;;
        --build) build=${2:?--build needs a directory}; shift 2 ;;
        --release) config=Release; shift ;;
        --crypto) crypto=${2:?--crypto needs mbedtls or openssl}; shift 2 ;;
        --bundle-from) bundle_from=${2:?--bundle-from needs a directory}; bundle=from; shift 2 ;;
        --no-bundle) bundle=none; shift ;;
        --unsigned) signing=none; shift ;;
        --keystore) keystore=${2:?--keystore needs a file}; signing=release; shift 2 ;;
        --real-package) real_package=yes; shift ;;
        -h|--help) sed -n '2,28p' "$0"; exit 0 ;;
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
    [ -e "$need" ] || { echo "missing: $need (see android/DEVELOPING.md)" >&2; exit 1; }
done
min_sdk=24
target_sdk=35

# The sources: git submodules in lib/android at pinned releases (SDL2 2.30.9, SDL2_ttf 2.22.0 with
# its FreeType, libssh 0.11.1, mbedTLS 3.6.2, libpng 1.6.44), so that nothing is downloaded while
# building (F-Droid builds offline). Only --crypto openssl downloads its source (checked by SHA-256).
src=$root/lib/android
for need in SDL/CMakeLists.txt SDL_ttf/external/freetype/CMakeLists.txt libssh/CMakeLists.txt \
            mbedtls/framework/CMakeLists.txt libpng/CMakeLists.txt; do
    [ -f "$src/$need" ] || { echo "missing $src/$need: git submodule update --init --recursive lib/android" >&2; exit 1; }
done
sdl=$src/SDL
ttf=$src/SDL_ttf
deps=$build/_deps
mkdir -p "$deps"
if [ "$crypto" = openssl ]; then
    if [ ! -d "$deps/openssl-3.0.15" ]; then
        archive=$deps/openssl-3.0.15.tar.gz
        sum=23c666d0edf20f14249b3d8f0368acaee9ab585b09e1de82107c66e1f3ec9533
        if [ ! -f "$archive" ] || ! echo "$sum  $archive" | sha256sum -c --status; then
            echo "downloading openssl-3.0.15"
            curl -sSLf -o "$archive.download" \
                https://github.com/openssl/openssl/releases/download/openssl-3.0.15/openssl-3.0.15.tar.gz
            echo "$sum  $archive.download" | sha256sum -c --status ||
                { rm -f "$archive.download"; echo "checksum mismatch: openssl" >&2; exit 1; }
            mv "$archive.download" "$archive"
        fi
        tar xf "$archive" -C "$deps"
    fi
    export OPENSSL_SOURCE=$deps/openssl-3.0.15
elif [ "$crypto" != mbedtls ]; then
    echo "--crypto: mbedtls or openssl, not $crypto" >&2
    exit 2
fi

# Native code, per ABI.
stage=$build/apk
rm -rf "$stage"
mkdir -p "$stage/lib" "$stage/assets"
strip=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip
for abi in $abis; do
    out=$build/$abi
    ssh=$build/$abi-ssh-$crypto
    "$root/tools/android/build-ssh.sh" "$ndk" "$abi" "$min_sdk" "$ssh" "$crypto"
    png=$build/$abi-png
    if [ ! -f "$png/lib/libpng16.a" ]; then
        rm -rf "$png.build"
        cmake -S "$src/libpng" -B "$png.build" -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
            -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-$min_sdk -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
            -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF \
            -DCMAKE_INSTALL_PREFIX="$png" >/dev/null
        cmake --build "$png.build" -j"$(nproc 2>/dev/null || echo 4)" >/dev/null
        cmake --install "$png.build" >/dev/null
        rm -rf "$png.build"
    fi
    cmake -S "$root/android" -B "$out" -DCMAKE_BUILD_TYPE=$config -DMATTERM_LIBSSH_PREFIX="$ssh" \
        -DMATTERM_RELEASE="$(tr -d ' \n' < "$root/VERSION")" \
        -DMATTERM_PNG_PREFIX="$png" \
        -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-$min_sdk \
        -DMATTERM_SDL2_SOURCE="$sdl" -DMATTERM_SDL2_TTF_SOURCE="$ttf" \
        >/dev/null
    cmake --build "$out" --target SDL2 matterm-mobile -j"$(nproc 2>/dev/null || echo 4)"
    mkdir -p "$stage/lib/$abi"
    "$strip" -o "$stage/lib/$abi/libSDL2.so" "$out/SDL2/libSDL2.so"
    "$strip" -o "$stage/lib/$abi/libssh.so" "$ssh/lib/libssh.so"
    # The same libraries with their symbols, for ndk-stack (android/DEVELOPING.md "When it crashes").
    mkdir -p "$build/symbols/$abi"
    cp "$out/SDL2/libSDL2.so" "$out/matterm/libmain.so" "$ssh/lib/libssh.so" "$build/symbols/$abi/"
    "$strip" -o "$stage/lib/$abi/libmain.so" "$out/matterm/libmain.so"
    # The font, read through SDL_RWFromFile from the APK's assets (app/support/fontpath.cpp).
    cp -r "$out/matterm/assets/." "$stage/assets/"
done

# What the app installs on a computer without matmux (src/mobile/remotescript.h): the static
# Linux x86_64 programs under versioned names, as tools/update-local.sh names them.
if [ "$bundle" = build ]; then
    # From this checkout: the two programs only, static (as --daemon-install copies them).
    bundle_from=$build/linux-x86_64
    cmake -S "$root" -B "$bundle_from" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
        -DMATTERM_BUILD_APP=OFF -DMATTERM_BUILD_DEMO=OFF -DMATTERM_BUILD_RENDERER=OFF \
        -DMATTERM_BUILD_MATTRIX=OFF -DMATTERM_BUILD_CHATD=OFF -DMATTERM_BUILD_SERVER=ON \
        -DMATTERM_STATIC_DAEMON=ON >/dev/null
fi
if [ "$bundle" != none ]; then
    if [ -f "$bundle_from/CMakeCache.txt" ]; then
        # A build folder: the programs as of this checkout.
        cmake --build "$bundle_from" --target matmux matterm-daemon -j"$(nproc 2>/dev/null || echo 4)" >/dev/null
    fi
    mkdir -p "$stage/assets/daemon"
    : > "$stage/assets/daemon/manifest"
    for program in matterm-daemon matmux; do
        file=$bundle_from/$program
        if [ ! -x "$file" ] || ldd "$file" >/dev/null 2>&1; then
            echo "no static $file: the app cannot install matmux (build it, or --no-bundle)" >&2
            exit 1
        fi
        suffix=$("$file" --version | sed -n 's/^[a-z-]* \([0-9]*\.[0-9]*\.[0-9]*\)+\([0-9a-f]\{8\}\).*$/\1-\2/p')
        [ -n "$suffix" ] || { echo "$file --version: no version with a build hash" >&2; exit 1; }
        cp "$file" "$stage/assets/daemon/$program"
        echo "$program-$suffix $program $program" >> "$stage/assets/daemon/manifest"
    done
fi
# The licenses of what the APK carries.
mkdir -p "$stage/assets/licenses"
cp "$sdl/LICENSE.txt" "$stage/assets/licenses/SDL2.txt"
cp "$ttf/LICENSE.txt" "$stage/assets/licenses/SDL2_ttf.txt"
cp "$ttf/external/freetype/docs/FTL.TXT" "$stage/assets/licenses/FreeType.txt"
cp "$src/libssh/COPYING" "$stage/assets/licenses/libssh.txt"
cp "$src/libpng/LICENSE" "$stage/assets/licenses/libpng.txt"
case "$crypto" in
    mbedtls) cp "$src/mbedtls/LICENSE" "$stage/assets/licenses/mbedtls.txt" ;;
    openssl) cp "$deps/openssl-3.0.15/LICENSE.txt" "$stage/assets/licenses/openssl.txt" ;;
esac

# SDL's activity and ours, as Java 8 class files for d8.
mkdir -p "$stage/classes"
find "$sdl/android-project/app/src/main/java" "$root/android/java" -name '*.java' > "$stage/sources.txt"
javac -nowarn -encoding UTF-8 --release 8 -classpath "$platform" -d "$stage/classes" @"$stage/sources.txt" 2>&1 |
    grep -v '^warning: \[options\]\|^Note: \|^[0-9]* warnings\?$' >&2 || true
[ -f "$stage/classes/se/laserskold/matterm/MattermActivity.class" ] || { echo "javac failed" >&2; exit 1; }
"$tools/d8" --release --min-api $min_sdk --lib "$platform" --output "$stage" \
    $(find "$stage/classes" -name '*.class')

# The manifest, the resources and the assets; then the code and libraries added.
# VERSION (major.minor.patch) and its code major*1000000 + minor*1000 + patch, which the manifest
# says too (F-Droid reads them there).
version_name=$(tr -d ' \n' < "$root/VERSION")
case "$version_name" in
    [0-9]*.[0-9]*.[0-9]*) ;;
    *) echo "VERSION: not major.minor.patch: $version_name" >&2; exit 1 ;;
esac
version_code=$(echo "$version_name" | awk -F. '{ print $1 * 1000000 + $2 * 1000 + $3 }')
grep -q "android:versionName=\"$version_name\"" "$root/android/AndroidManifest.xml" &&
    grep -q "android:versionCode=\"$version_code\"" "$root/android/AndroidManifest.xml" ||
    { echo "android/AndroidManifest.xml: versionName must be $version_name and versionCode $version_code (tools/release.sh)" >&2; exit 1; }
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
# A development build lives beside the real app: its own package (and so its own data, computers
# and key) and its own name under the icon. The Java classes keep their package (JNI names them).
package=se.laserskold.matterm
if [ "$signing" = debug ] && [ "$real_package" = no ]; then
    package=$package.dev
    sed -i 's|<string name="app_name">matterm</string>|<string name="app_name">matterm dev</string>|' \
        "$stage/res/values/strings.xml"
fi
"$tools/aapt2" compile --dir "$stage/res" -o "$stage/res.zip"
"$tools/aapt2" link -o "$stage/unsigned.apk" -I "$platform" \
    --manifest "$root/android/AndroidManifest.xml" --rename-manifest-package "$package" \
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

"$tools/zipalign" -f -p 4 "$stage/unsigned.apk" "$stage/aligned.apk"
case "$signing" in
none)
    cp "$stage/aligned.apk" "$build/matterm-unsigned.apk"
    echo "$build/matterm-unsigned.apk ($version_name, unsigned)"
    exit 0
    ;;
debug)
    if [ ! -f "$keystore" ]; then
        mkdir -p "$HOME/.android"
        keytool -genkeypair -keystore "$keystore" -storepass android -keypass android \
            -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 \
            -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
    fi
    "$tools/apksigner" sign --ks "$keystore" --ks-pass pass:android --key-pass pass:android \
        --out "$build/matterm.apk" "$stage/aligned.apk"
    ;;
release)
    : "${MATTERM_KEYSTORE_PASSWORD:?the keystore's password}"
    "$tools/apksigner" sign --ks "$keystore" --ks-pass env:MATTERM_KEYSTORE_PASSWORD \
        --ks-key-alias "${MATTERM_KEY_ALIAS:-matterm}" --out "$build/matterm.apk" "$stage/aligned.apk"
    ;;
esac
echo "$build/matterm.apk ($package $version_name, $(du -h "$build/matterm.apk" | cut -f1); install: adb install -r $build/matterm.apk)"
