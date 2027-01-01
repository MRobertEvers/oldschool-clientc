/*
 * Looks at every frame that the browser shows, from the login on and over teleports: none may be
 * black, and nothing may draw on the canvas but a picture (docs/platform_quirks.md, WEB-GL2-002).
 *
 *     node v4/platform/web/test/shown_frames.mjs --url 'http://127.0.0.1:PORT/?manifest=...' \
 *       --name NAME [--teles 0_50_53_22_22,0_46_52_22_22] [--profile FOLDER] [--keep FOLDER]
 *
 * It needs the page (serve.py) and a game server on this computer on which NAME may teleport.
 * Chrome, headless and silent, WebGL 2; Playwright is that of tools/memtrace.
 */
import { mkdirSync, mkdtempSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const { chromium } = createRequire(path.join(HERE, '../../../../tools/memtrace/package.json'))('playwright');
const said = { teles: '0_50_53_22_22,0_46_52_22_22,0_41_51_22_22' };
for (let i = 2; i < process.argv.length; i += 2) said[process.argv[i].slice(2)] = process.argv[i + 1];
if (!said.url || !said.name) throw new Error('see the top of shown_frames.mjs');
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
async function until(what, test, ms = 60000) {
  for (const end = Date.now() + ms; Date.now() < end; await sleep(100)) if (await test()) return;
  throw new Error(`not in time: ${what}`);
}

/* Before any script of the page: no sound, and a count of the draws on the canvas in a picture and
 * outside one. */
function watchPage() {
  for (const name of ['AudioContext', 'webkitAudioContext']) {
    const Real = window[name];
    if (Real) window[name] = class extends Real {
      constructor(...given) { super(...given); super.suspend(); }
      resume() { return Promise.resolve(); }
    };
  }
  HTMLMediaElement.prototype.play = () => Promise.resolve();
  const seen = window.shownFrames = { inPicture: 0, outside: 0, pictures: 0 };
  let inPicture = false;
  const ask = window.requestAnimationFrame.bind(window);
  window.requestAnimationFrame = (run) => ask((now) => {
    inPicture = true;
    seen.pictures++;
    try { run(now); } finally { inPicture = false; }
  });
  const gl = WebGL2RenderingContext.prototype;
  const offCanvas = new WeakMap();
  const bind = gl.bindFramebuffer;
  gl.bindFramebuffer = function bindFramebuffer(target, buffer) {
    if (target !== this.READ_FRAMEBUFFER) offCanvas.set(this, !!buffer);
    return bind.call(this, target, buffer);
  };
  for (const name of ['clear', 'drawArrays', 'drawElements', 'drawArraysInstanced', 'drawElementsInstanced', 'drawRangeElements', 'blitFramebuffer']) {
    const real = gl[name];
    gl[name] = function draw(...given) {
      if (this.canvas.isConnected && !offCanvas.get(this)) seen[inPicture ? 'inPicture' : 'outside']++;
      return real.apply(this, given);
    };
  }
}

const profile = said.profile || mkdtempSync(path.join(os.tmpdir(), 'shown-frames-'));
const browser = await chromium.launchPersistentContext(profile, { channel: 'chrome', headless: true,
  viewport: { width: 765, height: 503 }, args: ['--mute-audio', '--disable-background-networking', '--host-resolver-rules=MAP * ~NOTFOUND , EXCLUDE 127.0.0.1'] });
await browser.addInitScript(watchPage);
const page = browser.pages()[0];
let hasStarted = false;
page.on('console', (line) => { hasStarted ||= line.text().startsWith('startup: it took'); });

const frames = [];
const cdp = await browser.newCDPSession(page);
cdp.on('Page.screencastFrame', (frame) => {
  frames.push(Buffer.from(frame.data, 'base64'));
  cdp.send('Page.screencastFrameAck', { sessionId: frame.sessionId }).catch(() => {});
});
const click = async (x, y) => { await page.mouse.move(x, y); await sleep(100); await page.mouse.down(); await sleep(80); await page.mouse.up(); await sleep(500); };

await page.goto(said.url);
await cdp.send('Page.startScreencast', { format: 'jpeg', quality: 60, everyNthFrame: 1 });
await until('the startup', () => hasStarted);
await sleep(4000);
await click(434, 273); /* Existing User */
await page.keyboard.type(said.name, { delay: 40 });
await page.keyboard.press('Tab');
await page.keyboard.type('shownframes', { delay: 40 });
await page.keyboard.press('Enter');
await until('in the world', () => page.evaluate(() => !!torirs4.client._WebClient_HasPlayed()));
await sleep(6000);
await click(340, 298); /* the welcome screen, where there is one */
for (const place of said.teles.split(',')) {
  await page.keyboard.type(`::tele ${place}`, { delay: 15 });
  await page.keyboard.press('Enter');
  await sleep(5000);
}
const draws = await page.evaluate(() => window.shownFrames);
await cdp.send('Page.stopScreencast');
await Promise.race([browser.close(), sleep(5000)]);

/* A frame of one colour is a far smaller JPEG than what is beside it. */
const black = [];
for (let i = 1; i < frames.length - 1; i++) {
  const beside = (from, to) => Math.max(0, ...frames.slice(Math.max(0, from), to).map((frame) => frame.length));
  if (frames[i].length * 4 < Math.min(beside(i - 4, i), beside(i + 1, i + 5))) black.push(i);
}
if (said.keep) {
  mkdirSync(said.keep, { recursive: true });
  for (const i of black) for (const at of [i - 1, i, i + 1]) writeFileSync(path.join(said.keep, `${at}.jpg`), frames[at]);
}
console.log(`${frames.length} frames shown, ${black.length} of them black ${black.slice(0, 10).join(' ')}`);
console.log(`draws on the canvas: ${draws.inPicture} in ${draws.pictures} refreshes, ${draws.outside} outside them`);
const isGood = frames.length > 500 && draws.inPicture > 1000 && !black.length && !draws.outside;
console.log(isGood ? 'ok' : 'FAIL');
process.exit(isGood ? 0 : 1);
