# The page's API

A page made around matterm's web files (a playground, a course page) can add
commands to the demo's pretend shell, share files with it, type command lines,
open editors and make compiler output clickable. Everything here works on the
static demo (`?demo` or `demo.html`, no server); the editors also work with
`matterm-server`. It is for a script on the same page: a page that frames matterm
in an `<iframe>` from another origin cannot reach it.

The files: `index.html` (or `demo.html`), `index.js/.wasm/.data`, `login.js`,
`editors.js`, `host.js`, `style.css`, and `medit/` for the editor (see below).

## Commands and files: `window.mattermHost`

Defined before matterm starts (before `login.js` runs `index.js`; a `<script>`
above `login.js`, or anything that runs first):

```js
window.mattermHost = {
  // Commands of the pretend shell; each is a file in `directory`
  // (default /usr/local/bin), so which, ls, Tab, help and man know it.
  commands: [{ name: "matsprak", summary: "the compiler", directory: "/usr/local/bin" }],
  // Files in the first state (and again after `reset`); relative to the
  // user's home directory.
  files: [{ path: "examples/hello.msp", data: "print \"hi\"\n", mode: 0o644 }],

  // A command runs. `run` belongs to the terminal it was started in.
  start(run) {
    run.args;      // ["matsprak", "run", "main.msp"]
    run.cwd;       // "/home/guest"
    run.columns;   // the terminal's size now (COLUMNS, LINES)
    run.rows;
    run.read("main.msp");       // a file's text, a directory's entries
                                // ("name\n", "dir/\n"), or null
    run.write("text\n");        // output; ANSI escapes pass through
    run.wantInput(true);        // typed lines go to onInput (false: no more)
    run.onInput((text, eof) => {});   // "line\n"; Ctrl-D: the partial line,
                                      // or ("", true) at the end
    run.onInterrupt(() => {});        // Ctrl-C
    run.onResize((columns, rows) => {});
    run.exit(0);                // the end; the code becomes $?
  },

  reset() {},                   // `reset` restored the first files
  openLocation(where) {},       // optional, see "Source locations"
};
```

- Output and the exit can come at any time after `start` (from a Web Worker's
  messages, say). After `exit` the run's functions do nothing.
- One command runs at a time in a terminal. The rest of the command line runs
  after it: `matsprak build && ./a.out; echo $?`.
- A command's output goes to the terminal; `> file` does not catch it.
- Without input on, typed keys are ignored while it runs (Ctrl-C still reaches
  `onInterrupt`; the command still has to call `exit`).
- `start`, `onInput`, `onInterrupt`, `onResize`, `reset` and `openLocation` are
  called from a `setTimeout`, never from inside the terminal's frame.

## The page's functions: `window.matterm`

```js
matterm.typeLine("matsprak run main.msp"); // typed at the prompt of the focused
                                           // terminal and run (a Run button);
                                           // waits for the prompt
matterm.writeFile("main.msp", text);       // null, or why not; makes folders
matterm.writeFile("a.out", program, {mode: 0o755}); // runnable: ./a.out
matterm.chmod("a.out", 0o755);             // the shell has chmod too
matterm.removeFile("old");                 // a file or a whole folder
matterm.readFile("main.msp");              // text, entries, or null
matterm.size();                            // {columns, rows} of the focused terminal
const editor = await matterm.openEditor(path, text, options); // below
```

Paths are relative to the shell's directory (the home directory at first). Files
are written in every terminal of the page, so they stay the same everywhere.

A program a page's compiler builds is a file `#!builtin host NAME ARGS` (NAME one
of the page's commands) with the x bit: `./a.out more` then runs NAME with ARGS
and `more`, as if typed. Such a file can only start the page's own commands and
matterm's built-in programs, which the user can type anyway. Command names are
letters, digits and `._+-` (`c++`, `g++`).

## How the demo starts: `window.mattermStartOptions`

```js
window.mattermStartOptions = {
  intro: false,            // no opening animation (?nointro)
  reveal: false,           // output at once, not typed out (?noreveal)
  command: "cat README",   // typed at the first prompt (?cmd=)
  title: false,            // matterm leaves document.title alone
};
```

Set before matterm starts, like `mattermHost`. The address still wins: `?intro`
and `?reveal` bring back what the page turned off, `?cmd=` replaces its command.

## Editors: `matterm.openEditor`

medit over a pane of matterm's window: docs/EDITOR.md. By default beside the
terminal, the window wider and split in the middle; on a phone or a narrow
window a tab of its own. `options.where`: `"right"`, `"below"` or `"tab"`;
everything else goes to medit (`keymap: "vim"`, ...).

```js
const editor = await matterm.openEditor("main.msp", matterm.readFile("main.msp"));
editor.onSave(text => matterm.writeFile("main.msp", text)); // Ctrl+S
editor.onChange(text => {}); editor.onClose(text => {});
editor.text(); editor.text("new"); editor.goto(12, 5); editor.focus(); editor.close();
editor.medit;   // medit's own editor object (setDiagnostics, cursor, command, ...)
```

- `{element}` instead of `where`: the editor fills an element of the page, sized by
  the page; matterm's layout knows nothing of it.
- `matterm.languageServer({extensions, name, languageId, send})`: a language
  server the page runs (in a Web Worker), for every editor of a file with those
  extensions; resolves with `{receive(message)}` (medit's `languageServer`, as is).
  Register it before the editors it serves.
- medit's own options pass through (`ownDocument`, `readOnly`, `keymap`, ...).
- If the page loaded medit itself (`window.medit`), matterm uses that one.

For a playground:

```js
const editor = await matterm.openEditor("main.msp", text, {
  keys: { "Ctrl+Enter": run, "F5": run }, // the page's, before medit sees them
  escape: "terminal",   // Esc with nothing to cancel: the keyboard to the terminal
});
editor.onEscape(() => {});                 // that Esc, also without `escape`
editor.onOpen(({path, line, column}) => {  // go to definition into another file
  editor.open(path, readLibrary(path), { readOnly: true, at: { line, column } });
});
await editor.open("other.msp", text, { readOnly: false }); // another file, same place
editor.path;                               // the file shown now
```

- `keys`: names like `"Ctrl+Enter"`, `"Shift+Alt+F"`, `"F12"` (modifiers in any
  order, any case); the function runs from a `setTimeout`, and medit does not get
  the key. Ctrl+Q (close) and, with a server, the layout prefix stay matterm's.
- `onOpen` gets the path in the page's names (as given to `openEditor` or `open`,
  without medit's own `/embed/` root), the line and the column from 1. Without a
  handler medit refuses to open another file in an editor of its own document.
- `open` replaces the document in the same place (pane or element) and resolves
  once it is shown; the handlers (onSave, onChange, onOpen, onEscape, keys) stay.
  Going back (Alt+Left) is the page's: it knows what it opened.

## Source locations

Compiler errors, stack traces and debug output print `path:LINE` or
`path:LINE:COLUMN` (any extension). When the page has `openLocation`, or in the
demo when matterm has its editor, Ctrl+click on such text (as on a web address)
opens it:

- with `openLocation(where)`: the page gets `{text, path, line, column}` and moves
  its own editor there;
- without it: matterm opens the file (from the pretend file system) in an editor
  beside the terminal at that line, and Ctrl+S writes it back. A second click on
  the same file goes to the line in the open editor.

Without either, such text is not a link.

## Building

```
git submodule update --init --recursive lib/medit
emcmake cmake -S web -B build-web
cmake --build build-web
```

medit is built in by default from the submodule `lib/medit` (GPL-3.0-or-later,
as matterm). `-DMATTERM_MEDIT=OFF` leaves it out, for a page that embeds matterm
without an editor: no `edit` command, no default for source locations, and
`openEditor` rejects. `-DMATTERM_MEDIT_DIR=<medit's build>/embed` uses a medit
built elsewhere.

## Tests

- `test/fakeos_hostcommand_test.cpp`: the commands, input, Ctrl-C, size, files,
  typed lines and the rest of a line, with a pretend host.
- `test/urllink_test.cpp`: what counts as a source location.
- `web/tools/e2e-host.js URL`: in a headless browser, a page with
  `window.mattermHost` runs its commands, reads a line, gets Ctrl-C and a resize,
  writes, reads and removes files, types a line, and Ctrl+click on a location
  reaches `openLocation` or, without it, opens matterm's editor.

Not tried yet: a phone's keyboard in a command's input, and the playground
itself (matsprak's `ctest -R "web-node|web-browser"`) against this API.
