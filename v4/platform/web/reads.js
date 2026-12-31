/*
 * Where the client's reads are answered: this browser's own store first, then the network.
 *
 * C starts a read with a number (browser_reads.h). Its answer is put into `answers`, and `onAnswer`
 * is told once for all that came together; C takes them when it has its turn.
 *
 * v3's store (torirs_idb.js) reads everything that is asked for in one turn in one transaction, and
 * v3's JS5 client (torirs_js5.js) reconnects by itself and asks again.
 */
'use strict';

const crcTable = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let i = 0; i < 8; i++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
  return n;
});

function crcOf(bytes) {
  let crc = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) crc = crcTable[(crc ^ bytes[i]) & 255] ^ (crc >>> 8);
  return ~crc >>> 0;
}

/* The table that the lists of the others are the groups of. */
const LISTS = 255;
/* So many groups in one request, and not less than this part of what is here: somebody reads the
 * whole table. Of the models, of which there may be a hundred megabytes, nobody does. */
const MANY = 64;
const WHOLE_IN = 40;
/* So many groups are asked for at once, as v3's client on a desktop does (JS5_MAX_INFLIGHT_PER_LANE):
 * a server that is asked for more closes the connection. It has two queues: for what somebody waits
 * for, and for what is only to be here. A server of 2004 has a number of its own. */
const ASKED_AT_ONCE = 200;

/* `count` sizes, then the containers. */
function packGroups(parts) {
  const sizes = Uint32Array.from(parts, (part) => (part ? part.length : 0));
  const all = new Uint8Array(4 * parts.length + sizes.reduce((sum, size) => sum + size, 0));
  let at = 4 * parts.length;

  all.set(new Uint8Array(sizes.buffer));
  parts.forEach((part) => {
    if (!part) return;
    all.set(part, at);
    at += part.length;
  });
  return all;
}

class Reads {
  #store = window.ToriRS_IDB;
  #js5 = null;
  #cache = '';
  #present = new Map(); /* table -> which groups the store has: a miss costs no transaction */
  #whole = new Map(); /* table -> all of its groups, while many of them are asked for */
  #old = null; /* the server, if it is one of 2004: old_server.js */
  #queues = [{ asked: 0, waiting: [] }, { asked: 0, waiting: [] }]; /* the second: what is waited for */
  #versions = new Map(); /* table -> how often its list has changed since */
  #newLists = new Map(); /* table -> its list, which has come from the server */
  #told = false;
  sumOf = () => 0; /* (table, group): the client's to say, for whom has only asked by name */
  manifestFolder = ''; /* with its '/' */
  delayMs = 0; /* a test's: as if the server were so far away */
  open = 0; /* started and not answered */
  answers = [];
  onAnswer = () => {};
  onCache = () => {};
  counts = { store: 0, network: 0, wrong: 0, bytes: 0, thread: 0 };

  #answer(number, answer) {
    this.open--;
    this.answers.push({ number, ...answer });
    if (this.#told) return;
    this.#told = true;
    queueMicrotask(() => {
      this.#told = false;
      this.onAnswer();
    });
  }

  /* `work` answers with bytes, or with null: there is no such thing. */
  #start(number, work, value = () => 0) {
    this.open++;
    work.then(
      (bytes) => this.#answer(number, bytes ? { ok: true, bytes, value: value() } : { ok: false }),
      (error) => {
        console.warn(`read ${number}: ${error.message}`);
        this.#answer(number, { ok: false });
      });
  }

  /* `folder`: which cache this is, as the manifest names it, from its own folder on. That is v3's name for it in
   * the store (torirs_host.js, readBootIdentity): what v3 has downloaded on this site is not downloaded again. */
  openCache(folder, url, revision) {
    this.#cache = folder.startsWith(this.manifestFolder) ? folder.slice(this.manifestFolder.length) : folder;
    /* For the background thread, which reads the same store by itself. */
    this.onCache({ idb: this.#store.databaseName(), cacheKey: this.#cache });
    this.#js5 = window.ToriRS_CreateJs5(null, 0, revision, url);
    this.#js5.delayMs = this.delayMs;
  }

  /* The background thread reads the store by itself, and asks here for what it lacks
   * (worker/lib_missing_groups.js). */
  serveThread(channel) {
    channel.onmessage = async ({ data: { number, table, group } }) => {
      const crc = this.sumOf(table, group);
      let bytes = null;

      try {
        if (crc !== 0) bytes = await this.#groupOf(table, group, crc, false, true);
      } catch (error) {
        console.warn(`group ${table}/${group}: ${error.message}`);
      }
      this.counts.thread++;
      channel.postMessage({ number, bytes });
    };
  }

  /* The background thread is not told: it knows nothing of these. */
  openOldCache(name, url) {
    this.#cache = name;
    this.#js5 = this.#old = new OldServer(url);
  }

  /* ---- groups of the cache ---- */

  #groupsPresent(table) {
    if (!this.#present.has(table))
      this.#present.set(table, this.#store.groupIdsPresent(this.#cache, table, 0));
    return this.#present.get(table);
  }

  /* A table that is read from end to end comes out of the store at once: thousands of reads of one
   * group each take a second, this takes a moment. It is let go of when nobody has asked for a while. */
  #wholeTable(table) {
    const entry = this.#whole.get(table) || { groups: this.#store.groupGetAll(this.#cache, table, 0) };

    clearTimeout(entry.end);
    entry.end = setTimeout(() => this.#whole.delete(table), 1000);
    this.#whole.set(table, entry);
    return entry.groups;
  }

  async #keptGroup(table, group, many) {
    const kept = many && (await this.#wholeTable(table)).get(group);

    return kept || this.#store.groupGet(this.#cache, table, group, 0);
  }

  async #askServer(table, group, isWaitedFor, crc) {
    const queue = this.#queues[isWaitedFor ? 1 : 0];

    if (queue.asked < (this.#old ? this.#old.atOnce : ASKED_AT_ONCE)) queue.asked++;
    else await new Promise((go) => queue.waiting.push(go)); /* in the place of one that is answered */
    try {
      return await this.#js5.group(table, group, isWaitedFor, crc);
    } finally {
      const go = queue.waiting.shift();
      if (go) go();
      else queue.asked--;
    }
  }

  async #groupOf(table, group, crc, many, isWaitedFor) {
    const version = this.#versions.get(table);
    const newList = table === LISTS && this.#newLists.get(group);
    if (newList && crcOf(newList) === crc) return newList;
    if (crc !== 0 && (await this.#groupsPresent(table)).has(group)) {
      const kept = await this.#keptGroup(table, group, many);
      if (kept && crcOf(kept) === crc) {
        this.counts.store++;
        return kept;
      }
      this.counts.wrong++;
    }
    for (let tries = 0; tries < 3; tries++) {
      const bytes = await this.#askServer(table, group, isWaitedFor, crc);
      if (!bytes) return null;
      this.counts.network++;
      this.counts.bytes += bytes.length;
      if (crc === 0) return bytes;
      if (crcOf(bytes) === crc) {
        /* Not over the one of a newer list, which has come meanwhile. */
        if (this.#versions.get(table) !== version) return bytes;
        if (table === LISTS && !this.#old) this.#newLists.set(group, bytes); /* stored by #renewGroups */
        else await this.#storeGroup(table, group, bytes);
        return bytes;
      }
      console.warn(`group ${table}/${group} came with another checksum than its list has`);
      /* It has packed its content anew since. That is used, as the desktop does, and not kept. */
      if (this.#old) return bytes;
    }
    return null;
  }

  /* Brought here from the server, if it is not: what is here is tested by who reads it. */
  async #bringGroup(table, group, crc) {
    return (await this.#groupsPresent(table)).has(group) ||
      (await this.#groupOf(table, group, crc, false, false)) !== null;
  }

  async #storeGroup(table, group, bytes) {
    this.#store.groupPut(this.#cache, table, group, 0, bytes);
    (await this.#groupsPresent(table)).add(group);
  }

  /* What is here of the table, and has another checksum now, comes anew. The list is stored after that,
   * and only if all came: whoever finds a list in the store takes the groups beside it for those that it
   * describes, v3's page and the background thread alike. How many are here. */
  async #renewGroups(table, groups, crcs) {
    const list = this.#newLists.get(table);
    const present = await this.#groupsPresent(table);
    const renewed = await Promise.all(Array.from(groups, (group, i) =>
      (present.has(group) ? this.#groupOf(table, group, crcs[i], true, false) : undefined)));
    /* Not if there is a newer one meanwhile, which renews them once more. */
    if (list && list === this.#newLists.get(table) && !renewed.includes(null)) await this.#storeGroup(LISTS, table, list);
    return renewed.filter((bytes) => bytes).length;
  }

  /* `how`: enum BrowserGroups. */
  startGroups(number, table, groups, crcs, how) {
    const all = (work) => Promise.all(Array.from(groups, (group, i) => work(group, crcs[i])));

    if (how === 0) {
      const read = async () => {
        const many = groups.length >= MANY && groups.length * WHOLE_IN >= (await this.#groupsPresent(table)).size;
        return packGroups(await all((group, crc) => this.#groupOf(table, group, crc, many, true)));
      };
      this.#start(number, read(),
        () => (table === LISTS && this.#newLists.has(groups[0]) ? 1 : 0));
      return;
    }
    if (how === 2) this.#versions.set(table, (this.#versions.get(table) || 0) + 1);
    this.open++;
    const count = how === 2
      ? this.#renewGroups(table, groups, crcs)
      : all((group, crc) => this.#bringGroup(table, group, crc)).then((here) => here.filter((is) => is).length);
    count
      .catch((error) => {
        console.warn(`read ${number}: ${error.message}`);
        return 0;
      })
      .then((value) => this.#answer(number, { ok: true, value }));
  }

  /* ---- files ---- */

  async #servedFile(path) {
    const kept = await this.#store.fileEntry(path);
    const headers = kept && kept.etag ? { 'If-None-Match': kept.etag } : {};
    let response;

    try {
      response = await fetch(`files/${path}`, { cache: 'no-store', headers });
    } catch (error) {
      return kept && kept.bytes; /* no server: what is here */
    }
    if (response.status === 304) return kept.bytes;
    if (!response.ok) return null;
    const bytes = new Uint8Array(await response.arrayBuffer());
    this.#store.filePut(path, bytes, response.headers.get('ETag') || 'served');
    return bytes;
  }

  async #worldFile(path) {
    const reply = await fetch(`world${path}`);

    return reply.ok ? new Uint8Array(await reply.arrayBuffer()) : null;
  }

  startFile(number, kind, path) {
    const from = [
      () => this.#servedFile(path),
      () => this.#store.fileGet(path),
      () => this.#store.derivedGet(this.#cache, path),
      () => this.#worldFile(path),
    ];
    this.#start(number, from[kind]());
  }

  startWrite(number, kind, path, bytes) {
    const write = kind === 2
      ? this.#store.derivedPut(this.#cache, path, bytes)
      : this.#store.filePut(path, bytes, null).then(() => true);
    this.open++;
    write.then((ok) => this.#answer(number, { ok }), () => this.#answer(number, { ok: false }));
  }

  saveScreenshot(path, bytes) {
    this.#store.filePut(path, bytes, null)
      .catch((error) => console.warn(`${path} was not kept: ${error.message}`));
  }

  startScreenshotsRequest(number, verb, body) {
    this.#start(number, answerScreenshotsRequest(this.#store, verb, body).then((text) => new TextEncoder().encode(text)));
  }

  startPost(number, url, form) {
    const post = fetch(url, {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      credentials: 'include',
      body: form,
    });
    this.#start(number, post.then(async (reply) => new Uint8Array(await reply.arrayBuffer())));
  }
}
