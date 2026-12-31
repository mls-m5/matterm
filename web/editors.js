// Editors in matterm's window (docs/EDITOR.md): medit (its embed API,
// medit-embed.js) drawn over a pane of the terminal window. The terminal
// (main.cpp) owns the layout and tells where each editor is; this file owns the
// editors themselves, their keyboard and the page's API:
//
//   const editor = await matterm.openEditor("notes.md", "text", {where: "right"});
//   editor.text(); editor.text("new"); editor.onChange(f); editor.onSave(f);
//   editor.onClose(f); editor.focus(); editor.close();
//
// An editor is either a pane of its own (openEditor: beside the focused
// terminal, below it or in a new tab) or covers a terminal's pane while a
// program there edits a file (the demo's `edit FILE`). Ctrl+Q closes it; the
// layout keys (Ctrl+B ...) still move between panes.
//
// medit is loaded once, on the first editor, from window.mattermMeditScript
// (default: medit/medit-embed.js next to the page; the build copies it there
// when given MATTERM_MEDIT_DIR).
(function () {
  "use strict";
  const editors = new Map(); // id -> record
  let lastId = 0;
  let loading = null;
  let started = false;   // main.cpp runs (ready() was called).
  let waiting = [];      // openEditor calls made before that.
  let layoutKeys = false; // The layout prefix is on (not in the static demo).
  let armed = false;      // The prefix was pressed in an editor.
  const kinds = { saved: 3, closed: 4, failed: 5 };

  function module() {
    return window.Module && window.Module.ccall ? window.Module : null;
  }
  function call(name, returns, types, args) {
    const m = module();
    return m ? m.ccall(name, returns, types, args) : 0;
  }

  function loadMedit() {
    if (window.medit && window.medit.create) {
      return Promise.resolve(window.medit);
    }
    if (!loading) {
      loading = new Promise(function (resolve, reject) {
        const tag = document.createElement("script");
        tag.src = window.mattermMeditScript || "medit/medit-embed.js";
        tag.onload = function () {
          if (window.medit && window.medit.create) {
            resolve(window.medit);
          } else {
            reject(new Error("medit-embed.js did not define medit"));
          }
        };
        tag.onerror = function () {
          reject(new Error("could not load " + tag.src));
        };
        document.head.appendChild(tag);
      });
      loading.catch(function () {
        loading = null; // A later editor may try again.
      });
    }
    return loading;
  }

  // The editor's hidden text field: medit puts it in the body and names it on
  // its canvas.
  function inputOf(record) {
    const canvas = record.host.querySelector("canvas");
    const id = canvas && canvas.dataset.meditInput;
    return id ? document.getElementById(id) : null;
  }
  function recordForTarget(target) {
    for (const record of editors.values()) {
      if (record.input && record.input === target) {
        return record;
      }
    }
    return null;
  }

  function makeHost(record) {
    const host = document.createElement("div");
    if (record.element) {
      // In the page's own element (openEditor's `element`): it fills it, and
      // matterm's layout knows nothing of it.
      host.style.cssText = "width:100%;height:100%;overflow:hidden";
      record.element.appendChild(host);
      return host;
    }
    host.className = "matterm-editor";
    host.hidden = true; // Until main.cpp places it.
    host.setAttribute("role", "region");
    host.setAttribute("aria-label", "Editor: " + record.path);
    host.addEventListener("pointerdown", function () {
      call("matterm_editor_focus", null, ["number"], [record.id]);
    }, true);
    host.addEventListener("contextmenu", function (event) {
      event.stopPropagation(); // Not the terminal's.
    });
    (document.getElementById("window") || document.body).appendChild(host);
    return host;
  }

  // Keys typed into an editor are the editor's: the terminal (SDL listens on
  // the window) must not also get them, and SDL's preventDefault on keypress
  // would stop the text from reaching medit's field.
  function isolate(record) {
    const input = record.input;
    ["keydown", "keypress", "keyup", "input", "paste"].forEach(function (name) {
      input.addEventListener(name, function (event) {
        event.stopPropagation();
      });
    });
  }

  function start(record) {
    record.host = makeHost(record);
    create(record);
  }

  // medit's editor for the record's path and text, in its place (again after
  // open()). The page's handlers are given to each one.
  function create(record) {
    const made = record.made = (record.made || 0) + 1;
    record.ready = loadMedit()
      .then(function (medit) {
        if (record.closed || made !== record.made) {
          return null;
        }
        const options = Object.assign({}, record.options, {
          path: record.path,
          text: record.text,
        });
        delete options.keys;
        delete options.escape;
        return medit.create(record.host, options);
      })
      .then(function (editor) {
        if (!editor) {
          return null;
        }
        if (record.closed || made !== record.made) {
          editor.destroy();
          return null;
        }
        record.editor = editor;
        if (editor.onEscape) {
          // medit leaves the editor two ways: Escape with nothing to cancel
          // (human keys only) and quit (:q, :q!, :wq, :x, the palette's quit).
          // Quit closes it with what was last saved (:wq saved just before),
          // as vim leaves unsaved changes behind; Ctrl+Q keeps them.
          editor.onEscape(function (event) {
            if (event && event.reason === "quit") {
              setTimeout(function () { finish(record, kinds.closed, "", undefined, true); }, 0);
            } else {
              escaped(record);
            }
          });
        }
        if (editor.onOpen) {
          editor.onOpen(function (where) {
            // In the page's names: medit keeps the documents under its own
            // root, /embed/.
            const place = {
              path: String(where.path || "").replace(/^\/embed\//, ""),
              line: where.line,
              column: where.column,
            };
            record.openHandlers.forEach(function (f) { setTimeout(function () { f(place); }, 0); });
          });
        }
        record.input = inputOf(record);
        if (record.input) {
          isolate(record);
        }
        editor.onChange(function (text) {
          record.text = text;
          record.change.forEach(function (f) { f(text); });
        });
        editor.onSave(function (text) {
          record.text = text;
          record.saved = text;
          record.save.forEach(function (f) { f(text); });
          call("matterm_editor_event", null, ["number", "number", "string"],
            [record.id, kinds.saved, text]);
        });
        if (record.wantFocus) {
          editor.focus();
        }
        if (record.goto && editor.goto) {
          editor.goto(record.goto[0], record.goto[1]);
        }
        return editor;
      });
    record.ready.catch(function (error) {
      finish(record, kinds.failed, String(error && error.message || error));
    });
  }

  // The editor's end, whoever ends it: the visitor (Ctrl+Q), the page
  // (close()), the terminal (its pane closed: gone()) or a failed load.
  // `tell`: the terminal is told (not when it asked).
  function finish(record, kind, reason, tell, discard) {
    if (record.closed) {
      return;
    }
    record.closed = true;
    if (record.editor) {
      try {
        record.text = discard ? record.saved : record.editor.text();
      } catch (e) {
      }
      record.editor.destroy();
      record.editor = null;
    }
    if (record.host) {
      record.host.remove();
    }
    editors.delete(record.id);
    markEditing();
    const text = kind === kinds.failed ? reason : record.text;
    if (tell !== false && !record.element) {
      call("matterm_editor_event", null, ["number", "number", "string"],
        [record.id, kind, text]);
    }
    const canvas = document.getElementById("canvas");
    if (canvas && (!document.activeElement || document.activeElement === document.body ||
        document.activeElement === record.input)) {
      canvas.focus();
    }
    if (kind === kinds.failed && record.reject) {
      record.reject(new Error(reason));
    }
    record.closeHandlers.forEach(function (f) { f(record.text); });
  }

  // A short note in the editor's corner for a few seconds: how to leave it
  // (Ctrl+W is the browser's: it closes the tab).
  function hint(record, text) {
    if (!record.host) {
      return;
    }
    const note = document.createElement("div");
    note.className = "matterm-editor-hint";
    note.setAttribute("role", "status");
    note.textContent = text;
    record.host.appendChild(note);
    setTimeout(function () { note.classList.add("gone"); }, 5000);
    setTimeout(function () { note.remove(); }, 6000);
  }

  function newRecord(path, text, options) {
    const record = {
      id: ++lastId,
      path: String(path || "untitled.txt"),
      text: String(text || ""),
      saved: String(text || ""), // What was last saved (or opened).
      options: options || {},
      host: null,
      editor: null,
      input: null,
      ready: null,
      closed: false,
      wantFocus: true,
      change: [],
      save: [],
      closeHandlers: [],
      escapeHandlers: [],
      openHandlers: [],
      reject: null,
    };
    editors.set(record.id, record);
    return record;
  }

  function handle(record) {
    return {
      text: function (text) {
        if (text === undefined) {
          return record.editor ? record.editor.text() : record.text;
        }
        record.text = String(text);
        if (record.editor) {
          record.editor.text(record.text);
        }
      },
      onChange: function (f) { record.change.push(f); },
      onSave: function (f) { record.save.push(f); },
      onClose: function (f) { record.closeHandlers.push(f); },
      focus: function () {
        if (record.element) {
          if (record.editor) {
            record.editor.focus();
          }
          return;
        }
        call("matterm_editor_focus", null, ["number"], [record.id]);
      },
      // medit's own editor object (medit-embed.js: setDiagnostics, cursor,
      // command, keymap, ...), as medit gives it; null until it is shown.
      get medit() { return record.editor; },
      // The cursor to LINE, COLUMN (from 1), scrolled into view (medit's goto).
      goto: function (line, column) {
        record.goto = [line, column || 1];
        if (record.editor && record.editor.goto) {
          record.editor.goto(line, column || 1);
        }
      },
      close: function () { finish(record, kinds.closed); },
      get closed() { return record.closed; },
      // Escape with nothing left to cancel in the editor (medit's onEscape).
      onEscape: function (f) { record.escapeHandlers.push(f); },
      // Another file the editor would open (go to definition into another
      // file): f({path, line, column}); the page shows it (open(), say).
      onOpen: function (f) { record.openHandlers.push(f); },
      // Another file in the same place: `options.readOnly` (a library file
      // shown by go to definition), `options.at` {line, column}. Resolves when
      // it is shown.
      open: function (path, text, options) {
        options = options || {};
        record.path = String(path);
        record.text = String(text || "");
        record.saved = record.text;
        record.options = Object.assign({}, record.options, { readOnly: !!options.readOnly });
        record.goto = options.at ? [options.at.line | 0 || 1, options.at.column | 0 || 1] : null;
        if (record.editor) {
          record.editor.destroy();
          record.editor = null;
          record.input = null;
        }
        if (record.host) {
          record.host.setAttribute("aria-label", "Editor: " + record.path);
        }
        record.wantFocus = true;
        create(record);
        return record.ready.then(function () { return record.closed ? null : this; }.bind(this));
      },
      get path() { return record.path; },
    };
  }

  // The page's API. Resolves once medit shows the editor.
  // Where an editor goes by default: beside the terminal, the window split in
  // the middle (and wider, style.css "editing"); on a phone or a narrow window
  // a tab of its own that fills the screen.
  function defaultWhere() {
    const narrow = window.matchMedia &&
      window.matchMedia("(max-width: 799px), (pointer: coarse)").matches;
    return narrow ? "tab" : "right";
  }

  // The framed window is wider while an editor pane is shown (style.css).
  function markEditing() {
    let shown = false;
    editors.forEach(function (record) {
      shown = shown || !!(record.pane && record.host && !record.host.hidden);
    });
    // A boolean: toggle(name, undefined) would flip the class every time.
    if (document.body.classList.contains("editing") !== shown) {
      document.body.classList.toggle("editing", shown);
      window.dispatchEvent(new Event("resize")); // login.js sizes the frame again.
    }
  }

  function openEditor(path, text, options) {
    options = Object.assign({}, options || {});
    if (!options.where || options.where === "auto") {
      options.where = defaultWhere();
    }
    const whereName = options.where;
    const where = { right: 0, below: 1, tab: 2 }[whereName];
    delete options.where;
    if (where === undefined && !options.element) {
      return Promise.reject(new Error("where: right, below or tab"));
    }
    if (!started) {
      return new Promise(function (resolve) {
        waiting.push(function () { resolve(openEditor(path, text, Object.assign(options, {
          where: whereName }))); });
      });
    }
    const element = options.element;
    delete options.element;
    const record = newRecord(path, text, options);
    if (element) {
      // In an element of the page: no pane, no place in matterm's layout.
      record.element = element;
      return new Promise(function (resolve, reject) {
        record.reject = reject;
        start(record);
        record.ready.then(function (editor) {
          if (editor) {
            resolve(handle(record));
          }
        }, function () {});
      });
    }
    record.pane = true;
    return new Promise(function (resolve, reject) {
      start(record); // Its place exists before the layout gives it a pane.
      const pane = call("matterm_editor_pane", "number", ["number", "number", "string"],
        [record.id, where, record.path.split("/").pop()]);
      if (!pane) {
        finish(record, kinds.closed, "", false);
        reject(new Error("no room for an editor here"));
        return;
      }
      record.reject = reject;
      record.ready.then(function (editor) {
        if (editor) {
          resolve(handle(record));
        }
      }, function () {});
    });
  }

  // ---- what main.cpp calls ----

  window.mattermEditors = {
    // main.cpp runs; `layout`: the layout keys are on.
    ready: function (layout) {
      started = true;
      layoutKeys = !!layout;
      const queued = waiting;
      waiting = [];
      queued.forEach(function (f) { f(); });
    },
    // A program in a terminal edits a file: an editor over that terminal's
    // pane. Returns its id.
    cover: function (path, text, keymap) {
      const options = { ownDocument: true };
      if (keymap) {
        options.keymap = keymap; // vim and vi: medit with vim's keys.
      }
      const record = newRecord(path, text, options);
      start(record);
      hint(record, keymap === "vim" ? "Ctrl+Q or :q: back to the terminal"
                                    : "Ctrl+Q: back to the terminal");
      return record.id;
    },
    // Where the editors are: "id x y w h;..." in the canvas' device pixels,
    // `width` of the canvas in them. Editors not listed are not shown (their
    // pane is in another tab).
    place: function (list, width) {
      const canvas = document.getElementById("canvas");
      const scale = canvas && width > 0 ? canvas.clientWidth / width : 1;
      const shown = new Set();
      list.split(";").forEach(function (entry) {
        const v = entry.split(" ").map(Number);
        const record = editors.get(v[0]);
        if (!record || !record.host || v.length !== 5) {
          return;
        }
        shown.add(record.id);
        const style = record.host.style;
        style.left = v[1] * scale + "px";
        style.top = v[2] * scale + "px";
        style.width = v[3] * scale + "px";
        style.height = v[4] * scale + "px";
        record.host.hidden = false;
      });
      editors.forEach(function (record) {
        if (record.host && !shown.has(record.id)) {
          record.host.hidden = true;
        }
      });
      markEditing();
    },
    // The layout's focus moved to an editor's pane, or away from them all (0).
    focus: function (id) {
      const record = editors.get(id);
      if (record) {
        record.wantFocus = true;
        if (record.editor) {
          record.editor.focus();
        }
        return;
      }
      editors.forEach(function (r) { r.wantFocus = false; });
      const canvas = document.getElementById("canvas");
      if (canvas && recordForTarget(document.activeElement)) {
        canvas.focus();
      }
    },
    // The editor's pane is gone, or its program no longer wants it.
    gone: function (id) {
      const record = editors.get(id);
      if (record) {
        finish(record, kinds.closed, "", false);
      }
    },
  };

  // Ctrl+Q closes the editor that has the keyboard. With the layout keys on,
  // the prefix and the key after it go to the layout, as in a terminal.
  window.addEventListener("keydown", function (event) {
    const record = recordForTarget(event.target);
    if (!record) {
      return;
    }
    const mods = (event.ctrlKey ? 1 : 0) | (event.altKey ? 2 : 0) | (event.shiftKey ? 4 : 0);
    // Keys the page asked for (options.keys, Ctrl+Enter for Run): its, before medit's.
    const own = pageKey(record, event);
    if (own) {
      event.preventDefault();
      event.stopPropagation();
      setTimeout(function () { own(); }, 0);
      return;
    }
    if (event.ctrlKey && !event.altKey && !event.metaKey &&
        (event.key === "q" || event.key === "Q")) {
      event.preventDefault();
      event.stopPropagation();
      finish(record, kinds.closed);
      return;
    }
    if (!layoutKeys || !(armed || event.ctrlKey || event.altKey) ||
        ["Control", "Shift", "Alt", "Meta"].indexOf(event.key) >= 0) {
      return;
    }
    const wasArmed = armed;
    const result = call("matterm_editor_key", "number", ["string", "number"],
      [event.key, mods]);
    armed = (result & 2) !== 0;
    if ((result & 1) || wasArmed) {
      event.preventDefault();
      event.stopPropagation();
    }
  }, true);

  // A key's name as the page writes it in options.keys: "Ctrl+Enter",
  // "Shift+Alt+F", "F5" (modifiers in any order, any case).
  function chordName(text) {
    const parts = String(text).split("+").map(function (p) { return p.trim().toLowerCase(); })
      .filter(function (p) { return p !== ""; });
    const key = parts.pop() || "";
    const mods = ["ctrl", "alt", "shift", "meta"].filter(function (m) {
      return parts.indexOf(m) >= 0 || (m === "ctrl" && parts.indexOf("control") >= 0);
    });
    return mods.concat([key]).join("+");
  }
  function eventChord(event) {
    const mods = [];
    if (event.ctrlKey) mods.push("ctrl");
    if (event.altKey) mods.push("alt");
    if (event.shiftKey) mods.push("shift");
    if (event.metaKey) mods.push("meta");
    // Letters and digits by their place (Alt and Shift change event.key).
    let key = /^Key[A-Z]$/.test(event.code) ? event.code.slice(3).toLowerCase()
      : /^Digit[0-9]$/.test(event.code) ? event.code.slice(5)
      : event.key.toLowerCase();
    if (key === " ") key = "space";
    return mods.concat([key]).join("+");
  }
  function pageKey(record, event) {
    const keys = record.options.keys;
    if (!keys || typeof keys !== "object") {
      return null;
    }
    if (!record.keyMap) {
      record.keyMap = {};
      Object.keys(keys).forEach(function (name) {
        if (typeof keys[name] === "function") {
          record.keyMap[chordName(name)] = keys[name];
        }
      });
    }
    return record.keyMap[eventChord(event)] || null;
  }

  // Escape with nothing to cancel: the page hears it, and with
  // options.escape "terminal" the keyboard goes back to the terminal.
  function escaped(record) {
    record.escapeHandlers.forEach(function (f) { setTimeout(f, 0); });
    if (record.options.escape !== "terminal") {
      return;
    }
    if (record.pane) {
      call("matterm_editor_leave", null, ["number"], [record.id]);
    }
    const canvas = document.getElementById("canvas");
    if (canvas) {
      canvas.focus();
    }
  }

  // A language server the page runs (in a Web Worker, say) for the editors'
  // files with these extensions: medit's own (medit-embed.js), registered
  // before the editors it serves. Resolves with {receive(message)}.
  function languageServer(options) {
    return loadMedit().then(function (medit) {
      if (typeof medit.languageServer !== "function") {
        throw new Error("this medit has no languageServer");
      }
      return medit.languageServer(options);
    });
  }

  window.matterm = Object.assign(window.matterm || {}, {
    openEditor: openEditor,
    languageServer: languageServer,
  });
})();
