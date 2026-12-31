/*
 * The page's low-memory decision (torirs_host.js lowMemoryDecide) and the
 * device check's half of it (torirs_devicecheck.js lowMemorySuggestion,
 * lowMemoryAnswer), lifted out of the shipped pages as session_resume_test.js
 * does.
 *
 * Off unless the URL, the player, or a session that died of MEMORY says
 * otherwise. Being a phone is not a reason (owner, 2026-12-14). A bare abort
 * (an assertion) marked the owner's 32 GB Mac for good (DEFECTS
 * WEB-LOWMEM-STICKY-AFTER-ANY-ABORT).
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

function declaration(file, needle) {
  const src = fs.readFileSync(path.join(__dirname, '..', file), 'utf8');
  const start = src.indexOf(needle);
  assert.notStrictEqual(start, -1, `${file} no longer contains: ${needle}`);
  const firstBrace = src.indexOf('{', start);
  let depth = 0;
  for (let i = firstBrace; i < src.length; i++) {
    if (src[i] === '{') { depth++; }
    else if (src[i] === '}') { depth--; if (depth === 0) { return `${src.substring(start, i + 1)};`; } }
  }
  assert.fail(`unbalanced braces after: ${needle}`);
}

const host = {};
vm.runInNewContext(declaration('torirs_host.js', 'function lowMemoryDecide('), host, { filename: 'torirs_host.js' });
const { lowMemoryDecide } = host;

const check = { LOWMEM_SUGGEST_GB: 2 };
vm.runInNewContext([
  declaration('torirs_devicecheck.js', 'function lowMemoryStored('),
  declaration('torirs_devicecheck.js', 'function lowMemorySuggestion('),
  declaration('torirs_devicecheck.js', 'function lowMemoryAnswer('),
].join('\n'), check, { filename: 'torirs_devicecheck.js' });
const { lowMemoryStored, lowMemorySuggestion, lowMemoryAnswer } = check;

const base = { forced: null, deviceMemory: null, death: null, previousClean: false, previousBuild: '100', stored: null, now: 1000 };
const decide = over => lowMemoryDecide(Object.assign({}, base, over));
const OOM = { kind: 'abort', memory: true, why: 'out of memory: Aborted(OOM)' };
const ASSERT = { kind: 'abort', memory: false, why: 'abort: Assertion failed' };
const death = over => Object.assign({ why: 'out of memory: Aborted(OOM)', memory: true, at: 5, build: '100', clean: 0 }, over);
const v1 = over => JSON.stringify(Object.assign({ v: 1 }, death(over)));
const v2 = over => JSON.stringify(Object.assign({ v: 2 }, over));
const kept = over => v2({ death: death(over) });

let d;

/* ---- ?env=TORIRS_LOW_MEMORY= ----------------------------------------------- */

/* What the client will read, so it is before the player's choice and ?lowmem=,
 * and it leaves what is kept alone. */
d = decide({ env: '1', stored: v2({ user: 'off' }), forced: '0' });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'url'); assert.strictEqual(d.store, undefined);
d = decide({ env: '0', stored: kept() });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'url'); assert.strictEqual(d.store, undefined);
assert.strictEqual(decide({ env: null, stored: v2({ user: 'on' }) }).source, 'user_on');

/* ---- the default ---------------------------------------------------------- */

/* Nothing stored, nothing died: off, whatever the device. The page no longer
 * reads "mobile" at all: a phone is decided exactly like a desktop. */
d = decide({});
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'default'); assert.strictEqual(d.why, 'default');
assert.strictEqual(d.store, undefined);
assert.strictEqual(decide({ mobile: true }).on, false);
assert.strictEqual(decide({ mobile: true }).source, 'default');
/* A small device is a SUGGESTION (the device check's), not a rule. */
assert.strictEqual(decide({ deviceMemory: 4 }).on, false);
assert.strictEqual(decide({ deviceMemory: 1 }).on, false);
assert.strictEqual(decide({ deviceMemory: 1 }).source, 'default');

/* ---- the URL -------------------------------------------------------------- */

d = decide({ forced: '1' });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'url'); assert.strictEqual(d.store, undefined);
/* ?lowmem=1 wins over the player's off for the session, and writes nothing. */
d = decide({ forced: '1', stored: v2({ user: 'off' }) });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'url'); assert.strictEqual(d.store, undefined);
/* ?lowmem=0 wins over the player's on, and keeps their choice. */
d = decide({ forced: '0', stored: v2({ user: 'on', user_at: 7 }) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'url'); assert.strictEqual(d.store, undefined);
/* ?lowmem=0 forgets a death kept, as it always has; the player's choice stays. */
d = decide({ forced: '0', stored: kept() });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);
d = decide({ forced: '0', stored: v2({ user: 'on', death: death() }) });
assert.strictEqual(d.on, false);
assert.deepStrictEqual(JSON.parse(d.store), { v: 2, user: 'on' });
/* ...and a v1 death too. */
d = decide({ forced: '0', stored: v1() });
assert.strictEqual(d.store, null);

/* ---- the player's choice -------------------------------------------------- */

d = decide({ stored: v2({ user: 'on', user_at: 7, user_where: 'account page' }) });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'user_on'); assert.strictEqual(d.user, 'on');
assert.strictEqual(d.store, undefined);
d = decide({ stored: v2({ user: 'off', user_at: 7 }) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'user_off'); assert.strictEqual(d.store, undefined);
/* A suggestion accepted is the player's on; declined is its own source. */
d = decide({ stored: v2({ user: 'on', suggested: 'this device reports 2 GB of memory' }) });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'user_on');
assert.strictEqual(d.suggested, 'this device reports 2 GB of memory');
d = decide({ stored: v2({ user: 'off', suggested: 'this device reports 2 GB of memory' }) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'declined');
assert.ok(/declined/.test(d.why));
/* The player's on holds on a big device, with clean sessions, forever. */
d = decide({ stored: v2({ user: 'on' }), deviceMemory: 8, previousClean: true });
assert.strictEqual(d.on, true); assert.strictEqual(d.store, undefined);
/* An unknown user value is nobody's choice. */
assert.strictEqual(decide({ stored: v2({ user: 'maybe' }) }).source, 'default');

/* ---- a death of memory, nobody chose: the safety net ---------------------- */

/* An assertion's abort is not memory: nothing set, nothing kept. */
d = decide({ death: ASSERT });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, undefined);

/* An out-of-memory abort sets it, with why, when and the build. */
d = decide({ death: OOM });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'previous_death');
let rec = JSON.parse(d.store);
assert.strictEqual(rec.v, 2); assert.strictEqual(rec.user, undefined);
assert.strictEqual(rec.death.memory, true); assert.strictEqual(rec.death.build, '100');
assert.strictEqual(rec.death.at, 1000); assert.strictEqual(rec.death.clean, 0);

/* A tab killed with its heap grown is memory too -- on a phone as anywhere. */
d = decide({ death: { kind: 'killed', memory: true, why: 'killed after its heap grew' }, mobile: true });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'previous_death');

/* ---- a death of memory, the player chose ---------------------------------- */

/* Off is respected: the death is kept (the device check names it as its
 * reason next time) but does not turn the mode on. */
d = decide({ death: OOM, stored: v2({ user: 'off', user_at: 7 }) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'user_off');
rec = JSON.parse(d.store);
assert.strictEqual(rec.user, 'off'); assert.strictEqual(rec.user_at, 7); assert.strictEqual(rec.death.memory, true);
/* A kept death under the player's off: still off. */
d = decide({ stored: v2({ user: 'off', death: death() }) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'user_off'); assert.strictEqual(d.store, undefined);
/* Declined, then died of memory: still declined. */
d = decide({ death: OOM, stored: v2({ user: 'off', suggested: 'this device reports 2 GB of memory' }) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'declined');
/* On: on, and the death is kept beside it. */
d = decide({ death: OOM, stored: v2({ user: 'on' }) });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'user_on'); assert.strictEqual(JSON.parse(d.store).user, 'on');

/* ---- the death kept, and how it goes -------------------------------------- */

/* Kept: on, the count moves only on a clean session that built a world, and
 * goes on the third. Both the v2 record and an older page's v1. */
[kept, v1].forEach(make => {
  d = decide({ stored: make() });
  assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'previous_death'); assert.strictEqual(d.store, undefined);
  d = decide({ stored: make(), previousClean: true });
  assert.strictEqual(d.on, true); assert.strictEqual(JSON.parse(d.store).death.clean, 1);
  d = decide({ stored: make({ clean: 2 }), previousClean: true });
  assert.strictEqual(d.on, false); assert.strictEqual(d.store, null); assert.strictEqual(d.source, 'default');
  assert.ok(/3 clean sessions/.test(d.why));
  /* Another build: forgotten. */
  d = decide({ stored: make({ build: '99' }), previousBuild: '100' });
  assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);
  /* 8 GB or more: an out-of-memory mark stays. */
  d = decide({ stored: make(), deviceMemory: 8 });
  assert.strictEqual(d.on, true);
});

/* Forgetting the death keeps the player's choice in the record. */
d = decide({ stored: v2({ user: 'off', death: death({ clean: 2 }) }), previousClean: true });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'user_off');
assert.deepStrictEqual(JSON.parse(d.store), { v: 2, user: 'off' });

/* An older page's bare value: kept until the first clean session; on 8 GB,
 * not an out-of-memory, gone at once. */
d = decide({ stored: 'abort' });
assert.strictEqual(d.on, true); assert.strictEqual(d.source, 'previous_death');
d = decide({ stored: 'abort', previousClean: true });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);
d = decide({ stored: 'abort', deviceMemory: 8 });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);

/* ---- the device check: what it suggests ----------------------------------- */

const none = lowMemoryStored(null);
assert.strictEqual(JSON.stringify(none), '{"v":2}');
assert.strictEqual(lowMemoryStored(v1()).death.memory, true);
assert.strictEqual(lowMemoryStored('abort').death.legacy, true);

/* No size, no death: nothing to suggest -- an iPhone (no deviceMemory) and a
 * 4 GB Android phone alike. */
assert.strictEqual(lowMemorySuggestion(null, null, none), null);
assert.strictEqual(lowMemorySuggestion(4, null, none), null);
assert.strictEqual(lowMemorySuggestion(8, null, none), null);
/* A genuinely small device. */
assert.ok(/2 GB/.test(lowMemorySuggestion(2, null, none)));
assert.ok(/0.5 GB/.test(lowMemorySuggestion(0.5, null, none)));
/* A death of memory, just now or kept; not an assertion. */
assert.ok(/ran out of memory/.test(lowMemorySuggestion(null, OOM, none)));
assert.strictEqual(lowMemorySuggestion(null, ASSERT, none), null);
assert.ok(/ran out of memory/.test(lowMemorySuggestion(16, null, lowMemoryStored(kept()))));

/* ---- the device check: what OK writes ------------------------------------- */

const SMALL = 'this device reports 2 GB of memory';
/* Nobody chose, nothing suggested, box left clear: nothing written. */
assert.strictEqual(lowMemoryAnswer(none, null, false, 9), null);
/* Ticked: the player's on. */
rec = lowMemoryAnswer(none, null, true, 9);
assert.strictEqual(rec.user, 'on'); assert.strictEqual(rec.user_at, 9); assert.strictEqual(rec.user_where, 'device check');
assert.strictEqual(rec.suggested, undefined);
assert.strictEqual(decide({ stored: JSON.stringify(rec) }).source, 'user_on');
/* Suggested and kept ticked: accepted. */
rec = lowMemoryAnswer(none, SMALL, true, 9);
assert.strictEqual(rec.user, 'on'); assert.strictEqual(rec.suggested, SMALL);
assert.strictEqual(decide({ stored: JSON.stringify(rec) }).on, true);
/* Suggested and cleared: declined, which the host respects. */
rec = lowMemoryAnswer(none, SMALL, false, 9);
assert.strictEqual(rec.user, 'off'); assert.strictEqual(rec.suggested, SMALL);
d = decide({ stored: JSON.stringify(rec) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'declined');
/* The safety net's death, declined: off, and the death stays in the record. */
const died = lowMemoryStored(kept());
rec = lowMemoryAnswer(died, lowMemorySuggestion(null, null, died), false, 9);
assert.strictEqual(rec.user, 'off'); assert.strictEqual(rec.death.memory, true);
d = decide({ stored: JSON.stringify(rec) });
assert.strictEqual(d.on, false); assert.strictEqual(d.source, 'declined');
/* On before, cleared now with nothing suggested: the player's off. */
rec = lowMemoryAnswer(lowMemoryStored(v2({ user: 'on' })), null, false, 9);
assert.strictEqual(rec.user, 'off'); assert.strictEqual(rec.suggested, undefined);
assert.strictEqual(decide({ stored: JSON.stringify(rec) }).source, 'user_off');
/* The same answer as before: nothing written (the date of the choice stays). */
assert.strictEqual(lowMemoryAnswer(lowMemoryStored(v2({ user: 'on' })), SMALL, true, 9), null);
assert.strictEqual(lowMemoryAnswer(lowMemoryStored(v2({ user: 'off' })), SMALL, false, 9), null);
/* Turned off, then on again: no old suggestion carried over. */
rec = lowMemoryAnswer(lowMemoryStored(v2({ user: 'off', suggested: SMALL })), null, true, 9);
assert.strictEqual(rec.user, 'on'); assert.strictEqual(rec.suggested, undefined);

console.log('lowmem_decide_test: all passed');
