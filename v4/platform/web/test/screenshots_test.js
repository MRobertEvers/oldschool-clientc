/*
 * What a plugin asks about its kept pictures (screenshots.js), with v3's rules beside it (screenshot_rules.js, as
 * the build has taken them out).
 *
 *     make -C v4/platform/web test
 */
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

async function testScreenshots() {
  const files = new Map([
    ['own//plugin_assets/screenshot/anna/one.png', Uint8Array.of(1, 2, 3)],
    ['own//plugin_assets/screenshot/two.PNG', Uint8Array.of(4)],
    ['own//plugin_assets/screenshot/notes.txt', Uint8Array.of(5)],
    ['own//plugin_assets/other/three.png', Uint8Array.of(6)],
  ]);
  const store = {
    fileGet: async (name) => files.get(name) || null,
    fileKeysUnder: async (prefix) => [...files.keys()].filter((name) => name.startsWith(prefix)),
  };
  const saved = [];
  const world = vm.createContext({
    TextEncoder, Blob: class { constructor(parts, { type }) { Object.assign(this, { bytes: parts[0], type }); } },
    URL: { createObjectURL: (blob) => blob, revokeObjectURL() {} }, setTimeout() {},
    crcOf: () => 7,
    document: {
      body: { appendChild() {} },
      createElement: () => ({ click() { saved.push([this.download, this.href.type, this.href.bytes]); }, remove() {} }),
    },
  });
  for (const file of [path.join(process.argv[2], 'screenshot_rules.js'), path.join(__dirname, '..', 'screenshots.js')])
    vm.runInContext(fs.readFileSync(file, 'utf8'), world, { filename: file });
  const ask = (verb, body) => vm.runInContext('answerScreenshotsRequest', world)(store, verb, body);
  const all = 'dir=/plugin_assets/screenshot/\n';

  assert.strictEqual(await ask('list', all), 'ok\nanna/one.png\t0\t0\ntwo.PNG\t0\t0\n');
  assert.strictEqual(await ask('list', 'dir=/nowhere\n'), 'ok\n');
  assert.strictEqual(await ask('download', 'path=/plugin_assets/screenshot/anna/one.png\n'), 'ok\n1\n');
  assert.deepStrictEqual(saved.pop().slice(0, 2), ['one.png', 'image/png']);
  assert.strictEqual(await ask('download', all), 'ok\n2\n');
  const [name, type, zip] = saved.pop();
  assert(/^screenshots_.*\.zip$/.test(name) && type === 'application/zip');
  assert(Buffer.from(zip).includes('anna/one.png'));
  assert(/^error/.test(await ask('download', 'path=/x.png\n')));
  assert(/^error/.test(await ask('download', 'dir=/nowhere\n')));
  assert(/^unsupported/.test(await ask('reveal', all)));
  assert.strictEqual(saved.length, 0);
}

testScreenshots().then(() => console.log('screenshots_test: all passed'), (error) => {
  console.error(error);
  process.exit(1);
});
