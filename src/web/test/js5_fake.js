'use strict';
/*
 * The JS5 test harness shared by js5_invalidate_test.js and
 * js5_returning_browser_test.js: a fake js5_server over a real WebSocket
 * (it re-reads its cache on every 255/255 request, as Js5ServerCacheLoad
 * does), a fake IndexedDB groups store as torirs_idb.js answers it, and
 * torirs_js5.js + torirs_hostio.js loaded as shipped. Reference tables are
 * the tests' own format; the client never parses one (decodeReference is
 * injected, the executor's rscache decode in the browser).
 */
const net = require('net');
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');
const assert = require('assert');

const GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
const CONFIGS = 2;

function crc32(buf) {
  let c = 0xFFFFFFFF;
  for (const b of buf) {
    c ^= b;
    for (let k = 0; k < 8; k++) { c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); }
  }
  return (c ^ 0xFFFFFFFF) >>> 0;
}

/* An uncompressed container: [0][size:u32][payload]. */
function container(payload) {
  const head = Buffer.alloc(5);
  head.writeUInt32BE(payload.length, 1);
  return Buffer.concat([head, Buffer.from(payload)]);
}

/*
 * The test's reference-table payload: [count:u16] then (id:u16, crc:u32) per
 * group. The client never parses it -- decodeReference (the executor's rscache
 * decode in the browser) is injected -- so a format of the test's own is
 * exactly what the seam allows.
 */
function referencePayload(groups) {
  const ids = Array.from(groups.keys()).sort((a, b) => a - b);
  const out = Buffer.alloc(2 + ids.length * 6);
  out.writeUInt16BE(ids.length, 0);
  ids.forEach((id, i) => {
    out.writeUInt16BE(id, 2 + i * 6);
    out.writeUInt32BE(crc32(groups.get(id)), 4 + i * 6);
  });
  return out;
}

function decodeReference(bytes) {
  const payload = Buffer.from(bytes).subarray(5);
  const listing = new Map();
  const count = payload.readUInt16BE(0);
  for (let i = 0; i < count; i++) {
    listing.set(payload.readUInt16BE(2 + i * 6), { crc: payload.readUInt32BE(4 + i * 6), version: 1 });
  }
  return listing;
}

/* A cache: table -> (group -> container). 255/<table> and 255/255 derived. */
class Cache {
  constructor() { this.tables = new Map(); }
  set(table, group, text) {
    if (!this.tables.has(table)) { this.tables.set(table, new Map()); }
    this.tables.get(table).set(group, container(Buffer.from(text)));
  }
  snapshot() {
    const files = new Map();
    const refs = new Map();
    for (const [table, groups] of this.tables) {
      for (const [group, bytes] of groups) { files.set(`${table}/${group}`, bytes); }
      const ref = container(referencePayload(groups));
      refs.set(table, ref);
      files.set(`255/${table}`, ref);
    }
    const top = Math.max(...this.tables.keys());
    const master = Buffer.alloc((top + 1) * 8);
    for (const [table, ref] of refs) {
      master.writeUInt32BE(crc32(ref), table * 8);
      master.writeUInt32BE(1, table * 8 + 4);
    }
    files.set('255/255', container(master));
    return files;
  }
}

function fakeServer(cache, { delayMs = 0 } = {}) {
  const state = { connections: 0, requests: [], served: cache.snapshot(), server: null, port: 0, delayMs };
  state.server = net.createServer(socket => {
    state.connections++;
    let buffered = Buffer.alloc(0);
    let upgraded = false;
    let shook = false;
    const send = payload => {
      if (socket.destroyed) { return; }
      const head = payload.length < 126
        ? Buffer.from([0x82, payload.length])
        : Buffer.from([0x82, 126, payload.length >> 8, payload.length & 0xff]);
      socket.write(Buffer.concat([head, payload]));
    };
    const onMessage = payload => {
      if (!shook) {
        assert.strictEqual(payload.length, 21);
        shook = true;
        send(Buffer.from([0]));
        return;
      }
      assert.strictEqual(payload.length, 4, 'a request is 4 bytes');
      const archive = payload[1];
      const group = (payload[2] << 8) | payload[3];
      const name = `${archive}/${group}`;
      state.requests.push(name);
      /* js5_server re-reads its cache on every master request. */
      if (name === '255/255') { state.served = cache.snapshot(); }
      const bytes = state.served.get(name);
      if (!bytes) { return; }
      assert.ok(bytes.length - 5 + 8 <= 512, 'test containers fit one block');
      const header = Buffer.from([archive, group >> 8, group & 0xff, 0, 0, 0, 0, 0]);
      header.writeUInt32BE(bytes.length - 5, 4);
      const answer = Buffer.concat([header, bytes.subarray(5)]);
      if (state.delayMs) { setTimeout(() => send(answer), state.delayMs); }
      else { send(answer); }
    };
    socket.on('data', chunk => {
      buffered = Buffer.concat([buffered, chunk]);
      if (!upgraded) {
        const end = buffered.indexOf('\r\n\r\n');
        if (end < 0) return;
        const request = buffered.subarray(0, end).toString();
        buffered = buffered.subarray(end + 4);
        const key = /Sec-WebSocket-Key: (.+)\r\n/i.exec(request)[1].trim();
        const accept = crypto.createHash('sha1').update(key + GUID).digest('base64');
        socket.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n' +
          `Connection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
        upgraded = true;
      }
      for (;;) {
        if (buffered.length < 2) return;
        const opcode = buffered[0] & 0x0f;
        let len = buffered[1] & 0x7f;
        let at = 2;
        if (len === 126) { len = buffered.readUInt16BE(2); at = 4; }
        const masked = (buffered[1] & 0x80) !== 0;
        const need = at + (masked ? 4 : 0) + len;
        if (buffered.length < need) return;
        let payload = buffered.subarray(at + (masked ? 4 : 0), need);
        if (masked) {
          const mask = buffered.subarray(at, at + 4);
          payload = Buffer.from(payload.map((b, i) => b ^ mask[i % 4]));
        }
        buffered = buffered.subarray(need);
        if (opcode === 8) { socket.end(); return; }
        if (opcode === 2) onMessage(payload);
      }
    });
    socket.on('error', () => {});
  });
  return new Promise(resolve => state.server.listen(0, '127.0.0.1', () => {
    state.port = state.server.address().port;
    resolve(state);
  }));
}

/* The groups store, as torirs_idb.js answers it. */
function fakeIdb() {
  const rows = new Map();
  const k = (c, t, a, f) => `${c}|${t}|${a}|${f | 0}`;
  return {
    rows,
    reads: 0,
    held(table, archive) {
      const row = rows.get(k('lane', table, archive, 0));
      return row ? Buffer.from(row).toString('latin1') : null;
    },
    async groupGet(c, t, a, f) { this.reads++; const row = rows.get(k(c, t, a, f)); return row ? new Uint8Array(row) : null; },
    async groupGetMany(c, t, ids, f) {
      const found = new Map();
      for (const id of ids) { const row = rows.get(k(c, t, id, f)); if (row) { found.set(id, new Uint8Array(row)); } }
      return found;
    },
    async groupIdsPresent(c, t, f) {
      const prefix = `${c}|${t}|`;
      const suffix = `|${f | 0}`;
      const out = new Set();
      for (const key of rows.keys()) {
        if (key.startsWith(prefix) && key.endsWith(suffix)) { out.add(parseInt(key.substring(prefix.length), 10)); }
      }
      return out;
    },
    async groupPut(c, t, a, f, bytes) { rows.set(k(c, t, a, f), new Uint8Array(bytes)); },
  };
}

/* A page session: its own JS5 client and host over `idb` (a fresh store
 * when none is given -- pass one to come back to the same browser). */
function load(server, idbIn) {
  const window = {};
  const dir = path.join(__dirname, '..');
  new Function('window', 'WebSocket', fs.readFileSync(path.join(dir, 'torirs_js5.js'), 'utf8'))(window, WebSocket);
  const idb = idbIn || fakeIdb();
  window.ToriRS_IDB = idb;
  new Function('window', 'fetch', fs.readFileSync(path.join(dir, 'torirs_hostio.js'), 'utf8'))(window, null);
  const js5 = window.ToriRS_CreateJs5('127.0.0.1', server.port, 241, `ws://127.0.0.1:${server.port}/`);
  const host = window.ToriRS_CreateHostIO(() => 'lane', '/boot', { js5: () => js5 }, '/');
  return { js5, host, idb };
}

const text = bytes => (bytes ? Buffer.from(bytes).subarray(5).toString('latin1') : null);
const sleep = ms => new Promise(r => setTimeout(r, ms));

module.exports = { CONFIGS, crc32, container, decodeReference, Cache, fakeServer, fakeIdb, load, text, sleep };
