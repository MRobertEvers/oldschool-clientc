#!/usr/bin/env node
/*
 * The page's copy of its boot files, in a real browser: it belongs to the client
 * build that kept it (torirs_host.js boot.fetch).
 *
 *   node tools/web/boot_copy_test.mjs <dir>
 *
 * <dir> holds torirs.js, torirs.wasm and what they load, as `make -C src
 * PLATFORM=web OPT=1 PLATFORM_TARGET=<dir>/torirs.js all` leaves them. The rest of
 * the page and the boot files are this checkout's. No game server: the page is
 * followed to the point where the client has its files. A build is what the
 * module's ETag says, so two are made of one.
 *
 *   1  build A, the server answers: the page boots, and keeps a copy
 *   2  build B, boot files refused: it says so, and boots from nothing
 *   3  answered at last, with other files: it boots from those
 *   4  build B again, refused: it boots from its own copy
 *
 * Exit 1 when a check fails.
 */
import fs from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { freePort, openChrome, sleep } from './chrome_page.mjs';

const MANIFEST = 'manifests/manifest_osrs243.ini';
/* A database of its own, and by its name one that does not wait at the device panel
 * for a pick (index.html). */
const DATABASE = 'ws_boot_copy';
const WAIT_MS = 30000;
const dir = path.resolve(process.argv[2] || '.');
const checkout = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css',
                '.wasm': 'application/wasm' };

if (!fs.existsSync(path.join(dir, 'torirs.wasm'))) {
  console.log(`boot copy test: no torirs.wasm in ${dir}`);
  process.exit(2);
}

/* What the server is: which build it serves, what is in its boot files, and
 * whether it hands those out. */
const now = { build: 'A', files: 'first', refuse: false, refused: 0 };

function bootFile(res, name) {
  const file = path.join(checkout, name);
  if (!file.startsWith(checkout) || !fs.existsSync(file)) { res.writeHead(404); res.end(); return; }
  const body = `${fs.readFileSync(file, 'latin1')}\n; served as ${now.files}\n`;
  res.writeHead(200, { ETag: `"${now.files}-${name}"`, 'Cache-Control': 'no-store' });
  res.end(Buffer.from(body, 'latin1'));
}

function answer(req, res) {
  const name = path.normalize(decodeURIComponent(new URL(req.url, 'http://x').pathname)).replace(/^\/+/, '');
  const boot = name.startsWith('boot/') || name.endsWith('.ini');
  if (boot && now.refuse) { now.refused++; req.socket.destroy(); return; }
  if (boot) { bootFile(res, name.replace(/^boot\//, '')); return; }
  const file = [dir, path.join(checkout, 'src/web')].map(root => path.join(root, name || 'index.html'))
    .find(at => fs.existsSync(at) && !fs.statSync(at).isDirectory());
  if (!file) { res.writeHead(404); res.end(); return; }
  res.writeHead(200, {
    'Content-Type': TYPES[path.extname(file)] || 'application/octet-stream',
    'Cache-Control': 'no-store',
    ETag: `"${now.build}-${path.basename(file)}"`,
  });
  fs.createReadStream(file).pipe(res);
}

const failures = [];
function check(ok, what) {
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`);
  if (!ok) { failures.push(what); }
}

const port = await freePort();
const server = http.createServer(answer);
await new Promise(resolve => server.listen(port, '127.0.0.1', resolve));
const page = await openChrome();

async function until(what, probe) {
  for (const t0 = Date.now(); Date.now() - t0 < WAIT_MS; await sleep(100)) {
    try { if (await probe()) { return true; } } catch (err) { /* between two documents */ }
  }
  console.log(`  (waited ${WAIT_MS / 1000} s until ${what}; the page said: ${page.consoleLines.slice(-6).join(' | ')})`);
  return false;
}

const open = () => {
  page.consoleLines.length = 0;
  return page.send('Page.navigate', { url: `http://127.0.0.1:${port}/index.html?idb=${DATABASE}&args=--manifest,${MANIFEST}` });
};
const said = text => page.consoleLines.some(line => line.includes(text));
const status = () => page.eval("document.getElementById('status').textContent");
const staged = () => until('the client has its files', () => said('torirs: boot files manifests/'));
const manifestSays = async () => (await page.eval(`new TextDecoder('latin1').decode(Module.FS.readFile('/${MANIFEST}'))`))
  .trim().split('\n').pop();
const copy = () => page.eval(`ToriRS_IDB.bootGet('${MANIFEST}').then(row => row && row.build)`);

try {
  console.log('1: build A, answered');
  await open();
  check(await staged(), 'the page boots');
  check(await until('a copy is kept', async () => (await copy()) === '"A-torirs.wasm"'), 'and keeps a copy as build A\'s');

  console.log('2: build B, boot files refused');
  Object.assign(now, { build: 'B', files: 'second', refuse: true });
  await open();
  check(await until('it says so', async () => /not answering\. Trying again/.test(await status())), 'the page says that the server does not answer');
  const before = now.refused;
  check(await until('it asks again', () => now.refused > before), 'and asks again');
  check(!said('torirs: boot files') && !(await page.eval('!!window.torirsRuntimeUp')), 'the client has not started on build A\'s copy');

  console.log('3: answered');
  now.refuse = false;
  check(await staged(), 'the page boots by itself');
  check((await manifestSays()) === '; served as second', 'from what the server says now');
  check(!said('offline copy'), 'and from no copy');
  check(await until('the copy is replaced', async () => (await copy()) === '"B-torirs.wasm"'), 'the copy is build B\'s now');

  console.log('4: build B again, refused');
  Object.assign(now, { files: 'third', refuse: true });
  await open();
  check(await staged(), 'the page boots');
  check(said('(offline copy)') && (await manifestSays()) === '; served as second', 'from the copy of its own build');
} catch (err) {
  failures.push(String(err));
  console.log(err);
} finally {
  page.close();
  server.close();
}
console.log(failures.length ? `boot copy test: ${failures.length} failure(s)` : 'boot copy test: OK');
process.exit(failures.length ? 1 : 0);
