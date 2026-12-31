/*
 * The page's fields over the login form (login_fields.js), in a page that this test makes up: what the game tells of
 * its form goes in, what the fields send comes out.
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const SOURCE = path.join(__dirname, '..', 'login_fields.js');
const NAME = 0;
const PASSWORD = 1;

function makeElement(document, id) {
  const kinds = {};
  return {
    id, value: '', style: {}, readOnly: false, hidden: true, selectionStart: 0, selectionEnd: 0, filled: false,
    addEventListener: (kind, act) => (kinds[kind] ??= []).push(act),
    hear(kind, event = {}) { (kinds[kind] || []).forEach((act) => act({ target: this, ...event })); },
    setSelectionRange(from, to) { this.selectionStart = from; this.selectionEnd = to; },
    matches() { return this.filled; },
    focus() {
      if (document.activeElement === this) return;
      document.activeElement = this;
      this.hear('focus');
    },
    blur() { document.activeElement = null; },
  };
}

function openPage({ mobile = false, saved = null } = {}) {
  const document = Object.assign(makeElement(null, 'document'), { activeElement: null });
  const inputs = [makeElement(document, 'login-name'), makeElement(document, 'login-password')];
  const form = Object.assign(makeElement(document, 'login-fields'), {
    querySelectorAll: () => inputs,
    contains: (element) => inputs.includes(element),
    requestSubmit() { this.hear('submit', { preventDefault() {} }); },
  });
  const canvas = Object.assign(makeElement(document, 'canvas'), {
    getBoundingClientRect: () => ({ left: 10, top: 20, width: 500, height: 400 }),
  });
  const sent = [];
  const offered = [];
  const keyboard = [];

  document.getElementById = (id) => ({ 'login-fields': form, canvas })[id];
  form.addEventListener('submit', () => offered.push(inputs.map((input) => input.value)));
  const world = vm.createContext({
    document, addEventListener() {}, torirsMobileDevice: { mobile }, torirsSoftKeyboard: (isOn) => keyboard.push(isOn),
    navigator: {
      credentials: {
        get: async () => saved,
        store: async (made) => { offered.push(['store', made.form === form]); },
        preventSilentAccess: async () => { offered.push(['no silent login']); },
      },
    },
    Module: {
      ccall: (name, answer, kinds, [field, text]) => sent.push([field, text]),
      _WebClient_FocusLoginField: (field) => sent.push(['focus', field]),
      _WebClient_SubmitLoginForm: () => sent.push(['submit']),
    },
  });
  vm.runInContext(`globalThis.window = globalThis;
    globalThis.PasswordCredential = class { constructor(form) { this.form = form; } };
    ${fs.readFileSync(SOURCE, 'utf8')}
    globalThis.fields = loginFields;`, world, { filename: SOURCE });
  const tell = (what = {}) => world.fields.update({
    showing: true, connecting: false, inGame: false, backingW: 1000, backingH: 800, focus: NAME, passwordLen: 0, username: '',
    fields: [{ x: 100, y: 200, w: 200, h: 16 }, { x: 102, y: 216, w: 200, h: 16 }], ...what,
  });
  const press = (field, key) => {
    inputs[field].hear('keydown', { key, stopPropagation() {}, preventDefault() {} });
    return document.activeElement === inputs[NAME] ? NAME : PASSWORD;
  };
  const type = (field, text) => {
    inputs[field].value = text;
    inputs[field].hear('input');
  };
  return { document, form, inputs, canvas, sent, offered, keyboard, world, tell, press, type, take: () => sent.splice(0) };
}

function testPlace() {
  const page = openPage();

  assert.strictEqual(page.form.hidden, true);
  page.tell();
  assert.strictEqual(page.form.hidden, false);
  assert.strictEqual(page.document.activeElement, page.inputs[NAME]);
  /* The canvas is drawn at half its pixels. */
  const { left, top, width, height } = page.inputs[NAME].style;
  assert.deepStrictEqual([left, top, width, height], ['60px', '120px', '100px', '8px']);
  assert.strictEqual(page.inputs[PASSWORD].style.top, '128px');
  page.tell({ showing: false });
  assert.strictEqual(page.form.hidden, true);
  assert.strictEqual(page.document.activeElement, null);
}

function testKeys() {
  const page = openPage();

  page.tell();
  page.take();
  page.type(NAME, 'somebody');
  assert.deepStrictEqual(page.take(), [[NAME, 'somebody']]);
  assert.strictEqual(page.press(NAME, 'Tab'), PASSWORD);
  assert.deepStrictEqual(page.take(), [['focus', PASSWORD]]);
  page.tell({ username: 'somebody', focus: PASSWORD });
  assert.strictEqual(page.press(PASSWORD, 'Tab'), NAME);
  page.tell({ username: 'somebody', focus: NAME });
  assert.strictEqual(page.press(NAME, 'Enter'), PASSWORD);

  /* Two keys before the game has had a frame: it is told both. */
  page.tell({ username: 'somebody', focus: PASSWORD });
  page.take();
  page.press(PASSWORD, 'Tab');
  page.press(NAME, 'Enter');
  assert.deepStrictEqual(page.take(), [['focus', NAME], ['focus', PASSWORD]]);

  /* SDL hears Escape and nothing else that goes down. */
  for (const [key, isStopped] of [['a', true], ['Tab', true], ['Enter', true], ['Escape', false]]) {
    let stopped = false;
    page.inputs[NAME].hear('keydown', { key, stopPropagation() { stopped = true; }, preventDefault() {} });
    assert.strictEqual(stopped, isStopped, key);
  }
}

function testLogin() {
  const page = openPage();

  page.tell();
  page.type(NAME, 'somebody');
  page.type(PASSWORD, 'secret7');
  page.tell({ username: 'somebody', passwordLen: 7, focus: PASSWORD });
  page.take();
  page.form.requestSubmit();
  assert.deepStrictEqual(page.take(), [['submit']]);
  page.offered.length = 0;

  /* The game forgets the password as it sends it; it stays here, for the offer to save it. */
  page.tell({ connecting: true, username: 'somebody', focus: PASSWORD });
  assert.strictEqual(page.inputs[PASSWORD].value, 'secret7');
  assert.strictEqual(page.inputs[PASSWORD].readOnly, true);
  page.tell({ username: 'somebody', focus: PASSWORD }); /* refused */
  assert.strictEqual(page.inputs[PASSWORD].value, '');
  assert.strictEqual(page.inputs[PASSWORD].readOnly, false);
  assert.strictEqual(page.form.hidden, false);
  assert.deepStrictEqual(page.offered, []);

  page.type(PASSWORD, 'secret8');
  page.tell({ connecting: true, username: 'somebody', focus: PASSWORD });
  page.take();
  page.tell({ showing: false, inGame: true });
  assert.deepStrictEqual(page.offered, [['somebody', 'secret8'], ['store', true]]);
  assert.deepStrictEqual(page.take(), []); /* it is no second login */
  assert.deepStrictEqual(page.inputs.map((input) => input.value), ['', '']);
  assert.strictEqual(page.form.hidden, true);

  /* After a logout nobody is logged in without being asked. */
  page.offered.length = 0;
  page.tell({ showing: false });
  assert.deepStrictEqual(page.offered, [['no silent login']]);
}

/* A login without the form (a saved account's) saves nothing, though something was typed before. */
function testLoginWithoutForm() {
  const page = openPage();

  page.tell();
  page.type(NAME, 'somebody');
  page.type(PASSWORD, 'secret7');
  page.tell({ showing: false, username: 'somebody', passwordLen: 7 });
  assert.strictEqual(page.inputs[PASSWORD].value, 'secret7'); /* the game has it too */
  page.tell({ showing: false, connecting: true, username: 'somebody' });
  page.tell({ showing: false, inGame: true });
  assert.deepStrictEqual(page.offered, []);
  assert.strictEqual(page.inputs[PASSWORD].value, '');
}

/* What a browser has filled in and told nobody goes to the game with the first click. */
function testFilled() {
  const page = openPage();

  page.tell();
  page.take();
  page.inputs[NAME].value = 'somebody';
  page.inputs[PASSWORD].value = 'secret7';
  page.inputs[PASSWORD].filled = true;
  page.document.hear('pointerdown');
  assert.deepStrictEqual(page.take(), [[NAME, 'somebody'], [PASSWORD, 'secret7']]);
  page.tell({ username: 'somebody', passwordLen: 7 });
  page.document.hear('pointerdown');
  assert.deepStrictEqual(page.take(), []);

  /* The game's field takes fewer letters. */
  page.type(PASSWORD, 'secret789');
  page.tell({ username: 'somebody', passwordLen: 7 });
  assert.strictEqual(page.inputs[PASSWORD].value, 'secret7');

  /* A name and a password that the game had before the page's fields came are not emptied. */
  const other = openPage();
  other.tell({ username: 'somebody', passwordLen: 7, focus: PASSWORD });
  assert.strictEqual(other.inputs[NAME].value, 'somebody');
  other.take();
  other.document.hear('pointerdown');
  assert.deepStrictEqual(other.take(), []);
}

async function testAskedBrowser() {
  const page = openPage({ saved: { id: 'somebody', password: 'secret7' } });

  page.tell();
  await new Promise((resolve) => setImmediate(resolve));
  assert.deepStrictEqual(page.take().filter(([what]) => what !== 'focus'), [[NAME, 'somebody'], [PASSWORD, 'secret7']]);
  assert.strictEqual(page.document.activeElement, page.inputs[PASSWORD]);
}

/* The hidden field of the page's keyboard and these do not take the focus from each other. */
function testPhone() {
  const page = openPage({ mobile: true });

  page.world.torirsSoftKeyboard(true);
  assert.deepStrictEqual(page.keyboard.splice(0), [true]);
  page.tell();
  page.document.activeElement = null;
  page.world.torirsSoftKeyboard(true);
  assert.deepStrictEqual(page.keyboard, []);
  assert.strictEqual(page.document.activeElement, page.inputs[NAME]);
  page.document.activeElement = null;
  page.document.hear('touchend', { target: page.canvas });
  assert.strictEqual(page.document.activeElement, page.inputs[NAME]);
  page.tell({ showing: false });
  page.world.torirsSoftKeyboard(false);
  assert.deepStrictEqual(page.keyboard, [false]);
}

(async () => {
  testPlace();
  testKeys();
  testLogin();
  testLoginWithoutForm();
  testFilled();
  await testAskedBrowser();
  testPhone();
  console.log('login_fields_test: ok');
})();
