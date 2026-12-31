/*
 * Low memory mode: the client draws with the processor and makes no WebGL context at all (config.h,
 * PlatformConfig::low_memory). Whether it is on is v3's rule, in v3's own words: low_memory_rules.js
 * is taken out of its page at the build (from_v3.py), and the record of it is the same one,
 * `torirs.lowmem`, which v3's device check and the site's account page write too.
 *
 *     what the client is told in the address, ?env=TORIRS_LOW_MEMORY= or ?arg=--low-memory: it reads
 *                         that itself, so the page has to go by it. Nothing that is kept is touched
 *     ?lowmem=1 or 0      for this session. 0 also forgets a session that ran out of memory
 *     the player's word   on or off: nothing overrides it
 *     a session here that died of memory: on, until three have ended well after it
 *     else off            a phone is no reason
 */
'use strict';

class LowMemory {
  static #KEY = 'torirs.lowmem';
  on;
  why;
  source; /* 'url', 'user_on', 'user_off', 'declined', 'previous_death' or 'default' */
  #user;

  /* `last`: SessionNotes' of the session before. undefined: there was none. `told`: '1' or '0', what
   * the address tells the client. undefined: nothing. */
  constructor(last, forced, told) {
    const decided = lowMemoryDecide({
      env: told,
      forced,
      deviceMemory: navigator.deviceMemory || null,
      death: LowMemory.findDeath(last),
      previousClean: !!last && last.end === 'clean' && last.played,
      previousBuild: last ? last.build : null,
      stored: storage.get(LowMemory.#KEY),
      now: Date.now(),
    });

    this.on = decided.on;
    this.why = decided.why;
    this.source = decided.source;
    this.#user = decided.user;
    if (decided.store !== undefined) storage.set(LowMemory.#KEY, decided.store);
  }

  static isOutOfMemory(why) {
    return OOM_WHAT.test(why);
  }

  /* How the session `last` died, as v3's black box tells it (torirs_telemetry.js, previousDeathDetail). null: it ended well, or
   * in the background, where a browser ends what it likes. */
  static findDeath(last) {
    if (!last || last.end === 'clean') return null;
    if (last.end) {
      const memory = LowMemory.isOutOfMemory(last.end);
      return { memory, why: `${memory ? 'out of memory' : 'abort'}: ${last.end.slice(0, 60)}` };
    }
    if (!last.seen) return null;
    if (last.grew) return { memory: true, why: 'killed after its heap grew' };
    if (last.refused) return { memory: true, why: 'killed, its heap reservation refused' };
    return { memory: false, why: 'killed' };
  }

  /* A session that runs out of memory now: is the next one in this mode? */
  get comesByItself() {
    return !this.on && this.#user !== 'off' && this.source !== 'url';
  }

  turnOff() {
    const answer = lowMemoryAnswer(lowMemoryStored(storage.get(LowMemory.#KEY)), this.why, false, Date.now());

    if (answer) storage.set(LowMemory.#KEY, JSON.stringify({ ...answer, user_where: 'the notice' }));
  }
}
