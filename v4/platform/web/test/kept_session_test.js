/*
 * What a page keeps of its session, and who gets it: kept_session.js. When the client says so is
 * tested with the client (v4/test/login_test.c), and the whole with a real server and a browser.
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const SOURCE = fs.readFileSync(path.join(__dirname, '..', 'kept_session.js'), 'utf8');
const KEY = '11,-22,33,-44,5,0,1';
const WORLD = 'manifests/a.ini wss://here/game';
const ENTRY = 'torirs4.kept_session';
const GIVEN = ['--user', 'somebody', '--resume', KEY];

/* The locks of one browser: a page has its own until it is gone. */
class Locks {
  #held = new Map();

  request(name, options, act) {
    if (!act) [options, act] = [{}, options];
    const before = this.#held.get(name);
    const go = () => {
      let release;
      this.#held.set(name, { gone: new Promise((resolve) => { release = resolve; }), release });
      return Promise.resolve(act()).finally(() => this.release(name));
    };
    if (!before) return go();
    return new Promise((resolve, reject) => {
      options.signal?.addEventListener('abort', () => reject(new Error('aborted')));
      before.gone.then(() => resolve(go()));
    });
  }

  release(name) {
    this.#held.get(name)?.release();
    this.#held.delete(name);
  }

  names() { return [...this.#held.keys()]; }
}

/* A tab: its storage stays from one page to the next. */
class Tab {
  kept = {};
  refuses = false;

  constructor(locks) { this.locks = locks; }

  open(world = WORLD) {
    const { kept } = this;
    const tab = this;
    const before = this.locks ? this.locks.names() : [];
    const context = {
      navigator: { locks: this.locks }, AbortController, setTimeout, clearTimeout,
      get sessionStorage() {
        if (tab.refuses) throw new Error('refused');
        return {
          getItem: (key) => kept[key] ?? null,
          setItem: (key, value) => { kept[key] = String(value); },
          removeItem: (key) => { delete kept[key]; },
        };
      },
    };
    vm.runInNewContext(`${SOURCE}\nthis.KeptSession = KeptSession;`, context);
    const page = new context.KeptSession(world);
    this.lock = this.locks && this.locks.names().find((name) => !before.includes(name));
    return page;
  }

  /* The page is gone: loaded again, closed, thrown away. */
  leave() { if (this.locks) this.locks.release(this.lock); }
}

const same = (is, want, why) => assert.deepStrictEqual([...is], want, why);

(async () => {
  for (const locks of [new Locks(), undefined]) { /* an old Safari has none */
    const tab = new Tab(locks);
    same(await tab.open().findArguments([]), [], 'a first page has nothing to go on with');
    tab.leave();
    tab.open().keep('somebody', KEY);
    assert.ok(!/pass/i.test(tab.kept[ENTRY]));
    tab.leave();
    same(await tab.open().findArguments([]), GIVEN, 'loaded again');
    tab.leave();
    same(await tab.open().findArguments([]), GIVEN, 'and again, before it was logged in');
    tab.leave();

    const other = tab.open('manifests/a.ini wss://there/game');
    same(await other.findArguments([]), [], 'another server');
    tab.leave();
    same(await tab.open('manifests/b.ini wss://here/game').findArguments([]), [], 'another manifest');
    tab.leave();
    same(await tab.open().findArguments(['--user', 'another']), [], 'the address names another player');
    tab.leave();

    const page = tab.open();
    same(await page.findArguments(['--renderer', 'soft']), GIVEN);
    page.keep('somebody', '1,2,3,4,5,2,0');
    tab.leave();
    const next = tab.open();
    same((await next.findArguments([])).slice(-1), ['1,2,3,4,5,2,0'], 'the last key');
    next.keep('', '');
    assert.deepStrictEqual(tab.kept, {}, 'forgotten: nothing is left');
    tab.leave();
    same(await tab.open().findArguments([]), []);
    tab.leave();
  }

  /* A copy of a tab that plays, and one of a tab that is closed. */
  const locks = new Locks();
  const first = new Tab(locks);
  first.open().keep('somebody', KEY);
  const copy = new Tab(locks);
  copy.kept = { ...first.kept };
  same(await copy.open().findArguments([]), [], 'the first tab still plays');
  assert.deepStrictEqual(copy.kept, {}, 'and the copy never tries it again');
  assert.ok(first.kept[ENTRY], 'the first one keeps its own');
  const late = new Tab(locks);
  late.kept = { ...first.kept };
  const wanted = late.open().findArguments([]);
  setTimeout(() => first.leave(), 200);
  same(await wanted, GIVEN, 'a page that is just being left still has its lock for a moment');

  const junk = ['', 'no json', 'null', '{}', '[]', '7', ...[
    { world: WORLD, page: 'x', user: '', key: KEY }, { world: WORLD, page: 'x', user: ['somebody'], key: KEY },
    { world: WORLD, page: 'x', user: 'somebody' }, { world: WORLD, page: 'x', user: 'somebody', key: 'secret7' },
    { world: WORLD, page: 'x', user: 'somebody', key: '1,2,3,4,5' }, { world: WORLD, user: 'somebody', key: KEY },
    { world: WORLD, page: 'x', user: 'somebody', key: `${KEY},1` }, { world: WORLD, page: 'x', user: 'somebody', key: `${KEY},1,2,3,4,5` }, { world: WORLD, page: 'x', user: 'somebody', key: `${KEY}\n` },
  ].map((entry) => JSON.stringify(entry))];
  for (const entry of junk) {
    const tab = new Tab(new Locks());
    tab.kept[ENTRY] = entry;
    same(await tab.open().findArguments([]), [], entry);
  }

  const closed = new Tab(new Locks());
  closed.refuses = true;
  const both = new Tab(new Locks());
  both.open().keep('somebody', `${KEY},-1,2,-3,4`);
  both.leave();
  same((await both.open().findArguments([])).slice(-1), [`${KEY},-1,2,-3,4`], 'a key that was asked for, with the one before');

  const page = closed.open();
  page.keep('somebody', KEY);
  page.keep('', '');
  same(await page.findArguments([]), [], 'a browser that keeps nothing');
  console.log('kept_session_test: PASS');
})().catch((error) => { console.error(error); process.exit(1); });
