/*
 * Plays recordings in the page that counts, and saves the counts (README.md beside this).
 *
 *     node play.mjs --page FOLDER --js5 PORT --out FOLDER RECORDING:webgl2|soft:SECONDS[:TICK] ...
 *
 * --page: v4/build/web_counting/page. --js5: a js5_server on this computer, with the cache of each
 * revision that was recorded. With TICK the game goes there quickly first. Chrome, headless and
 * silent; Playwright is that of tools/memtrace. The browser's store is kept in --out: the first run
 * fills it from the js5_server.
 */
import { spawn } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const MANIFEST = 'manifests/manifest_osrs243_replay.ini';
const PORT = 8471;
const { chromium } = createRequire(path.join(HERE, '../../../../tools/memtrace/package.json'))('playwright');
const said = { runs: [] };

for (let i = 2; i < process.argv.length; i++)
  if (process.argv[i].startsWith('--')) said[process.argv[i].slice(2)] = process.argv[++i];
  else said.runs.push(process.argv[i]);
if (!said.page || !said.js5 || !said.out || !said.runs.length) throw new Error('see the top of play.mjs');
mkdirSync(said.out, { recursive: true });

/* The counts of one module, the page's or its worker's. */
async function saveCounts(where, file) {
  const text = await where.evaluate(() => {
    const bytes = globalThis.__pgo && globalThis.__pgo.dump();
    let all = '';

    if (!bytes) return null;
    for (let i = 0; i < bytes.length; i += 32768) all += String.fromCharCode(...bytes.subarray(i, i + 32768));
    return btoa(all);
  });

  if (!text) throw new Error(`${file}: this module does not count (PROFILE=make)`);
  writeFileSync(file, Buffer.from(text, 'base64'));
}

async function play(run) {
  const [recording, renderer, seconds, tick] = run.split(':');
  const name = `${renderer}.${path.basename(recording, '.bin')}${tick ? `.${tick}` : ''}`;
  const server = spawn('python3', [path.join(HERE, '../serve.py'), '--port', PORT, '--page', said.page, '--recording', recording],
    { stdio: 'inherit' });
  const browser = await chromium.launchPersistentContext(path.join(said.out, 'browser'), {
    channel: 'chrome', headless: true, viewport: { width: 1066, height: 523 },
    args: ['--mute-audio', '--ignore-gpu-blocklist', '--disable-background-timer-throttling'],
  });

  try {
    const page = await browser.newPage();
    const asked = new URLSearchParams({ manifest: MANIFEST, js5: `ws://127.0.0.1:${said.js5}`, recording: '1', devicecheck: '0' });

    for (const word of ['--renderer', renderer, ...(tick ? ['--replay-from', tick] : [])]) asked.append('arg', word);
    asked.append('env', 'TORIRS_PLUGINS=0');
    await page.addInitScript(() => { window.AudioContext = undefined; });
    await page.waitForTimeout(1000); /* for the server */
    await page.goto(`http://127.0.0.1:${PORT}/?${asked}`);
    await page.mouse.move(533, 200);
    await page.keyboard.down('ArrowLeft'); /* the camera turns */
    await page.waitForTimeout(Number(seconds) * 1000);
    await saveCounts(page, path.join(said.out, `${name}.page.profraw`));
    for (const worker of page.workers()) await saveCounts(worker, path.join(said.out, `${name}.worker.profraw`));
    console.log(`${name}: ${await page.evaluate(() => torirs4.frames.counts.frames)} pictures`);
  } finally {
    await browser.close();
    server.kill();
  }
}

for (const run of said.runs) await play(run);
