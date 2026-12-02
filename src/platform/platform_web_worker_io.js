/*
 * THE WORKER THREAD'S IO HARNESS, BROWSER, the JavaScript half
 * (platform/platform_worker_io.h; the C half is platform_web_worker_io.c):
 * the Web Worker's IndexedDB side. It runs on the Web Worker's thread and
 * touches the persisted cache only, never the network. Its game-thread
 * counterpart is platform_web_io.js. A read-only IndexedDB connection of the
 * worker's own on the page's
 * "groups" store. An emscripten JS library linked into the worker module
 * only (torirs_worker_module.js); the page's module has its own
 * ToriPlatformWeb_WorkerIO_Read (platform/platform_worker_web.js).
 *
 * torirs_worker.js opens the connection (self.TORIRS_WORKER_STORE) and keeps
 * the turn loop (self.torirsWorkerKick). No network: a group the database
 * does not hold is "not stored", and the client fetches it on the game
 * thread.
 */
mergeInto(LibraryManager.library, {
  ToriPlatformWeb_WorkerIO_Read: function (program, id, table, archive, flags) {
    const store = self.TORIRS_WORKER_STORE;
    const land = (bytes) => {
      let ptr = 0;
      if (bytes && bytes.length) {
        ptr = _TaskWorker_BlockNew(bytes.length);
        HEAPU8.set(bytes, ptr);
      }
      _TaskWorker_ProgramStoreLanded(program, id >>> 0, ptr);
      if (typeof self.torirsWorkerKick === 'function') { self.torirsWorkerKick(); }
    };
    if (!store) {
      Promise.resolve().then(() => land(null));
      return;
    }
    store.get(table, archive, flags).then((bytes) => land(bytes || null), () => land(null));
  },
});
