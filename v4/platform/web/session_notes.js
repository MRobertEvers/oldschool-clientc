/*
 * How the sessions before this one ended, on this machine. Each page writes down what it is doing,
 * and as it goes that it went. One that has not said so was ended by the browser, or its client
 * stopped. The next page reads that, once, and decides by it (renderer_memory.js, low_memory.js).
 *
 * A page also holds a lock of its note's name, which a dead page does not: so another tab that is
 * alive is no corpse.
 */
'use strict';

const storage = {
  /* No storage, no memory: a private window may have none. */
  get(key) {
    try { return localStorage.getItem(key); } catch (error) { return null; }
  },
  set(key, value) {
    try {
      if (value === null) localStorage.removeItem(key);
      else localStorage.setItem(key, value);
    } catch (error) { /* the same */ }
  },
  keys() {
    try { return Object.keys(localStorage); } catch (error) { return []; }
  },
};

class SessionNotes {
  static #PREFIX = 'torirs4.session.';
  #name = SessionNotes.#PREFIX + Math.random().toString(36).slice(2);
  /* gpu: it draws with it. seen: somebody looks at the page. grew: its heap had to. refused: a heap
   * was not to be had as large as it was asked for. played: it was in the world. build: which.
   * end: 'clean', or why its client stopped. null: it runs, or it was killed. */
  #note = { at: Date.now(), gpu: false, seen: true, grew: false, refused: false, played: false, build: null, end: null };
  ended = []; /* the notes of those before, the last one last */
  hasPlayed = () => false; /* the client's to say, as the page goes */

  async begin() {
    const alive = navigator.locks ? new Set((await navigator.locks.query()).held.map((lock) => lock.name)) : null;

    for (const name of storage.keys()) {
      if (!name.startsWith(SessionNotes.#PREFIX)) continue;
      const note = SessionNotes.#read(name);
      /* Without locks nobody knows of one that has not ended whether it is alive. */
      if (note && !note.end && (!alive || alive.has(name))) continue;
      storage.set(name, null);
      if (note) this.ended.push(note);
    }
    this.ended.sort((a, b) => a.at - b.at);
    if (navigator.locks) navigator.locks.request(this.#name, () => new Promise(() => {}));
    document.addEventListener('visibilitychange', () => this.put({}));
    addEventListener('pageshow', (event) => {
      if (event.persisted && this.#note.end === 'clean') this.put({ end: null });
    });
    addEventListener('pagehide', () => {
      if (!this.#note.end) this.put({ end: 'clean', played: this.hasPlayed() });
    });
  }

  static #read(name) {
    try { return JSON.parse(storage.get(name)); } catch (error) { return null; }
  }

  put(what) {
    Object.assign(this.#note, { seen: !document.hidden }, what);
    storage.set(this.#name, JSON.stringify(this.#note));
  }

  /* The player wants none of what this session would lead to. */
  forget() {
    this.put({ end: 'clean', played: false });
  }

  /* To grow is what a small device dies of: so it is written down before. */
  watchHeap(memory) {
    const grow = memory.grow;

    memory.grow = (pages) => {
      this.put({ grew: true });
      return grow.call(memory, pages);
    };
  }
}
