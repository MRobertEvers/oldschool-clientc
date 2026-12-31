/*
 * The asynchronous browser boot-file staging path, driven against a fake
 * server and a fake IndexedDB facade.
 *
 * Node only -- no browser, no wasm, no build step, matching chrome_dom_test.js.
 * The test deliberately lifts `boot` out of torirs_host.js instead of copying
 * its implementation: a rewrite of the shipped request/cache policy must also
 * change these expectations.
 *
 * Plugin scripts used to have a second, synchronous staging implementation in
 * this host. They no longer do. The platform IO executor now obtains plugin
 * manifests, scripts, and assets when the client asks for them; only the boot
 * manifest and its RevConfig files are staged into MEMFS here. A plugin-like
 * path is still useful for exercising fetch(), but load() must stage only the
 * files main() opens directly.
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');

const SRC = fs.readFileSync(path.join(__dirname, '..', 'torirs_host.js'), 'utf8');

/* ---- lift the shipped declarations out of the page IIFE ----------------- */

function declaration(needle) {
  const start = SRC.indexOf(needle);
  assert.notStrictEqual(start, -1, `torirs_host.js no longer contains: ${needle}`);
  let depth = 0;
  const firstBrace = SRC.indexOf('{', start);
  assert.notStrictEqual(firstBrace, -1, `torirs_host.js has no body after: ${needle}`);
  for (let i = firstBrace; i < SRC.length; i++) {
    if (SRC[i] === '{') { depth++; }
    else if (SRC[i] === '}') {
      depth--;
      if (depth === 0) { return `${SRC.substring(start, i + 1)};`; }
    }
  }
  assert.fail(`unbalanced braces after: ${needle}`);
}

const SOURCE = [
  "let cacheKey = '';",
  'let cacheRevision = 0;',
  'const BOOT_RETRY_MS = 2000;',
  'const BOOT_RETRY_MAX_MS = 15000;',
  declaration('function readBootIdentity('),
  declaration('const boot = ')
].join('\n');

/* ---- a fetch server, an IndexedDB facade, and MEMFS --------------------- */

function bytes(value) {
  if (value instanceof Uint8Array) { return new Uint8Array(value); }
  return new Uint8Array(Buffer.from(value, 'utf8'));
}

function text(value) {
  return value === null ? null : Buffer.from(value).toString('utf8');
}

function response(status, body, etag) {
  const payload = body && bytes(body);
  return {
    status,
    ok: status >= 200 && status < 300,
    headers: {
      get(name) { return String(name).toLowerCase() === 'etag' ? etag : null; }
    },
    async arrayBuffer() {
      assert(payload, `status ${status} has no response body`);
      return payload.buffer.slice(payload.byteOffset, payload.byteOffset + payload.byteLength);
    }
  };
}

function makeServer() {
  const server = {
    files: new Map(),       // URL -> { bytes, etag }
    down: false,            // both routes reject at the network layer
    away: 0,                // ...or answer 502, as a proxy without its server
    requests: [],           // { url, ifNoneMatch }
    put(url, body, etag) {
      this.files.set(url, { bytes: bytes(body), etag: etag || null });
    },
    async fetch(url, options) {
      const headers = options && options.headers;
      const ifNoneMatch = headers && headers['If-None-Match'] || null;
      this.requests.push({ url, ifNoneMatch });
      if (this.down) { throw new Error('network down'); }
      if (this.away) { return response(502, null, null); }

      const hit = this.files.get(url);
      if (!hit) { return response(404, null, null); }
      if (ifNoneMatch && ifNoneMatch === hit.etag) {
        return response(304, null, hit.etag);
      }
      return response(200, hit.bytes, hit.etag);
    }
  };
  return server;
}

/* The module this page runs, and the one it ran before. */
const BUILD = '"wasm-2"';
const OLD_BUILD = '"wasm-1"';

function makeIdb() {
  return {
    bootFiles: new Map(),
    async bootGet(file) {
      const row = this.bootFiles.get(file);
      return row ? { bytes: bytes(row.bytes), etag: row.etag, build: row.build } : null;
    },
    async bootPut(file, body, etag, build) {
      this.bootFiles.set(file, { bytes: bytes(body), etag: etag || null, build });
    },
    put(file, body, etag, build = BUILD) {
      this.bootFiles.set(file, { bytes: bytes(body), etag: etag || null, build });
    },
    get(file) { return this.bootFiles.get(file) || null; }
  };
}

function makeModule() {
  const files = new Map();
  const dirs = new Set();
  return {
    files,
    dirs,
    FS: {
      mkdir(dir) { dirs.add(dir); },
      writeFile(file, body) { files.set(file, bytes(body)); }
    }
  };
}

/* `beforeModule`: the page as it is when the host script runs -- no
 * runtime yet, so a fetch only stages its bytes (boot.gather) and load()
 * writes them later. Otherwise the runtime is up and a fetch writes at once,
 * which is what the fetch() cases below examine. */
function harness(server, idb, args, beforeModule, options) {
  const Module = makeModule();
  const said = [];
  const waits = [];
  const { build = BUILD, onWait = () => { throw new Error('the page waits for a server that answers'); } } = options || {};
  const result = new Function(
    'ToriRS_IDB', 'bootUrl', 'fetch', 'Module', 'TextDecoder', 'args',
    'bootStart', 'clientBuild', 'setStatus', 'log', 'bootPause',
    `${SOURCE}\nreturn { boot, identity: () => ({ cacheKey, cacheRevision }) };`
  )(idb, '/boot', server.fetch.bind(server), Module, TextDecoder, args || [],
    null, Promise.resolve(build), text => said.push(text), () => {},
    async ms => { waits.push(ms); onWait(waits.length); });
  result.Module = Module;
  result.said = said;
  result.waits = waits;
  if (!beforeModule) { result.boot.flushed = true; }
  return result;
}

/* A copy is kept behind the read that brought it. */
const settled = () => new Promise(resolve => setImmediate(resolve));

/* ---- fetch() ------------------------------------------------------------ */

const PLUGIN_PATH = 'script/plugins/tile_indicator.lua';
const OLD = 'draw.tile(x, z, level, colour, fill)';
const NEW = 'draw.tile(x, z, level, colour, fill_colour, alpha)';

async function firstFetch() {
  const server = makeServer();
  const idb = makeIdb();
  server.put(`/boot/${PLUGIN_PATH}`, NEW, '"v1"');

  const { boot, Module } = harness(server, idb);
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  await settled();
  assert.strictEqual(text(idb.get(PLUGIN_PATH).bytes), NEW);
  assert.strictEqual(idb.get(PLUGIN_PATH).etag, '"v1"');
  assert.strictEqual(text(Module.files.get(`/${PLUGIN_PATH}`)), NEW);
  assert.deepStrictEqual(boot.loaded, [PLUGIN_PATH]);
  assert.deepStrictEqual(server.requests, [
    { url: `/boot/${PLUGIN_PATH}`, ifNoneMatch: null }
  ]);
}

async function validatorAnd304() {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, NEW, '"v1"');
  server.put(`/boot/${PLUGIN_PATH}`, NEW, '"v1"');

  const { boot, Module } = harness(server, idb);
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  assert.strictEqual(boot.revalidated, 1);
  assert.strictEqual(boot.offline, 0);
  assert.deepStrictEqual(boot.loaded, [`${PLUGIN_PATH} (unchanged)`]);
  assert.strictEqual(text(Module.files.get(`/${PLUGIN_PATH}`)), NEW);
  assert.deepStrictEqual(server.requests, [
    { url: `/boot/${PLUGIN_PATH}`, ifNoneMatch: '"v1"' }
  ]);
}

async function changedUnderneath() {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, OLD, '"v1"');
  server.put(`/boot/${PLUGIN_PATH}`, NEW, '"v2"');

  const { boot } = harness(server, idb);
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  await settled();
  assert.strictEqual(text(idb.get(PLUGIN_PATH).bytes), NEW);
  assert.strictEqual(idb.get(PLUGIN_PATH).etag, '"v2"');
  assert.deepStrictEqual(boot.loaded, [`${PLUGIN_PATH} (changed)`]);
  assert.strictEqual(server.requests[0].ifNoneMatch, '"v1"');
}

async function cachedWithoutValidator() {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, OLD, null);
  server.put(`/boot/${PLUGIN_PATH}`, NEW, '"v2"');

  const { boot } = harness(server, idb);
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  assert.strictEqual(server.requests[0].ifNoneMatch, null);
}

async function offlineCached() {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, OLD, '"v1"');
  server.down = true;

  const { boot, Module } = harness(server, idb);
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), OLD);
  assert.strictEqual(text(Module.files.get(`/${PLUGIN_PATH}`)), OLD);
  assert.strictEqual(boot.offline, 1);
  assert.deepStrictEqual(boot.missing, []);
  assert.deepStrictEqual(boot.loaded, [`${PLUGIN_PATH} (offline copy)`]);
  assert.deepStrictEqual(server.requests.map(r => r.url), [
    `/boot/${PLUGIN_PATH}`, `/${PLUGIN_PATH}`
  ]);
}

async function missingEverywhere() {
  const server = makeServer();
  const idb = makeIdb();

  const { boot, Module } = harness(server, idb);
  assert.strictEqual(await boot.fetch(PLUGIN_PATH), null);
  assert.strictEqual(Module.files.has(`/${PLUGIN_PATH}`), false);
  assert.deepStrictEqual(boot.loaded, []);
  assert.deepStrictEqual(boot.missing, [PLUGIN_PATH]);
}

/* A new build meets the copy an older one kept, and nobody answers: it is not
 * booted from. The page says so and asks until it is answered. */
async function anotherBuildsCopy(refuse) {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, OLD, '"v1"', OLD_BUILD);
  server.put(`/boot/${PLUGIN_PATH}`, NEW, '"v2"');
  server[refuse] = true;

  const { boot, Module, said, waits } = harness(server, idb, [], false, {
    onWait(n) {
      assert.strictEqual(Module.files.size, 0, 'booted from another build\'s copy');
      if (n === 5) { server[refuse] = false; }
    }
  });
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  assert.deepStrictEqual(waits, [2000, 4000, 8000, 15000, 15000]);
  assert.strictEqual(said[0], 'The server is not answering. Trying again in 2 s\u2026');
  assert.strictEqual(said[said.length - 1], 'loading\u2026');
  assert.strictEqual(boot.offline, 0);
  assert.deepStrictEqual(boot.missing, []);
  await settled();
  assert.strictEqual(text(idb.get(PLUGIN_PATH).bytes), NEW);
  assert.strictEqual(idb.get(PLUGIN_PATH).build, BUILD);
}

/* What the server says is unchanged is what it has now, whoever kept it; and it is
 * this build's from then on. */
async function anotherBuildsCopyConfirmed() {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, NEW, '"v1"', OLD_BUILD);
  server.put(`/boot/${PLUGIN_PATH}`, NEW, '"v1"');

  const { boot } = harness(server, idb);
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  assert.strictEqual(boot.revalidated, 1);
  await settled();
  assert.strictEqual(idb.get(PLUGIN_PATH).build, BUILD);
}

/* A page that cannot say which build it runs keeps no copy and trusts none. */
async function noBuildNoCopy() {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, OLD, '"v1"', '');
  server.put(`/boot/${PLUGIN_PATH}`, NEW, '"v2"');
  server.down = true;

  const { boot, waits } = harness(server, idb, [], false, { build: '', onWait() { server.down = false; } });
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  assert.strictEqual(waits.length, 1);
  await settled();
  assert.strictEqual(text(idb.get(PLUGIN_PATH).bytes), OLD, 'kept a copy that no build owns');
}

async function fallsBackToBarePath() {
  const server = makeServer();
  const idb = makeIdb();
  idb.put(PLUGIN_PATH, OLD, '"v1"');
  server.put(`/${PLUGIN_PATH}`, NEW, '"v2"');

  const { boot } = harness(server, idb);
  assert.strictEqual(text(await boot.fetch(PLUGIN_PATH)), NEW);
  assert.deepStrictEqual(server.requests, [
    { url: `/boot/${PLUGIN_PATH}`, ifNoneMatch: '"v1"' },
    { url: `/${PLUGIN_PATH}`, ifNoneMatch: '"v1"' }
  ]);
}

/* ---- load(): boot manifest and every file it names ---------------------- */

async function loadManifestAndRevconfigs() {
  const server = makeServer();
  const idb = makeIdb();
  const manifestPath = 'manifests/test.ini';
  const manifest = [
    '[cache:boot]',
    'dir=osrs239',
    'revision=239',
    'client_revconfig_ui=../revconfig/test_ui.ini',
    'client_revconfig=../revconfig/test_cache.ini',
    '',
    '[client:args]',
    'arg=--revconfig',
    'arg=client/embedded_ui.ini',
    'arg=--pass',
    'arg=a value that is not a file',
    '',
    '[plugins]',
    'manifest=script/plugins/plugins.ini'
  ].join('\n');

  const wanted = new Map([
    [manifestPath, manifest],
    ['manifests/../revconfig/test_ui.ini', 'ui'],
    ['manifests/../revconfig/test_cache.ini', 'cache'],
    ['client/embedded_ui.ini', 'embedded ui'],
    ['client/embedded_cache.ini', 'embedded cache'],
    ['client/outer_cache.ini', 'outer cache']
  ]);
  for (const [file, body] of wanted) {
    server.put(`/boot/${file}`, body, `"${file}"`);
  }

  const args = [
    '--manifest', manifestPath,
    '--revconfig-cache', 'client/outer_cache.ini'
  ];
  const { boot, Module, identity } = harness(server, idb, args);
  await boot.load();
  await settled();

  assert.deepStrictEqual(identity(), { cacheKey: 'osrs239', cacheRevision: 239 });
  for (const [file, body] of wanted) {
    assert.strictEqual(text(Module.files.get(`/${file}`)), body, `${file} was not staged`);
    assert.strictEqual(text(idb.get(file).bytes), body, `${file} was not cached`);
  }
  assert.deepStrictEqual(boot.missing, []);
  assert.strictEqual(boot.loaded.length, wanted.size);

  /* Plugin files are intentionally not pre-staged by boot.load. Their reads
   * travel through torirs_hostio.js and the platform IO executor. */
  assert.strictEqual(
    server.requests.some(r => r.url.includes('script/plugins/plugins.ini')),
    false
  );
}

/* ---- gather() before the module, and RevConfig [memory] ---------------- */

async function gatherBeforeTheModule() {
  const server = makeServer();
  const idb = makeIdb();
  const manifestPath = 'manifests/lc.ini';
  const manifest = [
    '[cache:boot]',
    'dir=lc',
    'revision=289',
    '',
    '[ui:boot]',
    'client_revconfig_ui=../revconfig/lc_ui.ini',
    'client_revconfig=../revconfig/lc_cache.ini',
    '',
    '; the manifest\'s own section wins over both files',
    '[revconfig:memory]',
    'heap_mb_min=300',
    '[revconfig:memory@lowmemory]',
    'heap_mb_webgl1=120'
  ].join('\n');
  const ui = ['[memory]', 'heap_mb=100', 'worker_heap_mb=64'].join('\n');
  const cache = [
    '# the cache half, read after the ui half; its block counts in low memory mode, wherever it stands',
    '[memory@lowmemory]',
    'heap_mb=90',
    'heap_mb_webgl1=91',
    'heap_mb_min=80',
    '[memory]',
    'heap_mb=200',
    'heap_mb_webgl1=250',
    'heap_mb_min=150',
    'archive_resident_mb=16',
    '[features]',
    'heap_mb=999'
  ].join('\n');
  server.put(`/boot/${manifestPath}`, manifest, '"m"');
  server.put('/boot/manifests/../revconfig/lc_ui.ini', ui, '"u"');
  server.put('/boot/manifests/../revconfig/lc_cache.ini', cache, '"c"');
  /* main() takes the manifest's cache INI over the command line's. */
  server.put('/boot/client/other_cache.ini', '[memory]\nheap_mb=7', '"o"');

  const args = ['--manifest', manifestPath, '--revconfig-cache', 'client/other_cache.ini'];
  const { boot, Module } = harness(server, idb, args, true);
  await boot.gather();
  assert.strictEqual(Module.files.size, 0, 'gather() wrote before the runtime was up');
  assert.strictEqual(boot.sourceUi, 'manifests/../revconfig/lc_ui.ini');
  assert.strictEqual(boot.sourceCache, 'manifests/../revconfig/lc_cache.ini');
  assert.deepStrictEqual(boot.memory(), {
    heap_mb: 200,
    heap_mb_webgl1: 250,
    heap_mb_min: 300,
    worker_heap_mb: 64,
    archive_resident_mb: 16
  });
  /* Low memory mode: each file's block over that file; the manifest's plain
   * heap_mb_min still over the cache half's block, as the client reads it. */
  const low = { heap_mb: 90, heap_mb_webgl1: 120, heap_mb_min: 300, worker_heap_mb: 64, archive_resident_mb: 16 };
  assert.deepStrictEqual(boot.memory(true), low);

  await boot.load();
  assert.strictEqual(text(Module.files.get(`/${manifestPath}`)), manifest);
  assert.strictEqual(text(Module.files.get('/manifests/../revconfig/lc_cache.ini')), cache);
  /* One fetch per file: load() wrote what gather() had. */
  assert.strictEqual(server.requests.filter(r => r.url.endsWith('lc_cache.ini')).length, 1);
  /* A fetch after load() writes at once. */
  server.put('/boot/late.json', '{}', '"l"');
  await boot.fetch('late.json');
  assert.strictEqual(text(Module.files.get('/late.json')), '{}');
}

/* The option is the switch too: a manifest that asks for the mode, or ?arg=. */
async function lowMemoryByOption() {
  const manifest = '[ui:boot]\nclient_revconfig=c.ini\n';
  const cache = '[memory]\nheap_mb=256\n[memory@lowmemory]\nheap_mb=64';
  for (const [own, args, expected] of [['', [], 256], ['[client:args]\narg=--low-memory\n', [], 64],
    ['', ['--low-memory'], 64]]) {
    const server = makeServer();
    server.put('/boot/m.ini', manifest + own, '"m"');
    server.put('/boot/c.ini', cache, '"c"');
    const { boot } = harness(server, makeIdb(), ['--manifest', 'm.ini', ...args], true);
    await boot.gather();
    assert.strictEqual(boot.memory(false).heap_mb, expected);
  }
}

async function memoryUnstated() {
  const server = makeServer();
  const idb = makeIdb();
  server.put('/boot/m.ini', '[ui:boot]\nclient_revconfig=c.ini', '"m"');
  server.put('/boot/c.ini', '[memory]\nheap_mb=256\nworker_heap_mb=0', '"c"');
  const { boot } = harness(server, idb, ['--manifest', 'm.ini'], true);
  await boot.gather();
  const memory = boot.memory();
  assert.strictEqual(memory.heap_mb, 256);
  assert.strictEqual(memory.heap_mb_min, null, 'an unstated key reads as null, which stops the boot');
  assert.strictEqual(memory.worker_heap_mb, 0, 'worker_heap_mb=0 is stated (no worker thread), not unstated');
}

async function main() {
  await firstFetch();
  await validatorAnd304();
  await changedUnderneath();
  await cachedWithoutValidator();
  await offlineCached();
  await missingEverywhere();
  await anotherBuildsCopy('down');
  await anotherBuildsCopy('away');
  await anotherBuildsCopyConfirmed();
  await noBuildNoCopy();
  await fallsBackToBarePath();
  await loadManifestAndRevconfigs();
  await gatherBeforeTheModule();
  await memoryUnstated();
  await lowMemoryByOption();
  console.log('host boot files: ok');
}

main().catch(err => {
  console.error(err && err.stack || err);
  process.exitCode = 1;
});
