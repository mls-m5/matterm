# Editors in the browser window

matterm's web page can show an editor over a pane: [medit](https://github.com/mls-m5/medit)
through its embed API (`medit-embed.js`, medit's docs/embed-design.md). It works on
the static demo (`?demo`, no server) and with `matterm-server`.

Two ways to get one:

- **`edit FILE` in the demo**: the pretend system's `edit` command puts medit over
  the terminal's pane on the file's text. Ctrl+S writes the pretend file, Ctrl+Q
  returns to the shell (and keeps what is in the editor); `medit FILE` is the same.
  `vim FILE` and `vi FILE`
  open the same editor with vim's keys, `nano` and `emacs` with medit's own, each
  after a line that says it is medit. With vim's keys `:w` saves, `:wq` and `:x`
  save and return, `:q` and `:q!` return and leave unsaved changes behind (Ctrl+Q
  keeps them). A note in the editor's corner says how to leave for the first few
  seconds; Ctrl+W is the browser's and closes the tab. Without medit on the page
  these commands do not exist and `vim` and friends keep their old answer.
- **The page's own script**: a pane of its own, beside the focused terminal, below
  it or in a new tab. The page's other functions (commands, files, source
  locations that open in the editor) are in PAGE_API.md.

```js
const editor = await matterm.openEditor("notes.md", "# Notes\n", {
    where: "right",   // default: "right", on a phone "tab"; or "below"
    keymap: "vim",    // anything else is passed to medit.create
});
editor.text();               // the text now
editor.text("new text");     // replaces it
editor.onChange(text => …);  // while typing (medit: at most every 300 ms)
editor.onSave(text => …);    // Ctrl+S
editor.onClose(text => …);   // Ctrl+Q, close(), or its pane closed
editor.goto(12, 5);          // the cursor there
editor.focus();
editor.close();
```

`openEditor` can be called before the terminal has started; it waits. It rejects
when there is no room for another pane or medit cannot be loaded. It is for a script
on the same page (a page made around matterm's files); a page that frames the demo
in an `<iframe>` cannot reach it.

## Keyboard and focus

- The editor that has the keyboard gets every key; the terminal gets none of them.
  Ctrl+Q closes it.
- A click on an editor gives it the keyboard and the layout's focus; a click on a
  terminal takes both back. Moving the focus with the layout keys moves the keyboard
  too.
- With the layout keys on (with a server, not in the static demo), Ctrl+B and the
  key after it go to the layout from inside an editor as well, so the panes can be
  changed without the mouse. Ctrl+B is then not available to medit.

## Building it in

medit is built in by default from the submodule `lib/medit`
(`git submodule update --init --recursive lib/medit`): the web build builds its
`medit-embed` target with the same Emscripten toolchain and copies it to
`site/medit/`. `-DMATTERM_MEDIT=OFF` leaves it out (a page that embeds matterm
without an editor); `-DMATTERM_MEDIT_DIR=<medit's build>/embed` uses a medit
built elsewhere. A page can load medit from elsewhere by setting
`window.mattermMeditScript` to the script's address before the first editor; it
must be allowed by the page's Content-Security-Policy (the server's allows only
its own origin, `'self'`). There is no query parameter for it: a page address
must not be able to load a script.

medit is loaded only when the first editor opens, so a page that never opens one
does not download it (about 2 MB).

## Layout

Beside the terminal (the default on a computer) the framed window grows wider
(`body.editing` in style.css, up to 1800 px) and is split in the middle; its
rounded frame clips both halves. On a phone or a window narrower than 800 px the
editor gets a tab of its own, named after its file, that fills the screen.

## How it works

- `web/editors.js` owns the editors: one `<div class="matterm-editor">` per editor
  inside `#window`, above the canvas, with medit's canvas in it. medit is loaded
  once, on the first editor.
- `web/main.cpp` owns the layout. A pane may show an editor (`WebPane::editor`, its
  id in editors.js): a pane with no terminal (the page's editors), or a terminal's
  pane while its program edits (`editorCover`). Each frame it tells editors.js where
  those panes are (`mattermEditors.place`, only when something moved) and whose pane
  has the focus (`mattermEditors.focus`). A pane that goes away takes its editor
  with it (`mattermEditors.gone`).
- editors.js tells main.cpp when an editor is saved, closed or could not be shown
  (`matterm_editor_event`), when it is clicked (`matterm_editor_focus`), and asks for
  a pane (`matterm_editor_pane`). Keys go to the layout through `matterm_editor_key`.
- SDL listens for keys on the whole window and prevents the default of `keypress`,
  which would keep text from medit's field: editors.js stops key events at medit's
  field, so SDL never sees them.
- The demo's `edit` is a program of the pretend system (`src/fakeos/edit.cpp`) that
  holds the terminal while the editor is shown, through `fakeos::EditorLink` (as the
  chat uses `ChatLink`). Its text is seen only if no editor covers it.

## Tests

- `test/fakeos_edit_test.cpp`: the `edit` command and program with a pretend host.
- `web/tools/e2e-editor.js URL`: in a headless browser on the demo page (a site built
  with `MATTERM_MEDIT_DIR`): `edit` covers the pane, typing reaches medit and not the
  shell, Ctrl+S and Ctrl+Q write the pretend file; `openEditor` makes a pane beside the
  terminal, clicks move the keyboard, the editor follows a resize, `close()` removes
  the pane.

Not tried yet: a phone (touch keyboard into medit's field) and a real server with the
layout keys from inside an editor.
