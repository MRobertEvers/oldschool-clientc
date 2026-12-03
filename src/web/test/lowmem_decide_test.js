/*
 * The page's low-memory decision (torirs_host.js lowMemoryDecide), lifted out of
 * the shipped page as session_resume_test.js does: which deaths mark a device
 * low-memory, and when the mark goes. A bare abort (an assertion) marked the
 * owner's 32 GB Mac for good (DEFECTS WEB-LOWMEM-STICKY-AFTER-ANY-ABORT).
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const SRC = fs.readFileSync(path.join(__dirname, '..', 'torirs_host.js'), 'utf8');

function declaration(needle) {
  const start = SRC.indexOf(needle);
  assert.notStrictEqual(start, -1, `torirs_host.js no longer contains: ${needle}`);
  const firstBrace = SRC.indexOf('{', start);
  let depth = 0;
  for (let i = firstBrace; i < SRC.length; i++) {
    if (SRC[i] === '{') { depth++; }
    else if (SRC[i] === '}') { depth--; if (depth === 0) { return `${SRC.substring(start, i + 1)};`; } }
  }
  assert.fail(`unbalanced braces after: ${needle}`);
}

const context = {};
vm.runInNewContext(declaration('function lowMemoryDecide('), context, { filename: 'torirs_host.js' });
const { lowMemoryDecide } = context;

const base = { forced: null, mobile: false, deviceMemory: null, death: null, previousClean: false, previousBuild: '100', stored: null, now: 1000 };
const decide = over => lowMemoryDecide(Object.assign({}, base, over));
const OOM = { kind: 'abort', memory: true, why: 'out of memory: Aborted(OOM)' };
const ASSERT = { kind: 'abort', memory: false, why: 'abort: Assertion failed' };
const kept = (over) => JSON.stringify(Object.assign({ v: 1, why: 'out of memory: Aborted(OOM)', memory: true, at: 5, build: '100', clean: 0 }, over));

/* An assertion's abort is not memory: nothing set, nothing kept. */
let d = decide({ death: ASSERT });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, undefined);

/* An out-of-memory abort sets it, with why, when and the build. */
d = decide({ death: OOM });
assert.strictEqual(d.on, true);
const rec = JSON.parse(d.store);
assert.strictEqual(rec.memory, true); assert.strictEqual(rec.build, '100'); assert.strictEqual(rec.at, 1000); assert.strictEqual(rec.clean, 0);

/* A tab killed with its heap grown is memory too. */
d = decide({ death: { kind: 'killed', memory: true, why: 'killed after its heap grew' } });
assert.strictEqual(d.on, true);

/* Kept: on, the count moves only on a clean session that built a world, and
 * goes on the third. */
d = decide({ stored: kept() });
assert.strictEqual(d.on, true); assert.strictEqual(d.store, undefined);
d = decide({ stored: kept(), previousClean: true });
assert.strictEqual(d.on, true); assert.strictEqual(JSON.parse(d.store).clean, 1);
d = decide({ stored: kept({ clean: 2 }), previousClean: true });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);

/* Another build: forgotten. */
d = decide({ stored: kept({ build: '99' }), previousBuild: '100' });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);

/* 8 GB or more: an out-of-memory mark stays; anything else goes. */
d = decide({ stored: kept(), deviceMemory: 8 });
assert.strictEqual(d.on, true);
d = decide({ stored: 'abort', deviceMemory: 8 });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);

/* An older page's bare value: kept until the first clean session. */
d = decide({ stored: 'abort' });
assert.strictEqual(d.on, true);
d = decide({ stored: 'abort', previousClean: true });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);

/* ?lowmem=0 is normal and forgets; ?lowmem=1, a phone and a small device are low. */
d = decide({ forced: '0', stored: kept() });
assert.strictEqual(d.on, false); assert.strictEqual(d.store, null);
assert.strictEqual(decide({ forced: '1' }).on, true);
assert.strictEqual(decide({ mobile: true }).on, true);
assert.strictEqual(decide({ deviceMemory: 4 }).on, true);
assert.strictEqual(decide({}).on, false);

console.log('lowmem_decide_test: all passed');
