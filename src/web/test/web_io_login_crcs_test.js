'use strict';
/*
 * The browser's login CRCs (PlatformWeb_IO_ArchiveCrcs,
 * src/platform/platform_web_io.js), evaluated as shipped under node with the
 * emscripten runtime and the C exports stubbed:
 *
 *   - a dat2 cache (InitCacheId epoch 2) gathers, for every table the served
 *     master index lists, the CRC of the reference-table container the
 *     executor reads for it (through the memo the client's reads share);
 *     a table it holds none for states 0, an unlisted one is absent;
 *   - before the gather has finished the login states none (0);
 *   - a dat1 cache gathers nothing and never asks for a master;
 *   - a live reload of a table re-reads it and states the new CRC;
 *   - an unknown handle is a loud error.
 *
 *   node src/web/test/web_io_login_crcs_test.js
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const FILE = path.join(__dirname, '..', '..', 'platform', 'platform_web_io.js');

/* The stub's "CRC": what the C export would compute, made recognisable. */
const fakeCrc = bytes => (bytes.reduce((a, b) => (a * 31 + b) >>> 0, 7) | 0x80000000) >>> 0;

function makeRuntime() {
  const heap = new ArrayBuffer(1 << 20);
  let brk = 1024;
  const ctx = {
    HEAPU8: new Uint8Array(heap),
    HEAP32: new Int32Array(heap),
    HEAPU32: new Uint32Array(heap),
    ENV: {},
    performance: { now: () => Date.now() },
    console: { log: () => {}, error: () => {}, warn: () => {} },
    Promise, Map, Array, Error,
    _malloc: n => { const at = brk; brk += (n + 7) & ~7; return at; },
    _free: () => {},
    _ToriRS_WebApi_Dat2TableDiskId: (game, logical) => logical,
    _ToriRS_WebApi_MapKeysInit: () => 0,
    _ToriRS_WebApi_ArchiveFree: () => {},
    _ToriRS_WebApi_ReferenceContainerCrc: (ptr, size, out) => {
      const bytes = ctx.HEAPU8.slice(ptr, ptr + size);
      if (bytes[0] === 0xEE) { return 0; } /* "not a container" */
      ctx.HEAPU32[out >> 2] = fakeCrc(bytes);
      return 1;
    },
    Module: {},
  };
  const lib = {};
  ctx.mergeInto = (target, obj) => Object.assign(lib, obj);
  ctx.LibraryManager = { library: {} };
  vm.createContext(ctx);
  vm.runInContext(fs.readFileSync(FILE, 'utf8'), ctx, { filename: FILE });
  ctx.TORIRS_WEB_IO = lib.$TORIRS_WEB_IO;
  ctx.TORIRS_WEB_IO.init();
  return { ctx, lib };
}

/* A master index listing `tables` (crc, version) in its 8-byte entries. */
function master(highest, tables) {
  const out = new Uint8Array(5 + 8 * (highest + 1));
  for (const t of tables) { out[5 + 8 * t + 3] = 1; out[5 + 8 * t + 7] = 1; }
  return out;
}

function makeHost(tables, masterBytes) {
  const host = {
    masterAsked: 0,
    refReads: [],
    tables,
    masterGate: null,
    async masterIndex() {
      host.masterAsked++;
      if (host.masterGate) { await host.masterGate; }
      return masterBytes;
    },
    async readReferenceTable(table) {
      host.refReads.push(table);
      return host.tables.get(table) || null;
    },
    invalidateArchive() { return Promise.resolve({ refetched: [] }); },
  };
  return host;
}

const read = (ctx, lib, px, capacity) => {
  const at = 4096;
  ctx.HEAPU32.fill(0xDEADBEEF, at >> 2, (at >> 2) + 64);
  const count = lib.PlatformWeb_IO_ArchiveCrcs(px, at, capacity);
  return { count, crc: Array.from(ctx.HEAPU32.slice(at >> 2, (at >> 2) + count)) };
};

async function main() {
  let passed = 0;
  const b0 = new Uint8Array([0, 0, 0, 0, 1, 42]);
  const b2 = new Uint8Array([2, 0, 0, 0, 3, 1, 2, 3, 9]);
  const b7 = new Uint8Array([0xEE, 1, 2]);

  /* 1. A dat2 cache: the listed tables, each its container's CRC. */
  {
    const { ctx, lib } = makeRuntime();
    const host = makeHost(new Map([[0, b0], [2, b2], [7, b7]]), master(9, [0, 2, 5, 7]));
    let release;
    host.masterGate = new Promise(r => { release = r; });
    ctx.Module.torirsHostIO = host;
    const px = lib.PlatformWeb_IO_New();
    lib.PlatformWeb_IO_InitCacheId(px, 2, 7, 243, 0, 0);
    const inst = ctx.TORIRS_WEB_IO.instances.get(px);

    assert.strictEqual(read(ctx, lib, px, 64).count, 0,
      'before the gather has finished, the login states none');
    passed++;

    release();
    await inst.archiveCrcsGather;
    assert.strictEqual(host.masterAsked, 1, 'the master is asked once');
    assert.deepStrictEqual(host.refReads.slice().sort(), [0, 2, 5, 7],
      'every listed table is read, and only those');
    const got = read(ctx, lib, px, 64);
    assert.strictEqual(got.count, 8, 'entries up to the highest listed table');
    assert.deepStrictEqual(got.crc, [fakeCrc(b0), 0, fakeCrc(b2), 0, 0, 0, 0, 0],
      'listed and held: its CRC; listed and not held, or not a container: 0; unlisted: 0');
    passed++;

    /* The client's own read of the table shares the gather's bytes. */
    assert.strictEqual(inst.refTableBytes.has(2), true, 'the memo the client reads through');
    passed++;

    assert.strictEqual(read(ctx, lib, px, 3).count, 3, 'capacity bounds the count');
    passed++;

    /* 2. A live reload of table 2: the new container's CRC. */
    const b2new = new Uint8Array([2, 0, 0, 0, 3, 7, 7, 7, 9]);
    host.tables.set(2, b2new);
    lib.PlatformWeb_IO_SetArchiveBudget(px, 1 << 20, 1 << 20);
    lib.PlatformWeb_IO_InvalidateArchive(px, 2, 6);
    for (let i = 0; i < 10; i++) { await new Promise(r => setImmediate(r)); }
    assert.strictEqual(read(ctx, lib, px, 64).crc[2], fakeCrc(b2new),
      'a live reload states the new reference table');
    passed++;
  }

  /* 3. A dat1 cache gathers nothing and opens no JS5. */
  {
    const { ctx, lib } = makeRuntime();
    const host = makeHost(new Map(), master(3, [0]));
    ctx.Module.torirsHostIO = host;
    const px = lib.PlatformWeb_IO_New();
    lib.PlatformWeb_IO_InitCacheId(px, 1, 1, 245, 0, 0);
    await new Promise(r => setImmediate(r));
    assert.strictEqual(host.masterAsked, 0, 'a dat1 cache never asks for a master');
    assert.strictEqual(read(ctx, lib, px, 64).count, 0, 'and states no CRCs');
    passed++;
  }

  /* 4. No master (no JS5 producer): none. */
  {
    const { ctx, lib } = makeRuntime();
    const host = makeHost(new Map([[0, b0]]), null);
    ctx.Module.torirsHostIO = host;
    const px = lib.PlatformWeb_IO_New();
    lib.PlatformWeb_IO_InitCacheId(px, 2, 7, 243, 0, 0);
    await ctx.TORIRS_WEB_IO.instances.get(px).archiveCrcsGather;
    assert.strictEqual(read(ctx, lib, px, 64).count, 0, 'no master: the login states none');
    passed++;

    assert.throws(() => lib.PlatformWeb_IO_ArchiveCrcs(999, 4096, 64), /unknown IO handle/,
      'an unknown handle is a loud error');
    passed++;
  }

  console.log(`web_io_login_crcs_test: ${passed} passed`);
}

main().catch(err => { console.error(err); process.exit(1); });
