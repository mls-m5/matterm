# matterm on Android: the details

Everything the app does, for when you want to know. The short version is in [README.md](README.md).

## The list of computers

The app starts with a list of computers:

- `n` adds a computer. It asks for the host (a name or an address), the user and the port, then:
  - a **jump host** to go through, if the computer is not reachable directly (`-` for none);
  - what to show: `t` the computer's terminals (the default), `m` matmux in one terminal, `s` a
    plain shell;
  - **ports to forward**, like ssh's `-L` and `-R`: `L8080:localhost:80` lets the phone's browser
    open `localhost:8080` and reach port 80 on the computer; `R9000:localhost:8000` goes the other
    way. `-` for none.
- `e` edits a computer, `x` deletes one, its number connects.
- `k` shows and copies this phone's public key, to put in `~/.ssh/authorized_keys` on a computer.
- `i` uses a private key you paste in instead of the app's own.
- `p` opens a shell on the phone itself.
- `d` shows a demo.

## Connecting the first time

1. The computer's host key is shown; say yes to trust it.
2. The app logs in with its key, or asks for a password. After a password it offers to add its key
   on the computer, so that no password is needed next time.
3. If matterm is not on the computer (Linux x86_64), the app offers to install it there.

After that, connecting takes you straight to the terminal you used last.

## Using it

- **Tap** the terminal to bring up the keyboard.
- **Drag** to scroll back; let go while moving and it glides on. The ↓ at the bottom right goes back
  to the newest output.
- **Long press** selects a word; drag the handles, or use Copy, Line, Word, All or Paste above it.
- **Pinch** for bigger or smaller text.
- **The extra keys** at the bottom: ≡ (the side menu), Esc, Ctrl, Alt, Tab, arrows, PgUp, PgDn, Cmd
  (the palette), a few symbols, Home and End. Ctrl and Alt stay on for the next key.
- **The side menu** (≡, or swipe from the left edge): the computer's terminals (tap one to show it;
  ● marks one that wrote something in the last few seconds, ▶ the one shown), a new terminal,
  paste, rename or end a terminal, and Disconnect. A name given on the desktop (Rename tab or
  Rename terminal) shows here, and one given here shows on the desktop's tab.
- **Messages** from the app (connecting, a lost connection, reconnecting) appear in a small
  box at the top right while a terminal is shown, and go after a few seconds; they never write
  over what the program in the terminal drew. The side menu's Messages lists them all.
- **The palette** (Cmd): type a few letters of what you want and press Enter. Everything is there:
  other terminals, new, rename, end, paste, select or copy all text, scroll to the top or bottom,
  text size, files, disconnect.

## Files

From the palette:

- **Fetch a file from the computer** lists the folder the terminal is in; choose a file, then where
  on the phone to save it.
- **Send a file to the computer**: choose a file on the phone, then the folder on the computer. A file
  that is already there is replaced only if you say so.

## While using other apps

While connected, the phone shows a quiet notification. The connection then stays up while you use
other apps, so forwarded ports keep working (in the phone's browser, say). Tap the notification to
come back. Android asks once whether the app may show notifications; it works either way.

If Android closes the app anyway, it opens the same computer and terminal again the next time.

## Updating

When the app connects to a computer with an older matterm, it updates it there. The terminals keep
running and are moved over to the new version. Installations in `~/.local/share/matterm/bin` are
updated without asking, including ones you installed yourself with `tools/update-local.sh` or the
desktop client's installer. This directory is shared, not reserved for the mobile app.

If the selected matmux is outside that directory, the app asks before installing its newer copy
in `~/.local/share/matterm/bin`. Installing on a computer without matmux also asks first.

## When scrolling misbehaves

To help find a scrolling problem: choose **Record scrolling** in the palette, scroll until it goes
wrong, then choose **Copy the scroll record** and paste it into a bug report.

## Not done yet

- The Back button closes the app (the terminals stay on the computer).
- Keys typed while the app is reconnecting are not sent.
- One terminal on the screen at a time; no split panes.
- While other apps are in front, a lost connection is only made again, and file transfers only go
  on, once you come back to the app.
