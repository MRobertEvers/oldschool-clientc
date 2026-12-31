/*
 * The browser's persistent cache storage.
 *
 * One module, because there are three readers and writers of these records --
 * the platform IO executor, the JS5 producer and the dat1 on-demand producer --
 * and a second opinion about the schema would be a cache that decodes and is
 * wrong rather than one that fails.
 *
 * ## No mirror
 *
 * Records are read from IndexedDB and returned. There is no JavaScript Map in
 * front of it and no hydrate pass before the first frame. An earlier design had
 * both, for exactly one reason: the C side reached the store through a
 * synchronous facade and could not await a database request. Everything that
 * touches this file is asynchronous now, so the reason is gone -- and with it a
 * whole-cache cursor walk at boot and the entire resident cache held twice, in
 * the database and again on the JS heap, for the life of the tab.
 *
 * IndexedDB is itself an indexed on-disk key/value store with its own page
 * cache. Putting a hand-rolled one in front of it is a pessimisation until
 * something profiled says otherwise, and nothing has. If a cache is ever wanted
 * it belongs behind this interface, and measured.
 *
 * ## Schema
 *
 *   groups   one raw container per (cache, table, archive). What is stored is
 *            exactly what an idx record addresses -- compression byte, lengths,
 *            payload -- never a decoded archive: decoding is the reader's job
 *            and a stored decode would be a second format in the database.
 *            Keyed by generation as well as address, so a browser holding two
 *            caches never answers one's read out of the other's records.
 *
 *   files    client and server files by path: saved settings, plugin scripts,
 *            shipped assets.
 *
 *   boot     configuration the client opens by name, with the validator the
 *            server gave it, so the next boot can ask "still this one?".
 */

(function () {
  'use strict';

  /*
   * Which database this cache lives in.
   *
   * A constant meant one browser origin held exactly one cache, so two worlds
   * served from the same page shared a database and could only be separated by
   * editing this file. The native build segments its cache directory by game
   * and world for the same reason -- two caches that share a home wipe each
   * other whenever their server checksums differ, which is the re-streaming
   * the cache exists to avoid.
   *
   * Named, in order, by:
   *
   *   window.TORIRS_IDB_NAME   set by the page before the first read
   *   ?idb=<name>              the query string, matching how everything else
   *                            about this page is configured
   *   'torirs-cache'           the default, unchanged
   *
   * A boot manifest spells the same thing `[cache:boot] dir=idb:<name>`, which
   * is why the value is free-form here rather than assembled from parts: the
   * manifest has already decided what the name is.
   *
   * Resolved once and then frozen. The name is read on every openDb(), and a
   * value that changed underneath a running client would split its cache
   * across two databases -- reads missing records that were written moments
   * earlier, with nothing to say why.
   */
  let dbName = null;

  function databaseName() {
    if( dbName !== null )
      return dbName;
    let name = null;
    if (typeof window.TORIRS_IDB_NAME === 'string' && window.TORIRS_IDB_NAME)
      name = window.TORIRS_IDB_NAME;
    if (!name) {
      try {
        name = new URLSearchParams(window.location.search).get('idb');
      } catch (err) {
        /* No location to read (a worker, a file: page with a hostile
         * URLSearchParams). The default is still a working cache. */
        name = null;
      }
    }
    dbName = name || 'torirs-cache';
    return dbName;
  }

  const DB_VERSION = 1;

  function reqPromise(request) {
    return new Promise((resolve, reject) => {
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error);
    });
  }

  function openDb() {
    return new Promise(resolve => {
      let request;
      try {
        request = indexedDB.open(databaseName(), DB_VERSION);
      } catch (err) {
        /* Private browsing with storage disabled. Not fatal: reads miss and the
         * producers refill, which is a slow client rather than a broken one. */
        resolve(null);
        return;
      }
      request.onupgradeneeded = event => {
        const db = event.target.result;
        if (!db.objectStoreNames.contains('groups')) {
          db.createObjectStore('groups', { keyPath: 'k' })
            .createIndex('by_cache', 'c', { unique: false });
        }
        if (!db.objectStoreNames.contains('files')) {
          db.createObjectStore('files', { keyPath: 'k' });
        }
        if (!db.objectStoreNames.contains('boot')) {
          db.createObjectStore('boot', { keyPath: 'k' });
        }
      };
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => resolve(null);
    });
  }

  /*
   * WHAT A PAGE THAT GOES AWAY OWES. A transaction begun as the tab closes or goes to
   * another page need not end: WebKit drops it, and Chrome too on a navigation. The one
   * store that takes a write there and then is localStorage, so a player's file written
   * while the page is hidden or going is put down there as well, and goes from there when
   * the database has it. Opening the database takes in what the last page left.
   *
   * Small files alone, the settings: localStorage has 5 MB for all of the origin.
   */
  const OWED_BYTES_MAX = 256 * 1024;
  const owedKey = () => `torirs.files.owed.${databaseName()}`;
  let going = false;
  if (typeof window.addEventListener === 'function') {
    window.addEventListener('pagehide', () => { going = true; }, true);
    window.addEventListener('pageshow', () => { going = false; }, true);
  }

  function owedRead() {
    try {
      return JSON.parse(window.localStorage.getItem(owedKey()) || '{}');
    } catch (err) {
      /* No storage, or none of ours. */
      return {};
    }
  }

  function owedWrite(owed) {
    try {
      if (Object.keys(owed).length === 0) { window.localStorage.removeItem(owedKey()); }
      else { window.localStorage.setItem(owedKey(), JSON.stringify(owed)); }
    } catch (err) { /* private mode, or full: the database alone, as before */ }
  }

  /* `bytes` of `path` at the time `at`, if the page may not see their transaction end. */
  function owe(path, bytes, at) {
    if (!going && !(typeof document !== 'undefined' && document.visibilityState === 'hidden')) { return; }
    if (bytes.length > OWED_BYTES_MAX) { return; }
    const owed = owedRead();
    let text = '';
    for (const byte of bytes) { text += String.fromCharCode(byte); }
    owed[path] = { t: at, d: btoa(text) };
    owedWrite(owed);
  }

  /* The database has what `path` was at `at`; another tab's later one stays owed. */
  function owedPaid(path, at) {
    const owed = owedRead();
    if (!owed[path] || owed[path].t > at) { return; }
    delete owed[path];
    owedWrite(owed);
  }

  /* In front of every read, which waits for this transaction. */
  function owedTakeIn(handle) {
    const owed = owedRead();
    const paths = Object.keys(owed);
    if (paths.length === 0) { return; }
    const tx = handle.transaction(['files'], 'readwrite');
    for (const path of paths) {
      const bytes = Uint8Array.from(atob(owed[path].d), c => c.charCodeAt(0));
      tx.objectStore('files').put({ k: path, d: bytes.buffer, e: null });
    }
    tx.oncomplete = () => { for (const path of paths) { owedPaid(path, owed[path].t); } };
  }

  let dbPromise = null;
  const db = () => (dbPromise || (dbPromise = openDb().then(handle => {
    if (handle) {
      try { owedTakeIn(handle); } catch (err) { console.warn(`torirs cache: what the last page owed is lost — ${err.message}`); }
    }
    return handle;
  })));

  /*
   * DERIVED RECORDS: what the client computed from a cache and keeps so a
   * later run can skip the work (asyncio.h TORIRS_IOK_DERIVED_*; today the
   * CS2 jit pack, docs/archive/2026-11/CS2_JIT.md 4.6).
   *
   * In a database of their OWN, "<database name>-derived", not a fourth store
   * in this one. A new store means a version upgrade, and an upgrade waits
   * for as long as any other tab holds version 1 open (openDb sets no
   * onversionchange) -- every IndexedDB read of the new page would wait
   * behind it. A new database has no open connection to wait for. It also
   * keeps a pack write in its own transactions, never in front of a `groups`
   * or `files` read.
   *
   * One store, `derived`, keyed "<cacheKey>|<name>", index by_cache on the
   * cacheKey: scoped exactly as a cache's archives are, and cleared with
   * them (clearCache).
   */
  const DERIVED_DB_VERSION = 1;
  const derivedDatabaseName = () => `${databaseName()}-derived`;

  function openDerivedDb() {
    return new Promise(resolve => {
      let request;
      try {
        request = indexedDB.open(derivedDatabaseName(), DERIVED_DB_VERSION);
      } catch (err) {
        resolve(null);
        return;
      }
      request.onupgradeneeded = event => {
        const handle = event.target.result;
        if (!handle.objectStoreNames.contains('derived')) {
          handle.createObjectStore('derived', { keyPath: 'k' })
            .createIndex('by_cache', 'c', { unique: false });
        }
      };
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => resolve(null);
    });
  }

  let derivedDbPromise = null;
  const derivedDb = () => (derivedDbPromise || (derivedDbPromise = openDerivedDb()));
  let derivedWriteErrors = 0;

  let writeErrors = 0;

  async function get(storeName, key) {
    lastReadAt = nowMs();
    const handle = await db();
    if (!handle) { return null; }
    try {
      const tx = handle.transaction([storeName], 'readonly');
      return (await reqPromise(tx.objectStore(storeName).get(key))) || null;
    } catch (err) {
      return null;
    }
  }

  /*
   * One record in, awaited to completion: true when it is there.
   *
   * A failed write is reported once and then swallowed: quota is the usual
   * cause, the bytes have already been handed to whoever asked, and what is
   * lost is the warm start next time rather than this session.
   */
  async function put(storeName, row) {
    const handle = await db();
    if (!handle) { return false; }
    try {
      const tx = handle.transaction([storeName], 'readwrite');
      tx.objectStore(storeName).put(row);
      return await new Promise(resolve => {
        tx.oncomplete = () => resolve(true);
        tx.onabort = () => resolve(false);
        tx.onerror = () => {
          if (writeErrors++ === 0) {
            const why = tx.error ? tx.error.name : 'unknown';
            console.warn(`torirs cache: IndexedDB refused a write (${why}) — this ` +
                         'session is fine, but the cache will not persist');
          }
          resolve(false);
        };
      });
    } catch (err) {
      if (writeErrors++ === 0) {
        console.warn(`torirs cache: could not write to IndexedDB — ${err.message}`);
      }
      return false;
    }
  }

  /*
   * Single group reads are POOLED: every groupGet asked before the event
   * loop's next task (the window: this task and its microtasks -- one
   * Process of the IO executor issues a whole batch of items, each awaiting
   * a little before it reaches here) is read on ONE readonly transaction.
   * A transaction apiece made a rebuild's few hundred model reads a few
   * hundred storage round trips. Each caller still gets its own answer.
   */
  let readPool = [];
  let readPoolQueued = false;
  let readChannel = null;
  const readStats = { gets: 0, transactions: 0 };

  function flushReadPool() {
    const reads = readPool;
    readPool = [];
    readPoolQueued = false;
    if (reads.length === 0) { return; }
    lastReadAt = nowMs();
    readStats.transactions++;
    db().then(handle => {
      if (!handle) { reads.forEach(r => r.resolve(null)); return; }
      let tx;
      try {
        tx = handle.transaction(['groups'], 'readonly');
        const store = tx.objectStore('groups');
        for (const r of reads) {
          const request = store.get(r.key);
          request.onsuccess = () => r.resolve(request.result || null);
          request.onerror = () => r.resolve(null);
        }
      } catch (err) {
        reads.forEach(r => r.resolve(null));
        return;
      }
      /* An aborted transaction leaves its unanswered gets: none is kept
       * waiting (a second resolve is ignored). */
      tx.onabort = () => reads.forEach(r => r.resolve(null));
    }, () => reads.forEach(r => r.resolve(null)));
  }

  function pooledGroupRow(key) {
    readStats.gets++;
    return new Promise(resolve => {
      readPool.push({ key: key, resolve: resolve });
      if (readPoolQueued) { return; }
      readPoolQueued = true;
      if (!readChannel && typeof MessageChannel === 'function') {
        readChannel = new MessageChannel();
        readChannel.port1.onmessage = flushReadPool;
      }
      if (readChannel) { readChannel.port2.postMessage(0); }
      else { setTimeout(flushReadPool, 0); }
    });
  }

  /* Stored as ArrayBuffer (structured clone would otherwise serialise the whole
   * wasm heap behind a Uint8Array view); handed out as Uint8Array. */
  const asBytes = (d) => (d ? new Uint8Array(d) : null);
  const asBuffer = (bytes) => bytes.slice().buffer;

  /*
   * Group writes are BATCHED: one transaction per flush, not one per group.
   *
   * A transaction is the unit IndexedDB commits, and a commit is a round trip
   * to the browser's storage process. The loading screen writes 24,000 groups
   * on a cold start, and awaiting a transaction apiece put every one of them
   * on the critical path of the read it belonged to: the answer could not be
   * given until its own commit had come back. Measured on the browser lane
   * (2026-09-17) the answers landed one at a time, about 0.15 ms apart,
   * behind a wire that had delivered them in bulk.
   *
   * So groupPut queues the row and returns; a flush runs when the queue
   * reaches GROUP_FLUSH_ROWS or GROUP_FLUSH_MS after the first queued row,
   * whichever comes first, and writes the whole queue in one transaction. A
   * read of a group that is still queued is answered from the queue, so
   * nothing observes the delay. What a tab that closes mid-flush loses is
   * at most one batch of a warm start, never this session's bytes -- those
   * were handed to the reader before the row was queued.
   */
  /*
   * Small transactions, one at a time. A transaction on the store holds the
   * next one -- and any READ created meanwhile -- until it commits, so the
   * size of a write batch is the longest a read can be made to wait: at
   * ~1000 rows per commit the title screen's first file read waited 700 ms
   * behind the fill's tail. 96 rows commit in a few milliseconds, and the
   * queue drains through as many of them as it takes.
   */
  const GROUP_FLUSH_ROWS = 96;
  /* ...and large ones once nobody is reading: a commit of a thousand rows
   * costs about what a commit of a hundred does, and the queue a cold boot
   * leaves behind (20,000 rows) would otherwise take seconds to drain --
   * seconds a tab closed early loses. `lastReadAt` moves on every read of
   * either store; a queue that has not been read past for this long is
   * drained in big commits. */
  const GROUP_FLUSH_ROWS_IDLE = 1024;
  const GROUP_FLUSH_IDLE_MS = 250;
  const GROUP_FLUSH_MS = 20;
  let lastReadAt = 0;
  const nowMs = () => (typeof performance !== 'undefined' ? performance.now() : Date.now());
  const groupQueue = new Map();
  let groupFlushTimer = null;
  let groupFlushing = null;
  let groupsWritten = 0;
  let groupFlushes = 0;
  /* Every row queued gets the next serial; a commit's rows are kept here
   * until it completes, so "committed through" is known (committedThrough). */
  let groupPutSerial = 0;
  const groupCommitting = new Set();
  /* For the page's long_frame (torirs_telemetry.js): plain numbers, mutated
   * in place, so reading them every frame allocates nothing. `putMs` is the
   * main-thread time spent handing rows to a transaction (each row's bytes
   * are cloned there); `inflight` the rows of the commit now running. */
  const frameCounters = { written: 0, putMs: 0, inflight: 0 };

  /* One commit of up to GROUP_FLUSH_ROWS rows, awaited to completion. */
  async function commitGroups(rows) {
    for (const row of rows) { groupCommitting.add(row); }
    try {
      await commitGroupRows(rows);
    } finally {
      for (const row of rows) { groupCommitting.delete(row); }
    }
  }

  async function commitGroupRows(rows) {
    const handle = await db();
    if (!handle) { return; }
    try {
      const putAt = nowMs();
      const tx = handle.transaction(['groups'], 'readwrite');
      const store = tx.objectStore('groups');
      for (const row of rows) { store.put(row); }
      frameCounters.putMs += nowMs() - putAt;
      frameCounters.inflight = rows.length;
      await new Promise(resolve => {
        tx.oncomplete = resolve;
        tx.onabort = resolve;
        tx.onerror = () => {
          if (writeErrors++ === 0) {
            const why = tx.error ? tx.error.name : 'unknown';
            console.warn(`torirs cache: IndexedDB refused a write (${why}) — this ` +
                         'session is fine, but the cache will not persist');
          }
          resolve();
        };
      });
      groupsWritten += rows.length;
      groupFlushes++;
      frameCounters.written = groupsWritten;
      frameCounters.inflight = 0;
    } catch (err) {
      frameCounters.inflight = 0;
      if (writeErrors++ === 0) {
        console.warn(`torirs cache: could not write to IndexedDB — ${err.message}`);
      }
    }
  }

  /*
   * Drain the queue, one small transaction after another, until it is
   * empty -- including rows that arrive while it runs. ONE drain at a
   * time: a second caller joins the running one rather than opening a
   * transaction beside it.
   */
  function flushGroups() {
    if (groupFlushTimer !== null) { clearTimeout(groupFlushTimer); groupFlushTimer = null; }
    if (groupFlushing) { return groupFlushing; }
    groupFlushing = (async () => {
      while (groupQueue.size > 0) {
        const rows = [];
        const limit = nowMs() - lastReadAt > GROUP_FLUSH_IDLE_MS ? GROUP_FLUSH_ROWS_IDLE : GROUP_FLUSH_ROWS;
        for (const [key, row] of groupQueue) {
          rows.push(row);
          groupQueue.delete(key);
          if (rows.length >= limit) { break; }
        }
        await commitGroups(rows);
      }
    })().finally(() => { groupFlushing = null; });
    return groupFlushing;
  }

  function scheduleGroupFlush() {
    if (groupFlushing) { return; }
    if (groupQueue.size >= GROUP_FLUSH_ROWS) { flushGroups(); return; }
    if (groupFlushTimer === null) {
      groupFlushTimer = setTimeout(() => { groupFlushTimer = null; flushGroups(); }, GROUP_FLUSH_MS);
    }
  }

  /* A tab going away flushes what it has: `pagehide` is the one event a
   * closing tab reliably delivers, and a transaction started here is allowed
   * to finish. */
  if (typeof window !== 'undefined' && typeof window.addEventListener === 'function') {
    window.addEventListener('pagehide', () => { flushGroups(); });
  }

  window.ToriRS_IDB = {
    /* Which database this cache is in. Resolved on first use and stable after,
     * so a caller that reports it reports what is actually open. */
    databaseName,

    /*
     * A container's address, and `flags` is part of it.
     *
     * Not decoration: on dat1 a map square's TERRAIN and its LOCS are asked
     * for with the same table and the same archive id -- the square's --
     * and are told apart by the flags alone (RSCache_IO_Dat1MapTerrainLoad and
     * RSCache_IO_Dat1MapSceneryLoad both pass RSCache_MapSquareId). The
     * server resolves that pair to two different archives through its
     * versionlist; on this side they are two records, and a key without the
     * flags makes them one.
     *
     * What that looked like: terrain was fetched first and stored, the locs
     * read for the same square hit that record, and the loc decoder was handed
     * terrain bytes -- which it reads as a square with nothing on it. Every
     * tile drawn, not one scenery object, and no error anywhere, because
     * "this square has no locs" is a legitimate thing for a cache to say.
     *
     * dat2 passes 0 here and is unaffected; its two are already different
     * archives.
     */
    groupKey: (cacheKey, table, archive, flags) =>
      `${cacheKey}|${table}|${archive}|${flags | 0}`,

    async groupGet(cacheKey, table, archive, flags) {
      const key = this.groupKey(cacheKey, table, archive, flags);
      /* Queued, not yet committed: the write is the answer. */
      const queued = groupQueue.get(key);
      if (queued) { return asBytes(queued.d); }
      const row = await pooledGroupRow(key);
      return row ? asBytes(row.d) : null;
    },

    /** The pooled single reads: gets asked and transactions made. */
    readStats() {
      return { gets: readStats.gets, transactions: readStats.transactions };
    },

    /*
     * Many groups of one table in ONE readonly transaction, for a prefetch.
     *
     * A miss is the common case on a cold start, and a transaction per
     * lookup put 24,000 storage round trips ahead of the first JS5 request
     * of each wave. One transaction, one get per id, all settled together.
     * Returns a Map id -> bytes for the hits only.
     */
    async groupGetMany(cacheKey, table, ids, flags) {
      lastReadAt = nowMs();
      const found = new Map();
      const want = [];
      for (const id of ids) {
        const queued = groupQueue.get(this.groupKey(cacheKey, table, id, flags));
        if (queued) { found.set(id, asBytes(queued.d)); }
        else { want.push(id); }
      }
      if (want.length === 0) { return found; }
      const handle = await db();
      if (!handle) { return found; }
      try {
        const tx = handle.transaction(['groups'], 'readonly');
        const store = tx.objectStore('groups');
        const requests = want.map(id => reqPromise(store.get(this.groupKey(cacheKey, table, id, flags))));
        const rows = await Promise.all(requests);
        for (let i = 0; i < want.length; i++) {
          if (rows[i]) { found.set(want[i], asBytes(rows[i].d)); }
        }
      } catch (err) {
        /* Reads that failed are misses; the producer refills them. */
      }
      return found;
    },

    /*
     * Which archives of one table the database holds, as a Set of ids.
     *
     * One key-range scan (getAllKeys over the table's key prefix) instead of
     * one get per id: a prefetch wave on a cold cache asked 512 questions per
     * wave whose answer was "no" every time, and the transaction that asked
     * them sat ahead of the wave's first request to the server. The keys
     * are strings, so the range is the prefix and the prefix plus the
     * largest character. Queued-but-uncommitted rows count as present.
     */
    async groupIdsPresent(cacheKey, table, flags) {
      lastReadAt = nowMs();
      const present = new Set();
      const prefix = `${cacheKey}|${table}|`;
      const suffix = `|${flags | 0}`;
      for (const key of groupQueue.keys()) {
        if (key.startsWith(prefix) && key.endsWith(suffix)) {
          present.add(parseInt(key.substring(prefix.length), 10));
        }
      }
      const handle = await db();
      if (!handle) { return present; }
      try {
        const tx = handle.transaction(['groups'], 'readonly');
        const range = IDBKeyRange.bound(prefix, prefix + '\uffff');
        const keys = await reqPromise(tx.objectStore('groups').getAllKeys(range));
        for (const key of keys) {
          if (key.startsWith(prefix) && key.endsWith(suffix)) {
            present.add(parseInt(key.substring(prefix.length), 10));
          }
        }
      } catch (err) {
        /* An unreadable index reads as empty; the producer refills. */
      }
      return present;
    },

    /*
     * Every stored group of one table, in ONE request: a Map id -> bytes.
     *
     * What a warm prefetch wants. A wave of 512 gets in one transaction is
     * 512 answers marshalled one at a time; getAll over the table's key
     * range is one answer, and a boot that fills sprites, interfaces and
     * scripts reads three of them. Queued rows are included.
     */
    async groupGetAll(cacheKey, table, flags) {
      lastReadAt = nowMs();
      const found = new Map();
      const prefix = `${cacheKey}|${table}|`;
      const suffix = `|${flags | 0}`;
      const handle = await db();
      if (handle) {
        try {
          const tx = handle.transaction(['groups'], 'readonly');
          const range = IDBKeyRange.bound(prefix, prefix + '\uffff');
          const rows = await reqPromise(tx.objectStore('groups').getAll(range));
          for (const row of rows) {
            if (row.k.startsWith(prefix) && row.k.endsWith(suffix)) { found.set(row.a, asBytes(row.d)); }
          }
        } catch (err) {
          /* Unreadable reads as empty; the producer refills. */
        }
      }
      for (const [key, row] of groupQueue) {
        if (key.startsWith(prefix) && key.endsWith(suffix)) { found.set(row.a, asBytes(row.d)); }
      }
      return found;
    },

    /* Queued for the next batched transaction; resolves at once. See
     * flushGroups. */
    async groupPut(cacheKey, table, archive, flags, bytes) {
      groupQueue.set(this.groupKey(cacheKey, table, archive, flags), {
        k: this.groupKey(cacheKey, table, archive, flags),
        c: cacheKey, t: table, a: archive, f: flags | 0, d: asBuffer(bytes),
        s: ++groupPutSerial,
      });
      scheduleGroupFlush();
    },

    /**
     * The group writes as another connection to the database sees them (the
     * world rebuild's worker reads the store through its own): `queued` is
     * the serial of the last row queued, `committed` the serial through which
     * every row has committed (or failed to: a refused write is not retried).
     * A reader that needs what was queued by now waits for committed >= the
     * queued it read. A row queued again under its key takes the new serial.
     */
    writeSerials() {
      let oldest = groupPutSerial + 1;
      for (const row of groupQueue.values()) { if (row.s < oldest) { oldest = row.s; } }
      for (const row of groupCommitting) { if (row.s < oldest) { oldest = row.s; } }
      return { queued: groupPutSerial, committed: oldest - 1 };
    },

    /** Commit every queued group write now. */
    async flush() {
      await flushGroups();
    },

    /** How the batched writer has been doing: for the status line and the
     *  probe. */
    writeStats() {
      return { queued: groupQueue.size, written: groupsWritten, flushes: groupFlushes, errors: writeErrors };
    },

    /** The same, as numbers read without a call that allocates (the
     *  page's long_frame reads them every frame). */
    frameCounters,
    queuedGroups() { return groupQueue.size; },

    /*
     * Which paths the files store holds, as a Set: one key scan, for the
     * same reason groupIdsPresent exists. The store is a few hundred rows
     * of plugin scripts, assets and settings, and a cold boot asks for
     * most of them right after the fill -- each ask a transaction queued
     * behind the fill's commits.
     */
    async fileKeysPresent() {
      lastReadAt = nowMs();
      const present = new Set();
      const handle = await db();
      if (!handle) { return present; }
      try {
        const tx = handle.transaction(['files'], 'readonly');
        const keys = await reqPromise(tx.objectStore('files').getAllKeys());
        for (const key of keys) { present.add(key); }
      } catch (err) {
        /* Unreadable reads as empty; every path is then asked for. */
      }
      return present;
    },

    /** Every files-store key at or below `prefix` (a client-file directory
     *  with its trailing '/'), keys only: a listing of a folder of pictures
     *  must not read the pictures. Sorted, as IndexedDB keys come. */
    async fileKeysUnder(prefix) {
      const handle = await db();
      if (!handle) { return []; }
      try {
        const tx = handle.transaction(['files'], 'readonly');
        return await reqPromise(tx.objectStore('files')
          .getAllKeys(IDBKeyRange.bound(prefix, prefix + '\uffff')));
      } catch (err) {
        return [];
      }
    },

    async fileGet(path) {
      const row = await get('files', path);
      return row ? asBytes(row.d) : null;
    },

    /** The stored copy WITH its validator, for a read that revalidates. */
    async fileEntry(path) {
      const row = await get('files', path);
      return row ? { bytes: asBytes(row.d), etag: row.e || null } : null;
    },

    async filePut(path, bytes, etag) {
      const at = Date.now();
      /* What came from a server can be asked for again. */
      if (!etag) { owe(path, bytes, at); }
      if (await put('files', { k: path, d: asBuffer(bytes), e: etag || null })) { owedPaid(path, at); }
    },

    /*
     * Boot configuration -- the manifest and the RevConfig INIs it names.
     *
     * Kept apart from `files` because they are the only records with a
     * VALIDATOR that matters: they are edited by hand between runs, so a stored
     * copy can never simply be trusted, and a conditional request settles it in
     * a header instead of a body. A copy also has to survive a server that is
     * down, which is why it is stored at all rather than fetched every time.
     *
     * `build` is the client build that kept the copy: unconfirmed, it is that
     * build's alone (torirs_host.js boot.ask). One copy a path, the last kept.
     */
    async bootGet(path) {
      const row = await get('boot', path);
      return row ? { bytes: asBytes(row.d), etag: row.e || null, build: row.b || '' } : null;
    },

    async bootPut(path, bytes, etag, build) {
      await put('boot', { k: path, d: asBuffer(bytes), e: etag || null, b: build || '' });
    },

    /** The derived-record database's name (see openDerivedDb). */
    derivedDatabaseName,

    derivedKey: (cacheKey, name) => `${cacheKey}|${name}`,

    /** A derived record of `cacheKey`, or null: absent, unreadable, or no
     *  database (private browsing). Never an error -- the record is an
     *  optimisation and its consumer runs without it. */
    async derivedGet(cacheKey, name) {
      const handle = await derivedDb();
      if (!handle) { return null; }
      try {
        const tx = handle.transaction(['derived'], 'readonly');
        const row = await reqPromise(tx.objectStore('derived').get(this.derivedKey(cacheKey, name)));
        return row ? asBytes(row.d) : null;
      } catch (err) {
        return null;
      }
    },

    /** Replace a derived record, one transaction, awaited to its commit.
     *  True when it committed; false otherwise (reported once a session). */
    async derivedPut(cacheKey, name, bytes) {
      const handle = await derivedDb();
      if (!handle) { return false; }
      try {
        const tx = handle.transaction(['derived'], 'readwrite');
        tx.objectStore('derived').put({
          k: this.derivedKey(cacheKey, name), c: cacheKey, n: name,
          d: asBuffer(bytes), t: Date.now(),
        });
        return await new Promise(resolve => {
          tx.oncomplete = () => resolve(true);
          tx.onabort = () => resolve(false);
          tx.onerror = () => {
            if (derivedWriteErrors++ === 0) {
              const why = tx.error ? tx.error.name : 'unknown';
              console.warn(`torirs cache: IndexedDB refused a derived write (${why})`);
            }
            resolve(false);
          };
        });
      } catch (err) {
        if (derivedWriteErrors++ === 0) {
          console.warn(`torirs cache: could not write a derived record — ${err.message}`);
        }
        return false;
      }
    },

    /** Drop every group for one generation. `?cache_reset=1` — the only way to
     *  make a cold boot reproducible once a warm one has been measured. The
     *  cache's derived records go with it (clearDerived): they were computed
     *  from the groups being dropped. */
    async clearCache(cacheKey) {
      await this.clearDerived(cacheKey);
      const handle = await db();
      if (!handle) { return 0; }
      return await new Promise(resolve => {
        let removed = 0;
        try {
          const tx = handle.transaction(['groups'], 'readwrite');
          const index = tx.objectStore('groups').index('by_cache');
          index.openCursor(IDBKeyRange.only(cacheKey)).onsuccess = ev => {
            const cursor = ev.target.result;
            if (!cursor) { return; }
            cursor.delete();
            removed++;
            cursor.continue();
          };
          tx.oncomplete = () => resolve(removed);
          tx.onerror = () => resolve(removed);
        } catch (err) {
          resolve(0);
        }
      });
    },

    /** Drop every derived record of one cache; returns how many. Other
     *  caches' records stay. */
    async clearDerived(cacheKey) {
      const handle = await derivedDb();
      if (!handle) { return 0; }
      return await new Promise(resolve => {
        let removed = 0;
        try {
          const tx = handle.transaction(['derived'], 'readwrite');
          const index = tx.objectStore('derived').index('by_cache');
          index.openCursor(IDBKeyRange.only(cacheKey)).onsuccess = ev => {
            const cursor = ev.target.result;
            if (!cursor) { return; }
            cursor.delete();
            removed++;
            cursor.continue();
          };
          tx.oncomplete = () => resolve(removed);
          tx.onerror = () => resolve(removed);
        } catch (err) {
          resolve(0);
        }
      });
    },
  };
})();
