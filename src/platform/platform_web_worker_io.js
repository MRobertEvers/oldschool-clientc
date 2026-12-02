/*
 * THE WORKER THREAD'S IO HARNESS, BROWSER, the JavaScript half
 * (platform/platform_worker_io.h; the C half is platform_web_worker_io.c).
 *
 * What it may touch: the PERSISTED cache only -- the page's IndexedDB
 * "groups" store (torirs_idb.js's schema), read-only. Never the network,
 * never a write, never a database upgrade: a group the database does not
 * hold answers "not stored", and the client fetches it on the game thread.
 *
 * Which thread runs it: whichever runs the worker program. It is an
 * emscripten JS library linked into BOTH modules:
 *
 *   the worker module (torirs_worker_module.js, a Web Worker's thread):
 *     torirs_worker.js names the database and the cache generation in the
 *     module's options (Module.torirsWorkerIO = {idb, cacheKey}); this file
 *     opens a read-only connection of the worker's own on them.
 *   the page's module (torirs.js, the game thread; the inline placement):
 *     no Module.torirsWorkerIO; the read is the page's own reader of the
 *     same store (torirs_hostio.js readStored: the database and the page's
 *     uncommitted write queue, never a producer), or a test page's
 *     Module.torirsStoreRead.
 *
 * Its game-thread counterpart is platform_web_io.js (with torirs_hostio.js
 * and torirs_idb.js), which reads the same store AND goes to the network.
 *
 * Every read answers after an await, through _TaskWorker_ProgramStoreLanded,
 * and then calls Module.torirsWorkerIOLanded: the worker's turn loop
 * (torirs_worker.js) or the page's pump (platform_worker_web.js).
 */
mergeInto(LibraryManager.library, {
  $TORIRS_WORKER_IO: {
    /* The worker's connection: a promise of the IDBDatabase or null. */
    dbPromise: null,

    /* The worker's own read-only connection to the page's database. It never
     * opens at a new version: an upgrade is the page's. */
    open: function (name) {
      if (this.dbPromise) { return this.dbPromise; }
      this.dbPromise = new Promise((resolve) => {
        let request;
        if (!name || typeof indexedDB === 'undefined') { resolve(null); return; }
        try {
          request = indexedDB.open(name);
        } catch (err) {
          resolve(null);
          return;
        }
        /* No such database yet (or an older one): the page creates and
         * upgrades it, never a worker. Abandon the upgrade; reads answer
         * "not stored". */
        request.onupgradeneeded = () => { request.transaction.abort(); };
        request.onsuccess = () => {
          const db = request.result;
          /* The page upgrading its database must not wait on this
           * connection: close, and open again at the next read. */
          db.onversionchange = () => { db.close(); this.dbPromise = null; };
          resolve(db);
        };
        request.onerror = () => resolve(null);
        request.onblocked = () => resolve(null);
      }).then((db) => {
        /* A failed open is asked again at the next read, not kept for life. */
        if (!db) { this.dbPromise = null; }
        return db;
      });
      return this.dbPromise;
    },

    /* The worker: one record through its own connection. */
    workerGet: async function (io, table, archive, flags) {
      const db = await this.open(io.idb);
      if (!db || !db.objectStoreNames.contains('groups')) { return null; }
      return await new Promise((resolve) => {
        let request;
        try {
          request = db.transaction(['groups'], 'readonly').objectStore('groups')
            .get(`${io.cacheKey}|${table}|${archive}|${flags | 0}`);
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

    /* The page (the inline placement): its own reader. */
    pageReader: function () {
      if (Module.torirsStoreRead) { return Module.torirsStoreRead; }
      const host = Module.torirsHostIO;
      if (host && typeof host.readStored === 'function') { return (t, a, f) => host.readStored(t, a, f); }
      return null;
    },

    land: function (program, id, bytes) {
      let ptr = 0;
      if (bytes && bytes.length) {
        ptr = _TaskWorker_BlockNew(bytes.length);
        /* HEAPU8 read after the allocation: a heap that grew replaced it. */
        HEAPU8.set(bytes, ptr);
      }
      _TaskWorker_ProgramStoreLanded(program, id >>> 0, ptr);
      if (typeof Module.torirsWorkerIOLanded === 'function') { Module.torirsWorkerIOLanded(); }
    },
  },

  ToriPlatformWeb_WorkerIO_Read__deps: ['$TORIRS_WORKER_IO'],
  ToriPlatformWeb_WorkerIO_Read: function (program, id, table, archive, flags) {
    const S = TORIRS_WORKER_IO;
    const io = Module.torirsWorkerIO;
    const read = io ? (t, a, f) => S.workerGet(io, t, a, f) : S.pageReader();
    if (!read) {
      Promise.resolve().then(() => S.land(program, id, null));
      return;
    }
    Promise.resolve()
      .then(() => read(table, archive, flags))
      .then((bytes) => S.land(program, id, bytes || null), () => S.land(program, id, null));
  },
});
