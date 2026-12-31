/*
 * When the check of the device asks, what it proposes, and what it leaves behind: device_check.js, with v3's rules
 * beside it as the build has taken them out. The measurements and the panel are this test's own.
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const FILES = [
  path.join(process.argv[2], 'low_memory_rules.js'),
  path.join(process.argv[2], 'device_check_rules.js'),
  path.join(__dirname, '..', 'device_check.js'),
];
const GPU = { available: true, usable: true, software: false, name: 'a GPU', draw_ok: true };
const COMPAT = -2;
const WEBGL2 = 8;
const SOFTWARE = 0;

/* One browser: what it keeps, and what the player answers. */
class Machine {
  kept = {};
  tab = {};
  score = 100;
  gl2 = GPU;
  mobile = false;
  failure = null;
  answer = {};

  async open(address = '', { webdriver = false, death = null, simd = true } = {}) {
    const shown = [];
    const forgot = [];
    const element = () => ({ append() {}, appendChild() {}, setAttribute() {}, textContent: '' });
    const store = (kept) => ({ getItem: (key) => kept[key] ?? null, setItem: (key, value) => { kept[key] = String(value); } });
    const world = vm.createContext({
      URLSearchParams, location: { search: address }, navigator: { webdriver, deviceMemory: this.gigabytes },
      console: { log() {} }, requestAnimationFrame: (act) => act(), setTimeout: (act) => act(), performance,
      WebAssembly: { validate: () => simd }, sessionStorage: store(this.tab), torirsMobileDevice: { mobile: this.mobile },
      document: { createElement: element, getElementById: () => null, body: element() },
      storage: {
        get: (key) => this.kept[key] ?? null,
        set: (key, value) => { if (value === null) delete this.kept[key]; else this.kept[key] = value; },
      },
    });

    vm.runInContext('globalThis.window = globalThis; window.parent = window;', world);
    for (const file of FILES) vm.runInContext(fs.readFileSync(file, 'utf8'), world, { filename: file });
    Object.assign(world, {
      showChecking() {}, hide() {},
      probeGl: () => this.gl2,
      probeCpu: () => ({ score: this.score }),
      showChoice: (wasm, found, renderer, fps, lowMemory, resolve) => {
        shown.push({ renderer: renderer.kind, why: renderer.why, fps: fps.fps, lowMemory: lowMemory.initial, suggestion: lowMemory.suggestion });
        resolve({ renderer: renderer.kind, fps: fps.fps, low_memory: lowMemory.initial, dont_ask: false, ...this.answer });
      },
    });
    world.memory = { why: this.failure, forget() { forgot.push(this.why); } };
    world.death = death;
    if (!vm.runInContext('deviceCheck.canRun', world)) return { canRun: false };
    const chosen = await vm.runInContext('deviceCheck.ask(memory, death)', world);
    return { canRun: true, shown: shown[0], forgot, chosen: { ...chosen } };
  }
}

async function testProposes() {
  const machine = new Machine();
  let page = await machine.open();

  assert.strictEqual(page.shown.renderer, WEBGL2);
  assert.strictEqual(page.shown.fps, 999);
  assert.deepStrictEqual(page.chosen, { renderer: WEBGL2, fps: 999, flat: false, score: 100 });

  machine.tab = {};
  machine.mobile = true;
  assert.strictEqual((await machine.open()).shown.fps, 20);

  for (const [gl2, words] of [
    [{ available: false }, /no WebGL 2/],
    [{ ...GPU, usable: false, software: true }, /software is faster/],
    [{ ...GPU, usable: false, draw_why: 'black' }, /did not draw correctly/],
  ]) {
    machine.tab = {};
    machine.gl2 = gl2;
    page = await machine.open();
    assert.strictEqual(page.shown.renderer, SOFTWARE);
    assert.match(page.shown.why, words);
  }

  /* One that has failed is not proposed again; and the answer ends that memory. */
  machine.tab = {};
  machine.gl2 = GPU;
  machine.failure = 'it drew nothing';
  page = await machine.open();
  assert.strictEqual(page.shown.renderer, SOFTWARE);
  assert.deepStrictEqual(page.forgot, ['it drew nothing']);
}

async function testAsksOnce() {
  const machine = new Machine();

  assert.ok((await machine.open()).shown);
  let page = await machine.open(); /* loaded again in the same tab */
  assert.strictEqual(page.shown, undefined);
  assert.deepStrictEqual(page.chosen, { renderer: null, fps: null, flat: false, score: 100 });
  assert.ok((await machine.open('?devicecheck=1')).shown);

  machine.tab = {};
  assert.strictEqual((await machine.open('?devicecheck=0')).shown, undefined);
  assert.strictEqual((await machine.open('', { webdriver: true })).shown, undefined);
  assert.strictEqual((await machine.open('?recording')).shown, undefined);

  machine.answer = { dont_ask: true };
  await machine.open();
  machine.tab = {};
  assert.strictEqual((await machine.open()).shown, undefined);
  assert.strictEqual(JSON.parse(machine.kept['torirs.device_check']).dont_ask, true);
}

/* What v3's page has left in this browser. */
async function testComesFromV3() {
  const machine = new Machine();
  machine.kept = {
    'torirs.device_check': '{"v":1,"dont_ask":true,"at":1,"renderer":7,"fps":60}', 'torirs.device_score': '{"score":61,"at":1}',
  };
  assert.deepStrictEqual((await machine.open()).chosen, { renderer: null, fps: null, flat: false, score: 61 });

  machine.kept = { 'torirs.compat': '1', 'torirs.device_score': '{"score":3.1,"at":1}' };
  let page = await machine.open();
  assert.strictEqual(page.shown, undefined);
  assert.deepStrictEqual(page.chosen, { renderer: null, fps: null, flat: true, score: 3.1 });
  page = await machine.open('?compat=0&devicecheck=0');
  assert.strictEqual(page.chosen.flat, false);
  assert.strictEqual(machine.kept['torirs.compat'], undefined);
}

async function testFlatColours() {
  const machine = new Machine();
  machine.score = 3.1;
  const page = await machine.open();

  assert.strictEqual(page.shown.renderer, COMPAT);
  assert.deepStrictEqual(page.chosen, { renderer: null, fps: 5, flat: true, score: 3.1 });
  assert.strictEqual(machine.kept['torirs.compat'], '1');
  assert.strictEqual((await machine.open()).chosen.flat, true);
  machine.answer = { renderer: SOFTWARE };
  assert.strictEqual((await machine.open('?devicecheck=1')).chosen.renderer, SOFTWARE);
  assert.strictEqual(machine.kept['torirs.compat'], undefined);
}

async function testLowMemory() {
  const machine = new Machine();
  machine.gigabytes = 2;
  let page = await machine.open();

  assert.strictEqual(page.shown.lowMemory, true);
  assert.match(page.shown.suggestion, /2 GB/);
  assert.strictEqual(JSON.parse(machine.kept['torirs.lowmem']).user, 'on');

  machine.gigabytes = 8;
  machine.kept = {};
  machine.tab = {};
  page = await machine.open('', { death: { memory: true, why: 'killed after its heap grew' } });
  assert.match(page.shown.suggestion, /ran out of memory/);

  machine.kept = {};
  machine.tab = {};
  page = await machine.open();
  assert.strictEqual(page.shown.lowMemory, false);
  assert.strictEqual(machine.kept['torirs.lowmem'], undefined); /* nobody chose */
}

(async () => {
  await testProposes();
  await testAsksOnce();
  await testComesFromV3();
  await testFlatColours();
  await testLowMemory();
  assert.strictEqual((await new Machine().open('', { simd: false })).canRun, false);
  console.log('device_check_test: ok');
})();
