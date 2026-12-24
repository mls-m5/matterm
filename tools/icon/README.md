# matterm's icon

`matterm-icon.py` draws it from shapes (no image files, no libraries): a dark tile with a lighter rim,
a light `m` and a green block cursor. The cursor is light as well as green, so it stands out without
telling colours apart. Every size is drawn on its own, so small icons stay sharp.

Where it goes:

- **Desktop windows:** the build draws a 64×64 icon into `generated/matterm_icon.h` (needs Python 3;
  without it the windows have no icon) and `app/support/windowicon.cpp` sets it on each window.
- **Menus and the dock:** `tools/icon/install-desktop.sh` writes `matterm.desktop` and the icon into
  `~/.local/share`. GNOME on Wayland shows only that, not the window's own icon.
- **Android:** `tools/android/build-apk.sh` draws the launcher icons, an adaptive icon from Android 8
  (`android/res/mipmap-anydpi-v26`).

Other designs to choose between: `matterm-icon.py preview OUT.png` draws `m`, `>_` and `>_` beside a
split; `--variant prompt` or `--variant panes` (or changing the default in the script) uses another.
