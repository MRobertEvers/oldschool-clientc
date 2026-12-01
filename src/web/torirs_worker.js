/*
 * A worker thread for the web client (platform/platform_worker.h): this
 * script runs in a Web Worker and hosts the worker module
 * (torirs_worker_module.js / .wasm) -- a WebAssembly instance and memory of
 * its own, holding one worker program (taskworker/taskworker.h). The page
 * starts it from platform/platform_worker_web.js.
 *
 * It speaks only when spoken to: a 'wire' block from the page is a message
 * for a worker half (open, send, close); a 'wire' block back is a reply.
 * Blocks arrive as transferred ArrayBuffers and are copied into this
 * module's heap; replies are copied out and transferred back.
 *
 * It reads the persisted cache only: a read-only connection of its own to
 * the page's IndexedDB "groups" store (torirs_idb.js's schema, keyed by the
 * cache generation the page names). It never opens a database at a new
 * version -- an upgrade is the page's -- and it has no network.
 *
 * Turns: the program runs each half that can run for one slice, round the
 * halves, then this script yields to its event loop (a landed read, a new
 * message) before the next turn.
 */
'use strict';

let mod = null;
let ready = false;
const pending = [];
let scheduled = false;
let startedAt = 0;
let moduleMs = -1;

/* The page's groups store, read-only. */
function openStore(name, cacheKey) {
  let dbPromise = null;
  const open = () => dbPromise || (dbPromise = new Promise((resolve) => {
    let request;
    if (!name || typeof indexedDB === 'undefined') { resolve(null); return; }
    try {
      request = indexedDB.open(name);
    } catch (err) {
      resolve(null);
      return;
    }
    /* No such database yet (or an older one): the page creates and upgrades
     * it, never a worker. Abandon the upgrade; the store answers "not
     * stored". */
    request.onupgradeneeded = () => { request.transaction.abort(); };
    request.onsuccess = () => {
      const db = request.result;
      /* The page upgrading its database must not wait on this connection:
       * close, and open again at the next read. */
      db.onversionchange = () => { db.close(); dbPromise = null; };
      resolve(db);
    };
    request.onerror = () => resolve(null);
    request.onblocked = () => resolve(null);
  }).then((db) => {
    /* A failed open is asked again at the next read, not kept for life. */
    if (!db) { dbPromise = null; }
    return db;
  }));
  return {
    get: async function (table, archive, flags) {
      const db = await open();
      if (!db || !db.objectStoreNames.contains('groups')) { return null; }
      return await new Promise((resolve) => {
        let request;
        try {
          request = db.transaction(['groups'], 'readonly').objectStore('groups')
            .get(`${cacheKey}|${table}|${archive}|${flags | 0}`);
        } catch (err) {
          resolve(null);
          return;
        }
        request.onsuccess = () => {
          const row = request.result;
          resolve(row && row.d ? new Uint8Array(row.d) : null);
        };
        request.onerror = () => resolve(null);
      });
    },
  };
}

/* The next turn, after the event loop has had a go: a MessageChannel, not a
 * clamped setTimeout. */
const channel = new MessageChannel();
channel.port1.onmessage = () => turn();
function schedule() {
  if (scheduled || !ready) { return; }
  scheduled = true;
  channel.port2.postMessage(0);
}
self.torirsWorkerKick = schedule;

function deliver() {
  while (pending.length) {
    const buf = pending.shift();
    const ptr = mod._TaskWorker_WireNew(buf.byteLength);
    mod.HEAPU8.set(new Uint8Array(buf), ptr);
    mod._tw_message(ptr);
  }
}

function flush() {
  for (;;) {
    const wire = mod._tw_take_reply();
    if (!wire) { break; }
    const total = mod._tw_wire_total(wire);
    const buf = mod.HEAPU8.slice(wire, wire + total).buffer;
    mod._TaskWorker_WireFree(wire);
    self.postMessage({ type: 'wire', buf: buf }, [buf]);
  }
}

function turn() {
  scheduled = false;
  if (!ready) { return; }
  deliver();
  const more = mod._tw_turn();
  flush();
  if (more || pending.length) { schedule(); }
}

function start(m) {
  startedAt = performance.now();
  self.TORIRS_WORKER_STORE = openStore(m.idb, m.cacheKey);
  const base = self.location.href.replace(/[^/]*$/, '').replace(/\?.*$/, '');
  const version = m.stamp ? '?v=' + encodeURIComponent(m.stamp) : '';
  try {
    importScripts(m.moduleUrl || (base + 'torirs_worker_module.js' + version));
  } catch (err) {
    self.postMessage({ type: 'error', message: 'worker module did not load: ' + err });
    return;
  }
  /* global TorirsWorkerModule */
  TorirsWorkerModule({ locateFile: (path) => base + path + version }).then((instance) => {
    mod = instance;
    moduleMs = performance.now() - startedAt;
    /* The page compares this with its own build's: another build is no
     * worker. Reported before anything runs. */
    if (mod.torirsWorkerStamp !== m.stamp) {
      self.postMessage({ type: 'ready', stamp: mod.torirsWorkerStamp || '', heapBytes: 0, moduleMs: moduleMs });
      return;
    }
    mod._tw_start();
    ready = true;
    self.postMessage({ type: 'ready', stamp: mod.torirsWorkerStamp, heapBytes: mod.HEAPU8.length, moduleMs: moduleMs });
    schedule();
  }, (err) => {
    self.postMessage({ type: 'error', message: 'worker module did not start: ' + err });
  });
}

self.onmessage = (e) => {
  const m = e.data;
  if (m.type === 'start') {
    start(m);
  } else if (m.type === 'wire') {
    pending.push(m.buf);
    schedule();
  } else if (m.type === 'stats') {
    self.postMessage({ type: 'stats', heapBytes: mod ? mod.HEAPU8.length : 0, hosted: mod ? mod._tw_hosted() : 0,
                       moduleMs: moduleMs });
  }
};
