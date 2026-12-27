/*
 * The JS5 cache producer, in JavaScript.
 *
 * JS5 is how a dat2 cache fills over the network: the client asks for a group
 * by (archive, group) and the server streams back the exact container an idx
 * record would have addressed. In this build the asking is done here rather
 * than in C, for the same reason the platform IO executor is JavaScript -- the
 * transport is a WebSocket, a WebSocket delivers between turns of the event
 * loop, and the language that can wait for that without freezing the tab is
 * this one.
 *
 * What that buys is not just style. The C client is a state machine with
 * explicit connect / handshake-write / handshake-read / request-write /
 * response-read states, partial-read and partial-write bookkeeping, and a
 * pending table to match responses to requests, because it must be able to
 * return to its caller at any point and resume later. Here `await` is that
 * mechanism, so the states become straight-line code and the pending table
 * becomes a Map of promise resolvers -- which is what it always was.
 *
 * ## The protocol, as implemented below
 *
 * Handshake, 21 bytes:      [15][revision:u32][seed0..3:u32]
 *   answered with one status byte; 0 is success. Anything else is a refusal to
 *   serve this revision, which is a configuration mistake rather than something
 *   to retry -- a client asking for a generation the server does not have will
 *   be refused identically forever.
 *
 * Request, 4 bytes:         [urgent ? 1 : 0][archive][group >> 8][group & 0xFF]
 *
 * Response header, 8 bytes: [archive][group:u16][compression][compressed:u32]
 *   then the payload, in 512-byte blocks. Every block after the first begins
 *   with a 0xFF marker byte that is NOT part of the payload -- the header
 *   occupies the first 8 bytes of the first block, so the first block carries
 *   504 payload bytes and each one after it carries 511.
 *
 * The container handed back is what the cache stores and what rscache decodes:
 * [compression][compressed:u32]( [uncompressed:u32] if compressed )[payload].
 * Bytes are never decoded here -- compressed and XTEA-encrypted groups are
 * passed through exactly as received, because validating them is the cache
 * format's job and doing it twice in two languages is how the two disagree.
 */

(function () {
  'use strict';

  const HANDSHAKE_BYTES = 21;
  const RESPONSE_HEADER_BYTES = 8;
  const NETWORK_BLOCK_BYTES = 512;
  const COMPRESSION_NONE = 0;
  const COMPRESSION_GZIP = 2;

  /** The pause before re-dialling a server that has answered before, doubled
   *  per failed attempt up to the ceiling. */
  const RECONNECT_FIRST_MS = 250;
  const RECONNECT_MAX_MS = 5000;
  /** How long one step of a connection attempt -- the socket opening, the
   *  handshake's answer -- may take before it is given up and tried again.
   *  A connect once hung 29 s before the browser reported it (2026-12-13);
   *  a healthy one takes a round trip. */
  const CONNECT_STEP_TIMEOUT_MS = 2000;

  /** The master index: archive 255 addresses the reference tables, and 255/255
   *  is the index OF those tables. */
  const MASTER_ARCHIVE = 255;

  /*
   * CRC-32 (the zlib polynomial), for the one check this file makes of a
   * stored container: does it still match its reference table? The same
   * check, over the same span, as the native client's (js5.c,
   * RSCache_Crc32Buffer over the container without its version trailer).
   */
  const CRC_TABLE = (() => {
    const table = new Uint32Array(256);
    for (let n = 0; n < 256; n++) {
      let c = n;
      for (let k = 0; k < 8; k++) { c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); }
      table[n] = c >>> 0;
    }
    return table;
  })();

  function crc32(bytes, length) {
    let c = 0xFFFFFFFF;
    for (let i = 0; i < length; i++) { c = CRC_TABLE[(c ^ bytes[i]) & 0xFF] ^ (c >>> 8); }
    return (c ^ 0xFFFFFFFF) >>> 0;
  }

  /* The container's own length -- [compression][compressed:u32]
   * ([uncompressed:u32])[payload] -- without any version trailer a store
   * may carry; -1 when the bytes are too short to say. */
  function containerLength(bytes) {
    if (!bytes || bytes.length < 5) { return -1; }
    const compressed = ((bytes[1] << 24) | (bytes[2] << 16) | (bytes[3] << 8) | bytes[4]) >>> 0;
    const total = (bytes[0] === COMPRESSION_NONE ? 5 : 9) + compressed;
    return total <= bytes.length ? total : -1;
  }

  /* The CRC a reference table lists for these bytes, or -1 (unreadable). */
  function containerCrc(bytes) {
    const length = containerLength(bytes);
    return length < 0 ? -1 : crc32(bytes, length);
  }

  /* One table's (CRC, version) out of the master index, or null when the
   * master does not list it. The layout #tablesPresent reads. */
  function masterEntry(master, table) {
    if (!master || master[0] !== COMPRESSION_NONE || master.length < 5) { return null; }
    const at = 5 + table * 8;
    if (at + 8 > master.length) { return null; }
    const u32 = i => ((master[i] << 24) | (master[i + 1] << 16) | (master[i + 2] << 8) | master[i + 3]) >>> 0;
    const crc = u32(at);
    const version = u32(at + 4);
    return crc === 0 && version === 0 ? null : { crc, version };
  }

  /* Which tables a master index lists, as a Set; null when it does not read
   * as a master (see #tablesPresent). */
  function parseTablesPresent(master) {
    if (!master || master[0] !== COMPRESSION_NONE || master.length < 5) {
      return null;
    }
    const payload = master.subarray(5);
    const present = new Set();
    for (let i = 0; i + 8 <= payload.length; i += 8) {
      let empty = true;
      for (let b = 0; b < 8; b++) {
        if (payload[i + b] !== 0) { empty = false; break; }
      }
      if (!empty) { present.add(i / 8); }
    }
    return present;
  }

  /* A clock for the wire stats. `performance` is the page's; a test harness
   * evaluating this file in a bare context has only Date. */
  const nowMs = () => (typeof performance !== 'undefined' ? performance.now() : Date.now());

  /*
   * A byte sink that reassembles JS5 responses.
   *
   * Kept separate from the socket because it is the one piece with real state:
   * a WebSocket message boundary has nothing to do with a block boundary or a
   * response boundary, so bytes must be consumable in whatever sizes arrive.
   */
  class ResponseReader {
    constructor(onComplete) {
      this.onComplete = onComplete;
      this.reset();
    }

    reset() {
      this.header = new Uint8Array(RESPONSE_HEADER_BYTES);
      this.headerSize = 0;
      this.data = null;
      this.position = 0;
      this.blockPosition = 0;
    }

    /** Begin a response once its 8-byte header is complete. */
    begin() {
      const archive = this.header[0];
      const group = (this.header[1] << 8) | this.header[2];
      const compression = this.header[3];
      const compressedSize =
        ((this.header[4] << 24) | (this.header[5] << 16) |
         (this.header[6] << 8) | this.header[7]) >>> 0;

      if (compression > COMPRESSION_GZIP) {
        throw new Error(`js5: unknown compression ${compression} for ${archive}/${group}`);
      }

      /* An uncompressed container carries only its compressed length; a
       * compressed one carries the uncompressed length as well. */
      const headerSize = compression === COMPRESSION_NONE ? 5 : 9;
      const total = headerSize + compressedSize;

      this.data = new Uint8Array(total);
      this.data[0] = compression;
      this.data.set(this.header.subarray(4, 8), 1);
      this.position = 5;
      /* The header consumed the first 8 bytes of this block. */
      this.blockPosition = RESPONSE_HEADER_BYTES;
      this.archive = archive;
      this.group = group;

      if (this.position === this.data.length) { this.finish(); }
    }

    finish() {
      const done = { archive: this.archive, group: this.group, bytes: this.data };
      this.reset();
      this.onComplete(done);
    }

    /** Consume one arrival, whatever size it happens to be. */
    push(chunk) {
      let at = 0;
      while (at < chunk.length) {
        if (!this.data) {
          const take = Math.min(RESPONSE_HEADER_BYTES - this.headerSize, chunk.length - at);
          this.header.set(chunk.subarray(at, at + take), this.headerSize);
          this.headerSize += take;
          at += take;
          if (this.headerSize === RESPONSE_HEADER_BYTES) {
            this.headerSize = 0;
            this.begin();
          }
          continue;
        }

        if (this.blockPosition === NETWORK_BLOCK_BYTES) {
          if (chunk[at++] !== 0xFF) { throw new Error('js5: missing block marker'); }
          this.blockPosition = 1;
          if (at === chunk.length) { continue; }
        }

        const take = Math.min(
          this.data.length - this.position,
          NETWORK_BLOCK_BYTES - this.blockPosition,
          chunk.length - at);
        this.data.set(chunk.subarray(at, at + take), this.position);
        this.position += take;
        this.blockPosition += take;
        at += take;
        if (this.position === this.data.length) { this.finish(); }
      }
    }
  }

  class Js5Client {
    constructor(host, port, revision, url) {
      this.host = host;
      this.port = port;
      this.revision = revision;
      /* A complete socket URL beats host:port. Behind a TLS-terminating
       * reverse proxy the server is reached by a path (wss://host/x/ws), and
       * that is the same socket the game uses: the server picks JS5 or game
       * off the first byte, so one upgrade route serves both. */
      this.url = url || null;
      this.socket = null;
      /* key -> {resolve, reject}. What the C client called its in-flight table;
       * here the continuation IS the promise. */
      this.pending = new Map();
      this.readyPromise = null;
      this.failed = null;
      /* True between a completed handshake and the socket dropping. A request
       * made while it is false waits for ready(), and #connect sends it. */
      this.online = false;
      /* Sockets lost after a good handshake. Each one is reconnected, on the
       * spot if requests are outstanding and otherwise on the next request:
       * an idle title screen outlives any proxy's or server's idle timeout,
       * and a drop there is not an outage. */
      this.drops = 0;
      /* Handshakes the server has accepted, and attempts that found it
       * not answering (see #connectUntilAnswered). */
      this.handshakes = 0;
      this.retries = 0;
      /* Why the last attempt to connect failed, while no handshake has
       * landed since: the server is not answering (JS5 DOWN on the status
       * line). Null once one does. */
      this.down = null;
      /* The master index, parsed into "which tables exist" — see
       * #tablesPresent. One request per session. */
      this.tablesPromise = null;
      /* The master itself, kept with it (masterIndex). */
      this.masterPromise = null;
      this.bytesReceived = 0;
      this.groupsReceived = 0;
      /* The wire, measured: how long each group took from request to last
       * byte, how many were out at the most, and when the first and last
       * bytes of the session arrived -- what says whether the SERVER or the
       * asking is the slow half. */
      this.groupsSent = 0;
      this.latencyMs = 0;
      this.maxLatencyMs = 0;
      this.maxPending = 0;
      this.firstByteAt = 0;
      this.lastByteAt = 0;

      /*
       * Live reloads (invalidateArchive). One re-prime runs at a time, in
       * the order asked: `reprimeChain` is the last one queued. `reprimeGates`
       * names, per index, the latest re-prime queued for it; a request for
       * that index (its groups or 255/<index>) waits until no gate is left,
       * and a request for the master waits while any re-prime is queued
       * (`reprimesActive`), so nothing outside the re-prime is answered from
       * the expectation it is replacing.
       */
      this.reprimeChain = Promise.resolve();
      this.reprimeGates = new Map();
      this.reprimesActive = 0;
      this.reprimes = 0;

      /*
       * A test knob: hold every answer for this many milliseconds before it
       * is handed on, so a loopback server behaves like one a continent
       * away. ?js5_delay=80 on the page. Chrome's own network throttling
       * does not reach a WebSocket, which is why this exists here.
       */
      this.delayMs = 0;
      this.reader = new ResponseReader(done => {
        if (this.delayMs > 0) {
          setTimeout(() => this.#deliver(done), this.delayMs);
          return;
        }
        this.#deliver(done);
      });
    }

    #deliver(done) {
      {
        const key = (done.archive << 16) | done.group;
        const waiter = this.pending.get(key);
        const now = nowMs();
        this.bytesReceived += done.bytes.length;
        this.groupsReceived++;
        if (!this.firstByteAt) { this.firstByteAt = now; }
        this.lastByteAt = now;
        if (waiter) {
          this.pending.delete(key);
          const took = now - waiter.sentAt;
          this.latencyMs += took;
          if (took > this.maxLatencyMs) { this.maxLatencyMs = took; }
          waiter.resolve(done.bytes);
        }
        /* A response nobody is waiting for is dropped rather than treated as a
         * protocol error: a request can be abandoned while its bytes are in
         * flight, and the server is not wrong to have finished sending. */
      }
    }

    /** Connected and past the handshake. Idempotent; every caller awaits the
     *  same attempt rather than opening a second socket. */
    ready() {
      return this.readyPromise || (this.readyPromise = this.#connectUntilAnswered());
    }

    /*
     * Connect, and keep connecting until the server answers.
     *
     * A server that refuses the socket is restarting, or not up yet, or the
     * network blinked, and failing then was the bug: every waiter was
     * rejected, every later request threw, and the session ran on for good
     * with whatever the database already held -- an interface with half its
     * sprites, a world map with grey regions -- although the server was back
     * two seconds later. So the outstanding requests stay registered, and the
     * attempt repeats with a growing pause until a handshake lands, when
     * #connect re-sends all of them. The status line says JS5 DOWN meanwhile
     * (stats().down). A refused revision is permanent either way.
     *
     * That holds for a server this session has never reached as well. It
     * used to fail at once, on the theory that it was an outage or a wrong
     * address; but a deploy restarts the game server (about 15 s to load its
     * content) and every page reloads into that window on a cold cache, and
     * failing there left the boot with no reference tables at all: the
     * config store's gather then had nothing to build from and the client
     * aborted (2026-12-01). Waiting is what the boot needs: every read stays
     * outstanding, and the boot carries on, the same boot as one that found
     * the server up, the moment it answers.
     */
    async #connectUntilAnswered() {
      for (let attempt = 0; ; attempt++) {
        try {
          const ready = await this.#connect();
          this.down = null;
          return ready;
        } catch (err) {
          if (this.failed) { throw this.failed; }
          const waitMs = Math.min(RECONNECT_MAX_MS, RECONNECT_FIRST_MS << Math.min(attempt, 5));
          this.retries++;
          this.down = err.message;
          console.warn(`js5: ${err.message}; retrying in ${waitMs} ms ` +
            `(${this.pending.size} outstanding)`);
          await new Promise(resolve => setTimeout(resolve, waitMs));
        }
      }
    }

    /* One attempt. Rejects with a plain error on anything transient and
     * leaves the verdict to #connectUntilAnswered; fails the client itself
     * only for a refusal, which no retry can change. */
    async #connect() {
      const url = this.url || `ws://${this.host}:${this.port}/`;
      const socket = new WebSocket(url);
      socket.binaryType = 'arraybuffer';
      this.socket = socket;

      const step = (what, body) => new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
          try { socket.close(); } catch (err) { /* already gone */ }
          reject(new Error(`the JS5 server at ${url} did not ${what} in ${CONNECT_STEP_TIMEOUT_MS} ms`));
        }, CONNECT_STEP_TIMEOUT_MS);
        body(value => { clearTimeout(timer); resolve(value); }, err => { clearTimeout(timer); reject(err); });
      });
      await step('open', (resolve, reject) => {
        socket.onopen = resolve;
        socket.onerror = () => reject(new Error(`cannot reach the JS5 server at ${url}`));
      });

      /*
       * The handshake's reply is a single byte, and it arrives before any
       * response bytes. Read it with a one-shot handler, then hand the socket
       * to the reassembler -- rather than teaching the reassembler about a
       * state it sees exactly once.
       */
      const status = await step('answer the handshake', (resolve, reject) => {
        socket.onmessage = ev => resolve(new Uint8Array(ev.data)[0]);
        socket.onclose = () => reject(new Error('the JS5 server closed during the handshake'));
        socket.send(this.#handshake());
      });

      if (status !== 0) {
        socket.close();
        throw this.#fail(
          `the JS5 server refused revision ${this.revision} (status ${status}). ` +
          'That is a configuration mismatch, not a transient failure.');
      }
      this.handshakes++;

      socket.onmessage = ev => {
        try {
          this.reader.push(new Uint8Array(ev.data));
        } catch (err) {
          this.#fail(err.message);
        }
      };
      socket.onclose = () => this.#dropped(socket, 'the JS5 server closed the connection');
      socket.onerror = () => this.#dropped(socket, 'the JS5 connection failed');
      this.online = true;
      /* Everything registered while there was no socket -- a first request,
       * or the requests in flight when the previous socket dropped -- goes
       * out now. A group request is idempotent, so a re-send can only cost
       * one duplicate answer, which the reassembler drops. */
      for (const waiter of this.pending.values()) { this.#send(waiter); }
      return this;
    }

    /*
     * The socket went away after a good handshake.
     *
     * Not a failure: the next request reconnects, and if requests are
     * outstanding the reconnect starts now and re-sends them. The old
     * socket's error and close both land here, so the identity check keeps
     * the second one from tearing down the replacement.
     */
    #dropped(socket, message) {
      if (socket !== this.socket || this.failed) { return; }
      this.drops++;
      this.online = false;
      this.socket = null;
      this.readyPromise = null;
      this.reader.reset();
      console.warn(`js5: ${message}; reconnecting ` +
        (this.pending.size ? `now (${this.pending.size} outstanding)` : 'on the next request'));
      if (this.pending.size) { this.ready().catch(() => {}); }
    }

    #send(waiter) {
      try {
        this.socket.send(waiter.request);
      } catch (err) {
        this.#dropped(this.socket, err.message);
      }
    }

    #handshake() {
      const out = new Uint8Array(HANDSHAKE_BYTES);
      const view = new DataView(out.buffer);
      out[0] = 15;
      view.setUint32(1, this.revision >>> 0);
      /* Seeds are zero: this client neither encrypts nor is asked to prove
       * anything by them, and the reference implementation sends whatever it
       * was seeded with. A server that checked would reject every client. */
      return out;
    }

    /*
     * Fail everything outstanding, once.
     *
     * A dead socket is one condition, not one per request: without this each
     * waiter would hang forever, and the task that queued the read would park
     * with nothing to say why.
     */
    #fail(message) {
      const err = new Error(`js5: ${message}`);
      err.torirsUnreachable = true;
      if (!this.failed) {
        this.failed = err;
        this.pending.forEach(w => w.reject(err));
        this.pending.clear();
      }
      return this.failed;
    }

    /**
     * One group's raw container.
     *
     * `urgent` is the protocol's own priority bit: a read the client is blocked
     * on jumps the background fill. Two callers asking for the same group share
     * one request and one answer, because the server would send the same bytes
     * twice and the second copy has nowhere to go.
     */
    async group(archive, group, urgent = true) {
      if (this.failed) { throw this.failed; }
      for (;;) {
        /* A live reload of this index is re-priming: wait for it, so the
         * answer is read against the new master and reference table. */
        for (let gate = this.#gateFor(archive, group); gate; gate = this.#gateFor(archive, group)) {
          await gate.catch(() => null);
        }
        await this.ready();

        /*
         * Anything belonging to a table the master index does not list is
         * answered here, because the protocol cannot answer it at all -- see
         * #tablesPresent. That is the reference table 255/<table> and equally
         * any group inside it: the client addresses some groups without
         * having read a reference table first, so gating only the table
         * would move the hang one request along rather than remove it.
         */
        if (archive !== MASTER_ARCHIVE || group !== MASTER_ARCHIVE) {
          const table = archive === MASTER_ARCHIVE ? group : archive;
          const present = await this.#tablesPresent();
          if (present && !present.has(table)) { return null; }
        }
        /* Asked again after the awaits above: a live reload queued while
         * they ran must see this request wait, not slip in ahead of its
         * master. #request registers before it awaits anything. */
        if (!this.#gateFor(archive, group)) { break; }
      }
      return await this.#request(archive, group, urgent);
    }

    /* What a request for (archive, group) waits on, or null. */
    #gateFor(archive, group) {
      const table = archive === MASTER_ARCHIVE ? group : archive;
      if (table === MASTER_ARCHIVE) { return this.reprimesActive > 0 ? this.reprimeChain : null; }
      return this.reprimeGates.get(table) || null;
    }

    /*
     * One request on the wire, shared with any identical one outstanding.
     * No gate and no master check: group() makes those, and the re-prime
     * calls this directly because it is what the gates are waiting for.
     */
    async #request(archive, group, urgent = true) {
      if (this.failed) { throw this.failed; }
      const key = (archive << 16) | group;
      const existing = this.pending.get(key);
      if (existing) { return await existing.promise; }

      let resolve, reject;
      const promise = new Promise((res, rej) => { resolve = res; reject = rej; });
      const request = new Uint8Array(4);
      request[0] = urgent ? 1 : 0;
      request[1] = archive & 0xFF;
      request[2] = (group >> 8) & 0xFF;
      request[3] = group & 0xFF;
      const waiter = { resolve, reject, promise, request, sentAt: nowMs() };
      /* Registered before the send, so a socket lost between here and the
       * answer re-sends it from #connect instead of losing it. */
      this.pending.set(key, waiter);
      this.groupsSent++;
      if (this.pending.size > this.maxPending) { this.maxPending = this.pending.size; }
      if (this.online) { this.#send(waiter); }
      else { await this.ready(); }
      return await promise;
    }

    /** The master index: the (CRC, version) of every reference table.
     *  Asked once per session and kept; a live reload's re-prime replaces it
     *  with the master it asked (#reprime). */
    /** The master index as the page was handed it (the session service's
     *  /boot-start asks its cache server): checking a stored reference table
     *  then needs no socket. Taken only before anything asked for it. */
    seedMaster(bytes) {
      if (!this.masterPromise && bytes && bytes.length >= 5) { this.masterPromise = Promise.resolve(bytes); }
    }

    masterIndex() {
      if (!this.masterPromise) {
        this.masterPromise = this.group(MASTER_ARCHIVE, MASTER_ARCHIVE).catch(err => {
          this.masterPromise = null;
          throw err;
        });
      }
      return this.masterPromise;
    }

    /**
     * Is `bytes`, a stored 255/<table>, the reference table the server
     * serves? Its container's CRC against the served master's entry, the
     * test #reprime makes of a stored table. False also when the master no
     * longer lists the table; true when the master does not read as one
     * (nothing to hold it to).
     */
    async referenceServed(table, bytes) {
      const master = await this.masterIndex();
      if (!master || master[0] !== COMPRESSION_NONE || master.length < 5) { return true; }
      const entry = masterEntry(master, table);
      return !!entry && containerCrc(bytes) === entry.crc;
    }

    /**
     * Which reference tables the server actually holds. Asked once, kept.
     *
     * This is the only container this file looks inside, and the exception
     * earns itself: JS5 HAS NO REPLY FOR "no such group". A server that holds
     * one sends bytes and a server that does not sends nothing, so a request
     * for an absent table is a promise that never settles -- the client sits
     * on a boot bar with a healthy socket and a server that logs the miss and
     * carries on. Every cache has absent tables: `cache.osrs239` stops at
     * archive 24, and the client asks for 31.
     *
     * The native lane has this same list under another name -- its metadata
     * prime validates every table against this index before a task may ask for
     * one (docs/archive/2026-08/JS5_INCREMENTAL_CACHE.md). That barrier is gone on this lane,
     * so the gate lives here or nowhere.
     *
     * Format: the master index is stored uncompressed, so its payload begins
     * after the 5-byte container header and is one (CRC, version) pair per
     * archive, in archive order. Zero for both means the cache does not hold
     * that table; past the end means the same thing. Anything that does not
     * read that way returns null, which opens the gate rather than guessing --
     * a request that might be answerable is better than a boot refused on a
     * container this file declined to understand.
     */
    async #tablesPresent() {
      if (!this.tablesPromise) {
        this.tablesPromise = (async () => parseTablesPresent(await this.masterIndex()))();
      }
      return await this.tablesPromise;
    }

    /** One table's reference table. */
    async referenceTable(table) {
      return await this.group(MASTER_ARCHIVE, table);
    }

    /**
     * The server rewrote archive `archive` of index `index` (a live reload's
     * CACHE_INVALIDATE): re-prime the index. The web half of
     * Js5ClientInvalidateArchive (src/js5/js5.c), step for step:
     *
     *   1. Requests of the index already outstanding (and the master) carry
     *      the old expectation: they are taken out of the pending table and
     *      parked, and when one of them was already on the wire the socket
     *      is dropped and reopened, so no old answer can land against a
     *      re-asked key. Everything else outstanding is re-sent on the new
     *      socket, as after any drop.
     *   2. A fresh 255/255. The server re-checks its cache on every master
     *      request (js5_server Js5ServerCacheLoad), so it is asked first.
     *   3. 255/<index> when the stored reference table no longer matches the
     *      master's entry for it (or there is none stored).
     *   4. Every stored group of the index checked against the new table by
     *      its container's CRC; a group whose CRC moved is fetched and
     *      overwritten in the store, the rest stay. A group the new table
     *      does not list is left alone (the executor never reads one).
     *   5. The new reference table stored, the parked requests answered from
     *      the new state, the gate lifted.
     *
     * `opts.store` is the host's database for this index ({ids, get, put,
     * getReference, putReference}); `opts.decodeReference(bytes)` gives the
     * listing id -> {crc, version} (null: every stored group is re-fetched);
     * `opts.log(line)` prints each fetch under TORIRS_CACHE_INVALIDATE_DEBUG,
     * in the native client's words. Re-primes are serialised: one asked
     * while another runs starts when it is done, so the second always reads
     * a master asked after the first finished. Resolves to {master,
     * reference, refetched}.
     */
    invalidateArchive(index, opts) {
      if (!(index >= 0 && index < MASTER_ARCHIVE)) {
        throw new Error(`js5: invalidateArchive of index ${index}`);
      }
      if (this.failed) { return Promise.reject(this.failed); }
      const options = opts || {};
      this.reprimesActive++;
      const run = this.reprimeChain.catch(() => null).then(() => this.#reprime(index, options));
      this.reprimeChain = run;
      this.reprimeGates.set(index, run);
      const settle = () => {
        this.reprimesActive--;
        if (this.reprimeGates.get(index) === run) { this.reprimeGates.delete(index); }
      };
      run.then(settle, settle);
      return run;
    }

    async #reprime(index, opts) {
      const log = opts.log || null;
      const store = opts.store || null;
      this.reprimes++;

      /* 1. Park what was asked against the old expectation. */
      const parked = [];
      for (const [key, waiter] of Array.from(this.pending)) {
        const archive = key >>> 16;
        const group = key & 0xFFFF;
        const table = archive === MASTER_ARCHIVE ? group : archive;
        if (table !== index && table !== MASTER_ARCHIVE) { continue; }
        this.pending.delete(key);
        parked.push({ archive, group, waiter });
      }
      if (parked.length > 0 && this.online) { this.#reopen(); }

      let master = null;
      let reference = null;
      const refetched = [];
      try {
        /* 2. The master, asked after the rewrite. */
        master = await this.#request(MASTER_ARCHIVE, MASTER_ARCHIVE);
        if (log) { log(`cache invalidate: js5 fetched 255/255 (${master ? master.length : 0} bytes)`); }
        this.tablesPromise = Promise.resolve(parseTablesPresent(master));
        this.masterPromise = Promise.resolve(master);

        /* 3. The reference table, when the stored one is not the master's. */
        const entry = masterEntry(master, index);
        if (entry) {
          const held = store ? await store.getReference() : null;
          if (held && containerCrc(held) === entry.crc) {
            reference = held;
          } else {
            reference = await this.#request(MASTER_ARCHIVE, index);
            if (log) { log(`cache invalidate: js5 fetched 255/${index} (${reference ? reference.length : 0} bytes)`); }
          }
        }

        /* 4. Every stored group against the new table. */
        if (reference && store) {
          const listing = opts.decodeReference ? opts.decodeReference(reference) : null;
          const ids = await store.ids();
          await Promise.all(ids.map(async id => {
            const held = await store.get(id);
            if (!held) { return; }
            const want = listing ? listing.get(id) : null;
            if (listing && !want) { return; }
            if (want && containerCrc(held) === want.crc) { return; }
            const fresh = await this.#request(index, id);
            if (!fresh) { return; }
            if (want && containerCrc(fresh) !== want.crc) {
              console.warn(`js5: ${index}/${id} does not match its new reference table ` +
                `(crc ${containerCrc(fresh)} != ${want.crc}); stored anyway, as served`);
            }
            if (log) { log(`cache invalidate: js5 fetched ${index}/${id} (${fresh.length} bytes)`); }
            await store.put(id, fresh);
            refetched.push(id);
          }));
          /* 5. The table last: a tab closed mid-way keeps the old table
           * beside the groups it describes rather than the reverse. */
          await store.putReference(reference);
        }
      } catch (err) {
        for (const p of parked) { p.waiter.reject(err); }
        throw err;
      }

      /* 5. The parked requests, answered from the new state. */
      for (const p of parked) {
        if (p.archive === MASTER_ARCHIVE && p.group === MASTER_ARCHIVE) {
          p.waiter.resolve(master);
        } else if (p.archive === MASTER_ARCHIVE && p.group === index && reference) {
          p.waiter.resolve(reference);
        } else {
          this.#request(p.archive, p.group).then(p.waiter.resolve, p.waiter.reject);
        }
      }
      refetched.sort((a, b) => a - b);
      return { master, reference, refetched };
    }

    /*
     * Drop the socket on purpose and let the next request reconnect: what a
     * drop does (#dropped), without counting one or warning. The old
     * socket's handlers are detached first, so a partial answer still
     * arriving on it is never read.
     */
    #reopen() {
      const old = this.socket;
      this.online = false;
      this.socket = null;
      this.readyPromise = null;
      this.reader.reset();
      if (old) {
        old.onmessage = null;
        old.onclose = null;
        old.onerror = null;
        try { old.close(); } catch (err) { /* already closing */ }
      }
      if (this.pending.size) { this.ready().catch(() => {}); }
    }

    stats() {
      return {
        groups: this.groupsReceived,
        sent: this.groupsSent,
        bytes: this.bytesReceived,
        inflight: this.pending.size,
        maxInflight: this.maxPending,
        avgLatencyMs: this.groupsReceived ? this.latencyMs / this.groupsReceived : 0,
        maxLatencyMs: this.maxLatencyMs,
        /* Bytes per second over the span the wire was actually delivering. */
        wireBytesPerSec: this.lastByteAt > this.firstByteAt
          ? this.bytesReceived * 1000 / (this.lastByteAt - this.firstByteAt) : 0,
        drops: this.drops,
        reprimes: this.reprimes,
        retries: this.retries,
        failed: this.failed ? this.failed.message : null,
        down: this.down,
      };
    }
  }

  window.ToriRS_CreateJs5 = function (host, port, revision, url) {
    return new Js5Client(host, port, revision, url);
  };
})();
