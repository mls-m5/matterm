#!/bin/sh
# Updates this computer's matmux and matterm-daemon in ~/.local/share/matterm/bin from this
# checkout, the way --daemon-install does it on another computer (docs/REMOTE_DAEMON.md):
# versioned files, the stable names matmux and matterm-daemon pointing at them, old versions
# removed (never one that runs; the newest older one stays as a fallback). Then the new daemon
# takes the terminals over from a running older one; the programs in them keep running.
#   tools/update-local.sh [--build DIR] [--dir DIR] [--no-build] [--no-upgrade]
#   --build DIR    the build folder (default: build)
#   --dir DIR      where to install (default: ~/.local/share/matterm/bin)
#   --no-build     install what is built already
#   --no-upgrade   leave a running daemon alone (the new one is used when it next starts)
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
build=$root/build
dir=${HOME:?}/.local/share/matterm/bin
compile=1 upgrade=1
while [ $# -gt 0 ]; do
    case "$1" in
        --build) build=${2:?--build needs a directory}; shift 2 ;;
        --dir) dir=${2:?--dir needs a directory}; shift 2 ;;
        --no-build) compile=0; shift ;;
        --no-upgrade) upgrade=0; shift ;;
        -h|--help) sed -n '2,11p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1 (try --help)" >&2; exit 2 ;;
    esac
done

if [ "$compile" = 1 ]; then
    # Configure again: the build hash in the version is taken when cmake configures, so a
    # build after a pull without it would carry the old commit's name.
    cmake -S "$root" -B "$build" >/dev/null
    cmake --build "$build" --target matmux matterm-daemon -j"$(nproc 2>/dev/null || echo 4)"
fi

# "matmux 1.3.7+abcd1234-dirty" -> "matmux-1.3.7-abcd1234" (frontend/daemoninstall.h).
name_of() {
    "$build/$1" --version | sed -n 's/^[a-z-]* \([0-9]*\.[0-9]*\.[0-9]*\)+\([0-9a-f]\{8\}\).*$/\1-\2/p'
}

mkdir -p "$dir"
chmod 700 "$dir"
for program in matterm-daemon matmux; do
    [ -x "$build/$program" ] || { echo "no $build/$program (build it, or drop --no-build)" >&2; exit 1; }
    suffix=$(name_of "$program")
    [ -n "$suffix" ] || { echo "$build/$program --version: no version with a build hash" >&2; exit 1; }
    file=$program-$suffix
    # A new name, renamed into place: a process that runs an old file keeps it.
    cp "$build/$program" "$dir/.$file.$$"
    chmod 700 "$dir/.$file.$$"
    mv -f "$dir/.$file.$$" "$dir/$file"
    ln -sfn "$file" "$dir/.$program.$$"
    mv -fT "$dir/.$program.$$" "$dir/$program"
    echo "$program -> $file"

    # Old versions: never one that runs, the newest older one stays.
    real=$(cd "$dir" && pwd -P)
    older=$(cd "$dir" && for f in "$program"-[0-9]*.[0-9]*.[0-9]*-[0-9a-f]*; do
                [ -f "$f" ] && [ "$f" != "$file" ] && echo "$f"
            done | sort -V)
    keep=$(printf '%s\n' "$older" | tail -n 1)
    for f in $older; do
        [ "$f" = "$keep" ] && continue
        running=0
        for p in /proc/[0-9]*/exe; do
            [ "$(readlink "$p" 2>/dev/null)" = "$real/$f" ] && { running=1; break; }
        done
        if [ "$running" = 1 ]; then
            echo "  kept $f (runs)"
        else
            rm -f "$dir/$f" && echo "  removed $f"
        fi
    done
done

if [ "$upgrade" = 1 ]; then
    # The daemon beside the new matmux takes over the newest running daemon when that one is
    # older; with none running, or the same version, nothing changes.
    # It says on stderr what it took over.
    "$dir/matterm-daemon" --ensure --take-over --print-socket >/dev/null
fi
