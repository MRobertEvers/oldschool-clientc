/*
 * The worker module's store (taskworker/taskworker_store.h), in a Web
 * Worker: a read-only IndexedDB connection of the worker's own on the page's
 * "groups" store. An emscripten JS library linked into the worker module
 * only (torirs_worker_module.js); the page's module has its own
 * taskworker_web_store_begin (platform/platform_worker_web.js).
 *
 * torirs_worker.js opens the connection (self.TORIRS_WORKER_STORE) and keeps
 * the turn loop (self.torirsWorkerKick). No network: a group the database
 * does not hold is "not stored", and the client fetches it on the game
 * thread.
 */
mergeInto(LibraryManager.library, {
  taskworker_web_store_begin: function (program, id, table, archive, flags) {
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
