#!/usr/bin/env node
/*
 * Run the sealed tasks' browser test (web/test/coop_browser.html) in headless
 * Google Chrome, over the DevTools protocol, and print what the page found.
 *
 *   node tools/web/coop_browser_test.mjs <dir> [out.json]
 *
 * <dir> holds the page, coop_web_test.js/.wasm, torirs_worker.js,
 * torirs_worker_module.js/.wasm and coop_kinds_set.bin, which make
 * test-coop-kinds writes: `make -C src PLATFORM=web OPT=1
 * PLATFORM_TARGET=<dir>/torirs.js web-coop-test` puts the others there.
 * Exit 1 when a check fails.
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

function check(result, names) {
  if (result.error) { return [result.error]; }
  const fails = [];
  for (const name of names) {
    const run = result.runs.find((r) => r.name === name);
    if (!run) { fails.push(`${name}: did not run`); continue; }
    if (name === 'page') {
      if (run.here !== run.tasks || run.worker !== 0) { fails.push('page: not all here'); }
      continue;
    }
    if (run.differ !== 0) { fails.push(`${name}: ${run.differ} of ${run.tasks} tasks gave other bytes than the page's`); }
    if (run.worker === 0) { fails.push(`${name}: nothing was given to the worker`); }
    if ((name === 'worker') !== (run.again === 0)) { fails.push(`${name}: ${run.again} run again`); }
  }
  return fails;
}

const chromePort = await freePort();
const httpPort = await freePort();
const server = await serve(httpPort);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'coop-chrome-'));
const chrome = spawn(CHROME, ['--headless=new', `--remote-debugging-port=${chromePort}`, `--user-data-dir=${profile}`,
  '--no-first-run', '--no-default-browser-check', '--mute-audio', 'about:blank'],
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
  const url = `http://127.0.0.1:${httpPort}/coop_browser.html`;
  report.withWorker = await runPage(c, url);
  failures = failures.concat(check(report.withWorker, ['page', 'worker', 'killed', 'stale']));
  report.noWorker = await runPage(c, url + '?noworker=1');
  failures = failures.concat(check(report.noWorker, ['page']));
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
console.log(failures.length ? `coop browser test: ${failures.length} failure(s)` : 'coop browser test: OK');
process.exitCode = failures.length ? 1 : 0;
