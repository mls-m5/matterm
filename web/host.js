// The page's commands and files in the demo's pretend system (docs/PAGE_API.md).
// A page that embeds matterm's files defines, before login.js starts index.js:
//
//   window.mattermHost = {
//     commands: [{name: "matsprak", summary: "the compiler", directory: "/usr/local/bin"}],
//     files: [{path: "examples/hello.msp", data: "...", mode: 0o644}],
//     start(run) { ... },          // a command runs: see `run` below
//     reset() { ... },             // `reset` restored the first files
//     openLocation(where) { ... }, // optional: Ctrl+click on path:LINE[:COLUMN]
//   };
//
// `run`: args (the command's name first), cwd, columns, rows; write(text),
// exit(code), read(path), wantInput(on), and the handlers onInput(f(text, eof)),
// onInterrupt(f), onResize(f(columns, rows)). Each run belongs to the terminal
// it was started in.
//
// And on window.matterm: typeLine(line), writeFile(path, text, {mode}),
// removeFile(path), chmod(path, mode), readFile(path), size(), beside
// openEditor (editors.js). How the demo starts: window.mattermStartOptions.
(function () {
  "use strict";
  let demo = false;   // The pretend system runs (no server).
  let medit = false;  // matterm's own editor is built in.
  const runs = new Map(); // demo pane number -> its running command
  const enc = { output: 0, exit: 1, input: 2, line: 3 };

  function host() {
    return window.mattermHost || {};
  }
  function call(name, returns, types, args) {
    const m = window.Module;
    return m && m.ccall ? m.ccall(name, returns, types, args) : null;
  }
  function event(pane, kind, data) {
    call("matterm_host_event", null, ["number", "number", "string"], [pane, kind, String(data)]);
  }
  function fileOp(op, path, text, mode) {
    return call("matterm_host_file", "string", ["number", "string", "string", "number"],
      [op, String(path), String(text), mode]) || null;
  }
  function list(name) {
    const value = host()[name];
    return Array.isArray(value) ? value : [];
  }
  function read(pane, path) {
    const m = window.Module;
    if (!m || !m.ccall) {
      return null;
    }
    const pointer = m.ccall("matterm_host_read", "number", ["number", "string"], [pane, String(path)]);
    if (!pointer) {
      return null;
    }
    const text = m.UTF8ToString ? m.UTF8ToString(pointer) : null;
    m.ccall("free", null, ["number"], [pointer]);
    return text;
  }
  function later(f) {
    setTimeout(function () {
      try {
        f();
      } catch (error) {
        console.error(error);
      }
    }, 0);
  }

  function newRun(pane, args, cwd, columns, rows) {
    const handlers = { input: [], interrupt: [], resize: [] };
    let ended = false;
    const run = {
      args: args,
      cwd: cwd,
      columns: columns,
      rows: rows,
      write: function (text) {
        if (!ended) {
          event(pane, enc.output, text);
        }
      },
      exit: function (code) {
        if (!ended) {
          ended = true;
          runs.delete(pane);
          event(pane, enc.exit, (code | 0).toString());
        }
      },
      read: function (path) { return read(pane, path); },
      wantInput: function (on) {
        if (!ended) {
          event(pane, enc.input, on === false ? "0" : "1");
        }
      },
      onInput: function (f) { handlers.input.push(f); },
      onInterrupt: function (f) { handlers.interrupt.push(f); },
      onResize: function (f) { handlers.resize.push(f); },
      get ended() { return ended; },
    };
    return { run: run, handlers: handlers };
  }

  function fire(pane, name, args) {
    const entry = runs.get(pane);
    if (entry) {
      entry.handlers[name].forEach(function (f) {
        later(function () { f.apply(null, args); });
      });
    }
  }

  // A source location as printed by compilers: path:LINE or path:LINE:COLUMN.
  function parseLocation(text) {
    const m = /^(.*?):(\d+)(?::(\d+))?$/.exec(text);
    return m ? { text: text, path: m[1], line: +m[2], column: m[3] ? +m[3] : 1 } : null;
  }

  // matterm's own editor on a file of the pretend system, beside the terminal;
  // saving writes the file back. One editor per path: a second link reuses it.
  const opened = new Map(); // absolute-ish path -> editor
  function openInEditor(where, pane) {
    const text = read(pane, where.path);
    if (text === null || !window.matterm || !window.matterm.openEditor) {
      return;
    }
    const existing = opened.get(where.path);
    if (existing && !existing.closed) {
      existing.focus();
      if (existing.goto) {
        existing.goto(where.line, where.column);
      }
      return;
    }
    window.matterm.openEditor(where.path, text).then(function (editor) {
      opened.set(where.path, editor);
      editor.onSave(function (saved) { api.writeFile(where.path, saved); });
      editor.onClose(function () { opened.delete(where.path); });
      if (editor.goto) {
        editor.goto(where.line, where.column);
      }
    }, function (error) {
      console.error("matterm: " + error.message);
    });
  }

  // How the demo starts: the address first (?nointro, ?intro, ?noreveal,
  // ?reveal, ?cmd=), then the page's window.mattermStartOptions = {intro,
  // reveal, command, title}, then the defaults (on, on, none, shown).
  function startOptions() {
    const o = window.mattermStartOptions;
    return o && typeof o === "object" ? o : {};
  }
  function query() {
    return new URLSearchParams(location.search);
  }

  // What main.cpp calls.
  window.mattermHostApi = {
    startFlag: function (name) {
      const q = query();
      if (q.has("no" + name)) {
        return false;
      }
      return q.has(name) || startOptions()[name] !== false;
    },
    startCommand: function () {
      const q = query().get("cmd");
      if (q) {
        return q;
      }
      const c = startOptions().command;
      return typeof c === "string" ? c : "";
    },
    // The window's first title (SDL puts it in the tab): the page's own when
    // it keeps it.
    windowTitle: function () {
      return startOptions().title === false ? document.title : "matterm";
    },
    // The terminal's title in the browser's tab, unless the page keeps its own
    // (title: false).
    setTitle: function (text) {
      if (startOptions().title !== false) {
        document.title = text;
      }
    },
    ready: function (isDemo, hasMedit) {
      demo = !!isDemo;
      medit = !!hasMedit;
    },
    commandCount: function () {
      return typeof host().start === "function" ? list("commands").length : 0;
    },
    command: function (i, key) {
      return String(list("commands")[i][key] || "");
    },
    fileCount: function () { return list("files").length; },
    file: function (i, key) { return String(list("files")[i][key] || ""); },
    fileMode: function (i) { return list("files")[i].mode | 0 || 0o644; },
    start: function (pane, joined, cwd, columns, rows) {
      const made = newRun(pane, joined.split("\x1f"), cwd, columns, rows);
      runs.set(pane, made);
      later(function () { host().start(made.run); });
    },
    interrupt: function (pane) { fire(pane, "interrupt", []); },
    input: function (pane, text, eof) { fire(pane, "input", [text, eof]); },
    resize: function (pane, columns, rows) {
      const entry = runs.get(pane);
      if (entry) {
        entry.run.columns = columns;
        entry.run.rows = rows;
      }
      fire(pane, "resize", [columns, rows]);
    },
    reset: function () {
      if (typeof host().reset === "function") {
        later(function () { host().reset(); });
      }
    },
    opensLocations: function () {
      return typeof host().openLocation === "function" || (demo && medit);
    },
    openLocation: function (text, pane) {
      const where = parseLocation(text);
      if (!where) {
        return;
      }
      if (typeof host().openLocation === "function") {
        later(function () { host().openLocation(where); });
      } else if (demo && medit) {
        openInEditor(where, pane);
      }
    },
  };

  // The page's API, beside openEditor (editors.js).
  const api = {
    // Types `line` at the prompt of the focused terminal and runs it, as if
    // typed; waits until the shell is at its prompt.
    typeLine: function (line) { event(0, enc.line, line); },
    // The page's files, the same in every terminal of the demo. null: done;
    // otherwise why not.
    // `options.mode`: its permissions, 0o755 to run it (`./a.out`).
    writeFile: function (path, text, options) {
      const mode = options && options.mode !== undefined ? options.mode | 0 : -1;
      return fileOp(0, path, text, mode);
    },
    removeFile: function (path) { return fileOp(1, path, "", -1); },
    // A file's permissions: 0o755 makes it runnable (a compiler's a.out).
    chmod: function (path, mode) { return fileOp(2, path, "", mode | 0); },
    // A file's text, a directory's entries (one per line, directories end in
    // "/"), or null; relative to the focused terminal's directory.
    readFile: function (path) { return read(0, path); },
    // The focused terminal's size.
    size: function () {
      const v = call("matterm_size", "number", ["number"], [0]) | 0;
      return { columns: v >>> 16, rows: v & 0xffff };
    },
  };
  window.matterm = Object.assign(window.matterm || {}, api);
})();
