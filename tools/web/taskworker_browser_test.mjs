#!/usr/bin/env node
/*
 * Run the worker contract's browser test (web/test/taskworker_browser.html)
 * in headless Google Chrome, over the DevTools protocol, and print what the
 * page found.
 *
 *   node tools/web/taskworker_browser_test.mjs <dir> [out.json]
 *
 * <dir> holds the page, taskworker_web_test.js/.wasm, torirs_worker.js,
 * torirs_worker_module.js/.wasm and seed/ (tools/web/taskworker_seed.py):
 * `make -C src PLATFORM=web OPT=1 PLATFORM_TARGET=<dir>/torirs.js
 * web-taskworker-test` puts the first five there. Served with COOP/COEP, so
 * the page is cross-origin isolated and may ask
 * performance.measureUserAgentSpecificMemory for its workers' memory.
 *
 * Two runs: with Workers (the detached clients go to the worker), and with
 * ?noworker=1 (the budget answers no: everything inline). Exit 1 when either
 * run's checks fail.
 */
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';

const dir = path.resolve(process.argv[2] || '.');
const outPath = process.argv[3] || '';
const CHROME = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm',
                '.json': 'application/json', '.bin': 'application/octet-stream' };

function freePort() {
  return new Promise((resolve) => {
    const s = net.createServer();
    s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => resolve(p)); });
  });
}

function serve(port) {
  const server = http.createServer((req, res) => {
    const url = new URL(req.url, 'http://x');
    const file = path.join(dir, decodeURIComponent(url.pathname));
    if (!file.startsWith(dir) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) {
      res.writeHead(404); res.end(); return;
    }
    res.writeHead(200, {
      'Content-Type': TYPES[path.extname(file)] || 'application/octet-stream',
      'Cross-Origin-Opener-Policy': 'same-origin',
      'Cross-Origin-Embedder-Policy': 'require-corp',
      'Cache-Control': 'no-store',
    });
    fs.createReadStream(file).pipe(res);
  });
  return new Promise((resolve) => server.listen(port, '127.0.0.1', () => resolve(server)));
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function cdpTarget(port) {
  for (let i = 0; i < 100; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      const page = list.find((t) => t.type === 'page');
      if (page) { return page.webSocketDebuggerUrl; }
    } catch (err) { /* not up yet */ }
    await sleep(100);
  }
  throw new Error('chrome did not come up');
}

function cdp(wsUrl) {
  const ws = new WebSocket(wsUrl);
  let id = 0;
  const waiting = new Map();
  const consoleLines = [];
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.id && waiting.has(m.id)) { waiting.get(m.id)(m); waiting.delete(m.id); return; }
    if (m.method === 'Runtime.consoleAPICalled') {
      consoleLines.push(m.params.args.map((a) => a.value !== undefined ? a.value : a.description).join(' '));
    } else if (m.method === 'Runtime.exceptionThrown') {
      consoleLines.push('EXCEPTION ' + JSON.stringify(m.params.exceptionDetails.exception || m.params.exceptionDetails.text));
    }
  };
  const ready = new Promise((resolve) => { ws.onopen = resolve; });
  const send = (method, params = {}) => new Promise((resolve) => {
    const n = ++id;
    waiting.set(n, resolve);
    ws.send(JSON.stringify({ id: n, method, params }));
  });
  return { ready, send, consoleLines, close: () => ws.close() };
}

async function runPage(c, url) {
  c.consoleLines.length = 0;
  await c.send('Page.navigate', { url });
  const t0 = Date.now();
  for (;;) {
    const r = await c.send('Runtime.evaluate', { expression: 'window.__done === true', returnByValue: true });
    if (r.result && r.result.result && r.result.result.value === true) { break; }
    if (Date.now() - t0 > 120000) { return { error: 'timed out', console: c.consoleLines.slice() }; }
    await sleep(200);
  }
  const r = await c.send('Runtime.evaluate', { expression: 'JSON.stringify(window.__result)', returnByValue: true });
  const result = JSON.parse(r.result.result.value);
  result.console = c.consoleLines.slice();
  result.wallMs = Date.now() - t0;
  return result;
}

function check(name, result, wantThread) {
  const fails = [];
  if (result.error) { fails.push(result.error); return fails; }
  for (const e of result.effects) {
    if (!e.attached.done || !e.detached.done) { fails.push(`effect ${e.id} not done`); }
    if (!e.same) { fails.push(`effect ${e.id}: attached and detached replies differ`); }
    if (e.attached.placement !== 'serial') { fails.push(`effect ${e.id}: attached open was ${e.attached.placement}`); }
    const want = wantThread ? 'thread' : 'serial';
    if (e.detached.placement !== want) { fails.push(`effect ${e.id}: detached open was ${e.detached.placement}, not ${want}`); }
    if (e.attached.status !== 1) { fails.push(`effect ${e.id}: status ${e.attached.status}`); }
  }
  if (result.missing.status !== 4) { fails.push(`the unstored effect answered ${result.missing.status}, not MISSING (4)`); }
  if (wantThread) {
    if (!result.killed || result.killed.status !== 1 || result.killed.restarts !== 1) {
      fails.push('the client whose worker was killed did not finish inline');
    }
    if (!result.afterKill || result.afterKill.placement !== 'serial') { fails.push('a thread was used after the loss'); }
    if (!result.stats || result.stats.lost !== 1) { fails.push('no loss counted'); }
  } else if (result.stats.opens_thread !== 0) {
    fails.push('a thread was opened with Workers taken away');
  }
  return fails.map((f) => `${name}: ${f}`);
}

const chromePort = await freePort();
const httpPort = await freePort();
const server = await serve(httpPort);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'twtest-chrome-'));
const chrome = spawn(CHROME, ['--headless=new', `--remote-debugging-port=${chromePort}`, `--user-data-dir=${profile}`,
  '--no-first-run', '--no-default-browser-check', '--enable-blink-features=ForceEagerMeasureMemory', 'about:blank'],
  { stdio: ['ignore', 'ignore', 'pipe'] });
let failures = [];
const report = {};
try {
  const c = cdp(await cdpTarget(chromePort));
  await c.ready;
  await c.send('Runtime.enable');
  await c.send('Page.enable');
  const version = await (await fetch(`http://127.0.0.1:${chromePort}/json/version`)).json();
  report.browser = version.Browser;
  report.withWorker = await runPage(c, `http://127.0.0.1:${httpPort}/taskworker_browser.html`);
  failures = failures.concat(check('with a worker', report.withWorker, true));
  report.noWorker = await runPage(c, `http://127.0.0.1:${httpPort}/taskworker_browser.html?noworker=1`);
  failures = failures.concat(check('no worker', report.noWorker, false));
  /* A worker module from another build: refused, everything inline. */
  report.stale = await runPage(c, `http://127.0.0.1:${httpPort}/taskworker_browser.html?stale=1`);
  if (report.stale.error) { failures.push('stale: ' + report.stale.error); }
  else {
    for (const e of report.stale.effects) {
      if (!e.same || !e.detached.done) { failures.push(`stale: effect ${e.id} not answered the same`); }
    }
    if (report.stale.stats.lost !== 1) { failures.push(`stale: the refused worker was not lost (${report.stale.stats.lost})`); }
    if (report.stale.stats.replies_thread !== 0) { failures.push('stale: a refused worker answered'); }
  }
  /* The same bytes across the two runs, and so across a worker, the page
   * and no worker at all. */
  for (let i = 0; i < (report.withWorker.effects || []).length; i++) {
    const a = report.withWorker.effects[i];
    const b = report.noWorker.effects && report.noWorker.effects[i];
    if (!b || a.attached.hash !== b.detached.hash) { failures.push(`effect ${a.id}: the no-worker run's bytes differ`); }
  }
  c.close();
} catch (err) {
  failures.push(String(err && err.stack || err));
} finally {
  chrome.kill('SIGTERM');
  server.close();
}
report.failures = failures;
const text = JSON.stringify(report, null, 1);
if (outPath) { fs.writeFileSync(outPath, text + '\n'); }
console.log(text);
console.log(failures.length ? `taskworker browser test: ${failures.length} failure(s)` : 'taskworker browser test: OK');
process.exitCode = failures.length ? 1 : 0;
