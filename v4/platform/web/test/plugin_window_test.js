/*
 * What the page does for the window of the plugins: the button for fullscreen (fullscreen.js), and the
 * keys of the clipboard (hands.js).
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const HERE = path.join(__dirname, '..');

function run(world, name) {
  vm.runInContext(fs.readFileSync(path.join(HERE, name), 'utf8'), world, { filename: name });
}

function makeElement() {
  const kinds = {};
  return {
    hidden: true, dataset: {}, style: {}, kinds,
    setAttribute(name, value) { this[name] = value; },
    addEventListener: (kind, act) => (kinds[kind] ??= []).push(act),
    hear(kind, event = {}) { (kinds[kind] || []).forEach((act) => act(event)); },
  };
}

/* ---- fullscreen ---- */

/* `browser`: has (it can be had), opened (from the Home Screen), mobile, ios. */
function openFullscreen(browser) {
  const document = Object.assign(makeElement(), { fullscreenEnabled: browser.has, fullscreenElement: null });
  const asked = { in: 0, out: 0 };
  let now = 0;

  const turn = (is) => {
    document.fullscreenElement = is ? {} : null;
    document.hear('fullscreenchange');
  };
  document.documentElement = { requestFullscreen: () => { asked.in++; turn(true); return Promise.resolve(); } };
  document.exitFullscreen = () => { asked.out++; turn(false); };
  const world = vm.createContext({
    document, navigator: { standalone: browser.opened }, matchMedia: () => ({ matches: false }), performance: { now: () => now },
  });
  run(world, 'fullscreen.js');
  const corner = makeElement();
  const close = makeElement();
  const hint = Object.assign(makeElement(), { querySelector: () => close });
  const fullscreen = new (vm.runInContext('Fullscreen', world))(corner, hint, { mobile: !!browser.mobile, ios: !!browser.ios });
  const tap = () => { now += 1000; document.hear('pointerup'); };
  return { fullscreen, corner, close, hint, asked, tap, turn, wait: () => { now += 1000; } };
}

function testFullscreenOnDesktop() {
  const t = openFullscreen({ has: true });
  const told = [];

  assert.strictEqual(t.corner.hidden, false);
  t.corner.onclick();
  assert.deepStrictEqual([t.asked.in, t.fullscreen.state], [1, 3]);
  t.fullscreen.putOnRail((state) => told.push(state));
  assert.strictEqual(t.corner.hidden, true, 'the rail has it');
  t.turn(false); /* Escape */
  t.wait();
  t.fullscreen.toggle();
  t.wait();
  t.fullscreen.toggle();
  assert.deepStrictEqual(told, [3, 1, 3, 1]);
  assert.deepStrictEqual(t.asked, { in: 2, out: 1 });
  t.tap();
  assert.strictEqual(t.asked.in, 2, 'a click asks for nothing');
  t.fullscreen.takeOffRail();
  assert.strictEqual(t.corner.hidden, false, 'the page has it again');
}

function testFullscreenOnPhone() {
  const t = openFullscreen({ has: true, mobile: true });

  assert.strictEqual(t.corner.hidden, true, 'nothing covers the map');
  t.tap();
  t.fullscreen.toggle();
  assert.deepStrictEqual(t.asked, { in: 1, out: 0 }, 'the tap on the button is one wish, not two');
  t.turn(false); /* a swipe */
  t.tap();
  assert.strictEqual(t.asked.in, 2);
  t.wait();
  t.fullscreen.toggle();
  t.tap();
  assert.deepStrictEqual(t.asked, { in: 2, out: 1 }, 'left by the button: it is not asked for again');
}

function testFullscreenOnIphone() {
  const t = openFullscreen({ has: false, mobile: true, ios: true });

  t.tap();
  assert.strictEqual(t.fullscreen.state, 1);
  t.fullscreen.toggle();
  assert.strictEqual(t.hint.hidden, false);
  t.close.onclick();
  assert.strictEqual(t.hint.hidden, true);
  assert.strictEqual(openFullscreen({ has: false, opened: true, mobile: true, ios: true }).fullscreen.state, 0);
  assert.strictEqual(openFullscreen({ has: false }).fullscreen.state, 0);
}

/* ---- the clipboard ---- */

function openHands(platform = 'MacIntel') {
  const page = makeElement(); /* document and window */
  const said = [];
  let now = 0;
  const window = { torirs4: {}, Module: {
    _torirs_web_chord_key: (letter, isDown) => said.push(`${isDown ? '+' : '-'}${letter ? String.fromCharCode(letter) : 'ctrl'}`),
    ccall: (name, kind, kinds, values) => said.push(values[0]),
  } };
  const world = vm.createContext({
    window, Module: window.Module, performance: { now: () => now }, torirsPageKeyboard() {},
    document: Object.assign(page, { getElementById: () => makeElement() }), console,
    addEventListener: page.addEventListener, getComputedStyle: () => ({}),
    navigator: { platform, clipboard: { writeText: async (text) => said.push(`copied ${text}`) } },
  });

  run(world, 'hands.js');
  const key = (kind, name, held = {}) => {
    let isHeard = true; /* by SDL */
    page.hear(kind, { type: kind, key: name, target: {}, stopImmediatePropagation: () => { isHeard = false; }, ...held });
    return isHeard;
  };
  return { key, page, said, clipboard: vm.runInContext('clipboard', world), wait: (ms) => { now += ms; } };
}

function testChords() {
  const t = openHands();

  /* A Mac: no word of a letter that is let go of while Command is held. */
  assert(t.key('keydown', 'Meta', { metaKey: true }));
  assert(!t.key('keydown', 'v', { metaKey: true }));
  assert(!t.key('keydown', 'v', { metaKey: true, repeat: true }));
  assert(!t.key('keydown', 'v', { metaKey: true }));
  assert(t.key('keydown', 'r', { metaKey: true }), 'the browser keeps its own');
  t.key('keyup', 'Meta');
  assert.deepStrictEqual(t.said.splice(0), ['+ctrl', '+v', '-v', '+v', '-v', '-ctrl']);
  /* Elsewhere: Ctrl itself is SDL's, and V is not, or there would be no paste. */
  assert(t.key('keydown', 'Control', { ctrlKey: true }));
  assert(t.key('keydown', 'c', { ctrlKey: true }));
  assert(!t.key('keydown', 'v', { ctrlKey: true }));
  t.key('keyup', 'v', { ctrlKey: true });
  assert(t.key('keydown', 'v'), 'a letter that is typed');
  assert(t.key('keydown', 'v', { ctrlKey: true, altKey: true }), 'AltGr types');
  assert.deepStrictEqual(t.said.splice(0), ['+v', '-v']);
  /* The Windows key is not Command. */
  const windows = openHands('Win32');
  assert(windows.key('keydown', 'Meta', { metaKey: true }) && windows.key('keydown', 'v', { metaKey: true }));
  assert.deepStrictEqual(windows.said, []);
}

function testClipboard() {
  const t = openHands();
  const paste = (text) => t.page.hear('paste', { target: {}, clipboardData: { getData: () => text } });

  paste('two\nlines');
  assert.deepStrictEqual(t.said.splice(0), ['two lines'], 'it is typed for the game');
  assert.strictEqual(t.clipboard.takePasted(), 'two lines');
  assert.strictEqual(t.clipboard.takePasted(), '', 'and taken once');
  paste('old');
  t.said.length = 0;
  t.wait(1500);
  assert.strictEqual(t.clipboard.takePasted(), '', 'what was pasted long ago is not pasted now');
  t.clipboard.copy('347');
  assert.deepStrictEqual(t.said, ['copied 347']);
}

testFullscreenOnDesktop();
testFullscreenOnPhone();
testFullscreenOnIphone();
testChords();
testClipboard();
console.log('plugin_window_test: all passed');
