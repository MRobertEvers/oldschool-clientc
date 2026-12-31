/* The bodies of browser_reads.h. Each hands plain values to the page's reads (reads.js) and copies
 * what lies in the heap at once: the heap may grow, and move, before the answer is here. */
addToLibrary({
  BrowserReads_OpenCache: (folder, url, revision) =>
    Module.reads.openCache(UTF8ToString(folder), UTF8ToString(url), revision),

  BrowserReads_OpenOldCache: (name, url) => Module.reads.openOldCache(UTF8ToString(name), UTF8ToString(url)),

  BrowserReads_StartGroups: (number, table, groups, crcs, count, how) => {
    const from = (at) => HEAPU32.slice(at >> 2, (at >> 2) + count);
    Module.reads.startGroups(number, table, from(groups), from(crcs), how);
  },

  BrowserReads_StartFile: (number, kind, path) =>
    Module.reads.startFile(number, kind, UTF8ToString(path)),

  BrowserReads_StartWrite: (number, kind, path, bytes, size) =>
    Module.reads.startWrite(number, kind, UTF8ToString(path), HEAPU8.slice(bytes, bytes + size)),

  BrowserReads_SaveScreenshot: (path, bytes, size) =>
    Module.reads.saveScreenshot(UTF8ToString(path), HEAPU8.slice(bytes, bytes + size)),

  BrowserReads_StartScreenshotsRequest: (number, verb, body, size) =>
    Module.reads.startScreenshotsRequest(number, UTF8ToString(verb), UTF8ToString(body, size)),

  BrowserReads_StartPost: (number, url, form) =>
    Module.reads.startPost(number, UTF8ToString(url), UTF8ToString(form)),

  BrowserReads_NextAnswer: (size, value) => {
    const answer = Module.reads.answers[0];
    if (!answer) return 0;
    HEAP32[size >> 2] = answer.bytes ? answer.bytes.length : answer.ok ? 0 : -1;
    HEAP32[value >> 2] = answer.value || 0;
    return answer.number;
  },

  BrowserReads_TakeBytes: (to) => {
    const answer = Module.reads.answers.shift();
    if (to && answer.bytes) HEAPU8.set(answer.bytes, to);
  },

  /* v3's (platform/platform_web_io.h): how far the store is with its writes, for the background
   * thread, which reads it by itself. */
  PlatformWeb_StoreWriteSerial: (committed) => {
    const serials = window.ToriRS_IDB.writeSerials();
    HEAPU32[committed >> 2] = serials.committed;
    return serials.queued;
  },
  PlatformWeb_StoreFlush: () => {
    window.ToriRS_IDB.flush();
  },
});
