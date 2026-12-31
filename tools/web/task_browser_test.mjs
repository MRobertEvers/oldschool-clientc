#!/usr/bin/env node
/*
 * Run the sealed tasks' browser test (web/test/task_browser.html) in headless
 * Google Chrome, over the DevTools protocol, and print what the page found.
 *
 *   node tools/web/task_browser_test.mjs <dir> [out.json]
 *
 * <dir> holds the page, task_web_test.js/.wasm, torirs_worker.js,
 * torirs_worker_module.js/.wasm and task_kinds_set.bin, which make
 * test-task-kinds writes: `make -C src PLATFORM=web OPT=1
 * PLATFORM_TARGET=<dir>/torirs.js web-task-test` puts the others there.
 * Exit 1 when a check fails.
 */
import fs from 'node:fs';
import http from 'node:http';
import path from 'node:path';

import { freePort, openChrome, sleep } from './chrome_page.mjs';

const dir = path.resolve(process.argv[2] || '.');
const outPath = process.argv[3] || '';

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm',
                '.json': 'application/json', '.bin': 'application/octet-stream' };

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

const httpPort = await freePort();
const server = await serve(httpPort);
let failures = [];
const report = {};
const c = await openChrome();
try {
  report.browser = c.browser;
  const url = `http://127.0.0.1:${httpPort}/task_browser.html`;
  report.withWorker = await runPage(c, url);
  failures = failures.concat(check(report.withWorker, ['page', 'worker', 'killed', 'stale']));
  report.noWorker = await runPage(c, url + '?noworker=1');
  failures = failures.concat(check(report.noWorker, ['page']));
  c.close();
} catch (err) {
  failures.push(String(err && err.stack || err));
} finally {
  c.close();
  server.close();
}
report.failures = failures;
const text = JSON.stringify(report, null, 1);
if (outPath) { fs.writeFileSync(outPath, text + '\n'); }
console.log(text);
console.log(failures.length ? `task browser test: ${failures.length} failure(s)` : 'task browser test: OK');
process.exitCode = failures.length ? 1 : 0;
