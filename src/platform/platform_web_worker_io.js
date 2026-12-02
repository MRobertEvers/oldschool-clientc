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
 *   the page's module (torirs.js, the game thread; the serialized test placement):
 *     no Module.torirsWorkerIO; the read is the page's own reader of the
 *     same store (torirs_hostio.js readStored: the database and the page's
 *     uncommitted write queue, never a producer), or a test page's
 *     Module.torirsStoreRead.
 *
 * Its game-thread counterpart is platform_web_io.js (with torirs_hostio.js
 * and torirs_idb.js), which reads the same store AND goes to the network.
 *
 * Reads are POOLED (below): every read asked before the thread's current
 * task ends is read in one go, and each answers after an await, through
 * _TaskWorker_ProgramStoreLanded (a program's half) or
 * _ToriPlatformWeb_WorkerIOExec_Land (the load executor,
 * platform_worker_io_exec.c); then Module.torirsWorkerIOLanded runs once for
 * the pool: the worker's turn loop (torirs_worker.js) or the page's pump
 * (platform_worker_web.js).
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

    /*
     * THE POOL. Every read asked is queued here, and the queue is read in
     * one go when the event loop next turns: the window is everything asked
     * before this thread's current task ends (a worker program's turn, or an
     * App pump on the page), so a half that asks a round of 256 models, or
     * several halves asking one each, cost one IndexedDB transaction, not
     * one apiece. The keys are strings ("<generation>|<table>|<archive>|
     * <flags>") whose archives sort as text, so a round is not a key range:
     * it is many get()s on the one transaction, answered together when the
     * transaction completes.
     */
    pending: [],
    flushQueued: false,
    channel: null,
    /* Transactions (the worker) or reader calls (the page) made: batches. */
    batches: 0,
    reads: 0,

    /* A read for a program's half (`program`, `id`) or, with `exec` set, for
     * the load executor (platform_worker_io_exec.c: `exec`, `token`). Both
     * share the pool. */
    queue: function (program, id, table, archive, flags, exec) {
      this.pending.push({ program: program, id: id, table: table, archive: archive, flags: flags, exec: exec | 0 });
      this.reads++;
      if (this.flushQueued) { return; }
      this.flushQueued = true;
      /* A task, not a microtask: every microtask of this task (an awaited
       * read's continuation asking the next) joins the pool first. */
      if (!this.channel && typeof MessageChannel === 'function') {
        this.channel = new MessageChannel();
        this.channel.port1.onmessage = () => this.flush();
      }
      if (this.channel) { this.channel.port2.postMessage(0); }
      else { setTimeout(() => this.flush(), 0); }
    },

    flush: function () {
      const reads = this.pending;
      this.pending = [];
      this.flushQueued = false;
      if (reads.length === 0) { return; }
      const io = Module.torirsWorkerIO;
      const done = (rows) => {
        for (let i = 0; i < reads.length; i++) {
          if (reads[i].exec) { this.landExec(reads[i].exec, reads[i].id, rows ? rows[i] : null); }
          else { this.land(reads[i].program, reads[i].id, rows ? rows[i] : null); }
        }
        if (typeof Module.torirsWorkerIOLanded === 'function') { Module.torirsWorkerIOLanded(); }
      };
      if (io) {
        this.batches++;
        this.workerGetMany(io, reads).then(done, () => done(null));
        return;
      }
      /* The page: its reader, called for every read in this one task, so the
       * page's own store pools them as it pools its own reads
       * (torirs_idb.js groupGet). */
      const read = this.pageReader();
      if (!read) { Promise.resolve().then(() => done(null)); return; }
      this.batches++;
      Promise.all(reads.map((r) => Promise.resolve()
        .then(() => read(r.table, r.archive, r.flags))
        .then((bytes) => bytes || null, () => null))).then(done, () => done(null));
    },

    /* The worker: a pool's reads on ONE read-only transaction of its own
     * connection, answered (bytes or null each, in order) when it completes. */
    workerGetMany: async function (io, reads) {
      const db = await this.open(io.idb);
      const rows = new Array(reads.length).fill(null);
      if (!db || !db.objectStoreNames.contains('groups')) { return rows; }
      return await new Promise((resolve) => {
        let tx;
        try {
          tx = db.transaction(['groups'], 'readonly');
          const store = tx.objectStore('groups');
          reads.forEach((r, i) => {
            const request = store.get(`${io.cacheKey}|${r.table}|${r.archive}|${r.flags | 0}`);
            request.onsuccess = () => {
              const row = request.result;
              rows[i] = row && row.d ? new Uint8Array(row.d) : null;
            };
          });
        } catch (err) {
          resolve(rows);
          return;
        }
        tx.oncomplete = () => resolve(rows);
        tx.onabort = () => resolve(rows);
        tx.onerror = () => resolve(rows);
      });
    },

    /* The page (the serialized test placement): its own reader. */
    pageReader: function () {
      if (Module.torirsStoreRead) { return Module.torirsStoreRead; }
      const host = Module.torirsHostIO;
      if (host && typeof host.readStored === 'function') { return (t, a, f) => host.readStored(t, a, f); }
      return null;
    },

    land: function (program, id, bytes) {
      let ptr = 0;
      if (bytes && bytes.length) {
        ptr = _TaskWorker_Threaded_BlockNew(bytes.length);
        /* HEAPU8 read after the allocation: a heap that grew replaced it. */
        HEAPU8.set(bytes, ptr);
      }
      _TaskWorker_ProgramStoreLanded(program, id >>> 0, ptr);
    },

    /* The load executor's read: the raw container in the executor's
     * allocator, or none (not stored: the executor answers NOT_RESIDENT). */
    landExec: function (exec, token, bytes) {
      let ptr = 0;
      let size = 0;
      if (bytes && bytes.length) {
        size = bytes.length;
        ptr = _ToriPlatformWeb_WorkerIOExec_RawNew(size);
        HEAPU8.set(bytes, ptr);
      }
      _ToriPlatformWeb_WorkerIOExec_Land(exec, token >>> 0, ptr, size);
    },
  },

  ToriPlatformWeb_WorkerIO_Read__deps: ['$TORIRS_WORKER_IO'],
  ToriPlatformWeb_WorkerIO_Read: function (program, id, table, archive, flags) {
    TORIRS_WORKER_IO.queue(program, id, table, archive, flags);
  },

  ToriPlatformWeb_WorkerIOExec_Read__deps: ['$TORIRS_WORKER_IO'],
  ToriPlatformWeb_WorkerIOExec_Read: function (exec, token, table, archive) {
    TORIRS_WORKER_IO.queue(0, token >>> 0, table, archive, 0, exec);
  },

  ToriPlatformWeb_WorkerIO_Batches__deps: ['$TORIRS_WORKER_IO'],
  ToriPlatformWeb_WorkerIO_Batches: function () {
    return TORIRS_WORKER_IO.batches;
  },
});
