/*
 * What a session leaves behind, and what the next one makes of it: session_notes.js, low_memory.js,
 * renderer_memory.js, with v3's rules beside them (low_memory_rules.js, as the build has taken them
 * out). Those rules themselves are tested by v3 (src/web/test/lowmem_decide_test.js).
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const FILES = [
  path.join(__dirname, '..', 'session_notes.js'),
  path.join(process.argv[2], 'low_memory_rules.js'),
  path.join(__dirname, '..', 'low_memory.js'),
  path.join(__dirname, '..', 'renderer_memory.js'),
];

/* A machine: what its browser keeps from one page to the next. */
class Machine {
  storage = {};
  locks = new Set();

  constructor(deviceMemory = undefined) {
    this.deviceMemory = deviceMemory;
  }

  async open(forced = null, told = undefined) {
    const listeners = {};
    const hear = (kind, act) => (listeners[kind] ??= []).push(act);
    const mine = [];
    const kept = this.storage;
    const localStorage = new Proxy({
      getItem: (key) => kept[key] ?? null,
      setItem: (key, value) => { kept[key] = String(value); },
      removeItem: (key) => { delete kept[key]; },
    }, { ownKeys: () => Object.keys(kept), getOwnPropertyDescriptor: () => ({ enumerable: true, configurable: true }) });
    const document = { hidden: false, addEventListener: hear };
    const world = vm.createContext({
      localStorage, document, console: { warn() {} }, addEventListener: hear,
      navigator: {
        deviceMemory: this.deviceMemory,
        locks: {
          query: async () => ({ held: [...this.locks].map((name) => ({ name })) }),
          request: (name) => { this.locks.add(name); mine.push(name); },
        },
      },
    });

    for (const file of FILES) vm.runInContext(fs.readFileSync(file, 'utf8'), world, { filename: file });
    const { notes, lowMemory, renderer } = await vm.runInContext(`(async () => {
      const notes = new SessionNotes();
      await notes.begin();
      const lowMemory = new LowMemory(notes.ended.at(-1), forced, told);
      const renderer = new RendererMemory(notes);
      notes.put({ build: 'a' });
      return { notes, lowMemory, renderer };
    })()`, Object.assign(world, { forced, told }));
    const say = (kind) => (listeners[kind] ?? []).forEach((act) => act({}));

    return {
      notes, lowMemory, renderer,
      hide() { document.hidden = true; say('visibilitychange'); },
      close(played = true) { notes.hasPlayed = () => played; say('pagehide'); this.kill(); },
      kill: () => mine.forEach((name) => this.locks.delete(name)),
    };
  }
}

const OOM = 'Aborted(OOM). Build with -sASSERTIONS for more info.';
const grown = (page) => {
  const heap = { grow: (pages) => pages };
  page.notes.watchHeap(heap);
  assert.strictEqual(heap.grow(16), 16);
};

async function run() {
  let machine = new Machine();
  let page = await machine.open();
  assert.strictEqual(page.lowMemory.on, false);
  assert.strictEqual(page.lowMemory.source, 'default');
  page.close();
  assert.strictEqual((await machine.open()).lowMemory.on, false);

  /* What the address tells the client goes for the page too, and nothing is kept of it. */
  machine = new Machine();
  page = await machine.open('0', '1');
  assert.strictEqual(page.lowMemory.on, true);
  assert.strictEqual(page.lowMemory.source, 'url');
  page.close();
  assert.strictEqual((await machine.open()).lowMemory.on, false);

  /* It ran out of memory: on, until three have ended well after it. */
  machine = new Machine();
  page = await machine.open();
  assert.strictEqual(page.lowMemory.comesByItself, true);
  page.notes.put({ end: OOM });
  page.close();
  for (let clean = 0; clean < 3; clean++) {
    page = await machine.open();
    assert.strictEqual(page.lowMemory.source, 'previous_death', `after ${clean}`);
    page.close();
  }
  page = await machine.open();
  assert.strictEqual(page.lowMemory.on, false);
  page.close();

  /* One that was never in the world says nothing about the memory for one. */
  page = await machine.open();
  page.notes.put({ end: OOM });
  page.kill();
  for (let i = 0; i < 5; i++) (await machine.open()).close(false);
  page = await machine.open();
  assert.strictEqual(page.lowMemory.on, true);

  /* The player turns it off, and it stays off. */
  page.lowMemory.turnOff();
  page.notes.put({ end: OOM });
  page.kill();
  page = await machine.open();
  assert.strictEqual(page.lowMemory.on, false);
  assert.strictEqual(page.lowMemory.source, 'declined');
  assert.strictEqual(page.lowMemory.comesByItself, false);
  page.close();

  /* A stop that is a bug's is no reason, and "as before" forgets the other kind. */
  for (const leave of [
    (p) => p.notes.put({ end: 'Aborted(Assertion failed: core)' }),
    (p) => { p.notes.put({ end: OOM }); p.notes.forget(); },
  ]) {
    machine = new Machine();
    page = await machine.open();
    leave(page);
    page.close();
    assert.strictEqual((await machine.open()).lowMemory.on, false);
  }

  /* Ended by the browser: a reason if the heap had grown or was refused, and somebody looked. */
  for (const [before, on] of [
    [() => {}, false],
    [grown, true],
    [(p) => p.notes.put({ refused: true }), true],
    [(p) => { grown(p); p.hide(); }, false],
  ]) {
    machine = new Machine();
    page = await machine.open();
    page.renderer.tell(true);
    before(page);
    page.kill();
    page = await machine.open();
    assert.strictEqual(page.lowMemory.on, on, String(before));
    assert.strictEqual(!!page.renderer.why, before.toString().includes('hide') === false, String(before));
  }

  /* Another tab that is alive is no corpse. */
  machine = new Machine();
  page = await machine.open();
  page.renderer.tell(true);
  grown(page);
  const other = await machine.open();
  assert.strictEqual(other.lowMemory.on, false);
  assert.strictEqual(other.renderer.why, null);

  /* The address wins for its session. 0 also forgets that one died. */
  machine = new Machine();
  page = await machine.open('1');
  assert.strictEqual(page.lowMemory.on, true);
  page.close();
  page = await machine.open();
  assert.strictEqual(page.lowMemory.on, false);
  page.notes.put({ end: OOM });
  page.kill();
  assert.strictEqual((await machine.open('0')).lowMemory.on, false);
  assert.strictEqual((await machine.open()).lowMemory.on, false);

  /* v3's device check and the account page write the player's word. */
  machine = new Machine();
  machine.storage['torirs.lowmem'] = JSON.stringify({ v: 2, user: 'on', user_where: 'account page' });
  assert.strictEqual((await machine.open()).lowMemory.source, 'user_on');
  assert.strictEqual((await machine.open('0')).lowMemory.on, false);

  /* No storage at all. */
  machine = new Machine();
  Object.freeze(machine.storage);
  assert.strictEqual((await machine.open()).lowMemory.on, false);
  console.log('low_memory_test: all passed');
  process.exitCode = 0;
}

process.exitCode = 1; /* also if an answer never comes, and node has nothing left to do */
run().catch((error) => {
  console.error(error);
  process.exit(1);
});
