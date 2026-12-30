// play.mjs: play an RSProx recording in the web client, turning the camera, over ticks --from..--to.
//   node play.mjs --arm <folder on site.py> --rec <N of idxN.bin> --from T0 --to T1 [--r webgl2-zbuffer|soft3d]
//     [--seek] [--speed X (normal pace, with the worker)] [--pgo <out prefix>] [--profile f.cpuprofile] [--shot f.png]
//     [--cdp URL (a Chrome elsewhere)] [--nodraw (GPU draws stubbed)] [--webkit] [--still] [--limit seconds]
//     [--prof <browser profile> --waitfill (fill it once; a copy at ./warm is then used by every run)]
// Prints one JSON line: time per main-loop turn. site.py on --port 8641, js5_server on --js5 43651.
import { createRequire } from 'module'; import fs from 'fs'; import os from 'os'; import path from 'path'; import { execFileSync } from 'child_process';
const require = createRequire(new URL('../memtrace/package.json', import.meta.url));
const { chromium, webkit } = require('playwright');
const A = {}; for (let i = 2; i < process.argv.length; i++) { const k = process.argv[i].slice(2); const v = process.argv[i + 1]; if (v === undefined || v.startsWith('--')) A[k] = true; else { A[k] = v; i++; } }
const port = A.port || 8641, js5 = A.js5 || 43651, from = +(A.from || 40), to = +(A.to || 400);
const [w, h] = (A.size || '1280x800').split('x').map(Number);
const log = (...a) => console.error(...a);
const FLAGS = ['--mute-audio', '--disable-backgrounding-occluded-windows', '--disable-renderer-backgrounding', '--disable-background-timer-throttling',
  '--enable-gpu', '--ignore-gpu-blocklist', '--no-default-browser-check', '--disable-search-engine-choice-screen', '--password-store=basic',
  '--disable-features=LocalNetworkAccessChecks,BlockInsecurePrivateNetworkRequests'];
const INIT = `(() => {
  const N = 4e6, buf = new Float32Array(N); let n = 0; const T = window.__T = { big: [], on: false, reset() { n = 0; }, get() { return Array.from(buf.subarray(0, n)); }, n: () => n };
  const timed = f => (...a) => { const t = performance.now(); try { return f(...a); } finally { if (T.on && n < N) { const d = performance.now() - t; buf[n++] = d; if (d > 6) T.big.push([t, d]); } } };
  const ch = new MessageChannel(); const q = []; ch.port1.onmessage = () => { const f = q.shift(); if (f) f(); };
  window.setImmediate = f => { q.push(timed(f)); ch.port2.postMessage(0); return 1; }; window.clearImmediate = () => {};
  if (!window.scheduler) window.scheduler = { postTask: f => { q.push(timed(f)); ch.port2.postMessage(0); } }; else if (scheduler.postTask) { const pt = scheduler.postTask.bind(scheduler); scheduler.postTask = (f, o) => pt(timed(f), o); }
  const raf = window.requestAnimationFrame.bind(window); window.requestAnimationFrame = f => raf(timed(f));
  window.__long = []; try { new PerformanceObserver(l => { for (const e of l.getEntries()) window.__long.push(Math.round(e.duration)); }).observe({ entryTypes: ['longtask'] }); } catch (e) {}
})();`;
let ctx, browser, prof, page;
if (A.webkit) { prof = fs.mkdtempSync(path.join(os.tmpdir(), 'pgoprof-')); ctx = await webkit.launchPersistentContext(prof, { headless: true, executablePath: os.homedir() + '/Library/Caches/ms-playwright/webkit-2359/pw_run.sh', viewport: { width: w, height: h } }); } else if (A.cdp) { browser = await chromium.connectOverCDP(A.cdp); ctx = browser.contexts()[0]; for (const p of ctx.pages()) if (p.url() !== 'about:blank') await p.close().catch(() => {}); }
else {
  prof = A.prof; if (!prof) { prof = fs.mkdtempSync(path.join(os.tmpdir(), 'pgoprof-')); const warm = path.join(path.dirname(new URL(import.meta.url).pathname), 'warm');
    if (fs.existsSync(warm) && !A.cold) { fs.rmdirSync(prof); execFileSync('cp', ['-cR', warm, prof]); } }
  ctx = await chromium.launchPersistentContext(prof, { channel: 'chrome', headless: true, viewport: { width: w, height: h }, args: [...FLAGS, '--use-angle=metal'] });
}
const done = async c => { if (A.waitfill) { const e = Date.now() + 100000; while (Date.now() < e && !cons.some(x => /fills landed/.test(x))) await new Promise(r => setTimeout(r, 200)); log('filled', cons.some(x => /fills landed/.test(x))); await new Promise(r => setTimeout(r, 1500)); } try { if (browser) { await page.close(); await browser.close(); } else { await Promise.race([ctx.close(), new Promise(r => setTimeout(r, 3000))]); try { execFileSync('pkill', ['-f', 'user-data-dir=' + prof]); } catch (e) {} } } catch (e) {} if (prof && !A.prof) fs.rmSync(prof, { recursive: true, force: true }); process.exit(c); };
setTimeout(() => { log('hard stop'); done(3); }, (+(A.limit || 170)) * 1000);
page = browser ? await ctx.newPage() : (ctx.pages()[0] || await ctx.newPage());
await page.addInitScript(INIT); if (A.nodraw) await page.addInitScript(() => { const P = WebGL2RenderingContext.prototype; for (const k of ['drawElements', 'drawArrays', 'drawElementsInstanced', 'drawArraysInstanced', 'drawRangeElements']) P[k] = function () {}; }); if (browser) await page.setViewportSize({ width: w, height: h });
const cons = []; page.on('console', m => { cons.push(m.text()); if (A.v) log('  c:', m.text().slice(0, 300)); });
page.on('pageerror', e => { cons.push('pageerror ' + e.message); log('pageerror', e.message); });
const q = new URLSearchParams({ replay: `/rec/${A.rec}.bin`, args: `--manifest,manifests/manifest_osrs243_replay.ini,--${A.r || 'webgl2-zbuffer'}`, js5_port: js5, ...(A.speed ? { speed: A.speed } : { unlocked: '1' }), telemetry: '0', devicecheck: '0', fullcanvas: '1' });
if (A.env) q.set('env', A.env);
const t0 = Date.now(); await page.goto(`http://127.0.0.1:${port}/${A.arm}/index.html?${q}`);
const st = () => page.evaluate(() => window.ToriRS_Replay && window.ToriRS_Replay.status());
const waitTick = async t => { let last = -1, same = 0; for (;;) { const s = await st().catch(() => null); if (s && s.tick >= t) return s; if (s && s.phase && /end|done|finish/.test(s.phase)) return s;
  if (s && s.tick === last) { if (++same > 400) throw new Error('stuck at ' + JSON.stringify(s)); } else { same = 0; last = s ? s.tick : -1; } await page.waitForTimeout(40); } };
try {
  if (A.speed || A.seek) { await waitTick(3); await page.evaluate(t => { ToriRS_Replay.seek(t); ToriRS_Replay.run(); }, from); await page.waitForTimeout(500); for (;;) { const s = await st(); if (s && !s.seeking && s.tick >= from) break; await page.waitForTimeout(50); } await page.waitForTimeout(A.speed ? 1500 : 300); }
  await waitTick(from); const boot = Date.now() - t0;
  const cdp = A.webkit ? { send: async m => m === 'Performance.getMetrics' ? { metrics: [{ name: 'TaskDuration', value: 0 }, { name: 'NavigationStart', value: 0 }] } : {} } : await ctx.newCDPSession(page);
  await cdp.send('Performance.enable', { timeDomain: 'threadTicks' });
  const M = async () => Object.fromEntries((await cdp.send('Performance.getMetrics')).metrics.map(m => [m.name, m.value]));
  await page.mouse.click(w / 2, h / 2 - 60, { button: 'middle' }).catch(() => {});
  if (!A.still) await page.keyboard.down('ArrowLeft');
  if (A.profile) { await cdp.send('Profiler.enable'); await cdp.send('Profiler.setSamplingInterval', { interval: +(A.interval || 200) }); await cdp.send('Profiler.start'); }
  const m0 = await M(), w0 = Date.now(); const s0 = await st();
  await page.evaluate(() => { __T.reset(); __long.length = 0; __T.on = true; });
  const s1 = await waitTick(to);
  await page.evaluate(() => { __T.on = false; }); const m1 = await M(), w1 = Date.now();
  if (A.profile) { const p = await cdp.send('Profiler.stop'); p.profile.big = await page.evaluate(() => __T.big); p.profile.nav = m1.NavigationStart * 1e6; fs.writeFileSync(A.profile, JSON.stringify(p.profile)); }
  if (!A.still) await page.keyboard.up('ArrowLeft');
  const fr = await page.evaluate(() => __T.get()), lt = await page.evaluate(() => __long.slice());
  if (A.shot) { await page.evaluate(() => ToriRS_Replay.setUnlocked(false)); await page.waitForTimeout(300); await page.screenshot({ path: A.shot }); }
  if (A.pgo) {
    const grab = async (tgt, f) => { const b = await tgt.evaluate(() => { const g = globalThis.__pgo; if (!g) return null; const a = g.dump(); if (!a) return ''; let s = ''; for (let i = 0; i < a.length; i += 32768) s += String.fromCharCode.apply(null, a.subarray(i, i + 32768)); return btoa(s); });
      log('pgo', f, b === null ? 'no hook' : b.length); if (b) fs.writeFileSync(f, Buffer.from(b, 'base64')); };
    await grab(page, `${A.pgo}.page.profraw`); let i = 0; for (const wk of page.workers()) await grab(wk, `${A.pgo}.w${i++}.profraw`).catch(e => log('worker', e.message));
  }
  const s = fr.slice().sort((a, b) => a - b), sum = fr.reduce((a, b) => a + b, 0), pc = x => +s[Math.min(s.length - 1, Math.floor(x * s.length))].toFixed(3);
  const ticks = s1.tick - s0.tick;
  console.log(JSON.stringify({ arm: A.arm, rec: +A.rec, r: A.r || 'webgl2-zbuffer', ticks, turns: fr.length, boot, wall: w1 - w0, cpu: +((m1.TaskDuration - m0.TaskDuration) * 1000).toFixed(0), sum: +sum.toFixed(0),
    ms_turn: +(sum / fr.length).toFixed(4), cpu_turn: +((m1.TaskDuration - m0.TaskDuration) * 1000 / fr.length).toFixed(4), p50: pc(.5), p95: pc(.95), p99: pc(.99), p999: pc(.999), max: pc(1), over20: s.filter(x => x > 20).length, over10: s.filter(x => x > 10).length, longs: lt.length, worker: await page.evaluate(() => { try { const w = Module.torirsWorkerRecord || null; return w ? [w.posted, w.received] : null; } catch (e) { return null; } }), wk: page.workers().length, heapMB: await page.evaluate(() => Module.HEAPU8.length >> 20) }));
  if (A.dumpframes) fs.writeFileSync(A.dumpframes, JSON.stringify(fr.map(x => +x.toFixed(3))));
  await done(0);
} catch (e) { log('FAILED', e.message, cons.slice(-12).join('\n').slice(0, 2500)); await page.screenshot({ path: path.join(os.tmpdir(), 'play_fail.png') }).catch(() => {}); await done(2); }
