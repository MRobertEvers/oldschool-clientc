#!/usr/bin/env node
/*
 * The web client keeps its WebGL renderer through what browsers do to it.
 *
 *   node tools/web/web_gl_survive.mjs <out dir>
 *
 * Runs the shipped page (build-web/, behind an io_server with the osrs243
 * bench manifest and a js5_server: `make -C src test-web-gl-survive` starts
 * them) in headless Chromium through Playwright, on the default renderer
 * (WebGL 2 z-buffer), offline on one square with the camera pinned, and checks:
 *
 *   1. the heap: malloc's peak over the boot and the first world stays under
 *      WEB_GL_HEAP_BUDGET_MB (default 128: measured 84 MB on 2026-12-13, so
 *      a change that doubles the peak fails here);
 *   2. a lost context is survived, at three moments -- at launch before the
 *      world, while the first world is building, and with the world drawn:
 *      WEBGL_lose_context.loseContext(), 1.5 s, restoreContext(); the client
 *      must re-make the same renderer ("re-baked as 8"), record no renderer
 *      failure (torirs.renderer_fallback stays empty), keep reporting kind 8,
 *      and draw the same picture again (screenshot within a tolerance of the
 *      one before the loss);
 *   3. a refused world buffer (TORIRS_GPU_POOL_TEST_MB, below what two scenes
 *      take) is answered by the renderer carrying on with one world build,
 *      not by a failure, with the world drawn;
 *   4. a context that never comes back IS a failure after the deadline (the
 *      owner's rule: software, and the note for later boots).
 *
 * Environment: WEB_GL_URL (the io_server, default http://localhost:47581/),
 * WEB_GL_JS5 (default ws://localhost:47595/), WEB_GL_ANGLE (d3d11, vulkan,
 * metal, swiftshader; default: the platform's GPU), PLAYWRIGHT_DIR (a folder
 * whose node_modules holds playwright). Prints SKIPPED and exits 0 when
 * Playwright or its browser is not installed.
 */
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';

const OUT = path.resolve(process.argv[2] || 'web_gl_survive');
fs.mkdirSync(OUT, { recursive: true });
const BASE = process.env.WEB_GL_URL || 'http://localhost:47581/';
const JS5 = process.env.WEB_GL_JS5 || 'ws://localhost:47595/';
const BUDGET_MB = Number(process.env.WEB_GL_HEAP_BUDGET_MB || 128);
const POOL_TEST_MB = Number(process.env.WEB_GL_POOL_TEST_MB || 30);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

let chromium;
try {
  const req = createRequire(path.join(path.resolve(process.env.PLAYWRIGHT_DIR || process.cwd()), 'noop.js'));
  ({ chromium } = req('playwright'));
} catch (err) {
  console.log(`web_gl_survive: SKIPPED: no playwright (${String(err.message).split('\n')[0]}); set PLAYWRIGHT_DIR`);
  process.exit(0);
}
const angle = process.env.WEB_GL_ANGLE;
const args = ['--enable-gpu', '--ignore-gpu-blocklist'];
if (angle === 'swiftshader') { args.push('--use-angle=swiftshader', '--enable-unsafe-swiftshader'); }
else if (angle) { args.push(`--use-angle=${angle}`); }
let browser;
try {
  browser = await chromium.launch({ headless: true, args });
} catch (err) {
  console.log(`web_gl_survive: SKIPPED: playwright has no browser (${String(err.message).split('\n')[0]})`);
  process.exit(0);
}

let checks = 0;
let failures = 0;
const check = (ok, what, detail) => {
  checks++;
  if (!ok) { failures++; }
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}${detail ? `: ${detail}` : ''}`);
};

/* One boot of the page in a fresh context: nothing remembered from the last. */
async function boot(tag, env) {
  const ctx = await browser.newContext({ viewport: { width: 1280, height: 720 } });
  const page = await ctx.newPage();
  const logs = [];
  const t0 = Date.now();
  page.on('console', (m) => logs.push(`[${((Date.now() - t0) / 1000).toFixed(1)}s] ${m.text()}`));
  page.on('pageerror', (e) => logs.push(`[pageerror] ${e.message}`));
  let url = `${BASE}?arg=--manifest&arg=manifests/manifest_osrs243_bench.ini&js5_url=${encodeURIComponent(JS5)}` +
    `&fullcanvas=1&devicecheck=0&env=${encodeURIComponent('TORIRS_WORLD_MAP=50,50')}`;
  for (const e of env || []) { url += `&env=${encodeURIComponent(e)}`; }
  await page.goto(url);
  const self = {
    tag, page, ctx, logs,
    has: (re) => logs.some((l) => re.test(l)),
    async until(re, ms) {
      for (let waited = 0; waited < ms; waited += 250) { if (self.has(re)) { return true; } await sleep(250); }
      return false;
    },
    async mem() {
      return page.evaluate(() => {
        const M = window.Module;
        const used = M._torirs_heap_measure();
        const snap = window.ToriRS_Telemetry ? window.ToriRS_Telemetry.snapshot() : null;
        return { heap: M.HEAPU8.buffer.byteLength, used, peak: M._torirs_heap_peak_measured(), gl: snap && snap.gl };
      });
    },
    /* The world is drawn and still: GPU world bytes present, malloc steady. */
    async settled(ms) {
      let last = -1;
      let still = 0;
      for (let waited = 0; waited < ms; waited += 1000) {
        await sleep(1000);
        const m = await self.mem().catch(() => null);
        if (!m || !m.gl || !(m.gl.buf > 4 << 20)) { still = 0; continue; }
        still = Math.abs(m.used - last) < (256 << 10) ? still + 1 : 0;
        last = m.used;
        if (still >= 4) { return m; }
      }
      return null;
    },
    async store() {
      return page.evaluate(() => ({ renderer: localStorage.getItem('torirs.renderer'), fallback: localStorage.getItem('torirs.renderer_fallback') }));
    },
    async lose(restoreAfterMs) {
      await page.evaluate(() => {
        const c = window.Module.canvas;
        const ext = (c.getContext('webgl2') || c.getContext('webgl')).getExtension('WEBGL_lose_context');
        window.__survive_ext = ext;
        ext.loseContext();
      });
      if (restoreAfterMs === null) { return; }
      await sleep(restoreAfterMs);
      await page.evaluate(() => window.__survive_ext.restoreContext());
    },
    async shot(name) { const b = await page.screenshot(); fs.writeFileSync(path.join(OUT, `${tag}_${name}.png`), b); return b; },
    async close() { fs.writeFileSync(path.join(OUT, `${tag}_console.txt`), logs.join('\n')); await ctx.close(); },
  };
  return self;
}

/* Mean absolute difference per channel of two screenshots (0..255), worked
 * out in a page: no image library needed. */
const diffPage = await (await browser.newContext()).newPage();
async function diff(a, b) {
  return diffPage.evaluate(async ([x, y]) => {
    const load = (src) => new Promise((res) => { const i = new Image(); i.onload = () => res(i); i.src = src; });
    const [ia, ib] = await Promise.all([load(x), load(y)]);
    const w = Math.min(ia.width, ib.width); const h = Math.min(ia.height, ib.height);
    const px = (img) => { const c = document.createElement('canvas'); c.width = w; c.height = h; const g = c.getContext('2d'); g.drawImage(img, 0, 0); return g.getImageData(0, 0, w, h).data; };
    const pa = px(ia); const pb = px(ib);
    let sum = 0; let dark = 0;
    for (let i = 0; i < pa.length; i += 4) {
      sum += Math.abs(pa[i] - pb[i]) + Math.abs(pa[i + 1] - pb[i + 1]) + Math.abs(pa[i + 2] - pb[i + 2]);
      if (pb[i] + pb[i + 1] + pb[i + 2] < 24) { dark++; }
    }
    return { mad: sum / (pa.length / 4 * 3), dark: dark / (pa.length / 4) };
  }, [`data:image/png;base64,${a.toString('base64')}`, `data:image/png;base64,${b.toString('base64')}`]);
}
/* Water and the flags move: two pictures of the same still scene differ a
 * little. Measured run to run on 2026-12-13: under 2; a black or missing
 * world is 30 and more. */
const SAME = 6;
const sameKind = (s) => s.renderer === '8' && !s.fallback;

/* ---- 1 and 2c: the default renderer, its heap, a loss with the world drawn */
let b = await boot('world');
check(await b.until(/renderer: 8 \(--webgl2-zbuffer\) at launch/, 60000), 'the default renderer is WebGL 2 z-buffer');
let m = await b.settled(90000);
check(!!m, 'the first world is built and still');
const ref = await b.shot('before');
await sleep(3000);
const ref2 = await b.shot('before2');
const still = await diff(ref, ref2);
console.log(`     the same scene 3 s apart differs by ${still.mad.toFixed(2)}`);
if (m) {
  check(m.peak < BUDGET_MB * 1048576, `heap peak ${(m.peak / 1048576).toFixed(1)} MB under the ${BUDGET_MB} MB budget`);
  console.log(`     heap ${(m.heap / 1048576).toFixed(0)} MB, in use ${(m.used / 1048576).toFixed(1)} MB, GL buffers ${(m.gl.buf / 1048576).toFixed(1)} MB, textures ${(m.gl.tex / 1048576).toFixed(1)} MB`);
}
await b.lose(1500);
check(await b.until(/re-baked as 8/, 20000), 'in world: restored, the same renderer re-made');
await b.settled(30000);
let after = await b.shot('after');
let d = await diff(ref, after);
check(d.mad < SAME, `in world: the picture after the restore matches the one before`, `difference ${d.mad.toFixed(2)}, dark ${(d.dark * 100).toFixed(0)}%`);
let st = await b.store();
check(sameKind(st), 'in world: still kind 8, no renderer failure noted', JSON.stringify(st));
check(!b.has(/failed \(/), 'in world: no renderer failure in the log');
await b.close();

/* ---- 2a and 2b: a loss at launch, and while the first world builds */
for (const [tag, when] of [['launch', /renderer: 8 \(--webgl2-zbuffer\) at launch/], ['building', /gpu_world|es3_world|world_job|cache: .*model/i]]) {
  b = await boot(tag);
  await b.until(when, 60000);
  if (tag === 'building') {
    /* The first world's GPU buffers are being filled. */
    for (let i = 0; i < 120; i++) { const mm = await b.mem().catch(() => null); if (mm && mm.gl && mm.gl.buf > 4 << 20) { break; } await sleep(250); }
  }
  await b.lose(1500);
  check(await b.until(/re-baked as 8/, 30000), `${tag}: restored, the same renderer re-made`);
  check(!!(await b.settled(90000)), `${tag}: the world is built after the restore`);
  after = await b.shot('after');
  d = await diff(ref, after);
  check(d.mad < SAME, `${tag}: the picture matches the undisturbed boot's`, `difference ${d.mad.toFixed(2)}, dark ${(d.dark * 100).toFixed(0)}%`);
  st = await b.store();
  check(sameKind(st), `${tag}: still kind 8, no renderer failure noted`, JSON.stringify(st));
  await b.close();
}

/* ---- 3: a refused world buffer */
b = await boot('refused', [`TORIRS_GPU_POOL_TEST_MB=${POOL_TEST_MB}`]);
check(await b.until(/carries on holding one world build/, 90000), 'refused: the renderer carries on holding one world build');
m = await b.settled(90000);
check(!!m, 'refused: the world is built');
after = await b.shot('after');
d = await diff(ref, after);
check(d.mad < SAME, 'refused: the picture matches the undisturbed boot\'s', `difference ${d.mad.toFixed(2)}`);
st = await b.store();
check(sameKind(st), 'refused: still kind 8, no renderer failure noted', JSON.stringify(st));
await b.close();

/* ---- 4: a context that never comes back */
b = await boot('never');
await b.settled(90000);
await b.lose(null);
check(await b.until(/not restored in 15 s/, 30000), 'never restored: a renderer failure after the deadline');
check(await b.until(/renderer: 8 -> 0 started/, 10000), 'never restored: the client switched to software');
st = await b.store();
check(st.renderer === '0' && !!st.fallback, 'never restored: the note for later boots is kept', JSON.stringify(st));
/* The owner's rule: software until the PLAYER asks again -- through the rest
 * of this session and the next boots, which a reload is. */
let mark = b.logs.length;
await b.page.reload();
check(await b.until(/renderer: 0 \(--soft3d\) at launch/, 60000), 'never restored: the reload boots software');
await sleep(30000);
const back = b.logs.slice(mark).filter((l) => /-> 8 started|fallback cleared/.test(l));
check(back.length === 0, 'never restored: 30 s after the reload still software, the note standing', back.join(' | '));
st = await b.store();
check(st.renderer === '0' && !!st.fallback, 'never restored: after the reload the note stands', JSON.stringify(st));
await b.close();

/* ---- 5: the page's switch to software before preferences have loaded. A
 * failure early in a boot asked for software, and the client's saved
 * preferences, loading a few seconds later, put the GPU renderer back and
 * reported it as the player's pick, which cleared the note. */
b = await boot('early');
await b.until(/renderer: 8 \(--webgl2-zbuffer\) at launch/, 60000);
await b.page.evaluate(() => window.Module._torirs_web_renderer_request(1));
check(await b.until(/renderer: 8 -> 0 started/, 10000), 'early: the page\'s request switches to software');
await sleep(30000);
check(!b.has(/-> 8 started/), 'early: 30 s later, preferences loaded, still software');
check(!b.has(/fallback cleared: a renderer was picked/), 'early: the page\'s own request is not taken for the player\'s pick');
await b.close();

/* ---- 6: a phone backgrounds the tab and drops its context; it comes back
 * when the tab is shown. Hidden time is not the restore deadline's: 40 s
 * hidden (the deadline is 15 s of visible time) is survived. */
b = await boot('hidden');
await b.settled(90000);
const setHidden = (hidden) => b.page.evaluate((h) => {
  Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => (h ? 'hidden' : 'visible') });
  Object.defineProperty(document, 'hidden', { configurable: true, get: () => h });
  document.dispatchEvent(new Event('visibilitychange'));
}, hidden);
await setHidden(true);
await b.lose(null);
await sleep(40000);
await setHidden(false);
await sleep(1000);
await b.page.evaluate(() => window.__survive_ext.restoreContext());
check(await b.until(/re-baked as 8/, 20000), 'hidden: restored on return, the same renderer re-made');
check(!b.has(/failed \(/), 'hidden: 40 s hidden without a context is not a failure');
await b.settled(30000);
after = await b.shot('after');
d = await diff(ref, after);
check(d.mad < SAME, 'hidden: the picture after the return matches', `difference ${d.mad.toFixed(2)}`);
await b.close();

/* ---- 7: the tab killed while the GPU renderer runs (an out-of-memory kill):
 * the next boot is software, and stays so for 30 s and across a reload. */
b = await boot('crash');
await b.settled(90000);
{
  const url = b.page.url();
  const s = await b.ctx.newCDPSession(b.page);
  const gone = new Promise((r) => b.page.once('crash', () => r(true)));
  s.send('Page.crash').catch(() => {});
  await Promise.race([gone, sleep(10000)]);
  await b.page.close().catch(() => {});
  const page = await b.ctx.newPage();
  const logs = [];
  page.on('console', (msg) => logs.push(msg.text()));
  await page.goto(url);
  const until = async (re, ms) => { for (let w = 0; w < ms; w += 250) { if (logs.some((l) => re.test(l))) { return true; } await sleep(250); } return false; };
  check(await until(/renderer: 0 \(--soft3d\) at launch/, 60000), 'crash: the next boot is software');
  await sleep(30000);
  check(!logs.some((l) => /-> 8 started|fallback cleared/.test(l)), 'crash: 30 s later still software, the note standing');
  logs.length = 0;
  await page.reload();
  check(await until(/renderer: 0 \(--soft3d\) at launch/, 60000), 'crash: a reload is still software');
  await sleep(30000);
  check(!logs.some((l) => /-> 8 started|fallback cleared/.test(l)), 'crash: 30 s after the reload still software');
  fs.writeFileSync(path.join(OUT, 'crash_next_console.txt'), logs.join('\n'));
  await b.ctx.close();
}

await browser.close();
console.log(`web_gl_survive: ${checks - failures} of ${checks} checks passed`);
process.exit(failures ? 1 : 0);
