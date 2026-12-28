#!/bin/sh
# Builds libssh for one Android ABI into PREFIX (android/DEVELOPING.md): libssh.so (LGPL-2.1: a
# library of its own in the APK, so it can be replaced) with its crypto linked in. Called by
# tools/android/build-apk.sh; does nothing when PREFIX already has the result.
#   tools/android/build-ssh.sh NDK ABI MIN_SDK PREFIX CRYPTO
#   CRYPTO   mbedtls (default in build-apk.sh: small) or openssl (OpenSSL 3, as on the desktop)
# The sources: the submodules lib/android/libssh and lib/android/mbedtls (LIBSSH_SOURCE and
# MBEDTLS_SOURCE say otherwise), and for openssl OPENSSL_SOURCE (build-apk.sh fetches it).
set -eu
ndk=$1 abi=$2 min_sdk=$3 prefix=$4 crypto=$5
root=$(cd "$(dirname "$0")/../.." && pwd)
libssh_source=${LIBSSH_SOURCE:-$root/lib/android/libssh}
mbedtls_source=${MBEDTLS_SOURCE:-$root/lib/android/mbedtls}
openssl_source=${OPENSSL_SOURCE:-}
# What a finished build is: the crypto and this script's recipe version (2: mbedTLS with threads;
# 3: libssh reads OpenSSH 10's version; 4: from the submodules; 5: with zlib, for compression).
done_mark="$crypto 5"
[ -f "$prefix/lib/libssh.so" ] && [ "$(cat "$prefix/crypto" 2>/dev/null)" = "$done_mark" ] && exit 0
rm -rf "$prefix"
mkdir -p "$prefix"
work=$prefix.build
rm -rf "$work"
jobs=$(nproc 2>/dev/null || echo 4)
toolchain="-DCMAKE_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake -DANDROID_ABI=$abi
           -DANDROID_PLATFORM=android-$min_sdk -DCMAKE_BUILD_TYPE=Release
           -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_PREFIX=$prefix
           -DCMAKE_FIND_ROOT_PATH=$prefix"

case "$crypto" in
mbedtls)
    # libssh needs mbedTLS with threads (its init fails without, and nothing is seeded: the first
    # random number then crashes). In the configuration header, so that libssh sees it too.
    mkdir -p "$work"
    cp -r "$mbedtls_source" "$work/mbedtls-source"
    for option in MBEDTLS_THREADING_C MBEDTLS_THREADING_PTHREAD; do
        python3 -I "$work/mbedtls-source/scripts/config.py" \
            -f "$work/mbedtls-source/include/mbedtls/mbedtls_config.h" set "$option"
    done
    # shellcheck disable=SC2086
    cmake -S "$work/mbedtls-source" -B "$work/mbedtls" $toolchain \
        -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
        -DUSE_STATIC_MBEDTLS_LIBRARY=ON -DMBEDTLS_FATAL_WARNINGS=OFF >/dev/null
    cmake --build "$work/mbedtls" -j"$jobs" >/dev/null
    cmake --install "$work/mbedtls" >/dev/null
    with="-DWITH_MBEDTLS=ON -DMBEDTLS_ROOT_DIR=$prefix"
    ;;
openssl)
    # OpenSSL's own build, with the NDK's clang (its Configure knows the android-* targets).
    case "$abi" in
        arm64-v8a) target=android-arm64 ;;
        x86_64) target=android-x86_64 ;;
        armeabi-v7a) target=android-arm ;;
        x86) target=android-x86 ;;
        *) echo "no OpenSSL target for $abi" >&2; exit 1 ;;
    esac
    mkdir -p "$work"
    [ -d "$openssl_source" ] || { echo "OPENSSL_SOURCE: no OpenSSL source" >&2; exit 1; }
    cp -r "$openssl_source" "$work/openssl"
    (cd "$work/openssl" &&
        ANDROID_NDK_ROOT=$ndk PATH=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH \
            ./Configure "$target" -D__ANDROID_API__="$min_sdk" no-shared no-tests \
            no-engine no-dso --prefix="$prefix" --libdir=lib >/dev/null &&
        ANDROID_NDK_ROOT=$ndk PATH=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH \
            make -j"$jobs" build_libs >/dev/null &&
        make install_dev >/dev/null)
    with="-DOPENSSL_ROOT_DIR=$prefix -DOPENSSL_USE_STATIC_LIBS=ON"
    ;;
*)
    echo "unknown crypto: $crypto (mbedtls or openssl)" >&2
    exit 2
    ;;
esac

# libssh from a copy with one fix: OpenSSH 10 is OpenSSH (tools/android/libssh-openssh10.py).
cp -r "$libssh_source" "$work/libssh-source"
python3 -I "$(dirname "$0")/libssh-openssh10.py" "$work/libssh-source"

# libssh: a client only. No GSSAPI, server, SFTP, examples or running commands from its
# configuration; ProxyJump works in-process. zlib (Android's own libz) for compression: a replay
# of terminal output shrinks several times on a slow link. Android's C library lacks the old name S_IWRITE.
# shellcheck disable=SC2086
cmake -S "$work/libssh-source" -B "$work/libssh" $toolchain $with -DCMAKE_C_FLAGS=-DS_IWRITE=S_IWUSR \
    -DBUILD_SHARED_LIBS=ON -DWITH_GSSAPI=OFF -DWITH_ZLIB=ON -DWITH_SERVER=OFF -DWITH_SFTP=OFF \
    -DWITH_EXAMPLES=OFF -DWITH_PCAP=OFF -DWITH_NACL=OFF -DWITH_SYMBOL_VERSIONING=OFF \
    -DWITH_EXEC=OFF -DUNIT_TESTING=OFF -DCLIENT_TESTING=OFF -DWITH_DEBUG_CALLTRACE=OFF >/dev/null
cmake --build "$work/libssh" -j"$jobs" >/dev/null
cmake --install "$work/libssh" >/dev/null
echo "$done_mark" > "$prefix/crypto"
rm -rf "$work"
