// The debugger's repack on launch, asked of the map editor SERVER directly
// (docs/SCRIPT_DEBUGGER.md §10.1, the design's route): the session's
// session.json names the editor server's port (ports.maped); the extension
// speaks the editor's own wire to it and queues a Submit with origin
// "debugger", exactly as a window's Submit is queued, and follows that job to
// its end. The game server's relay (CTL_FACT_REPACK_REQ) stays the fallback
// when no session file names a reachable editor server.
//
// The wire (src/torirsmaped/torirs_maped.h, torirs_maped_build.h "Submit"):
// frames of [u32 type][u32 length] then the body, little-endian; a string is
// [u32 length][bytes]. Standard library only: this file is also run by node
// alone, from tools/vscode-runescript/test_maped_client.js.

'use strict';

const net = require('net');

const REQ_HELLO = 1;
const FACT_HELLO = 129;
const REQ_SUBMIT = 60;
const FACT_SUBMIT = 181;
const FACT_LIVE_LINE = 176;
const PROTO_VERSION = 2;
const ROLE_GENERIC = 0;

const SCOPE_EVERYTHING = 0;
const SCOPE_SCRIPTS = 1;
const FROM_DEBUGGER = 1;

const STATE_DONE = 4;
const STATE_SUPERSEDED = 5;
const STATE_CANCELLED = 6;

// enum ToriRSMapEdSubmitOutcome -> §10.1's body.repack.outcome.
const OUTCOMES = {
  1: 'applied', // live
  2: 'restartNeeded',
  3: 'failed',
  4: 'nothingToDo',
  5: 'handedBack',
  6: 'applied', // restarted on the new build
};

function frame(type, body) {
  const header = Buffer.alloc(8);
  header.writeUInt32LE(type, 0);
  header.writeUInt32LE(body ? body.length : 0, 4);
  return body && body.length ? Buffer.concat([header, body]) : header;
}

function u32s(...values) {
  const out = Buffer.alloc(4 * values.length);
  values.forEach((value, i) => out.writeUInt32LE(value >>> 0, 4 * i));
  return out;
}

class Reader {
  constructor(buffer) {
    this.buffer = buffer;
    this.at = 0;
    this.bad = false;
  }
  u32() {
    if (this.at + 4 > this.buffer.length) {
      this.bad = true;
      return 0;
    }
    const value = this.buffer.readUInt32LE(this.at);
    this.at += 4;
    return value;
  }
  string() {
    const length = this.u32();
    if (this.bad || this.at + length > this.buffer.length) {
      this.bad = true;
      return '';
    }
    const text = this.buffer.slice(this.at, this.at + length).toString('utf8');
    this.at += length;
    return text;
  }
}

function decodeSubmit(body) {
  const r = new Reader(body);
  const job = {
    id: r.u32(),
    nonce: r.u32(),
    scope: r.u32(),
    origin: r.u32(),
    flags: r.u32(),
    state: r.u32(),
    outcome: r.u32(),
    supersededBy: r.u32(),
    generation: r.u32(),
    elapsedMs: r.u32(),
    buildMs: r.u32(),
    waiting: r.u32(),
    message: r.string(),
    rows: [],
  };
  const rows = r.u32();
  for (let i = 0; i < rows && !r.bad; i++) job.rows.push(r.string());
  return r.bad ? null : job;
}

// "path/file.rs2:12: message" (sscompile's shape) -> {file, line, message}.
function diagnosticsOf(rows) {
  const out = [];
  for (const row of rows) {
    const match = /^(.*?\.rs2):(\d+):\s*(.*)$/.exec(row);
    if (match) out.push({ file: match[1], line: Number(match[2]), message: match[3] });
  }
  return out;
}

// Ask the editor server at host:port for a Submit (scripts only, or
// everything) with origin debugger; resolves with §10.1's repack object
// {outcome, generation, message, diagnostics?, pending?, job}. `onLine` gets
// the Live log's lines while it runs. Rejects when the editor server cannot
// be reached or closes first (the caller then falls back to the relay, or
// says the repack did not happen).
function submitForDebugger({ host = '127.0.0.1', port, everything = false, onLine = null, timeoutMs = 30 * 60 * 1000 }) {
  return new Promise((resolve, reject) => {
    const socket = net.connect(port, host);
    const nonce = (Date.now() ^ (process.pid << 8)) >>> 0;
    let input = Buffer.alloc(0);
    let hello = false;
    let following = 0; // the job id our request is carried by
    let settled = false;
    let lingerTimer = null;
    let queued = ''; // the editor's sentence when it queued our job
    const finish = (error, value) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      clearTimeout(lingerTimer);
      socket.destroy();
      if (error) reject(error);
      else resolve(value);
    };
    const timer = setTimeout(() => finish(new Error(`the editor server did not finish the repack in ${timeoutMs} ms`)), timeoutMs);
    const answer = (job, outcome) => {
      const repack = { outcome, generation: job.generation, message: job.message, job: job.id, queued };
      if (outcome === 'failed') repack.diagnostics = diagnosticsOf(job.rows);
      if (outcome === 'handedBack') repack.pending = job.rows;
      if (outcome === 'restartNeeded') repack.reasons = job.rows;
      finish(null, repack);
    };

    socket.on('connect', () => socket.write(frame(REQ_HELLO, u32s(PROTO_VERSION, ROLE_GENERIC, 0))));
    socket.on('error', (err) => finish(err));
    socket.on('close', () => finish(new Error('the editor server closed the connection before the repack ended')));
    socket.on('data', (data) => {
      input = Buffer.concat([input, data]);
      while (input.length >= 8) {
        const type = input.readUInt32LE(0);
        const length = input.readUInt32LE(4);
        if (input.length < 8 + length) return;
        const body = input.slice(8, 8 + length);
        input = input.slice(8 + length);
        if (type === FACT_HELLO && !hello) {
          hello = true;
          socket.write(frame(REQ_SUBMIT, u32s(everything ? SCOPE_EVERYTHING : SCOPE_SCRIPTS, FROM_DEBUGGER, 0, nonce)));
          continue;
        }
        if (type === FACT_LIVE_LINE && onLine) {
          const r = new Reader(body);
          const line = r.string();
          if (!r.bad && line) onLine(line);
          continue;
        }
        if (type !== FACT_SUBMIT) continue;
        const job = decodeSubmit(body);
        if (!job) continue;
        // Ours: by the nonce first; then the job that took its place, or the
        // scripts-only job a wider one owes it (a new debugger job queued
        // while we linger on an outcome that owes one).
        if (!following && job.nonce === nonce) {
          following = job.id;
          queued = job.message;
        }
        else if (lingerTimer && job.origin === FROM_DEBUGGER && job.scope === SCOPE_SCRIPTS && job.id > following) {
          clearTimeout(lingerTimer);
          lingerTimer = null;
          following = job.id;
        }
        if (job.id !== following) continue;
        if (job.state === STATE_SUPERSEDED && job.supersededBy) {
          following = job.supersededBy;
          continue;
        }
        if (job.state === STATE_CANCELLED) {
          answer(job, 'cancelled');
          continue;
        }
        if (job.state !== STATE_DONE) continue;
        const outcome = OUTCOMES[job.outcome] || 'failed';
        // A job for everything that absorbed ours and could not take its
        // scripts owes a scripts-only follow-up: give it a moment to appear.
        if (job.scope === SCOPE_EVERYTHING && !everything && (outcome === 'restartNeeded' || outcome === 'failed')) {
          lingerTimer = setTimeout(() => answer(job, outcome), 1500);
          continue;
        }
        answer(job, outcome);
      }
    });
  });
}

// 1 when something accepts on host:port within `ms` (the session's editor
// server is up), else 0.
function reachable(host, port, ms = 1000) {
  return new Promise((resolve) => {
    const socket = net.connect(port, host);
    const done = (ok) => {
      socket.destroy();
      resolve(ok);
    };
    socket.setTimeout(ms, () => done(false));
    socket.on('connect', () => done(true));
    socket.on('error', () => done(false));
  });
}

module.exports = { submitForDebugger, reachable, decodeSubmit, diagnosticsOf };
