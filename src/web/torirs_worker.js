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
 * It reads nothing itself. The persisted cache is read by the worker IO
 * harness linked into the module (platform/platform_web_worker_io.js), which
 * this script tells which database and cache generation to read (the page's
 * 'start' message names them); it has no network.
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

/* The next turn, after the event loop has had a go: a MessageChannel, not a
 * clamped setTimeout. */
const channel = new MessageChannel();
channel.port1.onmessage = () => turn();
function schedule() {
  if (scheduled || !ready) { return; }
  scheduled = true;
  channel.port2.postMessage(0);
}

function deliver() {
  while (pending.length) {
    const buf = pending.shift();
    const ptr = mod._TaskWorker_Threaded_WireNewUninit(buf.byteLength);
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
    mod._TaskWorker_Threaded_WireFree(wire);
    self.postMessage({ type: 'wire', buf: buf, heap: mod.HEAPU8.length, capPeak: mod._tw_cap_peak() }, [buf]);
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
  const base = self.location.href.replace(/[^/]*$/, '').replace(/\?.*$/, '');
  const version = m.stamp ? '?v=' + encodeURIComponent(m.stamp) : '';
  try {
    importScripts(m.moduleUrl || (base + 'torirs_worker_module.js' + version));
  } catch (err) {
    self.postMessage({ type: 'error', message: 'worker module did not load: ' + err });
    return;
  }
  /* global TorirsWorkerModule */
  /* The store it reads (the worker IO harness, platform_web_worker_io.js,
   * opens it) and how a landed read asks for the next turn. */
  TorirsWorkerModule({
    locateFile: (path) => base + path + version,
    torirsWorkerIO: { idb: m.idb, cacheKey: m.cacheKey },
    torirsWorkerIOLanded: schedule,
  }).then((instance) => {
    mod = instance;
    moduleMs = performance.now() - startedAt;
    /* The page compares this with its own build's: another build is no
     * worker. Reported before anything runs. */
    if (mod.torirsWorkerStamp !== m.stamp) {
      self.postMessage({ type: 'ready', stamp: mod.torirsWorkerStamp || '', heapBytes: 0, moduleMs: moduleMs });
      return;
    }
    mod._tw_start(m.capBytes >>> 0);
    ready = true;
    self.postMessage({ type: 'ready', stamp: mod.torirsWorkerStamp, heapBytes: mod.HEAPU8.length, moduleMs: moduleMs });
    schedule();
  }, (err) => {
    self.postMessage({ type: 'error', message: 'worker module did not start: ' + err });
  });
}

/* A fault inside the module (a trap) reaches the page as a bare message
 * ("function signature mismatch"); its stack, which names the wasm
 * functions (torirs_worker_module.js.symbols maps their indexes), goes with
 * it, so the page's console says where. */
self.addEventListener('error', (e) => {
  const stack = e && e.error && e.error.stack ? `\n${e.error.stack}` : '';
  self.postMessage({ type: 'error', message: `worker module fault: ${e && e.message}${stack}` });
});

self.onmessage = (e) => {
  const m = e.data;
  if (m.type === 'start') {
    start(m);
  } else if (m.type === 'wire') {
    pending.push(m.buf);
    schedule();
  } else if (m.type === 'store') {
    /* The page's cache generation changed: read the new key from here on,
     * and drop every memo of the old store. (The database is the page's
     * one; only its key -- the generation -- moves.) */
    if (mod && mod.torirsWorkerIO) {
      mod.torirsWorkerIO.cacheKey = m.cacheKey;
      if (ready) { mod._tw_store_replaced(); }
    }
  } else if (m.type === 'stats') {
    self.postMessage({ type: 'stats', heapBytes: mod ? mod.HEAPU8.length : 0, hosted: mod ? mod._tw_hosted() : 0,
                       moduleMs: moduleMs, capPeak: mod ? mod._tw_cap_peak() : 0, capLive: mod ? mod._tw_cap_live() : 0 });
  }
};
