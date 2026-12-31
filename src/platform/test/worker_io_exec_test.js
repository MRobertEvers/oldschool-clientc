/*
 * worker_io_exec_test.c as wasm under node (--post-js): the page reader the
 * browser harness's pool calls (Module.torirsStoreRead: a promise of the raw
 * container, from the test's C half over NODERAWFS, or null where the variant's
 * store lacks it), and the loop that steps the worker side's queue, awaiting
 * the event loop between passes so the pool flushes and lands.
 */
Module['torirsStoreRead'] = function (table, archive, flags) {
  return new Promise((resolve) => setTimeout(() => {
    const sizePtr = _malloc(4);
    const ptr = _wtest_store_get(table, archive, sizePtr);
    const size = HEAP32[sizePtr >> 2];
    _free(sizePtr);
    if (!ptr) { resolve(null); return; }
    const bytes = HEAPU8.slice(ptr, ptr + size);
    _wtest_store_free(ptr);
    resolve(bytes);
  }, 0));
};

Module['onRuntimeInitialized'] = async function () {
  const tick = () => new Promise((resolve) => setTimeout(resolve, 0));
  if (callMain(process.argv.slice(2)) !== 0) { process.exit(2); }
  /* 0..2 the plain variants (osrs242), 3..5 the encrypted square (osrs231). */
  for (let v = 0; v < 6; v++) {
    _wtest_begin(v);
    let r;
    let passes = 0;
    while ((r = _wtest_step()) > 0) {
      passes++;
      if (_wtest_in_flight() > 0) { await tick(); }
      if (passes > 100000) { break; }
    }
    _wtest_end(v, r < 0 ? 1 : 0);
  }
  process.exit(_wtest_finish());
};
