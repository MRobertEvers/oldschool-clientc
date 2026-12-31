/*
 * old_server.js against a made-up server: pieces cut in the middle, mixed and twice, a file that is
 * not there, a connection that is lost, and one that makes no sense. No network.
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const PIECE = 500;
const sockets = [];

class FakeSocket {
  sent = [];

  constructor(url) {
    this.url = url;
    sockets.push(this);
  }

  send(bytes) { this.sent.push([...bytes]); }
  close() { this.onclose(); }
  give(bytes) { this.onmessage({ data: Uint8Array.from(bytes).buffer }); }
  greet() {
    this.onopen();
    assert.deepStrictEqual(this.sent.shift(), [15]);
    this.give([0, 0, 0]);
    this.give([0, 0, 0, 0, 0]);
  }
}

/* One second is one step here. */
const timers = [];
const world = vm.createContext({
  WebSocket: FakeSocket,
  console: { warn() {} },
  setTimeout: (act, ms) => timers.push({ act, ms }) && timers.at(-1),
  clearTimeout: (timer) => timers.splice(timers.indexOf(timer) >>> 0, 1),
  fetch: async (url) => world.answer(url),
});
vm.runInContext(fs.readFileSync(path.join(__dirname, '..', 'old_server.js'), 'utf8'), world);
const pass = (ms) => timers.splice(0).forEach((timer) => (timer.ms <= ms ? timer.act() : timers.push(timer)));

/* A file as it lies on the server: its version is behind it. */
const made = (size, seed) => Array.from({ length: size }, (_, i) => (i * 7 + seed) & 255);
const pieces = (table, file, bytes) => Array.from({ length: Math.ceil(bytes.length / PIECE) }, (_, i) =>
  [table - 1, file >> 8, file & 255, bytes.length >> 8, bytes.length & 255, i, ...bytes.slice(i * PIECE, (i + 1) * PIECE)]);

async function run() {
  const server = vm.runInContext("new OldServer('ws://127.0.0.1:1/')", world);
  const a = made(1302, 1);
  const b = made(700, 2);
  const c = made(500, 3);
  let answers = [server.group(1, 300, true, 0), server.group(4, 7, false, 0), server.group(1, 300, true, 0)];
  let socket = sockets.at(-1);

  /* Nothing is asked for before the greeting, and one file once. */
  assert.strictEqual(sockets.length, 1);
  assert.strictEqual(socket.sent.length, 0);
  socket.greet();
  assert.deepStrictEqual(socket.sent, [[0, 1, 44, 2], [3, 0, 7, 1]]);

  /* Mixed, one of them twice, and cut at every 37th byte. */
  const [a0, a1, a2] = pieces(1, 300, a);
  const [b0, b1] = pieces(4, 7, b);
  const stream = [...a0, ...b0, ...a2, ...a0, ...b1, ...a1];
  for (let at = 0; at < stream.length; at += 37) socket.give(stream.slice(at, at + 37));
  answers = await Promise.all(answers);
  assert.deepStrictEqual([...answers[0]], a.slice(0, -2));
  assert.deepStrictEqual([...answers[1]], b.slice(0, -2));
  assert.deepStrictEqual([...answers[2]], a.slice(0, -2));

  /* It has it not; and a piece that nobody waits for any more is left. */
  let answer = server.group(2, 9, true, 0);
  socket.give([...a0, 1, 0, 9, 0, 0, 0]);
  assert.strictEqual(await answer, null);

  /* It hangs up while nothing is asked: there is no new connection until there is need of one. */
  socket.close();
  pass(1000);
  assert.strictEqual(sockets.length, 1);

  /* It hangs up in the middle of a file: that is asked for again, from its beginning. */
  answer = server.group(1, 300, true, 0);
  socket = sockets.at(-1);
  assert.strictEqual(sockets.length, 2);
  socket.greet();
  socket.give(a0);
  socket.close();
  pass(1000);
  assert.strictEqual(sockets.length, 3);
  socket = sockets.at(-1);
  socket.greet();
  assert.deepStrictEqual(socket.sent, [[0, 1, 44, 2]]);
  socket.give([...a1, ...a2]);
  let isHere = false;
  answer.then(() => { isHere = true; });
  await null;
  assert.strictEqual(isHere, false);
  socket.give(a0);
  assert.deepStrictEqual([...await answer], a.slice(0, -2));

  /* A piece behind its file's end, and then silence: a new connection each time. */
  answer = server.group(3, 1, true, 0);
  socket.give([2, 0, 1, 1, 244, 3, 9, 9]);
  pass(1000);
  assert.strictEqual(sockets.length, 4);
  sockets.at(-1).greet();
  pass(15000);
  pass(1000);
  assert.strictEqual(sockets.length, 5);
  sockets.at(-1).greet();
  sockets.at(-1).give(pieces(3, 1, c)[0]);
  assert.deepStrictEqual([...await answer], c.slice(0, -2));

  /* The archives: by name and sum, a sum above 2^31 as a negative number. */
  const asked = [];
  world.answer = (url) => {
    asked.push(url);
    return { ok: !url.includes('sounds'), status: url.includes('sounds') ? 404 : 200, arrayBuffer: async () => Uint8Array.of(5).buffer };
  };
  assert.deepStrictEqual([...await server.group(0, 0, true, 0)], [5]);
  assert.deepStrictEqual([...await server.group(0, 1, true, 0xde5b3345)], [5]);
  assert.strictEqual(await server.group(0, 8, true, 12), null);
  assert.deepStrictEqual(asked, ['world/crc', 'world/title-564448443', 'world/sounds12']);
  console.log('old_server_test: all passed');
  process.exitCode = 0;
}

process.exitCode = 1; /* also if an answer never comes, and node has nothing left to do */
run().catch((error) => {
  console.error(error);
  process.exit(1);
});
