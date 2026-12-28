'use strict';
/*
 * What a page that goes away owes the database (torirs_idb.js owe / owedTakeIn): a
 * player's file written while the page is hidden or going is in localStorage until the
 * database has it, and the next page takes it in before it reads.
 *
 * Node only: the shipped torirs_idb.js against a fake indexedDB whose writes end, or, as
 * in a tab that closes, do not, and a fake localStorage that both pages share.
 *
 *   node src/web/test/idb_owed_file_test.js
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const IDB_SRC = fs.readFileSync(path.join(__dirname, '..', 'torirs_idb.js'), 'utf8');
const KEY = 'torirs.files.owed.torirs-cache';

const files = new Map();
const kept = new Map();

/* A page: `ends`, its writes to the database do. */
function openPage() {
  const page = { ends: true, listeners: {}, visibility: 'visible' };
  const later = fn => setImmediate(fn);
  const transaction = (names, mode) => {
    const tx = { rows: [] };
    tx.objectStore = () => ({
      put(row) { tx.rows.push(row); },
      get(key) {
        const r = {};
        later(() => later(() => { r.result = files.get(key); r.onsuccess(); }));
        return r;
      },
    });
    if (mode === 'readwrite') {
      later(() => {
        if (!page.ends) { return; }
        for (const row of tx.rows) { files.set(row.k, row); }
        if (tx.oncomplete) { tx.oncomplete(); }
      });
    }
    return tx;
  };
  const context = {
    indexedDB: {
      open() {
        const r = { result: { transaction, objectStoreNames: { contains: () => true } } };
        later(() => r.onsuccess());
        return r;
      },
    },
    document: { get visibilityState() { return page.visibility; } },
    console: { log() {}, warn() {}, error() {} },
    window: {
      location: { search: '' },
      addEventListener(type, fn) { (page.listeners[type] = page.listeners[type] || []).push(fn); },
      localStorage: {
        getItem: k => (kept.has(k) ? kept.get(k) : null),
        setItem: (k, v) => { kept.set(k, v); },
        removeItem: k => { kept.delete(k); },
      },
    },
    setTimeout, clearTimeout, URLSearchParams, Date, Uint8Array, Map, Set, Promise, JSON, Object, String, btoa, atob,
    performance: { now: () => Date.now() },
  };
  vm.createContext(context);
  vm.runInContext(IDB_SRC, context, { filename: 'torirs_idb.js' });
  page.idb = context.window.ToriRS_IDB;
  page.fire = type => { for (const fn of page.listeners[type] || []) { fn({ type }); } };
  return page;
}

const text = bytes => (bytes ? Buffer.from(bytes).toString('latin1') : null);
const bytes = s => new Uint8Array(Buffer.from(s, 'latin1'));
const settle = () => new Promise(resolve => setTimeout(resolve, 20));

async function main() {
  let page = openPage();
  await page.idb.filePut('p.ini', bytes('one'), null);
  assert.strictEqual(kept.size, 0, 'a page that is shown owes nothing');

  /* It closes: the write does not end. */
  page.ends = false;
  page.fire('pagehide');
  page.idb.filePut('p.ini', bytes('two \xff\x00'), null);
  await settle();
  assert.strictEqual(text(files.get('p.ini').d && new Uint8Array(files.get('p.ini').d)), 'one');
  assert.ok(kept.has(KEY), 'it is owed');

  page = openPage();
  assert.strictEqual(text(await page.idb.fileGet('p.ini')), 'two \xff\x00', 'the next page reads it');
  await settle();
  assert.strictEqual(kept.size, 0, 'and owes it no more');

  /* Hidden and alive: the database has it, so nothing stays. */
  page.visibility = 'hidden';
  await page.idb.filePut('p.ini', bytes('three'), null);
  assert.strictEqual(kept.size, 0, 'paid at once');

  /* A tab closes on a change; one that was open beside it saves a later one. */
  const other = openPage();
  assert.strictEqual(text(await other.idb.fileGet('p.ini')), 'three');
  page.ends = false;
  page.idb.filePut('p.ini', bytes('four'), null);
  assert.ok(kept.has(KEY));
  await new Promise(resolve => setTimeout(resolve, 5));
  await other.idb.filePut('p.ini', bytes('five'), null);
  assert.strictEqual(kept.size, 0, 'the later one stands');
  assert.strictEqual(text(await openPage().idb.fileGet('p.ini')), 'five');

  /* What a server has is not owed, nor a picture of megabytes. */
  page.idb.filePut('script.txt', bytes('x'), '"etag"');
  page.idb.filePut('shot.png', new Uint8Array(1024 * 1024), null);
  assert.strictEqual(kept.size, 0, 'the small files of the player alone');

  /* Storage that is not ours to read says nothing. */
  kept.set(KEY, 'not json');
  assert.strictEqual(text(await openPage().idb.fileGet('p.ini')), 'five');
  console.log('idb_owed_file_test: ok');
}

main().catch(err => { console.error(err); process.exit(1); });
