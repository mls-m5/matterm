#!/bin/sh
# Puts matterm in this user's application menu with its icon: a .desktop file in
# ~/.local/share/applications and the icon in ~/.local/share/icons/hicolor. GNOME on Wayland takes
# a window's icon from the .desktop file that matches it (the window's app id is the program's
# name, matterm), not from the window, so this is what shows the icon there.
#   tools/icon/install-desktop.sh [PATH-TO-MATTERM]     (default: build/matterm of this checkout)
#   tools/icon/install-desktop.sh --remove
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
data=${XDG_DATA_HOME:-${HOME:?}/.local/share}
sizes="16 24 32 48 64 128 256 512"
if [ "${1:-}" = "--remove" ]; then
    rm -f "$data/applications/matterm.desktop"
    for size in $sizes; do rm -f "$data/icons/hicolor/${size}x$size/apps/matterm.png"; done
    echo "removed"
    exit 0
fi
program=${1:-$root/build/matterm}
[ -x "$program" ] || { echo "no program at $program (build it, or give its path)" >&2; exit 1; }
program=$(cd "$(dirname "$program")" && pwd)/$(basename "$program")
case "$program" in *[!A-Za-z0-9_./+-]*) echo "the path has characters a .desktop Exec line would need quoted: $program" >&2; exit 1 ;; esac

for size in $sizes; do
    mkdir -p "$data/icons/hicolor/${size}x$size/apps"
    python3 -I "$root/tools/icon/matterm-icon.py" png "$size" "$data/icons/hicolor/${size}x$size/apps/matterm.png"
done
mkdir -p "$data/applications"
cat > "$data/applications/matterm.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=matterm
Comment=Terminal with tabs, panes and sessions that outlive the window
Exec=$program
Icon=matterm
Terminal=false
Categories=System;TerminalEmulator;
StartupWMClass=matterm
DESKTOP
gtk-update-icon-cache -q "$data/icons/hicolor" 2>/dev/null || true
echo "matterm.desktop -> $program"
