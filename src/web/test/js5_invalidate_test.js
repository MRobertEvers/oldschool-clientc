'use strict';
/*
 * A live reload's CACHE_INVALIDATE re-primes the web client's JS5 cache
 * (torirs_js5.js invalidateArchive, through torirs_hostio.js against a fake
 * IndexedDB) the way the native client's Js5ClientInvalidateArchive does:
 *
 *   - a fresh 255/255, then 255/<index> because its master entry moved, then
 *     ONLY the group whose CRC changed -- the store is overwritten with the
 *     new bytes and an untouched group is still answered from the store with
 *     no request at all;
 *   - a request of that index already on the wire when the reload lands is
 *     parked, the socket reopened, and the request answered with the NEW
 *     bytes, never the old answer still in flight; a read of the index made
 *     during the re-prime waits for it instead of reading the old store;
 *   - a second invalidate while the first re-prime is in flight runs after
 *     it, reads a master asked after the first finished, and leaves the
 *     store holding the latest bytes.
 *
 * The fake server behaves like js5_server: it serves from a snapshot of its
 * cache that is refreshed only when a 255/255 request arrives
 * (Js5ServerCacheLoad), so a rewrite is invisible until the client asks for
 * the master -- which is what makes the ordering above observable.
 *
 * Node 22+ (global WebSocket), nothing installed:
 *
 *   node src/web/test/js5_invalidate_test.js
 */
const assert = require('assert');
const { CONFIGS, decodeReference, Cache, fakeServer, load, text, sleep } = require('./js5_fake');

async function boot(host) {
  await host.readReferenceTable(CONFIGS);
  for (const g of [6, 9, 10]) { await host.readArchive(CONFIGS, g, 0); }
  await host.readArchive(3, 0, 0);
}

async function main() {
  let passed = 0;
  const cache = new Cache();
  cache.set(CONFIGS, 6, 'loc blueflower op3=null');
  cache.set(CONFIGS, 9, 'npc v1');
  cache.set(CONFIGS, 10, 'obj v1');
  cache.set(3, 0, 'interface v1');
  const server = await fakeServer(cache);
  const { js5, host, idb } = load(server);

  /* 0. Boot: the store holds what the client read. */
  await boot(host);
  assert.ok(idb.held(CONFIGS, 6).endsWith('op3=null'));
  assert.ok(idb.held(255, CONFIGS));
  passed++;

  /* 1. One group rewritten: 255/255, 255/2 and that group, nothing else. */
  {
    cache.set(CONFIGS, 6, 'loc blueflower op3=Smell');
    server.requests.length = 0;
    const lines = [];
    const done = await host.invalidateArchive(CONFIGS, 6, { decodeReference, log: l => lines.push(l) });
    assert.deepStrictEqual(server.requests, ['255/255', '255/2', '2/6'],
      `the re-prime asks the master, the table and the rewritten group only: ${server.requests}`);
    assert.deepStrictEqual(done.refetched, [6]);
    assert.ok(idb.held(CONFIGS, 6).endsWith('op3=Smell'), 'the store holds the new bytes');
    assert.strictEqual(text(await idb.groupGet('lane', 255, CONFIGS, 0)), text(cache.snapshot().get('255/2')),
      'and the new reference table');
    assert.strictEqual(lines.length, 3, lines.join('\n'));
    assert.match(lines[0], /^cache invalidate: js5 fetched 255\/255 \(\d+ bytes\)$/);
    assert.match(lines[1], /^cache invalidate: js5 fetched 255\/2 \(\d+ bytes\)$/);
    assert.match(lines[2], /^cache invalidate: js5 fetched 2\/6 \(\d+ bytes\)$/);
    passed++;

    /* An untouched group and the rewritten one are both local now. */
    server.requests.length = 0;
    assert.strictEqual(text(await host.readArchive(CONFIGS, 9, 0)), 'npc v1');
    assert.strictEqual(text(await host.readArchive(CONFIGS, 6, 0)), 'loc blueflower op3=Smell');
    assert.strictEqual(text(await host.readArchive(3, 0, 0)), 'interface v1');
    assert.ok(await host.readReferenceTable(CONFIGS));
    assert.deepStrictEqual(server.requests, [], `no request after the re-prime: ${server.requests}`);
    passed++;
  }

  /* 2. A request of the index on the wire when the reload lands: parked,
   *    the socket reopened, answered with the new bytes. A read during the
   *    re-prime waits for it rather than reading the old store. */
  {
    server.delayMs = 40;
    cache.set(CONFIGS, 9, 'npc v2');           /* not served until the next master */
    const connections = server.connections;
    server.requests.length = 0;
    const onWire = js5.group(CONFIGS, 9);       /* a producer miss, in flight */
    await sleep(10);
    assert.deepStrictEqual(server.requests, ['2/9'], 'the old request reached the server');
    const reload = host.invalidateArchive(CONFIGS, 9, { decodeReference });
    const during = host.readArchive(CONFIGS, 9, 0);
    const [answer, , read] = await Promise.all([onWire, reload, during]);
    assert.strictEqual(text(answer), 'npc v2', 'the in-flight request is answered after the re-prime, new bytes');
    assert.strictEqual(text(read), 'npc v2', 'a read during the re-prime waited and read the new store');
    assert.ok(server.connections > connections, 'the socket was reopened under the stale answer');
    assert.strictEqual(server.requests[1], '255/255', `the master went first on the new socket: ${server.requests}`);
    assert.ok(idb.held(CONFIGS, 9).endsWith('npc v2'));
    assert.strictEqual(js5.stats().failed, null);
    passed++;
  }

  /* 3. Two invalidates, the second while the first is in flight:
   *    serialised, and the store ends on the latest bytes. */
  {
    server.delayMs = 30;
    cache.set(CONFIGS, 10, 'obj v2');
    server.requests.length = 0;
    const first = host.invalidateArchive(CONFIGS, 10, { decodeReference });
    await sleep(5);
    cache.set(CONFIGS, 10, 'obj v3');
    const second = host.invalidateArchive(CONFIGS, 10, { decodeReference });
    const during = host.readArchive(CONFIGS, 10, 0);
    const [a, b, read] = await Promise.all([first, second, during]);
    assert.deepStrictEqual(server.requests, ['255/255', '255/2', '2/10', '255/255', '255/2', '2/10'],
      `one re-prime after the other: ${server.requests}`);
    assert.deepStrictEqual(a.refetched, [10]);
    assert.deepStrictEqual(b.refetched, [10]);
    assert.strictEqual(text(read), 'obj v3', 'a read queued behind both reads the latest');
    assert.ok(idb.held(CONFIGS, 10).endsWith('obj v3'), 'the store holds the latest bytes');
    server.requests.length = 0;
    server.delayMs = 0;
    assert.strictEqual(text(await host.readArchive(CONFIGS, 10, 0)), 'obj v3');
    assert.strictEqual(text(await host.readArchive(CONFIGS, 6, 0)), 'loc blueflower op3=Smell');
    assert.deepStrictEqual(server.requests, []);
    assert.strictEqual(js5.stats().reprimes, 4);
    passed++;
  }

  /* 4. Nothing changed: the stored table still matches the master, so only
   *    the master is asked and no group is fetched. */
  {
    server.requests.length = 0;
    const done = await host.invalidateArchive(CONFIGS, 6, { decodeReference });
    assert.deepStrictEqual(server.requests, ['255/255']);
    assert.deepStrictEqual(done.refetched, []);
    passed++;
  }

  /* 5. A table the decoder cannot read: every stored group is suspect and
   *    fetched again (and still correct). */
  {
    server.requests.length = 0;
    cache.set(CONFIGS, 9, 'npc v3');
    const done = await host.invalidateArchive(CONFIGS, 9, { decodeReference: () => null });
    assert.deepStrictEqual(done.refetched, [6, 9, 10]);
    assert.ok(idb.held(CONFIGS, 9).endsWith('npc v3'));
    passed++;
  }

  console.log(`js5_invalidate_test: ${passed} passed`);
  process.exit(0);
}

main().catch(err => { console.error(err); process.exit(1); });
