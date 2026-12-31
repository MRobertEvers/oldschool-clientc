/*
 * A server of 2004 (LostCity's): where its files are for a page. The desktop's is cache_download_dat1.c.
 *
 *     the archives (the title, the types, the interfaces ...) by HTTP, from its web port. A page may
 *     only read them there if it comes from there too, so they are asked for beside the page, under
 *     world/: its server hands them on (serve.py --world), or is this one.
 *
 *     models, animations, songs and maps over a WebSocket to the same port: the first byte says that
 *     it is a connection for files. A file comes in pieces of 500 bytes, which may be mixed with
 *     those of others.
 *
 * Nobody fails for want of a network: what is asked for waits until there is one, and is null only
 * if the server says that it has it not.
 */
'use strict';

class OldServer {
  static #ARCHIVES = ['crc', 'title', 'config', 'interface', 'media', 'versionlist', 'textures', 'wordenc', 'sounds',
    'models' /* of 225, which has it in place of the version list, with that one's sum */];
  static #HELLO_FILES = 15;
  static #HELLO_REPLY = 8;
  static #HEAD = 6;
  static #PIECE = 500;
  static #AGAIN_MS = 1000;
  static #SILENT_MS = 15000;
  atOnce = 32; /* files on their way: some 100 KB, for what is asked for next is behind them */
  #url;
  #socket = null;
  #isOpen = false;
  #left = new Uint8Array(0); /* what came of the next piece, or of the greeting */
  #files = new Map(); /* 'table/file' -> what is on its way */
  #silence = 0;

  constructor(url) {
    this.#url = url;
  }

  /* As ToriRS_CreateJs5's. Table 0 are the archives; its file 0 is the list of their sums. */
  group(table, file, isWaitedFor, crc) {
    return table === 0 ? this.#archive(file, crc) : this.#file(table, file, isWaitedFor);
  }

  async #archive(file, crc) {
    /* The sum is in the name, as a number with a sign. */
    const path = OldServer.#ARCHIVES[file] + (file === 0 ? '' : crc | 0);

    for (;;) {
      try {
        const reply = await fetch(`world/${path}`, { cache: 'no-store' });
        if (reply.ok) return new Uint8Array(await reply.arrayBuffer());
        if (reply.status === 404 && file !== 0) return null;
        console.warn(`world/${path}: ${reply.status}`);
      } catch (error) { /* nobody answers */ }
      await new Promise((go) => setTimeout(go, OldServer.#AGAIN_MS));
    }
  }

  #file(table, file, isWaitedFor) {
    const key = `${table}/${file}`;
    let asked = this.#files.get(key);

    if (!asked) {
      asked = { request: [table - 1, file >> 8, file & 255, isWaitedFor ? 2 : 1], bytes: null, here: null };
      asked.answer = new Promise((resolve) => { asked.resolve = resolve; });
      this.#files.set(key, asked);
      if (this.#isOpen) this.#socket.send(new Uint8Array(asked.request));
      else if (!this.#socket) this.#connect();
    }
    return asked.answer;
  }

  #connect() {
    const socket = new WebSocket(this.#url);

    this.#socket = socket;
    this.#left = new Uint8Array(0);
    socket.binaryType = 'arraybuffer';
    socket.onopen = () => socket.send(new Uint8Array([OldServer.#HELLO_FILES]));
    socket.onmessage = (event) => {
      this.#watch();
      if (!this.#take(new Uint8Array(event.data))) {
        console.warn("the server's files make no sense");
        socket.close();
      }
    };
    socket.onclose = () => this.#lost();
    this.#watch();
  }

  /* A server that hangs up while nothing is asked of it is the usual. */
  #lost() {
    clearTimeout(this.#silence);
    this.#socket = null;
    this.#isOpen = false;
    for (const asked of this.#files.values()) asked.bytes = null;
    if (this.#files.size > 0) setTimeout(() => this.#socket || this.#connect(), OldServer.#AGAIN_MS);
  }

  #watch() {
    clearTimeout(this.#silence);
    this.#silence = setTimeout(() => {
      if (this.#files.size > 0 && this.#socket) this.#socket.close();
    }, OldServer.#SILENT_MS);
  }

  /* False: what came makes no sense. */
  #take(came) {
    let bytes = came;
    let at = 0;

    if (this.#left.length > 0) {
      bytes = new Uint8Array(this.#left.length + came.length);
      bytes.set(this.#left);
      bytes.set(came, this.#left.length);
    }
    if (!this.#isOpen && bytes.length >= OldServer.#HELLO_REPLY) {
      at = OldServer.#HELLO_REPLY;
      this.#isOpen = true;
      for (const asked of this.#files.values()) this.#socket.send(new Uint8Array(asked.request));
    }
    while (this.#isOpen && bytes.length - at >= OldServer.#HEAD) {
      const size = (bytes[at + 3] << 8) | bytes[at + 4];
      const from = bytes[at + 5] * OldServer.#PIECE;
      const length = Math.min(size - from, OldServer.#PIECE);

      if (length < 0 || (size > 0 && length === 0)) return false;
      if (bytes.length - at < OldServer.#HEAD + length) break;
      const key = `${bytes[at] + 1}/${(bytes[at + 1] << 8) | bytes[at + 2]}`;
      at += OldServer.#HEAD;
      this.#takePiece(key, size, from, bytes.subarray(at, at + length));
      at += length;
    }
    this.#left = bytes.slice(at);
    return true;
  }

  #takePiece(key, size, from, piece) {
    const asked = this.#files.get(key);

    if (!asked) return;
    if (size === 0) {
      this.#files.delete(key);
      asked.resolve(null);
      return;
    }
    if (!asked.bytes || asked.bytes.length !== size) {
      asked.bytes = new Uint8Array(size);
      asked.here = new Set();
    }
    asked.bytes.set(piece, from);
    asked.here.add(from);
    if (asked.here.size < Math.ceil(size / OldServer.#PIECE)) return;
    this.#files.delete(key);
    asked.resolve(asked.bytes.subarray(0, Math.max(0, size - 2))); /* its version is behind it */
  }
}
