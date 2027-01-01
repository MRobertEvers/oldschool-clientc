/*
 * The session that a page loaded again goes on with: after F5, after a phone threw the tab away, after
 * "Start again". The client says what is kept, and when it is to be forgotten: it has a new key after
 * each login and each time that a lost link was taken up again, and none after a logout or when the
 * server did not give the session back (GameCore_TakeSessionToKeep).
 *
 * It is a name and the key of that session, no password: once the session has ended, nothing here can
 * log anybody in. It goes into no log.
 *
 * It lies in the tab's own sessionStorage, and is gone with the tab. It is for the same manifest and
 * the same server alone. A browser gives a copy to a tab that is made from this one ("Duplicate"): so
 * each page holds a lock, and what a page that is still alive has kept is its own. Without that the two
 * tabs would throw each other out.
 */
'use strict';

class KeptSession {
  static #ENTRY = 'torirs4.kept_session';
  static #KEY = /^-?\d+(,-?\d+){3}(,\d+){3}((,-?\d+){4})?$/; /* v4/session/session_key.h */
  /* A page that is just being left may still have its lock. */
  static #LEAVING_MS = 1000;
  #world;
  #page = Math.random().toString(36).slice(2);

  /* `world`: what is played, and where. */
  constructor(world) {
    this.#world = world;
    if (navigator.locks) navigator.locks.request(KeptSession.#lockOf(this.#page), () => new Promise(() => {}));
  }

  static #lockOf(page) {
    return `torirs4.page.${page}`;
  }

  /* '' for the user: there is none any more. */
  keep(user, key) {
    try {
      if (!user) sessionStorage.removeItem(KeptSession.#ENTRY);
      else sessionStorage.setItem(KeptSession.#ENTRY, JSON.stringify({ world: this.#world, page: this.#page, user, key }));
    } catch (error) { /* a browser that keeps nothing: the login form comes, as without this */ }
  }

  static #read() {
    let entry = null;

    try { entry = JSON.parse(sessionStorage.getItem(KeptSession.#ENTRY)); } catch (error) { /* the same */ }
    const isGood = entry && typeof entry.world === 'string' && typeof entry.page === 'string' &&
      typeof entry.user === 'string' && entry.user !== '' && typeof entry.key === 'string' && KeptSession.#KEY.test(entry.key);
    return isGood ? entry : null;
  }

  static async #isAlive(page) {
    if (!navigator.locks) return false;
    const patience = new AbortController();
    const timer = setTimeout(() => patience.abort(), KeptSession.#LEAVING_MS);

    try {
      await navigator.locks.request(KeptSession.#lockOf(page), { signal: patience.signal }, () => {});
      return false;
    } catch (error) {
      return true;
    } finally {
      clearTimeout(timer);
    }
  }

  /* What the client is started with, so that it goes on with that session; [] for none. `typed`: the
   * address's own. Who says there as whom to log in wants that. */
  async findArguments(typed) {
    const entry = KeptSession.#read();

    if (!entry || entry.world !== this.#world || typed.includes('--user')) return [];
    if (await KeptSession.#isAlive(entry.page)) {
      this.keep('', '');
      return [];
    }
    return ['--user', entry.user, '--resume', entry.key];
  }
}
