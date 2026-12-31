'use strict';
/*
 * A browser that comes back after the server's client cache changed
 * (torirs_hostio.js readReferenceTable, torirs_js5.js referenceServed).
 *
 * The IndexedDB store is keyed by the manifest's cache `dir`, which a deploy
 * does not change, so the returning page finds the previous cache's
 * reference tables and groups under the same key. A stored table is held to
 * the served master before it is used:
 *
 *   - a table that is still the served one is used as stored: the session
 *     asks the master once and fetches no table and no group;
 *   - a table that is not re-primes its index as a live reload does: the
 *     served 255/<table> is fetched and stored, and of the stored groups
 *     only the ones whose CRC the new table moved are fetched again -- the
 *     rest are read from the store with no request;
 *   - a table the master no longer lists is not read at all (null), though
 *     the store held one;
 *   - without a reference decoder every stored group of the index is
 *     suspect and fetched again, and still correct.
 *
 * Node 22+ (global WebSocket), nothing installed:
 *
 *   node src/web/test/js5_returning_browser_test.js
 */
const assert = require('assert');
const { CONFIGS, decodeReference, Cache, fakeServer, fakeIdb, load, text } = require('./js5_fake');

const INTERFACES = 3;
const SPRITES = 8;

/* What a boot reads: every table's index, then the groups it needs. */
async function boot(host) {
  for (const t of [CONFIGS, INTERFACES, SPRITES]) {
    await host.readReferenceTable(t, { decodeReference });
  }
  for (const g of [6, 9, 10]) { await host.readArchive(CONFIGS, g, 0); }
  await host.readArchive(INTERFACES, 0, 0);
  await host.readArchive(SPRITES, 1, 0);
}

async function main() {
  let passed = 0;
  const cache = new Cache();
  cache.set(CONFIGS, 6, 'loc blueflower op3=null');
  cache.set(CONFIGS, 9, 'npc v1');
  cache.set(CONFIGS, 10, 'obj v1');
  cache.set(INTERFACES, 0, 'interface v1');
  cache.set(SPRITES, 1, 'sprite v1');
  const server = await fakeServer(cache);
  const idb = fakeIdb();

  /* The first visit fills the store. */
  {
    const { host } = load(server, idb);
    await boot(host);
    assert.ok(idb.held(CONFIGS, 9).endsWith('npc v1'));
    assert.ok(idb.held(255, CONFIGS));
    passed++;
  }

  /* Back, nothing changed: one master request and nothing else. */
  {
    const { host } = load(server, idb);
    server.requests.length = 0;
    await boot(host);
    assert.deepStrictEqual(server.requests, ['255/255'],
      `a warm, current store asks the master only: ${server.requests}`);
    passed++;
  }

  /* A deploy: one npc rewritten (its group and so its table change). */
  cache.set(CONFIGS, 9, 'npc v2');
  const servedConfigs = text(cache.snapshot().get('255/2'));
  {
    const { host, js5 } = load(server, idb);
    server.requests.length = 0;
    const table = await host.readReferenceTable(CONFIGS, { decodeReference });
    assert.strictEqual(text(table), servedConfigs, 'the returning page reads the SERVED table');
    assert.strictEqual(text(await idb.groupGet('lane', 255, CONFIGS, 0)), servedConfigs,
      'and the store holds it now');
    /* The master twice: once to hold the stored table to, once more by the
     * re-prime, which always asks a fresh one (as after a live reload). */
    assert.deepStrictEqual(server.requests, ['255/255', '255/255', '255/2', '2/9'],
      `the master, the table and only the group that moved: ${server.requests}`);
    passed++;

    server.requests.length = 0;
    assert.strictEqual(text(await host.readArchive(CONFIGS, 9, 0)), 'npc v2', 'the moved group is the new one');
    assert.strictEqual(text(await host.readArchive(CONFIGS, 6, 0)), 'loc blueflower op3=null',
      'an unmoved group is kept');
    assert.strictEqual(text(await host.readReferenceTable(INTERFACES, { decodeReference })) !== null, true);
    assert.strictEqual(text(await host.readArchive(INTERFACES, 0, 0)), 'interface v1');
    assert.deepStrictEqual(server.requests, [], `the rest from the store: ${server.requests}`);
    assert.strictEqual(js5.stats().failed, null);
    passed++;
  }

  /* A deploy that drops a table: the stored one is not read. */
  cache.tables.delete(SPRITES);
  {
    const { host } = load(server, idb);
    server.requests.length = 0;
    assert.ok(idb.held(255, SPRITES), 'the store still holds the old table');
    assert.strictEqual(await host.readReferenceTable(SPRITES, { decodeReference }), null,
      'a table the master no longer lists is not read');
    assert.ok(!server.requests.includes('255/8'), `nor asked for: ${server.requests}`);
    passed++;
  }

  /* Without a decoder: every stored group of the index is fetched again. */
  cache.set(CONFIGS, 10, 'obj v2');
  {
    const { host } = load(server, idb);
    server.requests.length = 0;
    await host.readReferenceTable(CONFIGS);
    assert.deepStrictEqual(server.requests.filter(r => r.startsWith('2/')).sort(), ['2/10', '2/6', '2/9'],
      `no listing: every stored group is suspect: ${server.requests}`);
    assert.ok(idb.held(CONFIGS, 10).endsWith('obj v2'));
    assert.ok(idb.held(CONFIGS, 6).endsWith('op3=null'));
    passed++;
  }

  console.log(`js5_returning_browser_test: ${passed} passed`);
  process.exit(0);
}

main().catch(err => { console.error(err); process.exit(1); });
