/*
 * A headless Google Chrome with one page, driven over the DevTools protocol: what
 * the browser tests of this folder share. A profile of its own, muted.
 *
 *   const page = await openChrome();
 *   await page.send('Page.navigate', { url });
 *   page.consoleLines; await page.eval('document.title'); page.close();
 */
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';

const CHROME = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';

export function freePort() {
  return new Promise((resolve) => {
    const s = net.createServer();
    s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => resolve(p)); });
  });
}

export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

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

export async function openChrome() {
  const port = await freePort();
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'torirs-chrome-'));
  const chrome = spawn(CHROME, ['--headless=new', `--remote-debugging-port=${port}`, `--user-data-dir=${profile}`,
    '--no-first-run', '--no-default-browser-check', '--mute-audio', 'about:blank'],
    { stdio: ['ignore', 'ignore', 'pipe'] });
  const page = cdp(await cdpTarget(port));
  await page.ready;
  await page.send('Runtime.enable');
  await page.send('Page.enable');
  return {
    ...page,
    browser: (await (await fetch(`http://127.0.0.1:${port}/json/version`)).json()).Browser,
    /* The value of `expression` in the page, a promise's when it is one. */
    async eval(expression) {
      const r = await page.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
      if (!r.result || r.result.exceptionDetails) { throw new Error(`in the page: ${JSON.stringify(r.result || r)}`); }
      return r.result.result.value;
    },
    close() {
      page.close();
      chrome.kill('SIGTERM');
    },
  };
}
