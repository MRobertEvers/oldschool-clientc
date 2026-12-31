/*
 * The plugin chrome on the web, used as a person would (make test-web-chrome):
 * a desk, an iPhone with a notch (WebKit, when Playwright has it) and an
 * Android phone. What a surface shows is read from its own picture, so nothing
 * here compares pixels; the pictures are written beside, to be looked at.
 *
 *   node web_chrome_check.mjs <out dir> [desk|iphone|android|lowmem ...]
 *
 * Environment: WEB_CHROME_URL and WEB_CHROME_JS5 (io_server, js5_server),
 * WEB_CHROME_MANIFEST, PLAYWRIGHT_DIR (a folder whose node_modules has
 * playwright or playwright-core). SKIPPED without a browser. The browser's
 * profile is kept in <out dir>, because the first load reads the cache.
 */
import { createRequire } from 'node:module';
import path from 'node:path';

const OUT = path.resolve(process.argv[2] || '.');
const URL_ = process.env.WEB_CHROME_URL || 'http://localhost:47891/';
const JS5 = process.env.WEB_CHROME_JS5 || 'ws://localhost:47892/';
const MANIFEST = process.env.WEB_CHROME_MANIFEST || 'manifests/manifest_osrs243.ini';
const LOAD_MS = Number(process.env.WEB_CHROME_LOAD_MS || 100000);
const IPHONE = 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Mobile/15E148 Safari/604.1';
const PIXEL = 'Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36';
const PHONE = { viewport: { width: 844, height: 390 }, deviceScaleFactor: 3, isMobile: true, hasTouch: true };
const CASES = {
  desk: { engine: 'chromium', options: { viewport: { width: 1400, height: 850 }, deviceScaleFactor: 2 } },
  iphone: { engine: 'webkit', options: { ...PHONE, userAgent: IPHONE }, safe: '0px 59px 21px 59px', orientation: -90 },
  android: { engine: 'chromium', options: { ...PHONE, userAgent: PIXEL } },
  lowmem: { engine: 'chromium', options: { viewport: { width: 1400, height: 850 } }, env: ['TORIRS_LOW_MEMORY=1'], old: true },
};
const sleep = ms => new Promise(r => setTimeout(r, ms));

let playwright;
const req = createRequire(path.join(path.resolve(process.env.PLAYWRIGHT_DIR || process.cwd()), 'noop.js'));
for (const name of ['playwright', 'playwright-core']) {
  try { playwright = playwright || req(name); } catch (err) { /* the other */ }
}
if (!playwright) { console.log('web_chrome_check: SKIPPED: no playwright; set PLAYWRIGHT_DIR'); process.exit(0); }

let failures = 0;
let ran = 0;

async function boot(name) {
  const c = CASES[name];
  const type = playwright[c.engine];
  const options = { headless: true, ...c.options };
  let ctx;
  try { ctx = await type.launchPersistentContext(path.join(OUT, `profile_${name}`), options); } catch (err) {
    if (c.engine === 'webkit') { console.log(`${name}: SKIPPED: no ${c.engine} for this playwright`); return null; }
    try { ctx = await type.launchPersistentContext(path.join(OUT, `profile_${name}`), { ...options, channel: 'chrome' }); } catch (err2) {
      console.log(`${name}: SKIPPED: no browser (${String(err2.message).split('\n')[0]})`);
      return null;
    }
  }
  const page = ctx.pages()[0] || await ctx.newPage();
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  let said = '';
  page.on('console', m => { said = m.text(); });
  /* What a real phone says and an emulated one does not. */
  await page.addInitScript(({ safe, orientation }) => {
    window.testOrientation = orientation;
    window.testVisible = 0;
    if (orientation !== undefined) { Object.defineProperty(window, 'orientation', { get: () => window.testOrientation }); }
    if (!safe) { return; }
    const height = Object.getOwnPropertyDescriptor(VisualViewport.prototype, 'height').get;
    Object.defineProperty(visualViewport, 'height', { get: () => window.testVisible || height.call(visualViewport) });
    document.addEventListener('DOMContentLoaded', () => {
      const style = document.createElement('style');
      style.textContent = `#safe-area-probe{padding:${safe} !important}`;
      document.head.appendChild(style);
    });
  }, { safe: c.safe, orientation: c.orientation });
  let url = `${URL_}?arg=--manifest&arg=${MANIFEST}&arg=--offline&js5_url=${encodeURIComponent(JS5)}&fullcanvas=1&devicecheck=0`;
  for (const e of ['TORIRS_PLUGINS=1', ...(c.env || [])]) { url += `&env=${encodeURIComponent(e)}`; }
  await page.goto(url);
  const t = {
    name, page, ctx, errors,
    check(ok, what, detail) {
      if (!ok) { failures++; }
      console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}: ${what}${ok || detail === undefined ? '' : `: ${JSON.stringify(detail)}`}`);
    },
    shot: what => page.screenshot({ path: path.join(OUT, `${name}_${what}.png`) }),
    /* Every surface: its box, and each run of text with where it stands, in
     * CSS pixels of the page. */
    surfaces: () => page.evaluate(() => {
      const out = {};
      for (const el of document.querySelectorAll('canvas[data-torirs-keys]')) {
        const s = el.torirsSurface;
        const b = el.getBoundingClientRect();
        const k = b.width / el.width;
        const texts = [];
        for (let i = 0; s.words && i < s.words.length; i += 1 + (s.words[i] >>> 8)) {
          if ((s.words[i] & 255) !== 5) { continue; }
          const n = (s.words[i] >>> 8) - 5;
          texts.push({ text: String.fromCharCode(...[...s.words.subarray(i + 6, i + 6 + n)].map(w => w & 255)),
            x: b.left + s.words[i + 3] * k, y: b.top + s.words[i + 4] * k - 4 });
        }
        out[['rail', 'page', 'handle'][s.role]] = { x: b.left, y: b.top, w: b.width, h: b.height, texts };
      }
      return out;
    }),
    async until(f, ms) {
      for (let i = 0; i < ms; i += 100) { const v = await f(await t.surfaces()); if (v) { return v; } await sleep(100); }
      return null;
    },
    /* A cell of the rail, by its character in the icon face. */
    cell: (s, icon) => s.rail && s.rail.texts.find(x => x.text === icon),
    header: () => page.evaluate(() => {
      const seen = id => document.getElementById(id).getClientRects().length > 0;
      return { strip: seen('btn-drawer'), buttons: seen('btn-fullcanvas') || seen('btn-fullscreen'),
        full: document.body.classList.contains('fullcanvas'),
        screen: !!document.fullscreenElement };
    }),
    text: (s, what) => s.page && s.page.texts.find(x => x.text.startsWith(what)),
    keyboard: () => page.evaluate(() => {
      const k = document.getElementById('torirs-keyboard');
      return document.activeElement === k && k.getAttribute('inputmode') === 'text';
    }),
  };
  const bundle = () => page.evaluate(() => document.querySelectorAll('#plugin-chrome-frame').length);
  const up = await t.until(async s => (c.old ? await bundle() : s.rail || s.handle), LOAD_MS);
  t.check(!!up, `the chrome comes up within ${LOAD_MS / 1000} s`, `the page last said: ${said}`);
  /* The profile keeps what was read, so a slow first load goes on next time. */
  if (!up) { await ctx.close(); return null; }
  if (!c.old) { t.check(await bundle() === 0, 'and no old bundle is loaded'); }
  await sleep(1500);
  return t;
}

/** Open the list, then a plugin's settings, and answer the field. */
async function settings(t, tap) {
  const s = await t.surfaces();
  /* The first cell: below the corner when the rail is in a phone's margin. */
  const corner = s.rail.w > 50 ? 41 : 0;
  await tap(s.rail.x + s.rail.w / 2, corner + 22);
  let row = await t.until(x => t.text(x, 'Tile Indicator (C)'), 4000);
  t.check(!!row, 'the plugin list opens');
  await tap(row.x + 20, row.y);
  row = await t.until(x => t.text(x, 'True tile fill opacity'), 4000);
  t.check(!!row, 'a plugin opens its settings');
  await sleep(300);
  return { x: row.x + 60, y: row.y + 28 };
}

/* TORIRS_CHROME_ICON_TOOL_RECT and _MAXIMISE: platform_web_items.c. */
const FULL_CANVAS = '#';
const FULLSCREEN = 'B';

/** Until the page's own view of itself is `want`. */
const shows = (t, want) => t.until(async () => {
  const now = await t.header();
  return Object.keys(want).every(k => now[k] === want[k]);
}, 3000);

/** Scroll the rail with a finger until the last of its cells is there. */
async function toItems(t, drag) {
  for (let i = 0; i < 6; i++) {
    const s = await t.surfaces();
    if (t.cell(s, FULLSCREEN)) { return s; }
    await drag(s.rail.x + s.rail.w / 2, 250, s.rail.x + s.rail.w / 2, 100);
    await sleep(200);
  }
  return null;
}

const RUN = {
  async lowmem(t) {
    const h = await t.header();
    t.check(h.strip && !(await t.page.evaluate(() => document.documentElement.classList.contains('torirs-view-on-rail'))),
      'and the page keeps its own view controls', h);
    t.check(Object.keys(await t.surfaces()).length === 0, 'low memory mode keeps the chrome it had');
  },
  async desk(t) {
    const { page } = t;
    const click = (x, y) => page.mouse.click(x, y);
    const game = await page.evaluate(() => document.getElementById('canvas').getBoundingClientRect().right);
    let s = await t.surfaces();
    t.check(s.rail.x >= game && s.rail.x + s.rail.w === 1400, 'the rail stands beside the game', [game, s.rail]);
    let h = await t.header();
    t.check(!h.strip && !h.buttons && h.full, "the page's own strip is gone", h);
    const canvasCell = t.cell(s, FULL_CANVAS), screenCell = t.cell(s, FULLSCREEN);
    t.check(canvasCell && screenCell && canvasCell.y > 700 && screenCell.y > canvasCell.y, 'its controls stand at the foot of the rail', s.rail.texts);
    await page.mouse.move(canvasCell.x + 5, canvasCell.y);
    t.check(await t.until(() => page.evaluate(() => !!document.querySelector('canvas[title="Full canvas"]')), 2000), 'the pointer on one is told what it is');
    await click(canvasCell.x + 5, canvasCell.y);
    t.check(await shows(t, { full: false, buttons: false }), 'full canvas is switched off there');
    await sleep(500);
    await t.shot('windowed');
    s = await t.surfaces();
    t.check(t.cell(s, FULL_CANVAS).y < 850, 'and its button is still on the screen', t.cell(s, FULL_CANVAS));
    await click(t.cell(s, FULL_CANVAS).x + 5, t.cell(s, FULL_CANVAS).y);
    t.check(await shows(t, { full: true }), 'and on again');
    await sleep(500);
    s = await t.surfaces();
    await click(t.cell(s, FULLSCREEN).x + 5, t.cell(s, FULLSCREEN).y);
    t.check(await shows(t, { screen: true }), 'fullscreen is switched on there');
    await sleep(500);
    t.check(!!t.cell(await t.surfaces(), FULLSCREEN), 'and the rail is still up');
    await t.shot('fullscreen');
    /* As Escape does: without the button. The next press must turn it on. */
    await page.evaluate(() => document.exitFullscreen());
    t.check(await shows(t, { screen: false }), 'the browser leaves fullscreen by itself');
    await sleep(500);
    s = await t.surfaces();
    await click(t.cell(s, FULLSCREEN).x + 5, t.cell(s, FULLSCREEN).y);
    t.check(await shows(t, { screen: true }), 'and the button turns it on again');
    await sleep(500);
    s = await t.surfaces();
    await click(t.cell(s, FULLSCREEN).x + 5, t.cell(s, FULLSCREEN).y);
    t.check(await shows(t, { screen: false }), 'and off');
    await sleep(500);
    const field = await settings(t, click);
    await click(field.x, field.y);
    await page.keyboard.type('7');
    t.check(await t.until(x => t.text(x, '407'), 2000), 'what is typed goes in the field');
    await click(400, 400);
    await page.keyboard.type('8');
    await sleep(400);
    s = await t.surfaces();
    t.check(t.text(s, '407') && !t.text(s, '4078'), 'and no longer after a click on the game');
    await t.shot('settings');
    await page.setViewportSize({ width: 1100, height: 600 });
    s = await t.until(x => x.rail.x + x.rail.w === 1100 && x.rail.h === 600 && x, 3000);
    t.check(!!s, 'the rail keeps to the side when the window changes');
  },
  async iphone(t) {
    const { page } = t;
    const tap = async (x, y) => { await page.touchscreen.tap(x, y); await sleep(250); };
    let s = await t.surfaces();
    t.check(s.rail && s.rail.x === 0 && s.rail.w === 59 && !s.handle, 'the rail is in the margin without the notch', s.rail);
    const h = await t.header();
    t.check(!h.strip && !h.buttons, "the page's own strip is gone", h);
    const field = await settings(t, tap);
    await tap(field.x, field.y);
    t.check(await t.until(() => t.keyboard(), 2000), "a field asks for the phone's keyboard");
    await page.evaluate(() => { window.testVisible = 190; visualViewport.dispatchEvent(new Event('resize')); });
    s = await t.until(x => { const f = t.text(x, '40'); return x.page.h === 190 && f && f.y < 186 && x; }, 3000);
    t.check(!!s, 'the page ends at the keyboard, and shows the field', (await t.surfaces()).page.texts.map(x => [x.text, x.y | 0]));
    await t.shot('keyboard');
    await page.evaluate(() => { window.testVisible = 0; visualViewport.dispatchEvent(new Event('resize')); });
    await tap(600, 200);
    t.check(await t.until(async () => !(await t.keyboard()), 2000), 'a tap on the game puts it away');
    await page.evaluate(() => { window.testOrientation = 90; window.dispatchEvent(new Event('orientationchange')); });
    s = await t.until(x => x.rail.x === 785 && x.page.x + x.page.w === 785 && x, 3000);
    t.check(!!s, 'the rail changes sides with the notch');
    await t.shot('turned');
    /* WebKit here has no touch drag to send: a wheel, which is the same list. */
    for (let i = 0; i < 12 && !t.cell(await t.surfaces(), FULLSCREEN); i++) {
      await page.evaluate(() => {
        const el = [...document.querySelectorAll('canvas[data-torirs-keys]')].find(e => e.torirsSurface.role === 0);
        el.dispatchEvent(new WheelEvent('wheel', { deltaY: 40, bubbles: true, cancelable: true }));
      });
      await sleep(150);
    }
    const cell = t.cell(await t.surfaces(), FULLSCREEN);
    t.check(!!cell, 'fullscreen is on the rail');
    await tap(cell.x + 5, cell.y);
    t.check(await t.until(() => page.evaluate(() => !document.getElementById('fullscreen-hint').hidden), 2000), 'and says how, where the browser cannot');
    await t.shot('hint');
  },
  async android(t) {
    const cdp = await t.ctx.newCDPSession(t.page);
    const touch = (type, x, y) => cdp.send('Input.dispatchTouchEvent', { type, touchPoints: type === 'touchEnd' ? [] : [{ x, y }] });
    const tap = async (x, y) => { await touch('touchStart', x, y); await sleep(50); await touch('touchEnd'); await sleep(250); };
    const drag = async (x0, y0, x1, y1) => {
      await touch('touchStart', x0, y0);
      for (let i = 1; i <= 12; i++) { await touch('touchMove', x0 + (x1 - x0) * i / 12, y0 + (y1 - y0) * i / 12); await sleep(20); }
      await touch('touchEnd');
    };
    const middle = b => [b.x + b.w / 2, b.y + b.h / 2];
    let s = await t.surfaces();
    t.check(s.handle && !s.rail, 'without a notch there is a handle');
    await drag(...middle(s.handle), 400, 380);
    s = await t.until(x => x.handle && x.handle.y + x.handle.h > 388 && x, 3000);
    t.check(!!s, 'it parks at the edge it was dragged to', (await t.surfaces()).handle);
    await tap(...middle((await t.surfaces()).handle));
    /* The rail alone would half cover the game's column of keys. */
    let alone = 0;
    s = await t.until(x => { alone += x.rail && !x.page ? 1 : 0; return x.rail && !x.handle && t.text(x, 'Tile Indicator (C)') && x; }, 4000);
    t.check(!!s, 'a tap opens the plugin list in its place');
    t.check(alone === 0, 'and never the rail without a page', alone);
    t.check(!(await t.header()).strip, "the page's own strip does not come with it");
    s = await toItems(t, drag);
    t.check(!!s, "a finger scrolls the rail to the page's controls", (await t.surfaces()).rail.texts);
    await t.shot('items');
    /* Any tap has put a phone in fullscreen by now; its button leaves, for good. */
    t.check(await shows(t, { screen: true }), 'a tap hid the browser bars');
    await tap(t.cell(s, FULLSCREEN).x + 5, t.cell(s, FULLSCREEN).y);
    t.check(await shows(t, { screen: false }), 'the button leaves fullscreen');
    await sleep(800);
    s = await toItems(t, drag);
    await tap(t.cell(s, FULLSCREEN).x + 5, t.cell(s, FULLSCREEN).y);
    t.check(await shows(t, { screen: true }), 'and one press goes back');
    await sleep(800);
    for (let i = 0; i < 6; i++) { s = await t.surfaces(); await drag(s.rail.x + 22, 100, s.rail.x + 22, 250); }
    s = await t.surfaces();
    const before = t.text(s, 'Loot Tracker').y;
    await drag(s.page.x + 80, 300, s.page.x + 80, 150);
    t.check(await t.until(x => { const r = t.text(x, 'Loot Tracker'); return r && before - r.y > 60; }, 2000), 'a finger scrolls the list');
    await t.shot('list');
    await tap(s.rail.x + 22, s.rail.h - 22);
    t.check(await t.until(x => x.handle && !x.rail && !x.page, 3000), 'the foot of the rail closes it');
    await tap(...middle((await t.surfaces()).handle));
    s = await t.until(x => x.page && t.text(x, 'Plugins') && x, 3000);
    t.check(!!s, 'and the handle opens it again');
    await tap(s.page.x + s.page.w - 16, 15);
    t.check(await t.until(x => x.handle && !x.rail && !x.page, 3000), 'its X closes the rail with the page');
  },
};

const wanted = process.argv.slice(3);
await Promise.all((wanted.length ? wanted : Object.keys(CASES)).map(async name => {
  const t = await boot(name);
  if (!t) { return; }
  ran++;
  try { await RUN[name](t); } catch (err) { t.check(false, `stopped: ${String(err.message).split('\n')[0]}`); }
  t.check(t.errors.length === 0, 'no page error', t.errors.slice(0, 3));
  await t.ctx.close();
}));
console.log(ran === 0 && !failures ? 'web_chrome_check: SKIPPED' : `web_chrome_check: ${failures ? `${failures} failure(s)` : 'ok'}`);
process.exit(failures ? 1 : 0);
