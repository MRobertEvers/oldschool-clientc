/*
 * What the cache's groups are kept under, and in which order (reads.js): v3's page reads the same store, and
 * takes the groups beside a list for those that the list describes.
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const LISTS = 255;
const TABLE = 7;

/* A browser that has `kept` ("folder|table|group" -> bytes), and a server that has `served`
 * ("table|group" -> bytes, or a promise of them). */
function openReads(kept, served) {
  const written = [];
  const store = {
    databaseName: () => 'torirs-cache',
    groupIdsPresent: async (folder, table) => new Set([...kept.keys()].filter((key) => key.startsWith(`${folder}|${table}|`))
      .map((key) => Number(key.split('|')[2]))),
    groupGet: async (folder, table, group) => kept.get(`${folder}|${table}|${group}`) || null,
    groupGetAll: async () => new Map(),
    async groupPut(folder, table, group, flags, bytes) {
      written.push(`${table}|${group}`);
      kept.set(`${folder}|${table}|${group}`, bytes);
    },
  };
  const world = vm.createContext({
    window: { ToriRS_IDB: store, ToriRS_CreateJs5: () => ({ group: async (table, group) => served.get(`${table}|${group}`) || null }) },
    console: { warn() {} }, queueMicrotask, setTimeout, clearTimeout,
  });
  vm.runInContext(fs.readFileSync(path.join(__dirname, '..', 'reads.js'), 'utf8'), world, { filename: 'reads.js' });
  const reads = new (vm.runInContext('Reads', world))();
  const crcOf = vm.runInContext('crcOf', world);
  let last = 0;

  reads.manifestFolder = 'manifests/';
  return {
    reads, written, crcOf,
    /* As io_web.c asks: `how` is enum BrowserGroups. */
    async start(how, table, groups, crcs) {
      const number = ++last;
      reads.startGroups(number, table, Uint32Array.from(groups), Uint32Array.from(crcs), how);
      for (let i = 0; i < 1000; i++) {
        const at = reads.answers.findIndex((answer) => answer.number === number);
        if (at >= 0) return reads.answers.splice(at, 1)[0];
        await new Promise((go) => setTimeout(go, 1));
      }
      throw new Error('no answer');
    },
  };
}

const bytesOf = (text) => new TextEncoder().encode(text);

async function testNames() {
  const kept = new Map([['../cache.osrs243.sparse|7|1', bytesOf('one')]]);
  const t = openReads(kept, new Map());

  t.reads.openCache('manifests/../cache.osrs243.sparse', 'ws://here/', 243);
  const answer = await t.start(0, TABLE, [1], [t.crcOf(bytesOf('one'))]);
  assert.strictEqual(new TextDecoder().decode(answer.bytes.slice(4)), 'one', 'v3 has brought it');
  assert.strictEqual(t.reads.counts.network, 0);
  const other = openReads(new Map([['idb:torirs_cache/x|7|1', bytesOf('one')]]), new Map());
  other.reads.openCache('idb:torirs_cache/x', 'ws://here/', 243);
  assert.strictEqual((await other.start(0, TABLE, [1], [other.crcOf(bytesOf('one'))])).ok, true);
  assert.strictEqual(other.reads.counts.store, 1);
}

/* The server has another list now, by which group 1 is another and group 2 is not. */
async function testListIsStoredLast(isServed) {
  const old = { list: bytesOf('old list'), one: bytesOf('old one'), two: bytesOf('two') };
  const kept = new Map([[`c|${LISTS}|${TABLE}`, old.list], [`c|${TABLE}|1`, old.one], [`c|${TABLE}|2`, old.two]]);
  const served = new Map([[`${LISTS}|${TABLE}`, bytesOf('new list')], ...(isServed ? [[`${TABLE}|1`, bytesOf('new one')]] : [])]);
  const t = openReads(kept, served);
  const crcs = [bytesOf('new one'), old.two, bytesOf('three')].map(t.crcOf);

  t.reads.openCache('c', 'ws://here/', 243);
  const list = await t.start(0, LISTS, [TABLE], [t.crcOf(bytesOf('new list'))]);
  assert.strictEqual(list.value, 1, 'it is another one: its groups are to be renewed');
  assert.deepStrictEqual(t.written, [], 'and till then the store has the old one');
  assert.strictEqual((await t.start(0, LISTS, [TABLE], [t.crcOf(bytesOf('new list'))])).value, 1);
  assert.strictEqual(t.reads.counts.network, 1, 'nor is it brought twice');
  const renewed = await t.start(2, TABLE, [1, 2, 3], crcs);
  assert.strictEqual(renewed.value, isServed ? 2 : 1);
  assert.deepStrictEqual(t.written, isServed ? [`${TABLE}|1`, `${LISTS}|${TABLE}`] : [],
    'a list never stands beside groups that it does not describe');
}

(async () => {
  await testNames();
  await testListIsStoredLast(true);
  await testListIsStoredLast(false);
  console.log('reads_test: all passed');
})().catch((error) => {
  console.error(error);
  process.exit(1);
});
