// The first-run setup (apps/browser-ui/src/Welcome.tsx) in the real React build,
// driven through Edge's DevTools protocol with a deliberately simulated welcome
// bridge (no Playwright needed: Node's own WebSocket). It walks the intro and the
// six setup cards in English and Ukrainian, checks what each one asks the native
// side, and saves a picture of every card. The native commands themselves
// (welcome_window.cpp) need a real first run; see docs/sol-plan.md, stage 6.
//
//   npm --prefix apps/browser-ui run build
//   node scripts/welcome_ui_smoke.cjs [out-dir]
const fs = require('fs'), http = require('http'), os = require('os'), path = require('path'), { spawn } = require('child_process');
const assert = require('assert/strict');

const DIST = path.resolve(__dirname, '../apps/browser-ui/dist');
const OUT = path.resolve(process.argv[2] || path.join(__dirname, '../artifacts/welcome-ui'));
const EDGE = ['C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', 'C:/Program Files/Microsoft/Edge/Application/msedge.exe']
  .find(file => fs.existsSync(file));
const WIDTH = 1120, HEIGHT = 720;  // welcome_window.cpp's kWidth, kHeight

// The welcome bridge as the page sees it (welcome_window.cpp's replies).
// `arc`: everything comes over except what only Arc itself can read.
const ARC = { label: 'Arc', spaces: 5, tabs: 109, folders: 17, favorites: 6, splits: 2, archived: 179, bookmarks: 40, history: 5200, favicons: 90 };
const EXTENSIONS = ['1Password – Password Manager', 'Dark Reader', 'Grammarly: AI Writing Assistant and Grammar Checker App', 'React Developer Tools', 'Raindrop.io', 'SponsorBlock',
  'Stylus', 'Vimium', 'Wappalyzer'].map((name, i) => ({ id: String.fromCharCode(97 + i).repeat(32), name }));
const BRIDGE = `(() => {
  const arc = location.search.includes('arc');
  const state = { slots: 2, sites: ['Gmail', 'YouTube', 'Drive', 'Calendar', 'ChatGPT', 'GitHub', 'Notion', 'Reddit', 'Spotify']
    .map(name => ({ id: name.toLowerCase(), name, saved: name === 'Drive' })), music: false, ready: true, searchEngine: 'google', contentBlocker: true,
    theme: { hue: 307, intensity: 100, mode: 'light', noise: 0, dark: false }, spaceId: 'space-1', defaultBrowser: { isDefault: false } };
  window.__welcome = { requests: [], state };
  window.cefQuery = ({ request, onSuccess, onFailure }) => {
    const c = JSON.parse(request); window.__welcome.requests.push(c);
    const reply = v => setTimeout(() => onSuccess(JSON.stringify(v)), 25);
    switch (c.method) {
      case 'workspace.setTheme': { const { method, save, spaceId, ...theme } = c; state.theme = { ...theme, dark: theme.mode === 'dark' }; return reply(state); }
      case 'welcome.searchEngine': state.searchEngine = c.value; return reply(state);
      case 'welcome.contentBlocker': state.contentBlocker = c.value; return reply(state);
      case 'import.sources': return reply({ sources: [
        { id: 'chrome', name: 'Chrome', profiles: [{ id: '0', name: 'Person 1' }] },
        ...(arc ? [{ id: 'arc', name: 'Arc', profiles: [{ id: '3', name: 'Default' }] }] : []),
        { id: 'edge', name: 'Edge', profiles: [{ id: '1', name: 'Personal' }, { id: '2', name: 'Work' }] }] });
      case 'welcome.browserIcons': return reply({ icons: {} });
      case 'import.read': if (arc) return reply({ ...${JSON.stringify(ARC)}, passwords: { found: 64, ready: 0, appBound: 64 },
        notes: [{ id: 'arcSkipped', count: 3 }, { id: 'arcArchive', count: 0 }], extensions: ${JSON.stringify(EXTENSIONS)} });
        return reply({ label: 'Chrome', tabs: 12, bookmarks: 140, history: 5200, passwords: { found: 30, ready: 30 }, notes: [] });
      case 'import.chooseFile': window.__welcome.file = true; return reply({ label: 'Arc', passwords: { found: 64, ready: 64 }, notes: [] });
      case 'import.openExtensions': return reply({});
      case 'import.commit': if (window.__welcome.file) return reply({ label: 'Arc', passwords: { added: 60, existing: 4, failed: 0 }, errors: [] });
        if (arc) { state.spaceId = 'arc-space'; return reply({ ...${JSON.stringify(ARC)}, passwords: { added: 0, existing: 0, failed: 0 }, errors: [] }); }
        return reply({ label: 'Chrome', tabs: 12, bookmarks: 140, history: 5200, folders: 0, favorites: 0, splits: 0, archived: 0,
        favicons: 0, passwords: { added: 30, existing: 0, failed: 0 }, errors: [] });
      case 'import.cancel': case 'welcome.music': case 'welcome.favorites': case 'welcome.finish': case 'welcome.makeDefault': return reply({});
      case 'welcome.state': return reply(state);
      default: setTimeout(() => onFailure(400, 'Unexpected ' + c.method), 0);
    }
  };
})();`;

function serve() {
  const server = http.createServer((req, res) => {
    const url = new URL(req.url, 'http://x');
    const name = url.pathname === '/welcome.html' ? 'index.html' : url.pathname.slice(1);
    const file = path.join(DIST, name);
    if (!file.startsWith(DIST) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) { res.writeHead(404); res.end(); return; }
    let body = fs.readFileSync(file);
    if (name === 'index.html') body = Buffer.from(body.toString('utf8').replace('<html lang="en">', `<html lang="${url.searchParams.get('lang') || 'en'}">`));
    res.setHeader('Content-Type', file.endsWith('.js') ? 'application/javascript' : file.endsWith('.css') ? 'text/css' : file.endsWith('.svg') ? 'image/svg+xml' : 'text/html');
    res.setHeader('Content-Security-Policy', "default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; font-src 'self'; connect-src 'self'; base-uri 'none'");
    res.end(body);
  });
  return new Promise(resolve => server.listen(0, '127.0.0.1', () => resolve(server)));
}

async function devtools(port) {
  for (let i = 0; i < 100; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      const page = list.find(t => t.type === 'page');
      if (page) return page.webSocketDebuggerUrl;
    } catch { /* not up yet */ }
    await new Promise(r => setTimeout(r, 150));
  }
  throw new Error('Edge DevTools did not start');
}

function client(url) {
  const socket = new WebSocket(url);
  let next = 1; const waiting = new Map(), errors = [];
  socket.onmessage = event => {
    const message = JSON.parse(event.data);
    if (message.id && waiting.has(message.id)) {
      const { resolve, reject } = waiting.get(message.id); waiting.delete(message.id);
      message.error ? reject(new Error(message.error.message)) : resolve(message.result);
    } else if (message.method === 'Runtime.exceptionThrown') errors.push(message.params.exceptionDetails.exception?.description ?? 'exception');
    else if (message.method === 'Runtime.consoleAPICalled' && message.params.type === 'error') errors.push(message.params.args.map(a => a.value ?? a.description).join(' '));
  };
  const send = (method, params = {}) => new Promise((resolve, reject) => { const id = next++; waiting.set(id, { resolve, reject }); socket.send(JSON.stringify({ id, method, params })); });
  return new Promise(resolve => { socket.onopen = () => resolve({ send, errors, close: () => socket.close() }); });
}

async function run(lang, port, scenario = '') {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'sol-welcome-ui-'));
  const debug = 9300 + Math.floor(Math.random() * 5000);
  const edge = spawn(EDGE, ['--headless=new', `--remote-debugging-port=${debug}`, `--user-data-dir=${profile}`, '--no-first-run',
    '--disable-extensions', '--force-color-profile=srgb', `--window-size=${WIDTH},${HEIGHT}`, 'about:blank'], { stdio: 'ignore' });
  const cdp = await client(await devtools(debug));
  const report = { lang, scenario, cards: [] };
  try {
    await cdp.send('Runtime.enable'); await cdp.send('Page.enable');
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: WIDTH, height: HEIGHT, deviceScaleFactor: 1, mobile: false });
    await cdp.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: 'light' }] });
    await cdp.send('Page.addScriptToEvaluateOnNewDocument', { source: BRIDGE });
    await cdp.send('Page.navigate', { url: `http://127.0.0.1:${port}/welcome.html?lang=${lang}${scenario && `&${scenario}`}` });
    const evaluate = async expression => {
      const result = await cdp.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
      if (result.exceptionDetails) throw new Error(`${expression}: ${result.exceptionDetails.exception?.description}`);
      return result.result.value;
    };
    const until = async (expression, what, timeout = 20000) => {
      const end = Date.now() + timeout;
      while (Date.now() < end) { if (await evaluate(expression)) return; await new Promise(r => setTimeout(r, 100)); }
      throw new Error(`Timed out: ${what}`);
    };
    const click = selector => evaluate(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e || e.disabled) throw new Error('No enabled ${selector}'); e.click(); return true; })()`);
    const picture = async name => {
      await new Promise(r => setTimeout(r, 900));  // the card's own entrance and colour transitions
      const shot = await cdp.send('Page.captureScreenshot', { format: 'png' });
      const file = path.join(OUT, `${lang}-${scenario && `${scenario}-`}${name}.png`); fs.writeFileSync(file, Buffer.from(shot.data, 'base64'));
      const card = await evaluate(`(() => { const c = document.querySelector('.welcome-card'); if (!c) return null; const r = c.getBoundingClientRect();
        const side = c.querySelector('.welcome-card-side'), text = c.querySelector('.welcome-card-text');
        const overflow = [...c.querySelectorAll('*')].filter(e => !e.closest('.welcome-extensions') || e.matches('.welcome-extensions')).some(e => { const b = e.getBoundingClientRect(); return b.width > 0 && (b.right > r.right + 0.5 || b.bottom > r.bottom + 0.5); });
        return { title: c.querySelector('h2')?.textContent, count: c.querySelector('.welcome-count')?.textContent, width: r.width, height: r.height,
          overflow, textScroll: text.scrollHeight > text.clientHeight + 1, sideScroll: side.scrollHeight > side.clientHeight + 1 }; })()`);
      report.cards.push({ name, file: path.basename(file), ...card });
      if (card) {
        assert.equal(card.overflow, false, `${lang} ${name}: something sticks out of the card`);
        assert.equal(card.textScroll, false, `${lang} ${name}: the text column overflows`);
        assert.equal(card.sideScroll, false, `${lang} ${name}: the choices overflow`);
      }
      return card;
    };
    const requests = method => evaluate(`window.__welcome.requests.filter(r => r.method === ${JSON.stringify(method)})`);

    // The intro: the arrow appears at about 12 s.
    await until(`!!document.querySelector('.welcome-go:not(:disabled)')`, 'intro arrow', 20000);
    await click('.welcome-go');
    await until(`!!document.querySelector('.welcome-card')`, 'first card');
    await until(`getComputedStyle(document.querySelector('.welcome-card')).opacity === '1'`, 'card shown', 4000);
    if (scenario === 'arc') {
      await click('.welcome-browser[data-browser="arc"]');
      await click('.welcome-primary');
      await until(`!!document.querySelector('.welcome-types')`, 'Arc data types');
      await picture('1-choose');
      await click('.welcome-primary');
      await until(`!!document.querySelector('.welcome-report')`, 'Arc report');
      assert.equal((await requests('import.read')).at(-1).firstRun, true);
      let card = await picture('2-done');
      assert.equal(card.count, lang === 'uk' ? '01 з 04' : '01 of 04');  // no colour or Favorites steps
      await click('.welcome-primary');
      await until(`!!document.querySelector('.welcome-steps')`, 'locked passwords');
      await picture('3-passwords');
      await click('.welcome-primary');
      await until(`!!document.querySelector('.welcome-done')`, 'passwords saved');
      assert.deepEqual((await requests('import.chooseFile')).at(-1), { method: 'import.chooseFile', kind: 'passwords', source: 'arc' });
      await picture('3b-passwords-saved');
      await click('.welcome-primary');
      await until(`document.querySelectorAll('.welcome-extensions .welcome-type').length === ${EXTENSIONS.length}`, 'extensions');
      await click('.welcome-extensions .welcome-type:first-child input');
      await picture('4-extensions');
      await click('.welcome-primary');
      await until(`!!document.querySelector('.welcome-option[data-name="duckduckgo"]')`, 'search follows');
      assert.deepEqual((await requests('import.openExtensions')).at(-1).ids, EXTENSIONS.slice(1).map(item => item.id));
      await click('.welcome-primary');
      await until(`!!document.querySelector('.welcome-option[data-name="no"]')`, 'blocker card');
      await click('.welcome-primary');
      await until(`!!document.querySelector('[data-step="default"]')`, 'default browser follows');
      card = await picture('5-default');
      assert.equal(card.count, lang === 'uk' ? '04 з 04' : '04 of 04');
      assert.deepEqual(cdp.errors, [], `${lang} ${scenario}: page errors`);
      return report;
    }
    // 1. Import: browsers on this PC first; Next waits for a choice.
    assert.equal(await evaluate(`document.querySelector('.welcome-primary').disabled`), true, 'Next before a browser is chosen');
    assert.deepEqual(await evaluate(`[...document.querySelectorAll('.welcome-browser')].map(b => b.dataset.browser + ':' + b.disabled)`),
      ['chrome:false', 'edge:false', 'arc:true', 'zen:true']);
    let card = await picture('1-import');
    assert.equal(card.count, lang === 'uk' ? '01 з 06' : '01 of 06');
    await click('.welcome-browser[data-browser="edge"]');
    await click('.welcome-primary');
    await until(`!!document.querySelector('.welcome-types')`, 'data types');
    assert.equal(await evaluate(`document.querySelectorAll('.welcome-profiles button').length`), 2, 'Edge profiles');
    await picture('1b-import-choose');
    await click('.welcome-primary');
    await until(`!!document.querySelector('.welcome-report')`, 'import report');
    const read = await requests('import.read');
    assert.equal(read.at(-1).profile, '1');
    assert.equal((await requests('import.commit')).length, 1);
    await picture('1c-import-done');
    await click('.welcome-primary');
    // 2. Colour: Sol's theme editor, saving for the first space; the field is that theme's background.
    await until(`!!document.querySelector('.welcome-card .orbit-editor')`, 'colour card');
    await picture('2-theme');
    const presets = await evaluate(`document.querySelectorAll('.welcome-card .orbit-preset').length`);
    assert(presets > 2, 'palette presets');
    await click('.welcome-card .orbit-preset:nth-child(3)');
    await until(`window.__welcome.requests.some(r => r.method === 'workspace.setTheme' && r.save)`, 'theme saved');
    const saved = (await requests('workspace.setTheme')).filter(r => r.save).at(-1);
    assert.equal(saved.spaceId, 'space-1'); assert(saved.palette, 'a palette is saved');
    await until(`!!document.documentElement.style.getPropertyValue('--theme-palette-gradient')`, 'field from the palette', 3000);
    await picture('2b-theme-palette');
    await click('.welcome-card .orbit-modes [data-mode="dark"]');
    await until(`document.documentElement.dataset.theme === 'dark'`, 'dark card');
    await until(`window.__welcome.requests.filter(r => r.method === 'workspace.setTheme' && r.save).at(-1).mode === 'dark'`, 'dark saved');
    await picture('2c-theme-dark');
    await click('.welcome-card .orbit-modes [data-mode="light"]');  // back to Light for the rest
    await until(`document.documentElement.dataset.theme === 'light'`, 'light card');
    await click('.welcome-primary');
    // 3. Search.
    await until(`!!document.querySelector('.welcome-option[data-name="duckduckgo"]')`, 'search card');
    await click('.welcome-option[data-name="duckduckgo"]');
    await until(`document.querySelector('.welcome-option[data-name="duckduckgo"]').getAttribute('aria-checked') === 'true'`, 'engine chosen');
    await picture('3-search');
    // Back keeps the choices.
    await click('.welcome-back');
    await until(`!!document.querySelector('.welcome-card .orbit-editor')`, 'back to colour');
    await click('.welcome-primary');
    await until(`document.querySelector('.welcome-option[data-name="duckduckgo"]')?.getAttribute('aria-checked') === 'true'`, 'engine kept');
    await click('.welcome-primary');
    // 4. Ad blocking: No is saved and says when it applies.
    await until(`!!document.querySelector('.welcome-option[data-name="no"]')`, 'blocker card');
    await click('.welcome-option[data-name="no"]');
    await until(`document.querySelector('.welcome-option[data-name="no"]').getAttribute('aria-checked') === 'true'`, 'no chosen');
    assert.deepEqual((await requests('welcome.contentBlocker')).at(-1), { method: 'welcome.contentBlocker', value: false });
    await picture('4-blocker');
    await click('.welcome-option[data-name="yes"]');
    await until(`document.querySelector('.welcome-option[data-name="yes"]').getAttribute('aria-checked') === 'true'`, 'yes chosen');
    await click('.welcome-primary');
    await until(`document.querySelectorAll('.welcome-sites button').length === 9`, 'Favorites');
    await until(`Array.from(document.querySelectorAll('.welcome-sites button')).every(button => {
      const icon = button.querySelector('img');
      return icon?.src.startsWith('data:image/') && icon.complete && icon.naturalWidth > 0;
    })`, 'nine offline site icons');
    assert.ok(await evaluate(`document.querySelector('[data-name="drive"]').disabled`));
    if (lang === 'en') {
      await click('[data-name="gmail"]');
      await click('[data-name="github"]');
      assert.ok(await evaluate(`document.querySelector('[data-name="reddit"]').disabled`));
    }
    await picture('5-favorites');
    await click('.welcome-primary');
    await until(`!!document.querySelector('[data-step="default"]')`, 'last step');
    await click('.welcome-back');
    await until(`!!document.querySelector('.welcome-sites')`, 'back to Favorites');
    assert.equal(await evaluate(`document.querySelectorAll('.welcome-sites [aria-checked="true"]').length`), lang === 'en' ? 3 : 1);
    await click('.welcome-primary');
    // 6. Default browser: Yes asks Windows when the setup ends.
    await until(`!!document.querySelector('.welcome-option[data-name="yes"][aria-checked="true"]')`, 'default card');
    card = await picture('6-default');
    assert.equal(card.count, lang === 'uk' ? '06 з 06' : '06 of 06');
    await click('.welcome-primary');
    await until(`window.__welcome.requests.some(r => r.method === 'welcome.finish')`, 'finish', 5000);
    assert.equal((await requests('welcome.makeDefault')).length, 1);
    assert.deepEqual(await requests('welcome.favorites'), lang === 'en' ? [{ method: 'welcome.favorites', sites: ['gmail', 'github'] }] : []);
    report.requests = (await evaluate(`window.__welcome.requests.map(r => r.method)`));
    assert.deepEqual(cdp.errors, [], `${lang}: page errors`);
    return report;
  } finally {
    await Promise.race([cdp.send('Browser.close').catch(() => {}), new Promise(r => setTimeout(r, 1500))]);
    cdp.close();
    if (edge.exitCode === null) edge.kill();
    await new Promise(r => setTimeout(r, 300));
    fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5 });
  }
}

(async () => {
  assert(EDGE, 'Microsoft Edge is required');
  assert(fs.existsSync(path.join(DIST, 'index.html')), 'Build apps/browser-ui first');
  fs.mkdirSync(OUT, { recursive: true });
  const server = await serve();
  try {
    const port = server.address().port, reports = [];
    for (const scenario of ['', 'arc']) reports.push(...await Promise.all(['en', 'uk'].map(lang => run(lang, port, scenario))));
    fs.writeFileSync(path.join(OUT, 'welcome_ui.json'), JSON.stringify(reports, null, 2));
    console.log(`welcome UI: ${reports.map(r => `${r.lang}${r.scenario && ` ${r.scenario}`} ${r.cards.length} cards`).join(', ')}; pictures in ${OUT}`);
  } finally { server.close(); }
})().catch(error => { console.error(error); process.exit(1); });
