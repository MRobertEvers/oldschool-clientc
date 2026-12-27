/*
 * The browser's platform IO executor.
 *
 * ARCHITECTURE: [game -> IO Queue] :> [platform IO executor]. The game puts
 * items on the queue and the platform's executor executes them. On the desktop
 * that executor is platform_x_io.c, which has a filesystem and sockets. In a
 * browser it is THIS FILE -- there is no C shim in between, and there must not
 * be one: a C file that forwarded each call into JavaScript would be a second
 * executor in the seam, and the queue would be read twice, in two languages,
 * with two chances to disagree about what an item says.
 *
 * So this is an emscripten JS library (--js-library): the functions below ARE
 * the definitions of the PlatformWeb_IO_* symbols the client calls. C declares
 * them, the linker resolves them here, and nothing about the call site changes.
 *
 * ## Reading the queue
 *
 * The queue is a plain C struct in the wasm heap, so this reads it there. The
 * offsets are not written down here -- they are asked of the queue itself at
 * startup (ToriRS_IO_DescribeAbi, src/asyncio_abi.c), because a hand-copied
 * offset desyncs silently the first time somebody adds a field, and a silently
 * misread queue dispatches an item on a `kind` decoded out of the middle of a
 * path.
 *
 * ## Plain async/await, and what "pending" means
 *
 * A browser cannot read anything synchronously without freezing the tab, so
 * every real answer arrives after an await. This file therefore writes an
 * ORDINARY async function -- `execute` below awaits its host call the way any
 * other JavaScript would, with no callback bookkeeping and no hand-rolled
 * continuation table. There was a version of this that registered `.then()`
 * handlers against a table of parked entries; it did by hand exactly what the
 * language does for free, and it is not what the queue asks for either.
 *
 * What the queue asks for is only this: while an item has not been answered,
 * say so. Process kicks off the async loop and returns immediately, having
 * marked each item it could not answer on the spot as pending (the item's
 * own `pending` word, which is what stops the task runner resuming a task
 * against an empty item), and the loop fills each item in and clears the
 * mark as its await resolves. The C side needs no ASYNCIFY --
 * a forbidden flag on this lane (platform_check.mk) -- because nothing in C is
 * ever suspended: C hands the work over and asks later whether it is done.
 */

mergeInto(LibraryManager.library, {
  // ---------------------------------------------------------------- state

  $TORIRS_WEB_IO__postset: 'TORIRS_WEB_IO.init();',
  $TORIRS_WEB_IO: {
    /* Filled from ToriRS_IO_DescribeAbi on first use. Never literals: see the
     * file comment. */
    abi: null,

    /* handle id -> executor instance. The client holds an opaque
     * `struct PlatformWeb_IO*` it never dereferences -- the type is declared
     * and never defined, precisely because the state is here -- so a small
     * integer is a legal handle and saves pretending to be a struct this file
     * does not have. Ids start at 1 so a handle is never a false-y pointer on
     * the C side. */
    instances: null,
    nextHandle: 1,

    /*
     * How many items are still in flight, per queue pointer.
     *
     * A COUNT, for the frame loop's pacing (PlatformWeb_PendingTotal) and the
     * idle-wire telemetry; the runner never asks it. What the runner reads is
     * each item's own `pending` word, written by run() below: 1 from the
     * moment Process could not answer the item on the spot until its answer
     * is in the item, then 0. The async loop already knows which item it is
     * filling -- that is what a local variable in an async function is.
     */
    inflight: null,

    addInflight: function (io, delta) {
      const now = (this.inflight.get(io) || 0) + delta;
      if (now > 0) { this.inflight.set(io, now); }
      else { this.inflight.delete(io); }
    },

    /* The platform seam's one word: is this item still on the wire? */
    setPending: function (item, busy) {
      HEAP32[(item + this.layout().pendingOff) >> 2] = busy ? 1 : 0;
    },

    init: function () {
      /* The two Maps are built HERE rather than in the object literal above,
       * and that is not a style choice. emscripten emits a --js-library `$name`
       * object by SERIALIZING it -- the generated module carries the literal's
       * data as JSON, so a `new Map()` written up there arrives as `{}`, a
       * plain object whose `.set` is not a function. The symptom is main()
       * refusing to start with "S.instances.set is not a function", which names
       * neither this file nor the reason.
       *
       * __postset runs this at module init, before any executor exists, which
       * is the earliest point at which a real object can be made.
       *
       * The ABI is still fetched lazily: a postset runs before main() has
       * necessarily set anything up. */
      this.instances = new Map();
      this.inflight = new Map();
      /* Reads whose group the worker thread is decompressing, by token. */
      this.workerWaits = new Map();
      this.telemetry = {
        batches: 0, items: 0, sync: 0, landed: 0, prefetched: 0,
        pumps: 0, pumpMs: 0, pumpSteps: 0,
        /* Milliseconds the wire spent with nothing in flight between one
         * answer landing and the next batch going out. The stall this whole
         * design measures: work the client could have had on the wire and
         * did not. */
        idleMs: 0, idleGaps: 0, maxIdleMs: 0,
        /* Derived records (DERIVED_READ / _WRITE, the CS2 jit pack): what
         * the host calls cost, measured around them. The browser half of
         * the jit cache's IO cost (docs/archive/2026-11/CS2_JIT.md section 5). */
        derived: {
          reads: 0, readMs: 0, readBytes: 0, readMisses: 0,
          writes: 0, writeMs: 0, writeBytes: 0, writeFailures: 0,
        },
      };
      /* The frame budget (platform/platform_io_budget.h): the open window,
       * the scope, the held list, and what the window decoded. */
      this.budget = {
        us: 0, spentUs: 0, scope: 0, window: 0, held: [],
        stats: {
          windows: 0, heldTotal: 0, expedited: 0, flushed: 0, waitUsMax: 0, waitWindowsMax: 0,
          calls: 0, items: 0, us: 0, callUsMax: 0, callItemsMax: 0, plainItems: 0, plainUs: 0, walkUs: 0,
        },
      };
      this.lastLandedAt = 0;
      this.pumpScheduled = false;
      /*
       * How a landed answer reaches the runner between frames.
       *
       * A MessageChannel message is a macrotask with no clamp: it runs after
       * every promise continuation of the turn that delivered the bytes and
       * before the browser's next timer, so the C side is stepped within a
       * fraction of a millisecond of the answer instead of at the next
       * animation frame -- or the 4 ms a nested setTimeout(0) degrades to,
       * which is what the boot's settimeout pacing actually pays per turn.
       * One message is outstanding at a time; a burst of answers costs one
       * pump. Absent (a worker, a test), the frame loop still drains as it
       * always did.
       */
      this.pumpChannel = typeof MessageChannel === 'function' ? new MessageChannel() : null;
      if (this.pumpChannel) {
        this.pumpChannel.port1.onmessage = () => this.pumpNow();
      }
      globalThis.__torirs_io_telemetry = this.telemetry;
    },

    /* A new budget window (PlatformWeb_IO_BudgetWindow): the last one's
     * counts are dropped. */
    budgetWindow: function (budgetUs) {
      const b = this.budget;
      b.us = budgetUs;
      b.spentUs = 0;
      b.window++;
      b.stats.windows++;
      b.stats.calls = 0;
      b.stats.items = 0;
      b.stats.us = 0;
      b.stats.callUsMax = 0;
      b.stats.callItemsMax = 0;
      b.stats.plainItems = 0;
      b.stats.plainUs = 0;
      b.stats.walkUs = 0;
    },

    /* One decode on the game thread, `us` long: counted into the window. */
    budgetNote: function (us) {
      const s = this.budget.stats;
      this.budget.spentUs += us;
      s.calls++;
      s.items++;
      s.us += us;
      if (us > s.callUsMax) { s.callUsMax = us; }
      if (s.callItemsMax < 1) { s.callItemsMax = 1; }
      if (this.budget.scope === 0) { s.plainItems++; s.plainUs += us; }
    },

    /* Answer a held item now (the main queue's drain). This executor holds
     * nothing (platform_web_io.h says why), so there is none to answer. */
    budgetExpedite: function (item) {
      return false;
    },

    /* A batch of reads has been answered: step the runner now. */
    landed: function () {
      this.telemetry.landed++;
      if (this.pumpScheduled || !this.pumpChannel) { return; }
      this.pumpScheduled = true;
      this.pumpChannel.port2.postMessage(0);
    },

    pumpNow: function () {
      this.pumpScheduled = false;
      /* The C side owns the decision of whether it may be stepped (main.c,
       * web_pump_armed); this only asks. Not exported in a build that does
       * not link main.c's hook (a bare library test), which is a no-op. */
      if (typeof _torirs_web_io_pump !== 'function') { return; }
      const t0 = performance.now();
      const stepped = _torirs_web_io_pump();
      this.telemetry.pumps++;
      this.telemetry.pumpSteps += stepped ? 1 : 0;
      this.telemetry.pumpMs += performance.now() - t0;
    },

    /* Nothing is in flight any more: remember when, so the next batch can
     * say how long the wire sat idle. */
    noteWireIdle: function () {
      let total = 0;
      this.inflight.forEach(n => { total += n; });
      if (total === 0) { this.lastLandedAt = performance.now(); }
    },

    /*
     * Ask the queue for its own layout, once.
     *
     * Refuses loudly on a mismatch rather than reading with what it has: every
     * value below is an offset into somebody else's memory, and being wrong
     * about one does not produce an error, it produces a wrong archive.
     */
    layout: function () {
      if (this.abi) { return this.abi; }

      const count = _ToriRS_IO_DescribeAbiCount();
      const EXPECTED_MAGIC = 0x494f4137; /* "IOA7", see asyncio_abi.c */
      const EXPECTED_COUNT = 29;

      if (count !== EXPECTED_COUNT) {
        throw new Error(
          `torirs: IO queue ABI has ${count} fields, this executor knows ` +
          `${EXPECTED_COUNT}. asyncio_abi.c and platform_web_io.js are out of step.`);
      }

      const ptr = _malloc(count * 4);
      if (!ptr) { throw new Error('torirs: out of memory reading the IO queue ABI'); }
      try {
        _ToriRS_IO_DescribeAbi(ptr);
        const v = new Int32Array(HEAP32.buffer, ptr, count).slice();
        if (v[0] !== EXPECTED_MAGIC) {
          throw new Error(
            `torirs: IO queue ABI magic ${v[0].toString(16)} != ` +
            `${EXPECTED_MAGIC.toString(16)}; the field order changed.`);
        }
        this.abi = {
          ioSize: v[1], activeOff: v[2], activeCountOff: v[3],
          itemSize: v[4], kindOff: v[5], errorOff: v[6], dataOff: v[7],
          dataSizeOff: v[8], pendingOff: v[9], uOff: v[10],
          cacheEpochOff: v[11], cacheTableOff: v[12], cacheArchiveOff: v[13],
          cacheFlagsOff: v[14],
          configPathOff: v[15], scriptPathOff: v[16],
          refTableOff: v[17], filePathOff: v[18],
          maxPath: v[19],
          derivedNameOff: v[20], derivedNameMax: v[21],
          cacheCountOff: v[22],
          cacheKeepOff: v[23],
          cacheKeyedOff: v[24], cacheKeyOff: v[25],
          mapKeyXOff: v[26], mapKeyZOff: v[27], mapKeyKeyOff: v[28],
        };
      } finally {
        _free(ptr);
      }
      return this.abi;
    },

    // ------------------------------------------------------- queue access

    /* The batch: `active_count` item POINTERS at `active`. Each item lives in
     * the task that queued it and never moves, so a pointer read here is good
     * across every await below -- only the HEAP views need re-taking, and
     * those are globals emscripten refreshes on growth. */
    batchItem: function (io, index) {
      const a = this.layout();
      return HEAP32[(HEAP32[(io + a.activeOff) >> 2] >> 2) + index];
    },

    /* The `kind` field is an enum, which is an int in this ABI. */
    itemKind: function (item) {
      return HEAP32[(item + this.layout().kindOff) >> 2];
    },

    /* A NUL-terminated path out of one of the union members. Bounded by the
     * queue's own TORIRS_IOITEM_MAX_PATH so a slot that somehow holds no
     * terminator cannot walk off into the rest of the heap. */
    itemPath: function (item, memberOff) {
      const a = this.layout();
      const at = item + a.uOff + memberOff;
      let end = at;
      const limit = at + a.maxPath;
      while (end < limit && HEAPU8[end] !== 0) { end++; }
      return UTF8ArrayToString(HEAPU8, at, end - at);
    },

    /* A derived record's name (IOItem_Derived), bounded by its own array. */
    itemDerivedName: function (item) {
      const a = this.layout();
      const at = item + a.uOff + a.derivedNameOff;
      let end = at;
      const limit = at + a.derivedNameMax;
      while (end < limit && HEAPU8[end] !== 0) { end++; }
      return UTF8ArrayToString(HEAPU8, at, end - at);
    },

    /* The executor's own check of a derived name (asyncio.h
     * ToriRS_IO_DerivedNameValid): it becomes part of a database key. */
    derivedNameValid: function (name) {
      return typeof name === 'string' && /^[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}$/.test(name);
    },

    itemCache: function (item) {
      const a = this.layout();
      const u = item + a.uOff;
      return {
        epoch: HEAP32[(u + a.cacheEpochOff) >> 2],
        table: HEAP32[(u + a.cacheTableOff) >> 2],
        archive: HEAP32[(u + a.cacheArchiveOff) >> 2],
        flags: HEAP32[(u + a.cacheFlagsOff) >> 2],
      };
    },

    /*
     * Answer an item.
     *
     * `result` is one of three things, matching what the queue's kinds
     * actually carry:
     *
     *   null            the read failed -- error_code -1 and an empty payload,
     *                   the same answer the desktop gives for an absent file
     *   a Uint8Array    bytes, copied into a fresh ToriRS_IO_AllocPayload
     *                   block (the client's NET group) the C side then owns
     *   {ptr, size}     something already IN wasm memory that C allocated -- a
     *                   decoded archive or reference table. Stored as-is: it is
     *                   a pointer to a struct, not a buffer to copy, and its
     *                   `size` is the struct's size because that is what the
     *                   platform has always written there.
     *
     * Either way the client owns what it receives and frees it as it always
     * has; nothing here is freed by the executor once it is placed.
     */
    answer: function (item, result) {
      const a = this.layout();
      if (!result) {
        HEAP32[(item + a.dataOff) >> 2] = 0;
        HEAP32[(item + a.dataSizeOff) >> 2] = 0;
        HEAP32[(item + a.errorOff) >> 2] = -1;
        return;
      }
      if (result.ptr !== undefined) {
        HEAP32[(item + a.dataOff) >> 2] = result.ptr;
        HEAP32[(item + a.dataSizeOff) >> 2] = result.size;
        HEAP32[(item + a.errorOff) >> 2] = 0;
        return;
      }
      if (result.written !== undefined) {
        /* A write that landed: error 0, and the lent bytes left where the
         * caller put them -- they are its own (a failed write is null). */
        HEAP32[(item + a.errorOff) >> 2] = 0;
        return;
      }
      if (result.prefetched !== undefined) {
        /* No payload: the groups are resident, and how many landed is the
         * whole answer. The id array the item lent stays the caller's. */
        HEAP32[(item + a.dataOff) >> 2] = 0;
        HEAP32[(item + a.dataSizeOff) >> 2] = result.prefetched;
        HEAP32[(item + a.errorOff) >> 2] = 0;
        return;
      }
      /* The payload is the client's NET block (ToriRS_IO_AllocPayload), not
       * a _malloc: ToriRS_IO_ClearItem frees it from that group. */
      const ptr = _ToriRS_IO_AllocPayload(result.length);
      if (!ptr) {
        /* Out of wasm memory is not a read failure and must not be reported as
         * one -- a caller told "no such file" would carry on with a plausible
         * empty result. */
        throw new Error(`torirs: out of memory answering a ${result.length} byte read`);
      }
      HEAPU8.set(result, ptr);
      HEAP32[(item + a.dataOff) >> 2] = ptr;
      HEAP32[(item + a.dataSizeOff) >> 2] = result.length;
      HEAP32[(item + a.errorOff) >> 2] = 0;
    },

    /*
     * A reference table's raw container, fetched once per table id.
     *
     * The BYTES are what is cached, never a decoded table. Every group in a
     * table needs its metadata, so re-fetching would be a download per model;
     * but a decoded table handed to the client becomes the client's to free
     * (the queue's consumer frees `data`), and a cache of pointers it had
     * already freed would be a use-after-free on the next request. Bytes have
     * no such problem: each decode below produces a fresh object with a single
     * owner.
     *
     * A table the cache does not ship is remembered as null rather than
     * retried, so a miss costs one fetch and not one per group.
     */
    refTableBytes: function (inst, table) {
      /* The PROMISE is what is memoised, not its result. This is async, and
       * a fan-out of hundreds of model reads calls it in one frame: with
       * the result cached, every one of them missed, fetched and decoded
       * its own copy of the 61,615-entry models table, and only the last
       * copy landed in the map -- 621 decodes, 1.06 GB of wasm heap that
       * nothing ever freed, on one login (memtrace, 2026-09-17). */
      let pending = inst.refTableBytes.get(table);
      if (!pending) {
        /* The decode is what lets the host hold a stored table's groups to
         * a re-fetched one (torirs_hostio.js readReferenceTable). */
        pending = inst.host.readReferenceTable(table, {
          decodeReference: bytes => this.referenceListing(table, bytes),
        }).then(bytes => bytes || null);
        inst.refTableBytes.set(table, pending);
      }
      return pending;
    },

    /* One decode of that container. Every call returns a NEW table, owned by
     * whoever asked. */
    refTableDecode: async function (inst, table) {
      const bytes = await this.refTableBytes(inst, table);
      if (!bytes) { return 0; }

      const scratch = _malloc(bytes.length);
      if (!scratch) { throw new Error('torirs: out of memory for a reference table'); }
      try {
        HEAPU8.set(bytes, scratch);
        return _ToriRS_WebApi_ReferenceTableFromContainer(scratch, bytes.length, table);
      } finally {
        _free(scratch);
      }
    },

    /*
     * The executor's OWN copy, for attaching metadata to groups.
     *
     * Kept apart from the one handed out above precisely because the lifetimes
     * differ: this one belongs to the executor for as long as the queue lives
     * and is never given to anybody, which is what makes caching it safe.
     */
    refTableForMetadata: function (inst, table) {
      /* Memoised as a promise for the reason refTableBytes is: concurrent
       * first readers of a table must share one decode. */
      let pending = inst.refTablesOwned.get(table);
      if (!pending) {
        pending = this.refTableDecode(inst, table).then(ptr => {
          /* A live reload dropped this memo while the decode was out
           * (invalidate): the table is the old one, and installing it
           * would hand the old metadata to every later group. Retired,
           * never freed -- the caller awaiting this promise still reads it. */
          if (inst.refTablesOwned.get(table) !== pending) {
            if (ptr) { inst.retiredRefTables.push(ptr); }
            return ptr || null;
          }
          inst.refTablesReady.set(table, ptr || null);
          return ptr || null;
        });
        inst.refTablesOwned.set(table, pending);
      }
      return pending;
    },

    // ---------------------------------------------------------- execution

    /*
     * A logical dat2 table as this cache's branch numbers it, or -1.
     *
     * The client's ids are roles and the cache's are idx numbers; they agree up
     * to 15 and part company after it (OldSchool keeps client defaults at 17
     * where the role's ordinal is 31). Everything below the queue — the wire,
     * the decode, the metadata table — wants the disk number, which is exactly
     * what the desktop executor resolves before it reads
     * (platform_x_io.c, dat2_resolve_table). Resolving here and once keeps the
     * two executors saying the same thing to the same cache.
     *
     * The table itself stays in rscache: a second copy in JavaScript is a
     * second thing to be wrong, and being wrong here does not fail — it reads
     * a real archive as the wrong type.
     */
    dat2DiskTable: function (inst, logical) {
      if (inst.cacheGame === null) {
        throw new Error('torirs: a dat2 read arrived before InitCacheId named the cache');
      }
      return _ToriRS_WebApi_Dat2TableDiskId(inst.cacheGame, logical);
    },

    /*
     * Everything the host needs to know about one item, read BEFORE any await.
     *
     * Read up front on purpose. Once this function awaits, the wasm heap may
     * have grown -- every HEAPU8/HEAP32 view taken before the await is
     * detached afterwards -- so reading the request out of the item late is
     * a read through a dead view. The item's ADDRESS is stable (it lives in
     * its task); only the views are re-taken after the await.
     *
     * FILE_WRITE's payload is copied here for a second reason as well: the
     * queue only LENDS those bytes for the duration of the request, and the
     * task may reuse the buffer the moment Process returns.
     */
    describe: function (inst, item) {
      const a = this.layout();
      const kind = this.itemKind(item);
      const K = inst.kinds;

      if (kind === K.CONFIG_FILE) {
        return { kind: kind, path: inst.join(inst.configDir, this.itemPath(item, a.configPathOff)) };
      }
      if (kind === K.SCRIPT) {
        const path = this.itemPath(item, a.scriptPathOff);
        /* An account-server request (game/task_accounts_io.h): the path names
         * the endpoint and `data` LENDS the form body, copied out here for the
         * reason FILE_WRITE's bytes are. The answer replaces the body. */
        if (path.startsWith('auth/')) {
          const ptr = HEAP32[(item + a.dataOff) >> 2];
          const size = HEAP32[(item + a.dataSizeOff) >> 2];
          return { kind: kind, auth: path.slice(5), bytes: HEAPU8.slice(ptr, ptr + size) };
        }
        /* The files service (plugin/task_plugin_io.h CreateTask_PluginFiles):
         * the player's own files, which here are records in the database. The
         * body is lent and copied out exactly as an auth request's is. */
        if (path.startsWith('files/')) {
          const ptr = HEAP32[(item + a.dataOff) >> 2];
          const size = HEAP32[(item + a.dataSizeOff) >> 2];
          return { kind: kind, files: path.slice(6), bytes: HEAPU8.slice(ptr, ptr + size) };
        }
        return { kind: kind, path: inst.join(inst.scriptDir, path) };
      }
      if (kind === K.FILE_READ) {
        return { kind: kind, path: this.itemPath(item, a.filePathOff) };
      }
      if (kind === K.FILE_WRITE) {
        const ptr = HEAP32[(item + a.dataOff) >> 2];
        const size = HEAP32[(item + a.dataSizeOff) >> 2];
        return {
          kind: kind,
          path: this.itemPath(item, a.filePathOff),
          bytes: HEAPU8.slice(ptr, ptr + size),
        };
      }
      if (kind === K.DERIVED_READ) {
        return { kind: kind, name: this.itemDerivedName(item) };
      }
      if (kind === K.DERIVED_WRITE) {
        /* Lent for the request, as FILE_WRITE's bytes are: copied out here,
         * before the first await, and the C buffer is the task's again the
         * moment Process returns. */
        const ptr = HEAP32[(item + a.dataOff) >> 2];
        const size = HEAP32[(item + a.dataSizeOff) >> 2];
        return {
          kind: kind,
          name: this.itemDerivedName(item),
          bytes: HEAPU8.slice(ptr, ptr + size),
        };
      }
      if (kind === K.CACHE) {
        const c = this.itemCache(item);
        /* dat1 numbers its own tables and has no roles to resolve; the flags
         * are what says which container space this read is in. */
        const table = this.isDat1(c.flags) ? c.table : this.dat2DiskTable(inst, c.table);
        /* A keyed read (a square's loc archive, asyncio.h IOItem_Cache::keyed)
         * carries the key its MAP_KEY read answered; copied out here, before
         * any await, like every other field. */
        const keyed = HEAP32[(item + a.uOff + a.cacheKeyedOff) >> 2] !== 0;
        const at = (item + a.uOff + a.cacheKeyOff) >> 2;
        const key = keyed ? [HEAP32[at], HEAP32[at + 1], HEAP32[at + 2], HEAP32[at + 3]] : null;
        return { kind: kind, table: table, archive: c.archive, flags: c.flags, epoch: c.epoch, key: key };
      }
      if (kind === K.MAP_KEY) {
        return {
          kind: kind,
          x: HEAP32[(item + a.uOff + a.mapKeyXOff) >> 2],
          z: HEAP32[(item + a.uOff + a.mapKeyZOff) >> 2],
        };
      }
      if (kind === K.CACHE_PREFETCH) {
        /* Addressed like a CACHE item with the count in archive_id and the
         * ids lent through data -- copied out of the heap here, before any
         * await, for the reason FILE_WRITE's bytes are. */
        const c = this.itemCache(item);
        const ptr = HEAP32[(item + a.dataOff) >> 2];
        const table = this.isDat1(c.flags) ? c.table : this.dat2DiskTable(inst, c.table);
        return {
          kind: kind, table: table, flags: c.flags, epoch: c.epoch,
          ids: Array.from(new Int32Array(HEAP32.buffer, ptr, c.archive)),
        };
      }
      if (kind === K.CACHE_GATHER) {
        /* A range of groups whose raw containers are handed to the client
         * (asyncio.h TORIRS_IOK_CACHE_GATHER). Nothing is lent. */
        const c = this.itemCache(item);
        const count = HEAP32[(item + a.uOff + a.cacheCountOff) >> 2];
        const keep = HEAP32[(item + a.uOff + a.cacheKeepOff) >> 2] !== 0;
        const table = this.isDat1(c.flags) ? -1 : this.dat2DiskTable(inst, c.table);
        return { kind: kind, table: table, flags: c.flags, epoch: c.epoch, first: c.archive, count: count, keep: keep };
      }
      if (kind === K.REFERENCE_TABLE) {
        /* dat2 only — dat1 has a versionlist, not reference tables. */
        return {
          kind: kind,
          table: this.dat2DiskTable(inst, HEAP32[(item + a.uOff + a.refTableOff) >> 2]),
        };
      }
      return { kind: kind };
    },

    /*
     * The decoded-archive LRU, per executor instance.
     *
     * Keyed by the group's address in its container space (flags, table,
     * archive); the value is the decoded archive's pointer and its payload
     * size. The LRU holds ONE reference to every archive it keeps, and a hit
     * hands the consumer another (ArchiveRetain), so the consumer's Free --
     * the queue's contract: whoever asked frees `data` -- is a release, and
     * an archive evicted while a consumer still holds it lives on until that
     * consumer is done. That is what makes a pointer cache safe here where
     * the reference-table note above rules one out: those are handed over
     * unretained. Every dat2 group goes through here, whatever its table: a
     * config group, an animation's frames, a sprite sheet, an interface pack
     * are all one container with entries inside. dat1 archives are a
     * different C type with no holder count and are not cached.
     *
     * Bounded by decoded bytes, not entries: one loc group decodes to a few
     * MB and one sprite to a few KB, and a count would either starve the
     * former or hoard the latter. Insertion order is the recency order --
     * a hit re-inserts -- so eviction is the Map's first key.
     *
     * The bound is the revision's (RevConfig `[memory] archive_lru_mb=`,
     * PlatformWeb_IO_SetArchiveBudget -> inst.decodedBudget): the decoded
     * archives are on the game thread's heap. osrs states 24 MB, not 64: 64
     * MB was filled by a long session (35 MB at a hostile session's peak,
     * still rising; logs/taskq/heap512). A miss here is answered by the
     * resident containers below in the same pass when they hold the group --
     * a decode, not a frame.
     */

    /*
     * Raw containers kept in memory, so that a group read a second time is
     * answered INSIDE Process rather than a frame later.
     *
     * Every answer the web executor gives is asynchronous, because IndexedDB
     * is: a read costs at least one turn of the event loop, and a task that
     * resolves one script or sprite per read pays a frame per item. After
     * login the interface hooks resolve about 900 of them one at a time --
     * 18 s of "Loading - please wait" for groups the loading screen had
     * already downloaded (browser_probe + TORIRS_IO_TRACE, 2026-09-17). The
     * desktop never sees it: its executor reads the disk inside Process and
     * the runner resumes the task in the same pass.
     *
     * So the bytes of every container that passes through here are kept,
     * bounded, and a request whose container AND reference table are both
     * resident is decoded and answered before Process returns; the runner
     * then steps the task again this pass, as on the desktop. The loading
     * screen's whole-archive fill is what makes the post-login groups
     * resident. Compressed bytes (osrs states 48 MB, which holds far more
     * than the 17 MB a boot downloads); the bound is the revision's,
     * `[memory] archive_resident_mb=` -> inst.residentBudget. Insertion order
     * is recency, a hit re-inserts.
     */

    residentKeep: function (inst, key, bytes) {
      if (!(inst.residentBudget > 0)) {
        throw new Error('platform_web_io: a container kept before PlatformWeb_IO_SetArchiveBudget (RevConfig [memory])');
      }
      const old = inst.resident.get(key);
      if (old) { inst.resident.delete(key); inst.residentBytes -= old.length; }
      inst.resident.set(key, bytes);
      inst.residentBytes += bytes.length;
      for (const [k, v] of inst.resident) {
        if (inst.residentBytes <= inst.residentBudget || inst.resident.size <= 1) { break; }
        inst.resident.delete(k);
        inst.residentBytes -= v.length;
      }
    },

    residentGet: function (inst, key) {
      const hit = inst.resident.get(key);
      if (!hit) { return null; }
      inst.resident.delete(key);
      inst.resident.set(key, hit);
      return hit;
    },

    /*
     * Read one dat2 or dat1 group and decode it: the CACHE kind's work, run
     * by at most one request per dat2 group at a time (see the CACHE branch).
     */
    cacheReadDecode: async function (inst, req) {
      /* A live reload (invalidate) bumps the table's generation. Bytes or a
       * table read across one may be the old ones: none of them is kept, and
       * the caller reads again (STALE). */
      const gen = this.tableGen(inst, req.table);
      const stale = () => !this.isDat1(req.flags) && this.tableGen(inst, req.table) !== gen;
      /*
       * A group the cache does not list is a failed read, as on disk -- and it
       * must be decided before asking, because a JS5 server answers a request
       * for one by closing the connection, and the reconnect re-sends it
       * forever (config group 72 on a rev-223 cache). The table's own
       * reference table says; 255 is the index of those and lists nothing.
       */
      if (!this.isDat1(req.flags) && req.table !== 255) {
        const listing = await this.refTableForMetadata(inst, req.table);
        if (stale()) { return this.STALE; }
        if (listing && !_ToriRS_WebApi_ReferenceTableHasArchive(listing, req.archive)) { return null; }
      }

      /* The group's bytes. A square's loc archive of a cache that encrypts
       * its map locs is decrypted with the key the read carries (req.key,
       * the platform's key store's answer to the load's MAP_KEY read). */
      /* A read answerSync handed to the worker thread already has its
       * container here (the fallback decodes it if the thread cannot). */
      const bytes = (req.viaWorker && this.residentGet(inst, `${req.flags}|${req.table}|${req.archive}`)) ||
        await inst.host.readArchive(req.table, req.archive, req.flags);
      if (stale()) { return this.STALE; }
      if (!bytes) { return null; }
      if (!this.isDat1(req.flags)) {
        this.residentKeep(inst, `${req.flags}|${req.table}|${req.archive}`, bytes);
      }

      /*
       * WHICH DECODER, decided here, from the flags the item carries.
       *
       * The two containers are not variants of one format: a dat2 group is a
       * compression byte and two lengths, a dat1 archive is a gzip stream or
       * a jag file, and each has its own decoder in rscache. Handing dat1
       * bytes to the dat2 one does not fail cleanly -- it reads the first
       * byte as a compression method and reports "Unknown compression
       * method: 31", a number that appears nowhere in the cache and names
       * nothing about what actually went wrong.
       *
       * The flags decide it, not the table id: a table number means
       * different things in the two container spaces, while the flags are
       * what the client already sets to say which space it is asking in.
       */
      if (this.isDat1(req.flags)) {
        const dat1 = this.decodeDat1Archive(bytes, req.table, req.archive);
        if (!dat1) { return null; }
        return { ptr: dat1, size: _ToriRS_WebApi_Dat1ArchiveStructSize() };
      }

      /*
       * Decoded once, then handed out retained: see decodedArchive. A
       * config group holds thousands of records, and a world load reads
       * one record per loc it places -- 664 reads of the 600 KB bzip2 loc
       * group in one login, measured -- so decoding per read was a
       * bzip2 pass per record. The desktop executor has had this LRU
       * since it was measured there.
       */
      const cached = this.decodedArchive(inst, req.flags, req.table, req.archive);
      if (cached) { return { ptr: cached, size: _ToriRS_WebApi_ArchiveStructSize() }; }

      /*
       * THE WORKER THREAD'S IO CHANNEL (platform/platform_worker_decode.h): a
       * large group nothing on the main queue is draining on is decompressed
       * there -- the thread reads it from the store itself -- and comes back
       * decoded. Not resident there (written this session, not landed yet),
       * failed, or the thread lost: decoded here, as before.
       */
      let ptr = 0;
      if (this.workerCould(inst, req, bytes.length)) {
        ptr = await this.workerDecode(req);
        if (ptr && stale()) {
          _ToriRS_WebApi_ArchiveFree(ptr);
          return this.STALE;
        }
      }
      if (!ptr) { ptr = this.decodeArchive(bytes, req.table, req.archive, req.key); }
      if (!ptr) {
        if (req.key) { return this.mapKeyRefused(inst, req); }
        return null;
      }

      /* Metadata is a separate fetch, and a group whose table has no entry
       * for it is a missing archive rather than a failure -- the same
       * judgement the desktop makes. The executor's own table, never the
       * client's: see refTableForMetadata. */
      const table = await this.refTableForMetadata(inst, req.table);
      if (stale()) {
        _ToriRS_WebApi_ArchiveFree(ptr);
        return this.STALE;
      }
      if (table) { _ToriRS_WebApi_ArchiveApplyMetadata(ptr, table); }

      this.decodedArchiveKeep(inst, req.flags, req.table, req.archive, ptr);
      return { ptr: ptr, size: _ToriRS_WebApi_ArchiveStructSize() };
    },

    /* cacheReadDecode's answer when a live reload landed during its awaits. */
    STALE: { stale: true },

    tableGen: function (inst, table) {
      return inst.tableGen.get(table) || 0;
    },

    /*
     * A live reload rewrote (index, archive): CACHE_INVALIDATE, through the
     * provider's archive hook (PlatformWeb_IO_InvalidateArchive). The web
     * half of PlatformX_IO_InvalidateArchive.
     *
     * Dropped here, synchronously, before the frame that handled the packet
     * reads again: the decoded copy (the LRU's reference released -- a
     * consumer holding one keeps it until its own Free), the resident
     * container, and the index's reference-table memo, whose owned decode is
     * retired rather than freed because a read parked on its promise may
     * still apply it. The table's generation moves, so a read already out
     * keeps nothing it fetched (cacheReadDecode, STALE). The host then
     * re-primes the index against the JS5 server and IndexedDB
     * (torirs_hostio.js / torirs_js5.js invalidateArchive), and the reads
     * after this one wait for that.
     */
    invalidate: function (inst, index, archive) {
      const table = this.dat2DiskTable(inst, index);
      const debug = typeof ENV !== 'undefined' && !!ENV.TORIRS_CACHE_INVALIDATE_DEBUG;
      if (table < 0) {
        if (debug) { console.log(`cache invalidate: io ${index}/${archive}: no such table on this cache`); }
        return;
      }
      inst.tableGen.set(table, this.tableGen(inst, table) + 1);

      let dropped = 0;
      const suffix = `|${table}|${archive}`;
      for (const [key, hit] of Array.from(inst.decoded)) {
        if (!key.endsWith(suffix) || this.isDat1(parseInt(key, 10))) { continue; }
        inst.decoded.delete(key);
        inst.decodedBytes -= hit.bytes;
        _ToriRS_WebApi_ArchiveFree(hit.ptr);
        dropped++;
      }
      for (const [key, bytes] of Array.from(inst.resident)) {
        if (!key.endsWith(suffix) || this.isDat1(parseInt(key, 10))) { continue; }
        inst.resident.delete(key);
        inst.residentBytes -= bytes.length;
      }
      const owned = inst.refTablesReady.get(table);
      if (owned) { inst.retiredRefTables.push(owned); }
      inst.refTablesReady.delete(table);
      inst.refTablesOwned.delete(table);
      inst.refTableBytes.delete(table);

      let js5Note = '';
      if (inst.host && typeof inst.host.invalidateArchive === 'function') {
        js5Note = "; js5 re-prime of 255/255 and the index's reference table queued";
        Promise.resolve(inst.host.invalidateArchive(table, archive, {
          decodeReference: bytes => this.referenceListing(table, bytes),
          log: debug ? line => console.log(line) : null,
        })).then(() => this.archiveCrcUpdate(inst, table)).catch(err => {
          if (err && err.torirsUnreachable) { inst.transportDown = true; }
          console.error(`torirs io: cache invalidate ${index}/${archive}: ${err && err.message}`);
        });
      }
      if (debug) {
        console.log(`cache invalidate: io ${index}/${archive}: ${dropped} decompressed ` +
          `cop${dropped === 1 ? 'y' : 'ies'} dropped${js5Note}`);
      }
    },

    /*
     * THE LOGIN BLOCK'S CRCs (PlatformWeb_IO_ArchiveCrcs; the desktop's
     * PlatformX_IO_ArchiveCrcs). The served master index (255/255, from the
     * host's JS5 producer) says which tables exist; for each, the CRC of the
     * reference-table container this executor reads for it -- the bytes in
     * IndexedDB when it holds them, else the wire's, through refTableBytes,
     * the same memo the client's own reads share. A stored table that is
     * not the served one states its own CRC, which is the point: a world
     * that checks (its server revconfig's [login] check_crcs) answers
     * "game updated". A table the client holds no container for states 0.
     *
     * Once per executor; a live reload re-reads its table (archiveCrcUpdate).
     * A host with no master (no JS5 producer: a dat1 or IO-server lane)
     * gathers nothing, and the login states no CRCs.
     */
    archiveCrcsGather: function (inst) {
      if (inst.archiveCrcsGather) { return inst.archiveCrcsGather; }
      const host = inst.host;
      if (!host || typeof host.masterIndex !== 'function') { return null; }
      inst.archiveCrcsGather = (async () => {
        const master = await host.masterIndex();
        if (!master || master.length < 5 || master[0] !== 0) {
          console.warn('torirs io: no master index to gather the login CRCs from; ' +
            'the login states none');
          return null;
        }
        const listed = [];
        for (let at = 5, table = 0; at + 8 <= master.length; at += 8, table++) {
          let empty = true;
          for (let b = 0; b < 8; b++) { if (master[at + b] !== 0) { empty = false; break; } }
          if (!empty) { listed.push(table); }
        }
        const crcs = new Map();
        await Promise.all(listed.map(async table => {
          crcs.set(table, this.containerCrc(await this.refTableBytes(inst, table)));
        }));
        inst.archiveCrcs = crcs;
        return crcs;
      })().catch(err => {
        if (err && err.torirsUnreachable) { inst.transportDown = true; }
        console.error(`torirs io: gathering the login CRCs: ${err && err.message}`);
        return null;
      });
      return inst.archiveCrcsGather;
    },

    /* A live reload replaced `table`'s reference table: state the new one. */
    archiveCrcUpdate: async function (inst, table) {
      if (!inst.archiveCrcsGather) { return; }
      await inst.archiveCrcsGather;
      if (!inst.archiveCrcs || !inst.archiveCrcs.has(table)) { return; }
      inst.archiveCrcs.set(table, this.containerCrc(await this.refTableBytes(inst, table)));
    },

    /* The CRC a master index lists for a reference-table container
     * (ToriRS_WebApi_ReferenceContainerCrc: the framed container, no
     * trailer); 0 for no bytes or bytes that are not a container. */
    containerCrc: function (bytes) {
      if (!bytes || bytes.length === 0) { return 0; }
      const scratch = _malloc(bytes.length + 8);
      if (!scratch) { throw new Error(`torirs: out of memory for a ${bytes.length} byte reference table`); }
      try {
        HEAPU8.set(bytes, scratch);
        const out = scratch + ((bytes.length + 3) & ~3);
        return _ToriRS_WebApi_ReferenceContainerCrc(scratch, bytes.length, out)
          ? HEAPU32[out >> 2] >>> 0 : 0;
      } finally {
        _free(scratch);
      }
    },

    /*
     * A reference table's listing as the re-prime reads it: id -> {crc,
     * version}, both unsigned. Decoded by rscache (the container may be
     * compressed any way the cache allows) and freed here: this copy is
     * never handed to the queue. Null when the bytes do not decode, which
     * the re-prime takes as "every stored group is suspect".
     */
    referenceListing: function (table, bytes) {
      const scratch = _malloc(bytes.length);
      if (!scratch) { throw new Error(`torirs: out of memory for a ${bytes.length} byte reference table`); }
      let ptr = 0;
      try {
        HEAPU8.set(bytes, scratch);
        ptr = _ToriRS_WebApi_ReferenceTableFromContainer(scratch, bytes.length, table);
      } finally {
        _free(scratch);
      }
      if (!ptr) { return null; }
      const listing = new Map();
      try {
        const span = _ToriRS_WebApi_ReferenceTableArchiveCount(ptr);
        for (let id = 0; id < span; id++) {
          if (!_ToriRS_WebApi_ReferenceTableHasArchive(ptr, id)) { continue; }
          listing.set(id, {
            crc: _ToriRS_WebApi_ReferenceTableArchiveCrc(ptr, id) >>> 0,
            version: _ToriRS_WebApi_ReferenceTableArchiveVersion(ptr, id) >>> 0,
          });
        }
      } finally {
        _ToriRS_WebApi_ReferenceTableFree(ptr);
      }
      return listing;
    },

    /*
     * Answer a dat2 group from memory, or say it cannot be.
     *
     * Everything here is synchronous: the decoded-archive LRU, the resident
     * container bytes, the settled reference table. The one thing the
     * asynchronous path awaits that has no synchronous twin is the XTEA key,
     * and the host answers null for every key, so nothing is lost.
     */
    /*
     * THE MAP KEY STORE's browser half (platform/platform_map_keys.h): the
     * store is the page module's C one (platform_web_api.c); this asks it,
     * reads an earlier session's persisted key when it has none, and writes
     * the item's answer.
     */
    mapKeyWrite: function (item, key) {
      const a = this.layout();
      const at = (item + a.uOff + a.mapKeyKeyOff) >> 2;
      for (let i = 0; i < 4; i++) { HEAP32[at + i] = key[i] | 0; }
      HEAP32[(item + a.dataOff) >> 2] = 0;
      HEAP32[(item + a.dataSizeOff) >> 2] = 0;
      HEAP32[(item + a.errorOff) >> 2] = 0;
    },
    mapKeySync: function (inst, req, item) {
      const ptr = _malloc(16);
      if (!ptr) { throw new Error('torirs: out of memory for a map key'); }
      try {
        if (!_ToriRS_WebApi_MapKeyGet(req.x, req.z, ptr)) { return false; }
        this.mapKeyWrite(item, Array.from(new Int32Array(HEAP32.buffer, ptr, 4)));
        return true;
      } finally {
        _free(ptr);
      }
    },
    mapKeyAnswer: function (item, found) {
      if (!found) { this.answerError(item, -1); return; }
      const ptr = _malloc(16);
      if (!ptr) { throw new Error('torirs: out of memory for a map key'); }
      try {
        for (let i = 0; i < 4; i++) { HEAP32[(ptr >> 2) + i] = found.key[i] | 0; }
        _ToriRS_WebApi_MapKeyLearned(found.x, found.z, ptr);
      } finally {
        _free(ptr);
      }
      this.mapKeyWrite(item, found.key);
    },
    answerError: function (item, code) {
      const a = this.layout();
      HEAP32[(item + a.dataOff) >> 2] = 0;
      HEAP32[(item + a.dataSizeOff) >> 2] = 0;
      HEAP32[(item + a.errorOff) >> 2] = code;
    },
    /* A keyed read whose bytes would not decrypt: the key is refused in the
     * store, its persisted copy follows, and the read answers BAD_KEY (-403,
     * asyncio.h TORIRS_IO_ERR_BAD_KEY), never "no locs". */
    mapKeyRefused: function (inst, req) {
      console.error(`torirs io: map archive ${req.archive} does not decrypt with the key it was given`);
      const table = inst.refTablesReady.get(req.table) || 0;
      const ptr = _malloc(16);
      if (!ptr) { throw new Error('torirs: out of memory for a map key'); }
      try {
        for (let i = 0; i < 4; i++) { HEAP32[(ptr >> 2) + i] = req.key[i] | 0; }
        const square = table ? _ToriRS_WebApi_MapKeyRefuse(table, req.archive, ptr) : -1;
        if (square >= 0) { this.mapKeyPersist(inst, square); }
      } finally {
        _free(ptr);
      }
      return { badKey: true };
    },
    /* The square's effective key (or none) into the persisted store. */
    mapKeyPersist: function (inst, square) {
      if (typeof inst.host.writeMapKey !== 'function') { return; }
      const ptr = _malloc(16);
      if (!ptr) { throw new Error('torirs: out of memory for a map key'); }
      let bytes;
      try {
        bytes = _ToriRS_WebApi_MapKeyGet((square >> 8) & 0xff, square & 0xff, ptr)
          ? HEAPU8.slice(ptr, ptr + 16) : new Uint8Array(0);
      } finally {
        _free(ptr);
      }
      inst.host.writeMapKey(square, bytes).catch((err) => {
        console.error(`torirs io: map key ${square} not persisted: ${err && err.message}`);
      });
    },

    answerSync: function (inst, req, item) {
      if (req.table < 0 || this.isDat1(req.flags)) { return false; }
      const cached = this.decodedArchive(inst, req.flags, req.table, req.archive);
      if (cached) {
        this.answer(item, { ptr: cached, size: _ToriRS_WebApi_ArchiveStructSize() });
        inst.syncHits++;
        return true;
      }
      if (!inst.refTablesReady.has(req.table)) { return false; }
      const bytes = this.residentGet(inst, `${req.flags}|${req.table}|${req.archive}`);
      if (!bytes) { return false; }
      /* A large group the main queue is not draining on: decompressed on the
       * worker thread instead (cacheReadDecode), not here. */
      if (this.workerCould(inst, req, bytes.length)) {
        req.viaWorker = true;
        return false;
      }
      /* A keyed read that will not decrypt goes the long way, which says so
       * (BAD_KEY) and refuses the key. */
      const ptr = this.decodeArchive(bytes, req.table, req.archive, req.key);
      if (!ptr) { return false; }
      const table = inst.refTablesReady.get(req.table);
      if (table) { _ToriRS_WebApi_ArchiveApplyMetadata(ptr, table); }
      this.decodedArchiveKeep(inst, req.flags, req.table, req.archive, ptr);
      this.answer(item, { ptr: ptr, size: _ToriRS_WebApi_ArchiveStructSize() });
      inst.syncHits++;
      return true;
    },

    decodedArchive: function (inst, flags, table, archive) {
      const key = `${flags}|${table}|${archive}`;
      const hit = inst.decoded.get(key);
      if (!hit) { return 0; }
      inst.decoded.delete(key);
      inst.decoded.set(key, hit);
      _ToriRS_WebApi_ArchiveRetain(hit.ptr);
      inst.decodedHits++;
      return hit.ptr;
    },

    decodedArchiveKeep: function (inst, flags, table, archive, ptr) {
      if (!(inst.decodedBudget > 0)) {
        throw new Error('platform_web_io: an archive kept before PlatformWeb_IO_SetArchiveBudget (RevConfig [memory])');
      }
      const bytes = _ToriRS_WebApi_ArchiveDataSize(ptr);
      const key = `${flags}|${table}|${archive}`;
      /* A second decode of a group already kept replaces it, and the LRU's
       * reference to the old one goes with it -- Map.set alone dropped that
       * reference, and the old archive could never be freed. */
      const old = inst.decoded.get(key);
      if (old) {
        inst.decoded.delete(key);
        inst.decodedBytes -= old.bytes;
        _ToriRS_WebApi_ArchiveFree(old.ptr);
      }
      /* The consumer gets its own reference now; the LRU keeps the creator's. */
      _ToriRS_WebApi_ArchiveRetain(ptr);
      inst.decoded.set(key, { ptr: ptr, bytes: bytes });
      inst.decodedBytes += bytes;
      for (const [k, v] of inst.decoded) {
        if (inst.decodedBytes <= inst.decodedBudget || inst.decoded.size <= 1) { break; }
        inst.decoded.delete(k);
        inst.decodedBytes -= v.bytes;
        _ToriRS_WebApi_ArchiveFree(v.ptr);
      }
    },

    /* Could this dat2 read of `size` stored bytes go to the worker thread
     * (ToriPlatform_WorkerDecode_Could and the size)? Never a keyed read, and
     * never a group whose write to the database has not committed yet: the
     * worker reads the database, not this page, and would answer "not
     * resident" (a group the page fetched moments ago sits in the batched
     * writer for GROUP_FLUSH_MS and the queue ahead of it; torirs_hostio.js
     * groupLanded). Such a read is decompressed here, as before, and counted
     * (telemetry.workerUnlanded). */
    workerCould: function (inst, req, size) {
      if (req.key || this.isDat1(req.flags) || !req.item || !req.io) { return false; }
      if (!this.workerMin) { this.workerMin = _ToriRS_WebApi_WorkerDecodeMinBytes(); }
      if (size < this.workerMin || !_ToriRS_WebApi_WorkerDecodeCould(req.io, req.item)) { return false; }
      if (typeof inst.host.groupLanded === 'function' && !inst.host.groupLanded(req.table, req.archive, req.flags)) {
        this.telemetry.workerUnlanded = (this.telemetry.workerUnlanded || 0) + 1;
        console.log(`torirs io: ${req.table}/${req.archive} (${size} B) is not in the database yet; decompressed here, not on the worker thread`);
        return false;
      }
      return true;
    },

    /* Send it; the archive the thread decoded, or 0 (decode on the page).
     * Answered by workerDecodePump. */
    workerDecode: function (req) {
      const token = _ToriRS_WebApi_WorkerDecodeSend(req.item, req.table, req.archive) >>> 0;
      if (!token) { return Promise.resolve(0); }
      return new Promise((resolve) => { this.workerWaits.set(token, resolve); });
    },

    /* The executor's pump: every answer the thread has sent, to its read. */
    workerDecodePump: function () {
      if (this.workerWaits.size === 0) { return; }
      if (!this.workerOut) { this.workerOut = _malloc(8); }
      while (_ToriRS_WebApi_WorkerDecodeTake(this.workerOut)) {
        const token = HEAP32[this.workerOut >> 2] >>> 0;
        const ptr = HEAP32[(this.workerOut + 4) >> 2];
        const resolve = this.workerWaits.get(token);
        this.workerWaits.delete(token);
        resolve(ptr);
      }
    },

    /*
     * Hand raw container bytes to the cache format's own decoder.
     *
     * The decode is C (platform_web_api.c -> 3rd/rscache) and deliberately so:
     * container framing, bzip2, gzip and XTEA have one implementation in this
     * tree and this is not the place to grow a second. A wrong decode does not
     * throw, it yields a plausible archive, so a JavaScript reimplementation
     * would be wrong in ways nothing downstream could catch.
     *
     * Bytes cross by copy into a scratch buffer rather than by view, because
     * the decoder owns and reallocates what it is given.
     */
    decodeArchive: function (bytes, table, archive, xteaKey) {
      const scratch = _malloc(bytes.length);
      if (!scratch) { throw new Error(`torirs: out of memory for a ${bytes.length} byte container`); }

      let keyPtr = 0;
      try {
        HEAPU8.set(bytes, scratch);
        if (xteaKey) {
          keyPtr = _malloc(16);
          if (!keyPtr) { throw new Error('torirs: out of memory for an XTEA key'); }
          for (let i = 0; i < 4; i++) { HEAP32[(keyPtr >> 2) + i] = xteaKey[i] | 0; }
        }
        /* A keyed read names its key (the platform's key store answered
         * TORIRS_IOK_MAP_KEY); there is no global fallback. */
        const t0 = performance.now();
        const ptr = _ToriRS_WebApi_ArchiveDecode(scratch, bytes.length, table, archive, keyPtr);
        this.budgetNote((performance.now() - t0) * 1000);
        return ptr;
      } finally {
        _free(scratch);
        if (keyPtr) { _free(keyPtr); }
      }
    },

    /*
     * Which container space an item is phrased in.
     *
     * Mirrors of the queue's cache flags (asyncio.h), and the same values
     * torirs_hostio.js routes producers by -- the two read the one field for
     * the two halves of the same decision: who can FETCH this, and who can
     * DECODE it.
     */
    dat1Flags: { DAT1: 1, MAP_TERRAIN: 2, MAP_SCENERY: 3 },

    isDat1: function (flags) {
      const f = this.dat1Flags;
      return flags === f.DAT1 || flags === f.MAP_TERRAIN || flags === f.MAP_SCENERY;
    },

    /*
     * The dat1 counterpart of decodeArchive.
     *
     * Separate because the two produce different TYPES -- a Dat1DiskArchive
     * and a Dat2DiskArchive -- and the item's data_size is what tells the
     * client which it was handed. A single "decode" that returned whichever
     * would leave the size to be guessed here, which is the one thing this
     * layer must never do.
     *
     * No XTEA and no reference table: nothing in the dat1 era is encrypted,
     * and an archive's file count comes out of the archive itself.
     */
    decodeDat1Archive: function (bytes, table, archive) {
      const scratch = _malloc(bytes.length);
      if (!scratch) { throw new Error(`torirs: out of memory for a ${bytes.length} byte container`); }
      try {
        HEAPU8.set(bytes, scratch);
        const t0 = performance.now();
        const ptr = _ToriRS_WebApi_Dat1ArchiveDecode(scratch, bytes.length, table, archive);
        this.budgetNote((performance.now() - t0) * 1000);
        return ptr;
      } finally {
        _free(scratch);
      }
    },

    /*
     * Execute one item. An ordinary async function: it awaits the host and
     * returns the bytes, or null when there are none.
     *
     * The host interface is deliberately small -- read a file, read or write
     * one of the player's own -- because that is the whole of what a platform
     * executor does. Everything else in this file is queue mechanics.
     */
    execute: async function (inst, req) {
      const K = inst.kinds;

      if (req.kind === K.SCRIPT && req.auth !== undefined) {
        return typeof inst.host.authPost === 'function'
          ? await inst.host.authPost(req.auth, req.bytes)
          : null;
      }
      if (req.kind === K.SCRIPT && req.files !== undefined) {
        /* Always an answer: a page with no files service says so in the
         * verdict line, the way a desktop with no chooser does. */
        return typeof inst.host.filesService === 'function'
          ? await inst.host.filesService(req.files, req.bytes)
          : Uint8Array.from('unsupported: this page has no files service\n', (c) => c.charCodeAt(0));
      }
      if (req.kind === K.CONFIG_FILE || req.kind === K.SCRIPT) {
        return await inst.host.readFile(req.path);
      }
      if (req.kind === K.FILE_READ) {
        /* The player's own file, and it never leaves this browser -- see
         * host.readClientFile. */
        return await inst.host.readClientFile(req.path);
      }
      if (req.kind === K.FILE_WRITE) {
        await inst.host.writeClientFile(req.path, req.bytes);
        return null;
      }
      if (req.kind === K.DERIVED_READ) {
        /* A record computed from this cache (asyncio.h TORIRS_IOK_DERIVED_*):
         * its own database, keyed by the cache (torirs_hostio.js
         * readDerived). Optional by contract, so a host without it -- or a
         * name that is not one -- answers "absent", never an error. */
        const d = this.telemetry.derived;
        if (!this.derivedNameValid(req.name) || typeof inst.host.readDerived !== 'function') {
          d.reads++; d.readMisses++;
          return null;
        }
        const t0 = performance.now();
        let bytes = null;
        try {
          bytes = await inst.host.readDerived(req.name);
        } finally {
          d.reads++;
          d.readMs += performance.now() - t0;
          if (bytes) { d.readBytes += bytes.length; } else { d.readMisses++; }
        }
        return bytes || null;
      }
      if (req.kind === K.DERIVED_WRITE) {
        const d = this.telemetry.derived;
        if (!this.derivedNameValid(req.name) || typeof inst.host.writeDerived !== 'function') {
          d.writes++; d.writeFailures++;
          return null;
        }
        const t0 = performance.now();
        let ok = false;
        try {
          ok = !!(await inst.host.writeDerived(req.name, req.bytes));
        } finally {
          d.writes++;
          d.writeMs += performance.now() - t0;
          if (ok) { d.writeBytes += req.bytes.length; } else { d.writeFailures++; }
        }
        return ok ? { written: true } : null;
      }

      if (req.kind === K.MAP_KEY) {
        /* Not in the page's key store: an earlier session's persisted key
         * (the cache's own store, platform/platform_map_keys.h), taken in as
         * SENT; else none. */
        const bytes = typeof inst.host.readMapKey === 'function'
          ? await inst.host.readMapKey(((req.x & 0xff) << 8) | (req.z & 0xff)) : null;
        if (!bytes || bytes.length !== 16) { return null; }
        const key = new Int32Array(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + 16));
        if (!key[0] && !key[1] && !key[2] && !key[3]) { return null; }
        return { key: Array.from(key), x: req.x, z: req.z };
      }

      if (req.kind === K.CACHE) {
        /* A role this branch has no table for: nothing to ask anyone for, and
         * the same answer the desktop gives (platform_x_io.c returns the item
         * failed rather than reading table -1). */
        if (req.table < 0) { return null; }

        /*
         * ONE decode per group at a time.
         *
         * A world load asks for the same config group once per record it
         * needs, many at once. Each request used to miss the LRU, read and
         * decode its own copy, and then -- the metadata await below lets the
         * others run -- all of them inserted under the same key: Map.set
         * dropped the LRU's reference to every copy but the last, so those
         * archives could never be freed. One osrs239 load decoded the 11
         * config groups 438 times and grew the wasm heap to 2.2 GB
         * (2026-10-14). Now a request that finds the group in flight waits for
         * that decode and takes it from the LRU.
         */
        const dat2 = !this.isDat1(req.flags);
        const key = `${req.flags}|${req.table}|${req.archive}`;
        if (dat2) {
          const hit = this.decodedArchive(inst, req.flags, req.table, req.archive);
          if (hit) { return { ptr: hit, size: _ToriRS_WebApi_ArchiveStructSize() }; }
          const pending = inst.decoding.get(key);
          if (pending) {
            await pending;
            const shared = this.decodedArchive(inst, req.flags, req.table, req.archive);
            if (shared) { return { ptr: shared, size: _ToriRS_WebApi_ArchiveStructSize() }; }
            /* It failed, or was evicted already: decode our own below. */
          }
        }
        let settle = null;
        if (dat2 && !inst.decoding.has(key)) {
          inst.decoding.set(key, new Promise(resolve => { settle = resolve; }));
        }
        try {
          /* Read again across a live reload until a read lands on one side
           * of it (cacheReadDecode keeps nothing it read across one). */
          for (;;) {
            const result = await this.cacheReadDecode(inst, req);
            if (result !== this.STALE) { return result; }
          }
        } finally {
          if (settle) { inst.decoding.delete(key); settle(); }
        }
      }

      if (req.kind === K.CACHE_PREFETCH) {
        /*
         * Every group through the host and into the resident store, nothing
         * decoded. The point of a fill is that the reads after login are
         * answered inside Process, and that takes the raw container AND the
         * table's metadata -- so the executor's own reference table is
         * primed here too, rather than on the first post-login decode.
         */
        if (req.table < 0) { return { prefetched: 0 }; }
        const dat1 = this.isDat1(req.flags);
        const gen = this.tableGen(inst, req.table);
        if (!dat1) { this.refTableForMetadata(inst, req.table).catch(() => null); }
        /* The host's many-at-once read when it has one (one database
         * transaction for the wave); one read per id otherwise. */
        const answers = typeof inst.host.readArchives === 'function'
          ? await inst.host.readArchives(req.table, req.ids, req.flags)
          : await Promise.all(req.ids.map(id => inst.host.readArchive(req.table, id, req.flags)));
        let n = 0;
        for (let i = 0; i < req.ids.length; i++) {
          const bytes = answers[i];
          if (!bytes) { continue; }
          /* Read across a live reload: possibly the old bytes, so not kept
           * (the next read of the group goes back to the host). */
          if (!dat1 && this.tableGen(inst, req.table) === gen) {
            this.residentKeep(inst, `${req.flags}|${req.table}|${req.ids[i]}`, bytes);
          }
          n++;
        }
        this.telemetry.prefetched += n;
        return { prefetched: n };
      }

      if (req.kind === K.CACHE_GATHER) {
        /*
         * The raw containers of groups [first, first + count), packed the way
         * asyncio.h states: a uint32 count, the sizes, then the bytes. A group
         * the fill's PREFETCH left in the resident store is TAKEN from it --
         * the client keeps it from here on, and two copies would be the same
         * bytes twice -- unless the request says `keep` (the client still
         * reads these groups through this store later: the config groups the
         * CS2 config store is built from), and one that is not there is read
         * from the host (and, with `keep`, kept in the store).
         * Absent (unlisted, or the host had nothing) is a size of 0.
         */
        if (req.table < 0) { return null; }
        const listing = await this.refTableForMetadata(inst, req.table);
        const parts = new Array(req.count).fill(null);
        const misses = [];
        for (let i = 0; i < req.count; i++) {
          const id = req.first + i;
          if (!listing || !_ToriRS_WebApi_ReferenceTableHasArchive(listing, id)) { continue; }
          const key = `${req.flags}|${req.table}|${id}`;
          const held = req.keep ? this.residentGet(inst, key) : inst.resident.get(key);
          if (held) {
            if (!req.keep) {
              inst.resident.delete(key);
              inst.residentBytes -= held.length;
            }
            parts[i] = held;
          } else {
            misses.push(i);
          }
        }
        if (misses.length) {
          const ids = misses.map(i => req.first + i);
          const answers = typeof inst.host.readArchives === 'function'
            ? await inst.host.readArchives(req.table, ids, req.flags)
            : await Promise.all(ids.map(id => inst.host.readArchive(req.table, id, req.flags)));
          for (let k = 0; k < misses.length; k++) {
            parts[misses[k]] = answers[k] || null;
            if (req.keep && answers[k]) {
              this.residentKeep(inst, `${req.flags}|${req.table}|${ids[k]}`, answers[k]);
            }
          }
        }
        let total = 4 + 4 * req.count;
        for (const p of parts) { if (p) { total += p.length; } }
        const out = new Uint8Array(total);
        const view = new DataView(out.buffer);
        view.setUint32(0, req.count, true);
        let at = 4 + 4 * req.count;
        for (let i = 0; i < req.count; i++) {
          const p = parts[i];
          view.setUint32(4 + 4 * i, p ? p.length : 0, true);
          if (p) { out.set(p, at); at += p.length; }
        }
        this.telemetry.gathered = (this.telemetry.gathered || 0) + (total - 4 - 4 * req.count);
        return out;
      }

      if (req.kind === K.REFERENCE_TABLE) {
        if (req.table < 0) { return null; }
        /* A FRESH decode, because this one is handed over and freed by whoever
         * asked for it. */
        const table = await this.refTableDecode(inst, req.table);
        if (!table) { return null; }
        return { ptr: table, size: _ToriRS_WebApi_ReferenceTableStructSize() };
      }

      /*
       * Loud rather than a failed read: an item answered "not found" would
       * surface far away as a blank model or a missing config, and the thing
       * that went wrong -- an executor handed a kind it does not know -- would
       * not appear anywhere in the report.
       */
      throw new Error(`torirs: the web IO executor cannot execute kind ${req.kind}`);
    },

    /*
     * Run one item to completion and fill it in.
     *
     * Kicked off by Process and never awaited by it -- that is what makes the
     * item outstanding rather than blocking the frame. The item's `pending`
     * word is set before the first await and cleared after the answer is in
     * the item, so it is truthful from the instant Process returns to the
     * instant the runner could look.
     */
    /*
     * TORIRS_IO_TRACE=1 (an ?env= boot parameter) records every Process batch
     * and every answer with a millisecond clock into window.__torirs_io_trace,
     * which tools/web/browser_probe.py --log saves. It is what the desktop
     * executor's TORIRS_IO_TRACE is for: seeing which reads a stall is made
     * of, and whether they went out together or one after another.
     */
    traceOn: function () {
      if (this.trace === undefined) {
        const env = typeof ENV !== 'undefined' ? ENV : {};
        this.trace = env.TORIRS_IO_TRACE ? [] : null;
        if (this.trace) { globalThis.__torirs_io_trace = this.trace; }
      }
      return this.trace !== null;
    },
    traceName: function (inst, req) {
      if (!inst.kindNames) {
        inst.kindNames = {};
        for (const name of Object.keys(inst.kinds)) { inst.kindNames[inst.kinds[name]] = name; }
      }
      const kind = inst.kindNames[req.kind] || String(req.kind);
      if (req.path) { return `${kind}:${req.path.replace(/^.*\//, '')}`; }
      if (req.name) { return `${kind}:${req.name}`; }
      if (req.ids) { return `${kind}:${req.table}x${req.ids.length}`; }
      if (req.table !== undefined && req.archive !== undefined) { return `${kind}:${req.table}/${req.archive}`; }
      if (req.table !== undefined) { return `${kind}:${req.table}`; }
      return kind;
    },

    run: async function (inst, io, item) {
      const req = this.describe(inst, item);
      /* The item and its batch, for the worker thread's question
       * (workerCould): addresses, stable while the item is pending. */
      req.item = item;
      req.io = io;
      const traced = this.traceOn();
      const started = traced ? performance.now() : 0;
      /* Answered before Process returns: never pending, and the runner steps
       * the asking task again this pass. */
      if (req.kind === inst.kinds.MAP_KEY && this.mapKeySync(inst, req, item)) {
        this.telemetry.sync++;
        return;
      }
      if (req.kind === inst.kinds.CACHE && this.answerSync(inst, req, item)) {
        this.telemetry.sync++;
        if (traced) {
          this.trace.push(`${performance.now().toFixed(1)} sync ${this.traceName(inst, req)} ${(performance.now() - started).toFixed(2)}ms`);
        }
        return;
      }
      this.addInflight(io, 1);
      this.setPending(item, true);
      try {
        const bytes = await this.execute(inst, req);
        if (req.kind === inst.kinds.MAP_KEY) { this.mapKeyAnswer(item, bytes); }
        else if (bytes && bytes.badKey) { this.answerError(item, -403); }
        else { this.answer(item, bytes); }
        if (traced) {
          const now = performance.now();
          const size = !bytes ? 0
            : bytes.length !== undefined ? bytes.length
            : bytes.prefetched !== undefined ? bytes.prefetched
            : bytes.written !== undefined ? 0
            : bytes.size;
          this.trace.push(`${now.toFixed(1)} done ${this.traceName(inst, req)} ${(now - started).toFixed(1)}ms ${size}B`);
        }
      } catch (err) {
        /* A transport that answered nothing is a different fact from a file
         * that is not there, and only the first is an outage. */
        if (err && err.torirsUnreachable) { inst.transportDown = true; }
        else { err && console.error(`torirs io: ${err.message}`); }
        this.answer(item, null);
      } finally {
        this.addInflight(io, -1);
        this.setPending(item, false);
        this.noteWireIdle();
      }
      /* After the finally: the item must read "not pending" by the time the
       * runner is stepped, or the task whose answer this is stays parked. */
      this.landed();
    },
  },

  // ------------------------------------------------------ PlatformWeb_IO_*

  PlatformWeb_IO_New__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_New: function () {
    const S = TORIRS_WEB_IO;
    const handle = S.nextHandle++;
    S.instances.set(handle, {
      handle: handle,
      configDir: '',
      scriptDir: '',
      transportDown: false,
      /* Raw reference-table containers, and the executor's own decoded copies.
       * Two maps because the two have different owners -- see refTableBytes. */
      refTableBytes: new Map(),
      refTablesOwned: new Map(),
      /* table id -> decoded reference table pointer (or null: the table has
       * none), filled when refTableForMetadata settles. What lets a later
       * group be decoded without awaiting anything. */
      refTablesReady: new Map(),
      /* The login block's reference-table CRCs (archiveCrcsGather): disk
       * table id -> CRC of the container this executor reads for it, for
       * every table the served master lists. Null until the gather has
       * finished, and on a lane that has none to gather. */
      archiveCrcs: null,
      archiveCrcsGather: null,
      /* Owned reference tables a live reload replaced (invalidate). Never
       * freed: a read parked on the old promise may still apply one; a dev
       * lane's cost, a few per RUN, as the client's retired records are. */
      retiredRefTables: [],
      /* disk table id -> how many live reloads have touched it. A read that
       * sees it move under its awaits keeps nothing (cacheReadDecode). */
      tableGen: new Map(),
      decoded: new Map(),
      decodedBytes: 0,
      /* PlatformWeb_IO_SetArchiveBudget's, from RevConfig [memory]; 0 until
       * then, and a cache read before then throws (cacheBudgetsSet). */
      decodedBudget: 0,
      residentBudget: 0,
      /* key -> Promise for a dat2 group being read and decoded right now (see
       * the CACHE branch): concurrent requests share the one decode. */
      decoding: new Map(),
      decodedHits: 0,
      /* Raw containers by "flags|table|archive", most recent last. */
      resident: new Map(),
      residentBytes: 0,
      syncHits: 0,
      /* Mirrors of enum ToriRS_IOKind. Not read from the ABI: the ABI
       * describes the LAYOUT, and these are values -- appending a kind does
       * not move a field, so the two change for different reasons. */
      kinds: {
        NONE: 0, CACHE: 1, CONFIG_FILE: 2, SCRIPT: 3,
        REFERENCE_TABLE: 4, FILE_READ: 5, FILE_WRITE: 6,
        CACHE_PREFETCH: 7, DERIVED_READ: 8, DERIVED_WRITE: 9,
        CACHE_GATHER: 10, MAP_KEY: 11,
      },
      join: function (base, path) {
        return base && base.length ? `${base}/${path}` : path;
      },
      /* Which branch's cache this is, from InitCacheId. Null until it is
       * called, and a cache read before then is a bug rather than a default —
       * see dat2DiskTable. */
      cacheGame: null,
      /* The page supplies the actual IO. Everything above is queue mechanics;
       * this is where bytes come from, and it is deliberately the only part a
       * different host would have to replace. */
      host: Module.torirsHostIO,
    });
    return handle;
  },

  /*
   * CACHE_INVALIDATE reached the IO (main.c registers the provider's archive
   * hook, PlatformWeb_IO_ArchiveInvalidateHook in platform_web_api.c). See
   * TORIRS_WEB_IO.invalidate. Never a silent no-op on a handle this
   * executor did not make.
   */
  PlatformWeb_IO_InvalidateArchive__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_InvalidateArchive: function (px, index, archive) {
    const inst = TORIRS_WEB_IO.instances.get(px);
    if (!inst) { throw new Error(`torirs: cache invalidate on unknown IO handle ${px}`); }
    if (index < 0 || index >= 255) { throw new Error(`torirs: cache invalidate of index ${index}`); }
    if (archive < 0) { throw new Error(`torirs: cache invalidate of archive ${archive}`); }
    TORIRS_WEB_IO.invalidate(inst, index, archive);
  },

  PlatformWeb_IO_SetArchiveBudget__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_SetArchiveBudget: function (px, decodedBytes, residentBytes) {
    const inst = TORIRS_WEB_IO.instances.get(px);
    if (!inst) { throw new Error('PlatformWeb_IO_SetArchiveBudget: no executor ' + px); }
    decodedBytes >>>= 0;
    residentBytes >>>= 0;
    if (!decodedBytes) { throw new Error('PlatformWeb_IO_SetArchiveBudget: decoded budget 0'); }
    if (!residentBytes) { throw new Error('PlatformWeb_IO_SetArchiveBudget: resident budget 0'); }
    inst.decodedBudget = decodedBytes;
    inst.residentBudget = residentBytes;
  },

  PlatformWeb_IO_Free__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_Free: function (px) {
    if (!px) { return; }
    TORIRS_WEB_IO.instances.delete(px);
  },

  /* The browser has no cache directory and no disk handle to be given. These
   * exist so the client's boot reads the same on every platform; a browser
   * simply has nothing to record. */
  PlatformWeb_IO_InitDat2Disk: function (px, disk) {},
  PlatformWeb_IO_InitDat1Disk: function (px, disk) {},

  /*
   * The cache's identity, of which one field is load-bearing here: the game.
   *
   * A dat2 table id is a ROLE on the client's side of the queue and an idx
   * number on the cache's, and which idx a role lives at is a property of the
   * branch. The desktop executor asks the open disk; this one has no disk, so
   * it keeps the game the manifest named and asks rscache directly — see
   * dat2DiskTable.
   */
  PlatformWeb_IO_InitCacheId__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_InitCacheId: function (px, epoch, game, revision, quirks, dir) {
    const inst = TORIRS_WEB_IO.instances.get(px);
    if (!inst) { throw new Error(`torirs: InitCacheId on unknown IO handle ${px}`); }
    inst.cacheGame = game;
    /* A dat2 cache (RSCACHE_EPOCH_DAT2): its reference tables' CRCs, for the
     * login (PlatformWeb_IO_ArchiveCrcs). Kicked, not awaited: the reads are
     * the ones the boot makes anyway, shared through refTableBytes. */
    if (epoch === 2) { TORIRS_WEB_IO.archiveCrcsGather(inst); }
    /* The key store, for a cache whose map locs are encrypted, with the
     * lane's staged xteas.json (platform/platform_map_keys.h). */
    _ToriRS_WebApi_MapKeysInit(epoch, game, revision, quirks, dir);
  },

  /* platform_web_api.c's key store changed square `square`'s key: persist it
   * (the page's store, where the worker reads it). */
  PlatformWeb_MapKeyStore__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_MapKeyStore: function (px, square) {
    const inst = TORIRS_WEB_IO.instances.get(px);
    if (!inst) { return 0; }
    TORIRS_WEB_IO.mapKeyPersist(inst, square);
    return typeof inst.host.writeMapKey === 'function' ? 1 : 0;
  },
  /* The page is served by the file server and reads every stored file relative
   * to its own boot URL, so there is no other server to be named. */
  PlatformWeb_IO_InitIoServer: function (px, host, port) {},

  PlatformWeb_IO_InitConfigPath__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_InitConfigPath: function (px, path) {
    TORIRS_WEB_IO.instances.get(px).configDir = UTF8ToString(path);
  },

  PlatformWeb_IO_InitScriptPath__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_InitScriptPath: function (px, path) {
    TORIRS_WEB_IO.instances.get(px).scriptDir = UTF8ToString(path);
  },

  /*
   * There is no synchronous read on this platform, so there is nothing this
   * can honestly do.
   *
   * It exists because the queue's interface has it and the desktop needs it --
   * a caller that has an answer already may take it without going round the
   * event loop. Here every answer is an await, so refusing is the truthful
   * reply and Process is the only way in.
   */
  PlatformWeb_IO_LoadItem: function (px, item) {
    return -1;
  },

  /*
   * Hand this pass's items to the executor and return.
   *
   * Deliberately NOT async and deliberately not awaited: Process is called
   * from the frame loop, and a Process that waited for its reads would be the
   * frozen tab this whole design exists to avoid. Each item runs on its own,
   * and its `pending` word is how the caller learns when it is finished.
   */
  PlatformWeb_IO_Process__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_Process: function (px, io) {
    const S = TORIRS_WEB_IO;
    const a = S.layout();
    const inst = S.instances.get(px);
    const activeCount = HEAP32[(io + a.activeCountOff) >> 2];

    if (activeCount > 0) {
      S.telemetry.batches++;
      S.telemetry.items += activeCount;
      /* A batch going out onto an idle wire: how long was it idle? Only
       * once something has landed, so the page's own startup is not
       * counted as a stall. */
      if (S.lastLandedAt && S.inflight.size === 0) {
        const gap = performance.now() - S.lastLandedAt;
        S.telemetry.idleMs += gap;
        S.telemetry.idleGaps++;
        if (gap > S.telemetry.maxIdleMs) { S.telemetry.maxIdleMs = gap; }
        S.lastLandedAt = 0;
      }
    }
    if (activeCount > 0 && S.traceOn()) {
      const names = [];
      for (let i = 0; i < activeCount && i < 16; i++) {
        names.push(S.traceName(inst, S.describe(inst, S.batchItem(io, i))));
      }
      S.trace.push(`${performance.now().toFixed(1)} batch n=${activeCount} inflight=${S.inflight.get(io) || 0} ` +
        names.join(' ') + (activeCount > 16 ? ' ...' : ''));
    }
    for (let i = 0; i < activeCount; i++) {
      S.run(inst, io, S.batchItem(io, i));
    }

    /* ToriRS_IOBatch_Reset, done here because the queue expects Process to
     * have consumed the batch by the time it returns. The items themselves
     * stay outstanding -- the batch is what is new THIS pass, not what is
     * unanswered. */
    HEAP32[(io + a.activeCountOff) >> 2] = 0;

    return activeCount;
  },

  /*
   * An answer lands on its own, between turns of the event loop, and clears
   * its item's `pending` as it does; the one thing the pass does here is hand
   * the worker thread's decoded groups to the reads waiting on them.
   */
  PlatformWeb_IO_Pump__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_Pump: function (px) {
    /* The worker thread's decoded groups that have come back. */
    TORIRS_WEB_IO.workerDecodePump();
  },

  /*
   * The frame budget (platform/platform_io_budget.h). The browser's executor
   * keeps the window and the scope, and counts what it decoded on the game
   * thread in the window; what it holds is in TORIRS_WEB_IO.budget.
   */
  PlatformWeb_IO_BudgetWindow__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_BudgetWindow: function (px, budgetUs) {
    TORIRS_WEB_IO.budgetWindow(budgetUs);
  },

  PlatformWeb_IO_BudgetScope__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_BudgetScope: function (px, scope) {
    if (scope !== 0 && scope !== 1 && scope !== 2) { throw new Error(`torirs: io budget scope ${scope}`); }
    const b = TORIRS_WEB_IO.budget;
    const was = b.scope;
    b.scope = scope;
    return was;
  },

  PlatformWeb_IO_Expedite__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_Expedite: function (px, item) {
    if (!item) { throw new Error('torirs: io expedite of a NULL item'); }
    return TORIRS_WEB_IO.budgetExpedite(item) ? 1 : 0;
  },

  /* platform_web_io.h. Synchronous: the gather ran at InitCacheId. */
  PlatformWeb_IO_ArchiveCrcs__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_ArchiveCrcs: function (px, crcPtr, capacity) {
    const inst = TORIRS_WEB_IO.instances.get(px);
    if (!inst) { throw new Error(`torirs: ArchiveCrcs on unknown IO handle ${px}`); }
    if (!crcPtr) { throw new Error('torirs: ArchiveCrcs into NULL'); }
    if (!(capacity > 0)) { throw new Error(`torirs: ArchiveCrcs capacity ${capacity}`); }
    if (!inst.archiveCrcs) {
      if (inst.archiveCrcsGather) {
        console.warn('torirs io: the login CRCs are still being gathered; this login states none');
      }
      return 0;
    }
    let count = 0;
    for (const table of inst.archiveCrcs.keys()) {
      if (table < capacity && table + 1 > count) { count = table + 1; }
    }
    for (let i = 0; i < count; i++) {
      const crc = inst.archiveCrcs.get(i);
      HEAPU32[(crcPtr >> 2) + i] = crc === undefined ? 0 : crc >>> 0;
    }
    return count;
  },

  PlatformWeb_IO_BudgetHeld__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_BudgetHeld: function (px) {
    return TORIRS_WEB_IO.budget.held.length;
  },

  PlatformWeb_IO_BudgetStatsField__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_BudgetStatsField: function (px, field) {
    const s = TORIRS_WEB_IO.budget.stats;
    const fields = [s.windows, s.heldTotal, s.expedited, s.flushed, s.waitUsMax, s.waitWindowsMax,
      s.calls, s.items, s.us, s.callUsMax, s.callItemsMax, TORIRS_WEB_IO.budget.held.length,
      s.plainItems, s.plainUs, s.walkUs];
    if (field < 0 || field >= fields.length) { throw new Error(`torirs: io budget stats field ${field}`); }
    return fields[field];
  },

  /*
   * Everything outstanding, across every queue.
   *
   * The frame loop uses this for PACING (platform_web_host.h): while reads are
   * in flight it runs from the event loop rather than requestAnimationFrame.
   * Answered here because what is outstanding is exactly what this executor is
   * still awaiting -- nothing else in the process knows.
   */
  /*
   * The page's group writes into the persisted store, as a reader on another
   * connection sees them (src/web/torirs_idb.js, writeSerials): returns the
   * serial of the last row queued and writes the one through which every row
   * has committed to *out_committed. 0 and 0 without the store.
   */
  PlatformWeb_StoreWriteSerial: function (outCommitted) {
    const idb = (typeof window !== 'undefined') ? window.ToriRS_IDB : null;
    let queued = 0;
    let committed = 0;
    if (idb && typeof idb.writeSerials === 'function') {
      const w = idb.writeSerials();
      queued = w.queued | 0;
      committed = w.committed | 0;
    }
    HEAP32[outCommitted >> 2] = committed | 0;
    return queued | 0;
  },

  /* Commit the queued group writes now rather than after the batch window. */
  PlatformWeb_StoreFlush: function () {
    const idb = (typeof window !== 'undefined') ? window.ToriRS_IDB : null;
    if (idb && typeof idb.flush === 'function') { idb.flush(); }
  },

  PlatformWeb_PendingTotal__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_PendingTotal: function () {
    let total = 0;
    TORIRS_WEB_IO.inflight.forEach(n => { total += n; });
    return total;
  },

  /*
   * Nothing to pump.
   *
   * There was, when the cache producer was a C state machine that could only
   * advance while somebody called Tick. Both producers are JavaScript now
   * (src/web/torirs_js5.js, src/web/torirs_ondemand.js) and their sockets
   * deliver on their own, so a turn is something the event loop already gives
   * them. Kept because main()'s loop calls it on every platform, and a browser
   * saying "nothing needed" is an answer.
   */
  PlatformWeb_Pump: function () {},

  /*
   * Also nothing. There is no synchronous read anywhere on this platform to
   * suppress -- every answer arrives after an await, which is the design.
   */
  PlatformWeb_SetBlockingReads: function (allowed) {},

  PlatformWeb_IO_ServerReachable__deps: ['$TORIRS_WEB_IO'],
  PlatformWeb_IO_ServerReachable: function (px) {
    const inst = TORIRS_WEB_IO.instances.get(px);
    return inst && inst.transportDown ? 0 : 1;
  },
});
