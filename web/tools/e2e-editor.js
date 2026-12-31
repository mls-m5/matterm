// Editors in the browser (docs/EDITOR.md), on the static demo: `edit FILE` puts
// medit over the terminal, Ctrl+S saves into the pretend file, Ctrl+Q returns;
// the page's matterm.openEditor makes a pane of its own beside the terminal.
// Needs a site built with MATTERM_MEDIT_DIR. No server is involved.
// usage: node e2e-editor.js URL_OF_index.html [out.png]
const { chromium } = require('playwright-core');
let failures = 0;
const check = (name, ok, detail) => {
  console.log((ok ? 'PASS ' : 'FAIL ') + name + (ok ? '' : '  ' + (detail || '')));
  if (!ok) failures++;
};
(async () => {
  const [base, out] = process.argv.slice(2);
  const browser = await chromium.launch({ args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist', '--no-sandbox'] });
  const ctx = await browser.newContext({ viewport: { width: 1000, height: 640 }, permissions: ['clipboard-read', 'clipboard-write'] });
  const page = await ctx.newPage();
  page.on('pageerror', e => console.log('pageerror:', e.message));
  page.on('console', m => { if (m.type() === 'error') console.log('console:', m.text()); });
  const shot = async suffix => out && page.screenshot({ path: out.replace(/\.png$/, '') + suffix + '.png' });
  // The terminal's text (select all, copy).
  const text = async () => {
    await page.evaluate(() => document.getElementById('canvas').focus());
    await page.keyboard.press('Control+Shift+A');
    await page.keyboard.press('Control+Shift+C');
    await page.waitForTimeout(300);
    return page.evaluate(() => navigator.clipboard.readText());
  };
  const editors = () => page.evaluate(() => [...document.querySelectorAll('.matterm-editor')]
    .map(e => ({ hidden: e.hidden, w: e.getBoundingClientRect().width, h: e.getBoundingClientRect().height,
                 canvas: !!e.querySelector('canvas'), focused: document.activeElement && document.activeElement.tagName })));
  const url = base + (base.includes('?') ? '&' : '?') + 'demo&nointro&noreveal&smooth=0';
  await page.goto(url);
  await page.waitForTimeout(1500);
  await page.click('#canvas');

  // ---- edit FILE: medit over the terminal ----
  await page.keyboard.type('echo first line > plan.msp\n', { delay: 10 });
  await page.keyboard.type('edit plan.msp\n', { delay: 10 });
  await page.waitForFunction(() => {
    const e = document.querySelector('.matterm-editor');
    return e && !e.hidden && e.querySelector('canvas');
  }, null, { timeout: 15000 }).catch(() => {});
  await page.waitForTimeout(800);
  let shown = await editors();
  check('edit shows an editor over the terminal', shown.length === 1 && !shown[0].hidden && shown[0].canvas,
    JSON.stringify(shown));
  check('it covers the whole pane', shown.length === 1 && shown[0].w > 900 && shown[0].h > 550, JSON.stringify(shown));
  // The window stays still under it: no class or size that changes by itself
  // (a toggle without a boolean once flipped them every frame).
  const steady = await page.evaluate(() => new Promise(done => {
    const seen = new Set();
    let n = 0;
    const step = () => {
      const e = document.querySelector('.matterm-editor');
      seen.add(document.body.className + '|' + document.getElementById('window').getBoundingClientRect().width +
        '|' + (e && e.style.width));
      if (++n < 30) requestAnimationFrame(step); else done([...seen]);
    };
    requestAnimationFrame(step);
  }));
  check('the window and the editor stay still while editing', steady.length === 1 && !steady[0].includes('editing'),
    JSON.stringify(steady));
  check('the editor has the keyboard', shown.length === 1 && shown[0].focused === 'TEXTAREA', JSON.stringify(shown));
  await page.keyboard.press('Control+End');
  await page.keyboard.press('End');
  await page.keyboard.type('\nadded in medit', { delay: 20 });
  await page.waitForTimeout(300);
  await shot('-edit');
  await page.keyboard.press('Control+s');
  await page.waitForTimeout(300);
  await page.keyboard.press('Control+q');
  await page.waitForTimeout(600);
  shown = await editors();
  check('Ctrl+Q closes it', shown.length === 0, JSON.stringify(shown));
  await page.keyboard.type('cat plan.msp\n', { delay: 10 });
  await page.waitForTimeout(500);
  let screen = await text();
  check('the saved text is in the pretend file', /first line\s*\n\s*added in medit/.test(screen), JSON.stringify(screen.slice(-300)));
  check('typing in the editor did not reach the shell', !/guest@matterm:~\$ [^\n]*added in medit/.test(screen),
    JSON.stringify(screen.slice(-300)));

  // ---- vim is medit with vim's keys ----
  await page.keyboard.type('vim vimfile.txt\n', { delay: 10 });
  await page.waitForFunction(() => {
    const e = document.querySelector('.matterm-editor');
    return e && !e.hidden && e.querySelector('canvas');
  }, null, { timeout: 15000 }).catch(() => {});
  await page.waitForTimeout(500);
  await page.keyboard.type('ivim text', { delay: 20 });
  await page.keyboard.press('Escape');
  await page.keyboard.press('Control+s');
  await page.waitForTimeout(300);
  await page.keyboard.press('Control+q');
  await page.waitForTimeout(600);
  await page.keyboard.type('cat vimfile.txt\n', { delay: 10 });
  await page.waitForTimeout(500);
  screen = await text();
  check('vim opens medit with vim\'s keys and says so', screen.includes('this is medit, with vim\'s keys') &&
    /\nvim text/.test(screen), JSON.stringify(screen.slice(-300)));

  // ---- :wq saves and closes, :q leaves unsaved changes behind; a hint says how to leave ----
  const openVim = async name => {
    await page.keyboard.type('vim ' + name + '\n', { delay: 10 });
    await page.waitForFunction(() => {
      const e = document.querySelector('.matterm-editor');
      return e && !e.hidden && e.querySelector('canvas');
    }, null, { timeout: 15000 }).catch(() => {});
    await page.waitForTimeout(500);
  };
  await openVim('wq.txt');
  const hintText = await page.evaluate(() => {
    const h = document.querySelector('.matterm-editor-hint');
    return h ? h.textContent : null;
  });
  check('an editor opened from the terminal says how to leave it', hintText === 'Ctrl+Q or :q: back to the terminal',
    JSON.stringify(hintText));
  await page.keyboard.type('isaved by wq', { delay: 20 });
  await page.keyboard.press('Escape');
  await page.keyboard.type(':wq\n', { delay: 40 });
  await page.waitForTimeout(700);
  let left = await editors();
  await openVim('q.txt');
  await page.keyboard.type('ithrown away', { delay: 20 });
  await page.keyboard.press('Escape');
  await page.keyboard.type(':q\n', { delay: 40 });
  await page.waitForTimeout(700);
  left = left.concat(await editors());
  await page.keyboard.type('cat wq.txt q.txt\n', { delay: 10 });
  await page.waitForTimeout(500);
  screen = await text();
  check(':wq saves and closes, :q closes without saving', left.length === 0 && /\nsaved by wq/.test(screen) &&
    !/\nthrown away/.test(screen) && screen.includes('q.txt: No such file'), JSON.stringify([left, screen.slice(-300)]));

  // ---- the page's API: a pane of its own ----
  const opened = await page.evaluate(async () => {
    const editor = await window.matterm.openEditor('notes.md', '# Notes\n', { where: 'right' });
    window.testEditor = editor;
    window.testClosed = null;
    editor.onClose(t => { window.testClosed = t; });
    return editor.text();
  });
  await page.waitForTimeout(800);
  shown = await editors();
  check('openEditor resolves with the text', opened === '# Notes\n', JSON.stringify(opened));
  check('the editor is a pane beside the terminal', shown.length === 1 && !shown[0].hidden && shown[0].w > 300 && shown[0].w < 600,
    JSON.stringify(shown));
  await page.keyboard.type('more ', { delay: 20 });
  await page.waitForTimeout(300);
  const edited = await page.evaluate(() => window.testEditor.text());
  check('typing reaches the editor pane', edited.includes('more'), JSON.stringify(edited));
  await shot('-pane');
  // A click on the terminal gives it the keyboard back; a click on the editor takes it.
  await page.mouse.click(100, 300);
  await page.keyboard.type('echo back\n', { delay: 10 });
  await page.waitForTimeout(400);
  screen = await text();
  check('a click on the terminal gives it the keyboard', screen.includes('back'), JSON.stringify(screen.slice(-200)));
  const before = await page.evaluate(() => window.testEditor.text());
  await page.mouse.click(800, 300);
  await page.waitForTimeout(200);
  await page.keyboard.type('x', { delay: 20 });
  await page.waitForTimeout(300);
  const after = await page.evaluate(() => window.testEditor.text());
  check('a click on the editor gives it the keyboard', after.length === before.length + 1, JSON.stringify([before, after]));
  // The window grows: the editor follows its pane.
  const width0 = shown[0].w;
  await page.setViewportSize({ width: 1300, height: 700 });
  await page.waitForTimeout(800);
  shown = await editors();
  check('the editor follows a resize', shown.length === 1 && shown[0].w > width0 + 50, JSON.stringify([width0, shown]));
  await page.evaluate(() => window.testEditor.close());
  await page.waitForTimeout(500);
  shown = await editors();
  const closed = await page.evaluate(() => window.testClosed);
  check('close() removes the pane and reports the text', shown.length === 0 && typeof closed === 'string' && closed.includes('more'),
    JSON.stringify([shown, closed]));
  await shot('-closed');

  // ---- what a playground needs: its keys, Escape, another file, go to definition ----
  await page.evaluate(async () => {
    window.ranKey = 0;
    window.escapes = 0;
    const editor = await window.matterm.openEditor('play.msp', 'one\ntwo\nthree\n', {
      keys: { 'Ctrl+Enter': () => { window.ranKey++; } }, escape: 'terminal' });
    window.playEditor = editor;
    editor.onEscape(() => { window.escapes++; });
  });
  await page.waitForTimeout(800);
  await page.keyboard.press('Control+Enter');
  await page.waitForTimeout(300);
  let state = await page.evaluate(() => [window.ranKey, window.playEditor.text()]);
  check('a key the page asked for reaches it, not medit', state[0] === 1 && state[1] === 'one\ntwo\nthree\n',
    JSON.stringify(state));
  await page.keyboard.press('Escape');
  await page.waitForTimeout(400);
  await page.keyboard.type('echo esc-back\n', { delay: 10 });
  await page.waitForTimeout(400);
  state = await page.evaluate(() => [window.escapes, window.playEditor.text()]);
  screen = await text();
  check('Escape with nothing to cancel tells the page and gives the keyboard to the terminal',
    state[0] >= 1 && state[1] === 'one\ntwo\nthree\n' && screen.includes('esc-back'), JSON.stringify([state, screen.slice(-120)]));
  const reopened = await page.evaluate(async () => {
    const e = window.playEditor;
    await e.open('lib.msp', 'a\nb\nc\n', { readOnly: true, at: { line: 2, column: 1 } });
    return [e.text(), e.path, e.medit && e.medit.cursor()];
  });
  check('open() shows another file in the same place, at a line', reopened[0] === 'a\nb\nc\n' && reopened[1] === 'lib.msp' &&
    reopened[2] && reopened[2].line === 2, JSON.stringify(reopened));
  await page.evaluate(() => window.playEditor.focus());
  await page.waitForTimeout(300);
  await page.keyboard.type('x', { delay: 20 });
  await page.waitForTimeout(300);
  state = await page.evaluate(() => window.playEditor.text());
  check('a file opened read-only cannot be changed', state === 'a\nb\nc\n', JSON.stringify(state));
  await page.evaluate(() => window.playEditor.close());
  // Go to definition into another file reaches onOpen (a pretend language server).
  const definition = await page.evaluate(async () => {
    let server = null;
    const reply = (id, result) => server.receive({ jsonrpc: '2.0', id: id, result: result });
    server = await window.matterm.languageServer({
      extensions: ['.def'], name: 'pretend', languageId: 'pretend',
      send: text => {
        const m = JSON.parse(text);
        if (m.method === 'initialize') {
          setTimeout(() => reply(m.id, { capabilities: { definitionProvider: true, textDocumentSync: 1 } }), 0);
        } else if (m.method === 'textDocument/definition') {
          setTimeout(() => reply(m.id, { uri: 'file:///embed/other.def',
            range: { start: { line: 4, character: 2 }, end: { line: 4, character: 5 } } }), 0);
        } else if (m.id !== undefined && m.method) {
          setTimeout(() => reply(m.id, null), 0);
        }
      },
    });
    const editor = await window.matterm.openEditor('main.def', 'use thing\n', { where: 'right' });
    const seen = new Promise(done => editor.onOpen(done));
    await new Promise(r => setTimeout(r, 1500));
    editor.medit.command('goto_definition');
    const where = await Promise.race([seen, new Promise(r => setTimeout(() => r(null), 4000))]);
    editor.close();
    return where;
  });
  check('go to definition into another file reaches onOpen', definition && definition.path === 'other.def' &&
    definition.line === 5, JSON.stringify(definition));

  await browser.close();
  console.log(failures ? failures + ' failed' : 'all passed');
  process.exit(failures ? 1 : 0);
})();
