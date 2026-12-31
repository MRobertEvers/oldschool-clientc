/*
 * maped_wire.mjs -- a page's own connection to the torirsmaped daemon, for
 * the Script panel (script_panel.mjs).
 *
 * The panel is one more CLIENT of the editor server, as torirs_maped.h says a
 * command panel is: it opens text documents, sends its edits as TEXT_SPLICE
 * commands, and applies the server's FACT_CMD broadcasts -- its own echoes and
 * every other window's edits alike. Dirty state, undo and saving stay the
 * server's: the same documents SAVE_ALL and RUN read.
 *
 * Why its own connection and not the canvas's: the wasm client reaches the
 * daemon through synchronous XHRs inside C calls (editor/editor_host_remote.c),
 * and a frame between them is the only time the page runs. A panel that went
 * through the wasm would need a C relay for every message and would wait on
 * the canvas's frame rate; this one is plain JavaScript on the same /maped/
 * proxy (src/ioserver/io_maped_proxy.c), with its own proxy session. Nothing
 * here assumes it is the only session: every connection is its own proxy id.
 *
 * Transport: POST <base>/open?port=N answers a session id; POST
 * <base>/io?s=ID&wait=0 writes the body to the daemon and answers whatever the
 * daemon said since. One request is in flight at a time (that is what keeps
 * the bytes in order), and the polls use wait=0: the proxy serves one request
 * at a time on io_server's worker thread, and a held wait would stall the
 * canvas's synchronous XHR behind it.
 *
 * Wire (torirs_maped.h, little-endian): [u32 type][u32 length][payload];
 * strings are u32 length + bytes.
 */

export const REQ = {
  HELLO: 1, CMD: 10, UNDO: 11, REDO: 12, STROKE: 13, SAVE_ALL: 14,
  DOC_OPEN: 17, DOC_CLOSE: 18, SAVE: 19, BYE: 8, LINKS: 23, SUBMIT: 60
};
export const FACT = {
  HELLO: 129, STATUS: 132, CMD: 136, SAVED: 137, STATE: 138, DOC_TEXT: 139, LINKS: 141, SUBMIT: 181
};
/** TORIRSMAPED_CAP_* bits FACT_HELLO v2 reports (torirs_maped.h). */
export const CAP = { LINKS: 16384 };
/** enum ToriRSMapEdLinksOp (torirs_maped_links.h). */
export const LINKS_OP = { ENTITY: 1, CONFIG: 2, SPAWNS: 3, TILE: 4, PLAN_ADD: 5, PLAN_COPY: 6, MAKE_COPY: 7 };
/** enum ToriRSMapEdCopyStatus. */
export const COPY = { OK: 0, ALREADY: 1, REFUSED: 2 };
/** enum ToriRSMapEdSubmitScope / State / Outcome (torirs_maped_build.h). */
export const SUBMIT_SCOPE = { EVERYTHING: 0, SCRIPTS: 1 };
export const SUBMIT_STATE = ['', 'queued', 'building', 'applying', 'done', 'superseded', 'cancelled'];
export const SUBMIT_OUTCOME = ['', 'live', 'restart needed', 'failed', 'no change', 'handed back'];
/** enum Editor_DocKind */
export const DOC = { SQUARE: 0, SPAWN: 1, CFG: 2, IFACE: 3, TEXT: 4 };
/** enum Editor_CmdKind */
export const CMD_TEXT_SPLICE = 8;
/** enum EditorHost_Status */
export const STATUS = ['ok', 'absent', 'io error', 'locked', 'build failed', 'refused', 'unsupported', 'busy', 'frozen'];
/** EDITOR_CMD_SPLICE_MAX: before and after together, in bytes. */
export const SPLICE_MAX = 1024;
const ROLE_CONTROLLER = 2;
const PROTO_VERSION = 2;

const enc = new TextEncoder();
const dec = new TextDecoder();

/* ---- bytes ---------------------------------------------------------------- */

export class Writer {
  constructor() { this.parts = []; this.length = 0; }
  u32(v) {
    const b = new Uint8Array(4);
    new DataView(b.buffer).setUint32(0, v >>> 0, true);
    return this.bytes(b);
  }
  bytes(b) { this.parts.push(b); this.length += b.length; return this; }
  string(s) { const b = typeof s === 'string' ? enc.encode(s) : s; this.u32(b.length); return this.bytes(b); }
  done() {
    const out = new Uint8Array(this.length);
    let at = 0;
    for (const p of this.parts) { out.set(p, at); at += p.length; }
    return out;
  }
}

export class Reader {
  constructor(bytes) {
    this.b = bytes;
    this.v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    this.at = 0;
    this.bad = false;
  }
  u32() {
    if (this.at + 4 > this.b.length) { this.bad = true; return 0; }
    const v = this.v.getUint32(this.at, true);
    this.at += 4;
    return v;
  }
  raw(n) {
    if (this.at + n > this.b.length) { this.bad = true; return new Uint8Array(0); }
    const out = this.b.subarray(this.at, this.at + n);
    this.at += n;
    return out;
  }
  string() { return dec.decode(this.raw(this.u32())); }
}

export function frame(type, payload) {
  return new Writer().u32(type).u32(payload ? payload.length : 0).bytes(payload || new Uint8Array(0)).done();
}

/** Split a byte stream into whole frames; returns [frames, leftover]. */
export function splitFrames(bytes) {
  const frames = [];
  let at = 0;
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  while (at + 8 <= bytes.length) {
    const type = view.getUint32(at, true);
    const length = view.getUint32(at + 4, true);
    if (at + 8 + length > bytes.length) { break; }
    frames.push({ type, payload: bytes.subarray(at + 8, at + 8 + length) });
    at += 8 + length;
  }
  return [frames, bytes.subarray(at)];
}

/** One TEXT_SPLICE in the v2 command encoding (ToriRSMapEd_CmdEncode). */
export function encodeSplice(kind, key, offset, before, after) {
  const b = typeof before === 'string' ? enc.encode(before) : before;
  const a = typeof after === 'string' ? enc.encode(after) : after;
  if (b.length + a.length > SPLICE_MAX) {
    throw new Error(`maped_wire: a splice carries ${b.length + a.length} bytes, more than ${SPLICE_MAX}`);
  }
  const payload = new Writer().u32(offset).u32(b.length).u32(a.length).bytes(b).bytes(a).done();
  return new Writer().u32(kind).string(key).u32(CMD_TEXT_SPLICE).u32(1).u32(1)
    .u32(payload.length).bytes(payload).done();
}

/** A FACT_CMD body: { seq, direction, kind, key, cmdKind, splice? }. */
export function decodeFactCmd(payload) {
  const r = new Reader(payload);
  const out = { seq: r.u32(), direction: r.u32(), kind: r.u32(), key: r.string(), cmdKind: r.u32() };
  r.u32(); /* has_before */
  r.u32(); /* has_after */
  const body = r.raw(r.u32());
  if (out.cmdKind === CMD_TEXT_SPLICE && !r.bad) {
    const s = new Reader(body);
    const offset = s.u32();
    const bl = s.u32();
    const al = s.u32();
    const before = s.raw(bl);
    const after = s.raw(al);
    if (!s.bad) { out.splice = { offset, before, after }; }
  }
  out.bad = r.bad;
  return out;
}

export function decodeDocText(payload) {
  const r = new Reader(payload);
  const out = { status: r.u32(), kind: r.u32(), key: r.string(), storage: r.string(), dirty: r.u32() };
  const parts = r.u32();
  out.parts = [];
  for (let i = 0; i < parts && !r.bad; i++) {
    const sizePlus = r.u32();
    out.parts.push(sizePlus === 0 ? null : r.raw(sizePlus - 1));
  }
  out.bad = r.bad;
  return out;
}

export function decodeSaved(payload) {
  const r = new Reader(payload);
  const count = r.u32();
  const docs = [];
  for (let i = 0; i < count && !r.bad; i++) { docs.push({ kind: r.u32(), key: r.string() }); }
  return docs;
}

/** REQ_SUBMIT: scope, origin (0: a window), flags, the asker's nonce. */
export function encodeSubmit(scope, nonce) {
  return new Writer().u32(scope).u32(0).u32(0).u32(nonce >>> 0).done();
}

/** FACT_SUBMIT (torirs_maped_build.h "Submit"). */
export function decodeFactSubmit(payload) {
  const r = new Reader(payload);
  const out = {
    id: r.u32(), nonce: r.u32(), scope: r.u32(), origin: r.u32(), flags: r.u32(), state: r.u32(), outcome: r.u32(),
    supersededBy: r.u32(), generation: r.u32(), elapsedMs: r.u32(), buildMs: r.u32(), waiting: r.u32(),
    message: r.string(), rows: []
  };
  const rows = r.u32();
  for (let i = 0; i < rows && !r.bad; i++) { out.rows.push(r.string()); }
  out.bad = r.bad;
  return out;
}

export function decodeStatus(payload) {
  const r = new Reader(payload);
  return { request: r.u32(), status: r.u32(), extra: r.u32() };
}

/** FACT_HELLO: version, writable, clientId and, from v2, capabilities. */
export function decodeFactHello(payload) {
  const r = new Reader(payload);
  const out = { version: r.u32(), writable: r.u32(), clientId: r.u32(), capabilities: 0 };
  if (r.at + 4 <= payload.length) { out.capabilities = r.u32(); }
  out.bad = r.bad;
  return out;
}

/**
 * REQ_LINKS (torirs_maped_links.h "over the wire";
 * ToriRSMapEd_LinksQueryEncode): u32 op, string type, name, category,
 * trigger, feature, quest, file, i32 x, z, level, u32 has_tile. `file` is a
 * content-relative path (PLAN_COPY / MAKE_COPY: the file to make the world's
 * version of).
 */
export function encodeLinks(q) {
  return new Writer().u32(q.op).string(q.type || '').string(q.name || '').string(q.category || '')
    .string(q.trigger || '').string(q.feature || '').string(q.quest || '').string(q.file || '')
    .u32(q.x | 0).u32(q.z | 0).u32(q.level | 0).u32(q.hasTile ? 1 : 0).done();
}

/**
 * FACT_LINKS for a request of `op` (ToriRSMapEd_LinksAnswerDecode, field for
 * field): { status, world, why, rows, plan?, copy?, bad }. `copy` (PLAN_COPY
 * and MAKE_COPY, when status is ok): { status (COPY), official, copy, hash,
 * why, line, officialText: the official file's bytes, or null when the server
 * could not read it }. Bytes left over make the answer bad, as in C.
 */
export function decodeFactLinks(op, payload) {
  const r = new Reader(payload);
  const out = { status: r.u32(), world: r.string(), why: r.string(), rows: [] };
  const count = r.u32();
  for (let i = 0; i < count && !r.bad; i++) {
    out.rows.push({
      header: r.string(), trigger: r.string(), subject: r.string(), rel: r.string(), line: r.u32() | 0,
      tier: r.u32(), origin: r.u32(), effective: r.u32(), configRank: r.u32() | 0, note: r.string()
    });
  }
  if (out.status === 0 && op === LINKS_OP.PLAN_ADD) {
    out.plan = { rule: r.u32() | 0, rel: r.string(), header: r.string(), note: r.string(), copyOf: r.string(),
      copyLine: r.u32() | 0 };
  } else if (out.status === 0 && (op === LINKS_OP.PLAN_COPY || op === LINKS_OP.MAKE_COPY)) {
    out.copy = { status: r.u32(), official: r.string(), copy: r.string(), hash: r.string(), why: r.string(),
      line: r.u32() | 0, officialText: null };
    const sizePlus = r.u32();
    if (sizePlus > 0) { out.copy.officialText = r.raw(sizePlus - 1).slice(); }
  }
  out.bad = r.bad || r.at !== payload.length;
  return out;
}

/* ---- the connection --------------------------------------------------------- */

/**
 * opts.base     the proxy's base URL ("./maped" on io_server's origin)
 * opts.port     the daemon's port (the page's editor manifest names it)
 * opts.onFrame  (type, payload) for every frame the daemon says
 * opts.onClose  (why) once the daemon or the proxy went away
 */
export class MapedLink {
  constructor(opts) {
    this.base = opts.base.replace(/\/$/, '');
    this.port = opts.port;
    this.onFrame = opts.onFrame || (() => {});
    this.onClose = opts.onClose || (() => {});
    this.pollMs = opts.pollMs || 120;
    this.fetch = opts.fetch || ((...a) => globalThis.fetch(...a));
    this.out = [];
    this.inbox = new Uint8Array(0);
    this.session = null;
    this.closed = false;
    this.wake = null;
    this.ws = null;
    this.forced = opts.transport || null;
  }

  async open() {
    /* The session service's WebSocket (tools/websession: /s/<world>/maped/ws):
     * frames as they come, nothing polled. io_server's /maped/ proxy has only
     * the XHR routes below. */
    if (this.transport() === 'ws') { return this.openSocket(); }
    const answer = await this.fetch(`${this.base}/open?port=${this.port}`, { method: 'POST', cache: 'no-store' });
    const text = (await answer.text()).trim();
    if (answer.status !== 200) { throw new Error(`the editor server proxy said ${answer.status}: ${text}`); }
    this.session = text;
    /* HELLO v2 as a CONTROLLER with a group of its own: the panel shares
     * documents with every window, and no selection or tool state. */
    this.send(REQ.HELLO, new Writer().u32(PROTO_VERSION).u32(ROLE_CONTROLLER).u32(0).done());
    this.pump();
  }

  transport() {
    if (this.forced) { return this.forced; }
    const where = new URL(this.base, globalThis.location ? globalThis.location.href : 'http://x/');
    return /^\/s\/[^/]+\/maped$/.test(where.pathname) && typeof WebSocket !== 'undefined' ? 'ws' : 'xhr';
  }

  openSocket() {
    const where = new URL(`${this.base}/ws`, globalThis.location.href);
    where.protocol = where.protocol === 'https:' ? 'wss:' : 'ws:';
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(where.href);
      ws.binaryType = 'arraybuffer';
      ws.onopen = () => {
        this.ws = ws;
        this.session = 'ws';
        ws.send(frame(REQ.HELLO, new Writer().u32(PROTO_VERSION).u32(ROLE_CONTROLLER).u32(0).done()));
        for (const f of this.out.splice(0)) { ws.send(f); }
        resolve();
      };
      ws.onerror = () => { if (!this.ws) { reject(new Error('the editor server socket did not open')); } };
      ws.onclose = () => { this.ws = null; this.close('the editor server closed the connection'); };
      ws.onmessage = (ev) => this.take(new Uint8Array(ev.data));
    });
  }

  take(got) {
    if (!got.length) { return; }
    const joined = new Uint8Array(this.inbox.length + got.length);
    joined.set(this.inbox, 0);
    joined.set(got, this.inbox.length);
    const [frames, rest] = splitFrames(joined);
    this.inbox = rest.slice();
    for (const f of frames) {
      try { this.onFrame(f.type, f.payload); } catch (err) { console.error('[script] a fact handler threw', err); }
    }
  }

  send(type, payload) {
    if (this.closed) { return; }
    if (this.ws) { this.ws.send(frame(type, payload)); return; }
    this.out.push(frame(type, payload));
    if (this.wake) { const w = this.wake; this.wake = null; w(); }
  }

  async pump() {
    while (!this.closed) {
      const body = this.out.length ? new Writer() : null;
      if (body) { for (const f of this.out) { body.bytes(f); } this.out = []; }
      let answer;
      try {
        answer = await this.fetch(`${this.base}/io?s=${encodeURIComponent(this.session)}&wait=0`, {
          method: 'POST', cache: 'no-store', body: body ? body.done() : new Uint8Array(0)
        });
      } catch (err) {
        this.close(`the editor server proxy did not answer (${err && err.message ? err.message : err})`);
        return;
      }
      if (answer.status === 410) { this.close('the editor server closed the connection'); return; }
      if (answer.status !== 200) { this.close(`the editor server proxy said ${answer.status}`); return; }
      const got = new Uint8Array(await answer.arrayBuffer());
      if (got.length) {
        const joined = new Uint8Array(this.inbox.length + got.length);
        joined.set(this.inbox, 0);
        joined.set(got, this.inbox.length);
        const [frames, rest] = splitFrames(joined);
        this.inbox = rest.slice();
        for (const f of frames) {
          try { this.onFrame(f.type, f.payload); } catch (err) { console.error('[script] a fact handler threw', err); }
        }
      }
      if (this.out.length) { continue; }
      await new Promise((resolve) => {
        this.wake = resolve;
        setTimeout(() => { if (this.wake === resolve) { this.wake = null; resolve(); } }, this.pollMs);
      });
    }
  }

  close(why) {
    if (this.closed) { return; }
    this.closed = true;
    if (this.ws) { try { this.ws.close(); } catch (e) { /* gone */ } this.ws = null; }
    if (this.session && this.session !== 'ws') {
      /* Best effort: an idle proxy session is closed after 120 s anyway. */
      this.fetch(`${this.base}/close?s=${encodeURIComponent(this.session)}`, { method: 'POST', keepalive: true })
        .catch(() => {});
    }
    this.onClose(why || 'closed');
  }
}

/* ---- text helpers ------------------------------------------------------------ */

/** FNV-1a 64 as ToriRSMapEd_LinksFileHash spells it (its offset basis is
 *  1469598103934665603, kept as written there so the hashes agree). */
export function linksFileHash(bytes) {
  let hash = 1469598103934665603n;
  const mask = (1n << 64n) - 1n;
  for (const b of bytes) {
    hash ^= BigInt(b);
    hash = (hash * 1099511628211n) & mask;
  }
  return hash.toString(16).padStart(16, '0');
}

/**
 * Turn one replacement of [from, to) by `insert` in `text` (UTF-16 indices)
 * into TEXT_SPLICEs on the UTF-8 bytes, each within SPLICE_MAX and cut at
 * character boundaries: the deletion in pieces from the end, then the
 * insertion in pieces from the start. Applied in order they make the same
 * change. Returns [{ offset, before, after }] (byte offsets, Uint8Arrays).
 */
export function splicesFor(text, from, to, insert) {
  const out = [];
  const offset = enc.encode(text.slice(0, from)).length;
  const removed = text.slice(from, to);
  const half = SPLICE_MAX >> 1;
  const pieces = (s, max) => {
    const list = [];
    let cur = '';
    let curBytes = 0;
    for (const ch of s) {
      const n = enc.encode(ch).length;
      if (curBytes + n > max && cur) { list.push(cur); cur = ''; curBytes = 0; }
      cur += ch;
      curBytes += n;
    }
    if (cur) { list.push(cur); }
    return list;
  };
  const del = pieces(removed, half);
  const ins = pieces(insert, half);
  /* The common case in one splice: a keystroke, a short paste. */
  if (del.length <= 1 && ins.length <= 1) {
    const b = enc.encode(removed);
    const a = enc.encode(insert);
    if (b.length + a.length <= SPLICE_MAX) { return [{ offset, before: b, after: a }]; }
  }
  let delStart = offset + enc.encode(removed).length;
  for (let i = del.length - 1; i >= 0; i--) {
    const b = enc.encode(del[i]);
    delStart -= b.length;
    out.push({ offset: delStart, before: b, after: new Uint8Array(0) });
  }
  let at = offset;
  for (const piece of ins) {
    const a = enc.encode(piece);
    out.push({ offset: at, before: new Uint8Array(0), after: a });
    at += a.length;
  }
  return out;
}

/** UTF-8 byte offset -> UTF-16 index in `text`. */
export function charIndexOfByte(text, byteOffset) {
  let bytes = 0;
  let i = 0;
  while (i < text.length && bytes < byteOffset) {
    const cp = text.codePointAt(i);
    bytes += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    i += cp >= 0x10000 ? 2 : 1;
  }
  return i;
}

export function bytesEqual(a, b) {
  if (a.length !== b.length) { return false; }
  for (let i = 0; i < a.length; i++) { if (a[i] !== b[i]) { return false; } }
  return true;
}

export const utf8 = { encode: (s) => enc.encode(s), decode: (b) => dec.decode(b) };
