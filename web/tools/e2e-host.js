// The page's commands and files in the demo (docs/PAGE_API.md): a page defines
// window.mattermHost before matterm starts; its commands run in the pretend
// shell, take input and Ctrl-C, learn the size; the page writes, reads and
// removes files, types command lines, and Ctrl+click on path:LINE:COLUMN reaches
// its openLocation (or, without one, opens matterm's editor when built in).
// usage: node e2e-host.js URL_OF_index.html [out.png]
const { chromium } = require('playwright-core');
let failures = 0;
const check = (name, ok, detail) => {
  console.log((ok ? 'PASS ' : 'FAIL ') + name + (ok ? '' : '  ' + (detail || '')));
  if (!ok) failures++;
};

// The page's side, run before any of matterm's scripts.
function hostPage(withLocation) {
  window.hostLog = [];
  window.mattermHost = {
    commands: [{ name: 'c++', summary: 'a compiler' }, { name: 'greet', summary: 'says hello' }, { name: 'ask', summary: 'reads a line' },
               { name: 'spin', summary: 'runs until Ctrl-C' }, { name: 'fail', summary: 'prints a location' }],
    files: [{ path: 'examples/hello.msp', data: 'print "hi"\nprint "there"\n' }],
    start(run) {
      window.hostLog.push({ args: run.args, cwd: run.cwd, columns: run.columns, rows: run.rows });
      const name = run.args[0];
      if (name === 'c++') {
        run.write('built ' + run.args.slice(1).join(' ') + '\n');
        run.exit(0);
      } else if (name === 'greet') {
        run.write('hello ' + run.args.slice(1).join(' ') + '\n');
        run.write('file: ' + JSON.stringify(run.read('examples/hello.msp')) + '\n');
        run.exit(3);
      } else if (name === 'ask') {
        run.write('name? ');
        run.wantInput(true);
        run.onInput((text, eof) => { run.write('got ' + JSON.stringify(text) + '\n'); run.exit(0); });
      } else if (name === 'spin') {
        run.write('spinning\n');
        run.onResize((c, r) => window.hostLog.push({ resized: [c, r] }));
        run.onInterrupt(() => { run.write('stopped\n'); run.exit(130); });
      } else if (name === 'fail') {
        run.write('examples/hello.msp:2:3: error: something\n');
        run.exit(1);
      }
    },
    reset() { window.hostLog.push('reset'); },
  };
  if (withLocation) {
    window.mattermHost.openLocation = where => window.hostLog.push({ location: where });
  }
}

(async () => {
  const [base, out] = process.argv.slice(2);
  const browser = await chromium.launch({ args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist', '--no-sandbox'] });
  const url = base + (base.includes('?') ? '&' : '?') + 'demo&nointro&noreveal&smooth=0';
  const open = async withLocation => {
    const ctx = await browser.newContext({ viewport: { width: 1000, height: 640 }, permissions: ['clipboard-read', 'clipboard-write'] });
    const page = await ctx.newPage();
    page.on('pageerror', e => console.log('pageerror:', e.message));
    await page.addInitScript(hostPage, withLocation);
    await page.goto(url);
    await page.waitForTimeout(1500);
    await page.click('#canvas');
    return page;
  };
  const text = async page => {
    await page.evaluate(() => document.getElementById('canvas').focus());
    await page.keyboard.press('Control+Shift+A');
    await page.keyboard.press('Control+Shift+C');
    await page.waitForTimeout(300);
    return page.evaluate(() => navigator.clipboard.readText());
  };
  const type = async (page, line, wait = 500) => {
    await page.keyboard.type(line, { delay: 10 });
    await page.waitForTimeout(wait);
  };
  const log = page => page.evaluate(() => window.hostLog);

  let page = await open(true);
  await type(page, 'help\n');
  let screen = await text(page);
  check('help lists the page\'s commands', screen.includes('Commands of this page') && screen.includes('greet  says hello'),
    JSON.stringify(screen.slice(-400)));
  await type(page, 'clear\n');
  await type(page, 'greet a b && echo never; echo status=$?\n');
  screen = await text(page);
  let entries = await log(page);
  check('a command gets its arguments, directory and size',
    entries.length >= 1 && JSON.stringify(entries[0].args) === '["greet","a","b"]' && entries[0].cwd === '/home/guest' &&
    entries[0].columns > 20 && entries[0].rows > 5, JSON.stringify(entries));
  check('its output and exit code reach the shell', screen.includes('hello a b') && screen.includes('status=3') && !/\nnever\n/.test(screen),
    JSON.stringify(screen.slice(-300)));
  check('it reads the page\'s example files', screen.includes('file: "print \\"hi\\"\\nprint \\"there\\"\\n"'), JSON.stringify(screen.slice(-300)));

  await type(page, 'ask\n');
  await type(page, 'Ada\n');
  screen = await text(page);
  check('a command reads a typed line', screen.includes('name? Ada') && screen.includes('got "Ada\\n"'), JSON.stringify(screen.slice(-300)));

  await type(page, 'spin\n');
  await page.setViewportSize({ width: 1100, height: 700 });
  await page.waitForTimeout(800);
  await page.click('#canvas');
  await page.keyboard.press('Control+c');
  await page.waitForTimeout(500);
  await type(page, 'echo after=$?\n');
  screen = await text(page);
  entries = await log(page);
  check('Ctrl-C reaches the command and its exit ends it', screen.includes('stopped') && screen.includes('after=130'),
    JSON.stringify(screen.slice(-300)));
  check('a resize while it runs reaches it', entries.some(e => e.resized && e.resized[0] > 0), JSON.stringify(entries));

  const written = await page.evaluate(() => [window.matterm.writeFile('notes/new.msp', 'one\ntwo\n'),
    window.matterm.readFile('notes/new.msp'), window.matterm.size()]);
  check('the page writes and reads files', written[0] === null && written[1] === 'one\ntwo\n', JSON.stringify(written));
  check('the page gets the terminal\'s size', written[2].columns > 20 && written[2].rows > 5, JSON.stringify(written[2]));
  await page.evaluate(() => window.matterm.typeLine('cat notes/new.msp'));
  await page.waitForTimeout(600);
  screen = await text(page);
  check('the page types a command line that runs', /\$ cat notes\/new\.msp\s*\none\s*\ntwo/.test(screen), JSON.stringify(screen.slice(-200)));
  const removed = await page.evaluate(() => [window.matterm.removeFile('notes'), window.matterm.readFile('notes/new.msp')]);
  check('the page removes files', removed[0] === null && removed[1] === null, JSON.stringify(removed));

  // A compiler writes a program; ./a.out runs it once it may be run.
  const made = await page.evaluate(() => window.matterm.writeFile('a.out', '#!builtin host c++ --run a.out\n', { mode: 0o644 }));
  await type(page, 'clear\n');
  await type(page, './a.out x\n');
  screen = await text(page);
  check('a file written without x does not run', made === null && screen.includes('Permission denied'), JSON.stringify(screen.slice(-200)));
  const chmodded = await page.evaluate(() => window.matterm.chmod('a.out', 0o755));
  await type(page, './a.out x\n');
  await type(page, 'chmod -x a.out; ./a.out; chmod +x a.out\n');
  screen = await text(page);
  check('matterm.chmod makes it run as the page\'s command, with its arguments', chmodded === null &&
    screen.includes('built --run a.out x'), JSON.stringify(screen.slice(-300)));
  await type(page, 'c++ -O2 main.cpp\n');
  screen = await text(page);
  check('a command may be called c++', screen.includes('built -O2 main.cpp'), JSON.stringify(screen.slice(-200)));
  // An editor in an element of the page, with medit's own object on the handle.
  const element = await page.evaluate(async () => {
    const box = document.createElement('div');
    box.id = 'page-editor';
    box.style.cssText = 'position:fixed;right:0;bottom:0;width:300px;height:200px;z-index:5';
    document.body.appendChild(box);
    const editor = await window.matterm.openEditor('side.msp', 'side\n', { element: box });
    const result = { text: editor.text(), medit: !!editor.medit && typeof editor.medit.text === 'function',
      inside: !!box.querySelector('canvas'), panes: document.querySelectorAll('.matterm-editor').length,
      server: typeof window.matterm.languageServer };
    editor.close();
    result.after = !!box.querySelector('canvas');
    return result;
  });
  check('openEditor into the page\'s element, not a pane', element.text === 'side\n' && element.inside && element.panes === 0 &&
    !element.after, JSON.stringify(element));
  check('the handle has medit\'s editor and matterm.languageServer exists', element.medit && element.server === 'function',
    JSON.stringify(element));

  // A location the command printed: Ctrl+click on it.
  await type(page, 'clear\n');
  await type(page, 'fail\n');
  const box = await page.locator('#canvas').boundingBox();
  const size = await page.evaluate(() => window.matterm.size());
  let cw = box.width / size.columns, ch = box.height / size.rows;
  await page.mouse.move(box.x + cw * 4.5, box.y + ch * 1.5, { steps: 2 });
  await page.keyboard.down('Control');
  await page.mouse.move(box.x + cw * 4.5 + 1, box.y + ch * 1.5, { steps: 3 });
  await page.waitForTimeout(200);
  await page.mouse.click(box.x + cw * 4.5 + 1, box.y + ch * 1.5);
  await page.waitForTimeout(200); // A frame sees Control still held.
  await page.keyboard.up('Control');
  await page.waitForTimeout(500);
  entries = await log(page);
  const location = entries.find(e => e.location);
  check('Ctrl+click on path:LINE:COLUMN reaches openLocation', location && location.location.path === 'examples/hello.msp' &&
    location.location.line === 2 && location.location.column === 3, JSON.stringify(entries.slice(-3)));
  await type(page, 'reset\n', 800);
  entries = await log(page);
  check('reset tells the page', entries.includes('reset'), JSON.stringify(entries.slice(-3)));
  await page.context().close();

  // Without openLocation: matterm's own editor opens the file (when built with medit).
  page = await open(false);
  await type(page, 'clear\n');
  await type(page, 'fail\n');
  {
    const b = await page.locator('#canvas').boundingBox();
    const s2 = await page.evaluate(() => window.matterm.size());
    Object.assign(box, b);
    cw = b.width / s2.columns;
    ch = b.height / s2.rows;
  }
  await page.mouse.move(box.x + cw * 4.5, box.y + ch * 1.5, { steps: 2 });
  await page.keyboard.down('Control');
  await page.mouse.move(box.x + cw * 4.5 + 1, box.y + ch * 1.5, { steps: 3 });
  await page.waitForTimeout(200);
  await page.mouse.click(box.x + cw * 4.5 + 1, box.y + ch * 1.5);
  await page.waitForTimeout(200); // A frame sees Control still held.
  await page.keyboard.up('Control');
  await page.waitForFunction(() => {
    const e = document.querySelector('.matterm-editor');
    return e && !e.hidden && e.querySelector('canvas');
  }, null, { timeout: 15000 }).catch(() => {});
  await page.waitForTimeout(500);
  const shown = await page.evaluate(() => [...document.querySelectorAll('.matterm-editor')].map(e => !e.hidden));
  check('without openLocation the file opens in matterm\'s editor', shown.length === 1 && shown[0], JSON.stringify(shown));
  if (out) {
    await page.screenshot({ path: out });
  }
  await page.context().close();

  // The page chooses the start: no intro, output at once, a first command, its own title.
  {
    const ctx = await browser.newContext({ viewport: { width: 1000, height: 640 }, permissions: ['clipboard-read', 'clipboard-write'] });
    const p3 = await ctx.newPage();
    await p3.addInitScript(() => {
      window.mattermStartOptions = { intro: false, reveal: false, command: 'echo started-by-page', title: false };
      document.addEventListener('DOMContentLoaded', () => { document.title = 'My page'; });
    });
    await p3.goto(base + (base.includes('?') ? '&' : '?') + 'demo&smooth=0');
    await p3.waitForTimeout(2000);
    await p3.click('#canvas');
    const shown = await text(p3);
    const title = await p3.evaluate(() => document.title);
    check('start options: no intro, the page\'s command at once', shown.includes('started-by-page') && !shown.includes('Mattrix OS 6.0 boot'),
      JSON.stringify(shown.slice(0, 300)));
    check('title: false keeps the page\'s title', title === 'My page', title);
    await ctx.close();
  }
  await browser.close();
  console.log(failures ? failures + ' failed' : 'all passed');
  process.exit(failures ? 1 : 0);
})();
