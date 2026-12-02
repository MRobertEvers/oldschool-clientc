/*
 * The browser's worker seam (platform/platform_worker.h), on the page's side:
 * the Platform_Worker_* functions as a Web Worker. An emscripten JS library
 * (--js-library), like platform_web_io.js: these ARE the C symbols. It reads
 * no store: the serialized test placement's reads are the worker IO harness's
 * (platform/platform_web_worker_io.js, linked beside this), which calls
 * Module.torirsWorkerIOLanded -- set here -- when one lands.
 *
 * A worker is a Web Worker running torirs_worker.js, which loads the worker
 * module (torirs_worker_module.js / .wasm): its own WebAssembly instance and
 * memory, a few megabytes, holding only the worker program, the pairs'
 * worker halves and the cache format. Nothing is shared. A block posted is
 * copied out of this module's heap into an ArrayBuffer, the C block is freed,
 * and the buffer is TRANSFERRED (no copy across); a reply is copied into this
 * heap when the service takes it, inside its pump. C never sees an
 * ArrayBuffer.
 *
 * The page may refuse: no Worker, one core, a device the device check calls
 * low on memory (navigator.deviceMemory < 2, or the check's lowMemory pick),
 * or window.TORIRS_NO_WORKERS. Then the budget is 0 and every conversation
 * runs inline.
 */
mergeInto(LibraryManager.library, {
  $TORIRS_WORKER__postset: 'TORIRS_WORKER.init();',
  $TORIRS_WORKER: {
    workers: null,
    next: 1,

    init: function () {
      /* Built here, not in the literal: a --js-library object is serialized
       * (platform_web_io.js says why a Map in the literal arrives as {}). */
      this.workers = new Map();
      /* A serialized test placement's store read landed: run the pump, as a reply. */
      Module.torirsWorkerIOLanded = () => TORIRS_WORKER.landed();
    },

    /* May this page run a worker at all? */
    available: function () {
      const g = (typeof window !== 'undefined') ? window : self;
      if (typeof Worker !== 'function') { return 0; }
      if (g.TORIRS_NO_WORKERS) { return 0; }
      if ((navigator.hardwareConcurrency || 1) < 2) { return 0; }
      if (typeof navigator.deviceMemory === 'number' && navigator.deviceMemory < 2) { return 0; }
      if (g.torirsDeviceChoice && g.torirsDeviceChoice.lowMemory) { return 0; }
      return 1;
    },

    /* Where the worker reads: the page's database and the cache generation
     * its groups are keyed by (torirs_idb.js groupKey). */
    store: function () {
      if (Module.torirsWorkerStore) { return Module.torirsWorkerStore; }
      const host = Module.torirsHostIO;
      if (host && typeof host.storeIdentity === 'function') { return host.storeIdentity(); }
      return { idb: '', cacheKey: '' };
    },

    /* This module's build of the worker pair (a --pre-js, makefile
     * WEB_WORKER_STAMP): the worker must say the same or it is refused. */
    stamp: function () { return Module.torirsWorkerStamp || ''; },

    url: function () {
      const base = Module.torirsWorkerUrl || 'torirs_worker.js';
      return base + (base.indexOf('?') < 0 ? '?' : '&') + 'v=' + encodeURIComponent(this.stamp());
    },

    /* A reply arrived: queued for the service, and the page's pump asked to
     * run, as a landed read does (torirs_web_io_pump steps App_PumpAsync,
     * where the service takes it). */
    landed: function () {
      if (typeof _torirs_web_io_pump === 'function') { _torirs_web_io_pump(); }
      if (typeof Module.torirsWorkerLanded === 'function') { Module.torirsWorkerLanded(); }
    },
  },

  Platform_Worker_Budget__deps: ['$TORIRS_WORKER'],
  Platform_Worker_Budget: function (out) {
    /* struct Platform_WorkerBudget on wasm32: int workers; size_t heap_bytes.
     * The room a worker module's heap may grow to: a quarter of the device's
     * memory, as natively, at most 128 MB (PLATFORM_WORKER_HEAP_MAX: the module
     * is linked with that maximum, so it can never hold more). Where the
     * browser does not say (Safari, Firefox), the most. TORIRS_WORKER_HEAP_MB
     * forces a smaller one (admission refuses more). */
    const g = (typeof window !== 'undefined') ? window : self;
    const gb = (typeof navigator.deviceMemory === 'number') ? navigator.deviceMemory : 1;
    let mb = Math.floor(gb * 1024 / 4);
    if (g.TORIRS_WORKER_HEAP_MB) { mb = g.TORIRS_WORKER_HEAP_MB | 0; }
    mb = Math.max(32, Math.min(128, mb));
    HEAP32[out >> 2] = TORIRS_WORKER.available();
    HEAPU32[(out + 4) >> 2] = mb * 1024 * 1024;
  },

  Platform_Worker_Start__deps: ['$TORIRS_WORKER'],
  Platform_Worker_Start: function (heapBytes) {
    const handle = TORIRS_WORKER.next++;
    const rec = { worker: null, state: 0, inbox: [], posted: 0, received: 0, startedAt: performance.now(),
                  readyMs: -1, heapBytes: 0, heapPeak: 0, capPeak: 0 };
    let worker;
    try {
      worker = new Worker(TORIRS_WORKER.url());
    } catch (err) {
      return 0;
    }
    rec.worker = worker;
    worker.onmessage = (e) => {
      const m = e.data;
      if (m.type === 'wire') {
        rec.received++;
        /* The worker's memory as it answered: its module's size and the
         * most its program held (ToriMem_WorkerCap). */
        if (m.heap > rec.heapPeak) { rec.heapPeak = m.heap; }
        if (m.capPeak > rec.capPeak) { rec.capPeak = m.capPeak; }
        rec.inbox.push(m.buf);
        TORIRS_WORKER.landed();
      } else if (m.type === 'ready') {
        if (m.stamp !== TORIRS_WORKER.stamp()) {
          /* A worker module from another build: not this page's pair. */
          rec.state = 2;
          console.warn(`torirs worker: module ${m.stamp} is not this page's ${TORIRS_WORKER.stamp()}; no worker`);
          worker.terminate();
          TORIRS_WORKER.landed();
          return;
        }
        rec.state = 1;
        rec.readyMs = performance.now() - rec.startedAt;
        rec.heapBytes = m.heapBytes;
        rec.moduleMs = m.moduleMs;
      } else if (m.type === 'stats') {
        rec.heapBytes = m.heapBytes;
        if (rec.onStats) { rec.onStats(m); rec.onStats = null; }
      } else if (m.type === 'error') {
        rec.state = 2;
        console.warn('torirs worker: ' + m.message);
        TORIRS_WORKER.landed();
      }
    };
    worker.onerror = (e) => {
      /* Failed to load, threw, or ran out of memory: its clients go inline. */
      rec.state = 2;
      console.warn('torirs worker lost: ' + (e && e.message ? e.message : 'error'));
      TORIRS_WORKER.landed();
    };
    const store = TORIRS_WORKER.store();
    /* Posted before it has loaded: the browser holds messages for a worker
     * until its script runs, and the script holds them until its module is
     * ready. */
    /* TORIRS_WORKER_CAP_MB: a forced smaller cap on what the program may hold
     * (it is lost at it), below the module's own 128 MB. */
    const g = (typeof window !== 'undefined') ? window : self;
    const capBytes = g.TORIRS_WORKER_CAP_MB ? (g.TORIRS_WORKER_CAP_MB | 0) * 1024 * 1024 : 0;
    rec.cacheKey = store.cacheKey;
    worker.postMessage({ type: 'start', heapBytes: heapBytes >>> 0, capBytes: capBytes, idb: store.idb, cacheKey: store.cacheKey,
                         moduleUrl: Module.torirsWorkerModuleUrl || '', stamp: TORIRS_WORKER.stamp() });
    TORIRS_WORKER.workers.set(handle, rec);
    /* The newest worker's record, for a test page or a stats panel to read
     * (its load time, its heap). */
    Module.torirsWorkerLast = rec;
    return handle;
  },

  Platform_Worker_Post__deps: ['$TORIRS_WORKER'],
  Platform_Worker_Post: function (handle, wire, size) {
    const rec = TORIRS_WORKER.workers.get(handle);
    /* The copy out of this heap; the C block is this side's to free. */
    const buf = HEAPU8.slice(wire, wire + size).buffer;
    _TaskWorker_Threaded_WireFree(wire);
    if (!rec || rec.state === 2) { return; }
    /* A new cache generation on the page (its key changed): the worker reads
     * the new one from this message on, and drops what it decoded of the
     * old (TaskWorker_ProgramStoreReplaced). */
    const store = TORIRS_WORKER.store();
    if (store.cacheKey !== rec.cacheKey) {
      rec.cacheKey = store.cacheKey;
      rec.worker.postMessage({ type: 'store', idb: store.idb, cacheKey: store.cacheKey });
    }
    rec.posted++;
    rec.worker.postMessage({ type: 'wire', buf: buf }, [buf]);
  },

  Platform_Worker_Take__deps: ['$TORIRS_WORKER'],
  Platform_Worker_Take: function (handle) {
    const rec = TORIRS_WORKER.workers.get(handle);
    if (!rec || rec.inbox.length === 0) { return 0; }
    const buf = rec.inbox.shift();
    /* The copy into this heap. HEAPU8 is read after the allocation: a heap
     * that grew replaced the view. */
    const ptr = _TaskWorker_Threaded_WireNewUninit(buf.byteLength);
    HEAPU8.set(new Uint8Array(buf), ptr);
    return ptr;
  },

  Platform_Worker_State__deps: ['$TORIRS_WORKER'],
  Platform_Worker_State: function (handle) {
    const rec = TORIRS_WORKER.workers.get(handle);
    return rec ? rec.state : 2;
  },

  Platform_Worker_Stop__deps: ['$TORIRS_WORKER'],
  Platform_Worker_Stop: function (handle) {
    if (!handle) { return; }
    const rec = TORIRS_WORKER.workers.get(handle);
    if (!rec) { return; }
    /* terminate() gives its whole heap back to the browser. */
    rec.worker.terminate();
    TORIRS_WORKER.workers.delete(handle);
  },

  Platform_Worker_Kill__deps: ['$TORIRS_WORKER'],
  Platform_Worker_Kill: function (handle) {
    const rec = TORIRS_WORKER.workers.get(handle);
    if (!rec) { return; }
    rec.worker.terminate();
    rec.state = 2;
    rec.inbox = [];
  },
});
