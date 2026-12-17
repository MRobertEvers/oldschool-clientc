/*
 * What a lost WebGL context does (torirs_host.js glLossDecide), lifted out of
 * the shipped page as lowmem_decide_test.js does. A lost context is survived:
 * the client pauses and re-makes the same renderer when the browser restores
 * it. It is a renderer failure only when the context does not come back in
 * time (counting only time the tab is visible), when the renderer will not
 * start again, or when the GPU keeps losing it right after restores.
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const SRC = fs.readFileSync(path.join(__dirname, '..', 'torirs_host.js'), 'utf8');

function declaration(needle) {
  const start = SRC.indexOf(needle);
  assert.notStrictEqual(start, -1, `torirs_host.js no longer contains: ${needle}`);
  const firstBrace = SRC.indexOf('{', SRC.indexOf(')', start));
  let depth = 0;
  for (let i = firstBrace; i < SRC.length; i++) {
    if (SRC[i] === '{') { depth++; }
    else if (SRC[i] === '}') { depth--; if (depth === 0) { return `${SRC.substring(start, i + 1)};`; } }
  }
  assert.fail(`unbalanced braces after: ${needle}`);
}

const context = {};
vm.runInNewContext(declaration('function glLossDecide('), context, { filename: 'torirs_host.js' });
const { glLossDecide } = context;

let checks = 0;
const run = (events, state) => {
  let s = state || null;
  const actions = [];
  for (const ev of events) {
    const out = glLossDecide(s, ev);
    s = out.state;
    actions.push(out.action.k);
  }
  return { state: s, actions, last: glLossDecide(s, { k: 'none' }) };
};
const eq = (a, b, what) => { assert.deepStrictEqual(a, b, what); checks++; };

/* A loss and a restore: pause, then resume -- never a failure. */
let r = run([{ k: 'lost', now: 1000 }, { k: 'tick', now: 3000, visibleMs: 2000 }, { k: 'restored', now: 3000 }]);
eq(r.actions, ['pause', 'none', 'resume'], 'a restored loss pauses and resumes');
eq(r.state.lost, false, 'not lost after the restore');
eq(r.state.losses, 1, 'one loss counted');
eq(r.state.restores, 1, 'one restore counted');

/* A second loss is not handled twice: the browser sends one event per loss,
 * but a stray second one changes nothing. */
r = run([{ k: 'lost', now: 0 }, { k: 'lost', now: 10 }]);
eq(r.actions, ['pause', 'none'], 'a duplicate loss event is ignored');

/* No restore in 15 s of VISIBLE time: a failure, which switches now. */
r = run([{ k: 'lost', now: 0 }, { k: 'tick', now: 14000, visibleMs: 14000 }]);
eq(r.actions, ['pause', 'none'], '14 s visible: still waiting');
let out = glLossDecide(r.state, { k: 'tick', now: 15000, visibleMs: 1000 });
eq(out.action.k, 'fail', '15 s visible without a restore fails');
eq(out.action.switchNow, true, 'the deadline failure switches to software now');
assert.match(out.action.reason, /not restored in 15 s/); checks++;

/* A hidden tab is given its context back when it is shown: hidden time does
 * not count toward the deadline. */
r = run([{ k: 'lost', now: 0 }, { k: 'tick', now: 600000, visibleMs: 0 }, { k: 'tick', now: 601000, visibleMs: 1000 }]);
eq(r.actions, ['pause', 'none', 'none'], 'ten hidden minutes are not the deadline');
out = glLossDecide(r.state, { k: 'restored', now: 602000 });
eq(out.action.k, 'resume', 'restored when shown again: resumed');

/* After the failure the client switches to software and reports it: the
 * surface comes back (for the software renderer), and later restores of the
 * old canvas are nobody's. */
r = run([{ k: 'lost', now: 0 }, { k: 'tick', now: 15000, visibleMs: 15000 },
  { k: 'restored', now: 15100 }, { k: 'reported', now: 15200, gpu: false, activeGpu: true }]);
eq(r.actions, ['pause', 'fail', 'none', 'resume'], 'a failed loss resumes on software, ignoring a late restore');
eq(r.state.failing, false, 'not failing once software runs');
eq(r.state.lost, false, 'not lost once software runs');

/* The re-bake could not start the renderer and the client went to software on
 * its own: a failure, but no switch to ask for. */
r = run([{ k: 'lost', now: 0 }, { k: 'restored', now: 2000 }]);
out = glLossDecide(r.state, { k: 'reported', now: 2100, gpu: false, activeGpu: true });
eq(out.action.k, 'fail', 'software reported right after a restore: the renderer would not start');
eq(out.action.switchNow, false, 'already on software: no switch asked');
/* ... but a player's own pick of software later is not one. */
out = glLossDecide(r.state, { k: 'reported', now: 2000 + 10001, gpu: false, activeGpu: true });
eq(out.action.k, 'none', 'software picked well after a restore is not a failure');
/* ... nor is the same renderer reporting itself again. */
out = glLossDecide(r.state, { k: 'reported', now: 2100, gpu: true, activeGpu: true });
eq(out.action.k, 'none', 'a GPU renderer reported after a restore is the re-bake working');

/* Losses spread out over a long session are all survived. */
r = run([
  { k: 'lost', now: 0 }, { k: 'restored', now: 1000 },
  { k: 'lost', now: 120000 }, { k: 'restored', now: 121000 },
  { k: 'lost', now: 240000 }, { k: 'restored', now: 241000 },
  { k: 'lost', now: 360000 }, { k: 'restored', now: 361000 },
]);
eq(r.actions, ['pause', 'resume', 'pause', 'resume', 'pause', 'resume', 'pause', 'resume'], 'four losses minutes apart: all survived');

/* A GPU that keeps falling over: the second loss within a minute of a restore
 * fails the renderer (the first is survived). */
r = run([
  { k: 'lost', now: 0 }, { k: 'restored', now: 1000 },
  { k: 'lost', now: 20000 }, { k: 'restored', now: 21000 },
  { k: 'lost', now: 40000 },
]);
eq(r.actions, ['pause', 'resume', 'pause', 'resume', 'fail'], 'lost again within a minute of a restore twice: a failure');
eq(r.state.failing, true, 'failing until software reports');

/* A restore with nothing lost (another canvas's, or a late one) is ignored. */
out = glLossDecide(null, { k: 'restored', now: 5 });
eq(out.action.k, 'none', 'a restore with nothing lost does nothing');
out = glLossDecide(null, { k: 'tick', now: 5, visibleMs: 99999 });
eq(out.action.k, 'none', 'time passing with nothing lost does nothing');

console.log(`gl_loss_decide_test: ${checks} checks passed`);
