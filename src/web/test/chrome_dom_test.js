/* The web adapter driven against a fake application document and a recording
 * canonical runtime. Canonical DOM behavior itself lives in
 * plugin_chrome/test/runtime_test.js; this pins the one-frame host boundary. */
'use strict';

const assert = require('assert');
const path = require('path');

function node(tag) {
  const value = {
    tagName: String(tag).toUpperCase(), children: [], parentNode: null,
    className: '', hidden: false, style: {}, _attrs: {}, _events: {},
    clientWidth: 0, clientHeight: 500
  };
  value.classList = {
    contains(name) { return value.className.split(/\s+/).includes(name); },
    add(name) { if (!this.contains(name)) value.className = `${value.className} ${name}`.trim(); },
    remove(name) {
      value.className = value.className.split(/\s+/).filter(v => v && v !== name).join(' ');
    },
    toggle(name, on) { if (on) this.add(name); else this.remove(name); }
  };
  value.style.setProperty = (name, item) => { value.style[name] = item; };
  value.appendChild = child => {
    child.parentNode = value;
    value.children.push(child);
    return child;
  };
  value.removeChild = child => {
    const index = value.children.indexOf(child);
    if (index >= 0) value.children.splice(index, 1);
    child.parentNode = null;
  };
  value.setAttribute = (name, item) => { value._attrs[name] = String(item); };
  value.getAttribute = name => value._attrs[name] || null;
  value.addEventListener = (name, fn) => {
    (value._events[name] = value._events[name] || []).push(fn);
  };
  value.fire = name => {
    const event = {
      target: value, defaultPrevented: false, propagationStopped: false,
      preventDefault() { event.defaultPrevented = true; },
      stopPropagation() { event.propagationStopped = true; },
    };
    (value._events[name] || []).forEach(fn => fn(event));
    return event;
  };
  value.getBoundingClientRect = () => ({ width: value.clientWidth, height: value.clientHeight });
  value.focus = () => { value.focused = true; };
  if (value.tagName === 'IFRAME') value.contentWindow = {};
  return value;
}

function fixture() {
  const ids = {};
  const document = {
    documentElement: node('html'), body: node('body'),
    createElement: node,
    getElementById(id) { return ids[id] || null; }
  };
  function add(id, tag, parent) {
    const item = node(tag);
    item.id = id;
    ids[id] = item;
    if (parent) parent.appendChild(item);
    return item;
  }
  const app = add('torirs-app', 'div', document.body);
  app.clientWidth = 900;
  const layout = add('app-content', 'main', app);
  layout.clientWidth = 900;
  const game = add('game-region', 'div', layout);
  const canvas = add('canvas', 'canvas', game);
  const mount = add('plugin-chrome-mount', 'aside', layout);
  mount.hidden = true;
  return { document, ids, app, layout, game, canvas, mount };
}

const built = fixture();
const selects = [];
const layouts = [];
const resize = [];
const focused = [];
const global_ = {
  document: built.document,
  innerWidth: 900,
  Uint8Array,
  btoa(value) { return Buffer.from(value, 'binary').toString('base64'); },
  addEventListener(name, fn) { if (name === 'resize') resize.push(fn); },
  Module: {
    _ToriRSChromeExecWeb_RequestSelect(plugin, generation) {
      selects.push({ plugin, generation });
    },
    _ToriRSChromeExecWeb_RequestLayout(...args) { layouts.push(args); }
  },
  torirsPluginChromeEditorFocus(value, generation) { focused.push({ value, generation }); }
};
global_.window = global_;

const modulePath = path.join(__dirname, '..', 'torirs_chrome.js');
const priorWindow = global.window;
const priorDocument = global.document;
global.window = global_;
global.document = built.document;
delete require.cache[require.resolve(modulePath)];
const exported = require(modulePath);
global.window = priorWindow;
global.document = priorDocument;

const host = global_.torirsPluginChromeHost;
assert(host instanceof exported.PluginChromeHost);
assert.strictEqual(built.mount.children.length, 0, 'no bundle is loaded until the client asks');
assert.strictEqual(global_.torirsPluginChromeShow(0), true, 'the client asks');
assert.strictEqual(built.mount.children.length, 1, 'one app-owned frame is mounted');
const frame = built.mount.children[0];
assert.strictEqual(frame.tagName, 'IFRAME');
assert.strictEqual(frame.src, 'plugin_chrome/modern.html');
assert.strictEqual(frame.getAttribute('sandbox'), 'allow-scripts allow-same-origin');

const received = [];
let rejectPage = false;
let rejectCustom = false;
const runtime = {
  receive(message) {
    if (rejectPage && /^page\./.test(message.type)) {
      rejectPage = false;
      return false;
    }
    if (rejectCustom && message.type === 'custom.bitmap') {
      rejectCustom = false;
      return false;
    }
    received.push(JSON.parse(JSON.stringify(message)));
    return true;
  }
};
assert(host.attachRuntime(runtime, frame.contentWindow));
assert.strictEqual(received[0].type, 'theme', 'theme reaches runtime before retained state');
assert.strictEqual(received[0].assets.buttonMiddle, 'skin/ButtonMid.png');

const entries = [{ kind: 1, p: -2, pw: 320, title: 'Manage Plugins', icon: '', badge: '' }];
for (let i = 0; i < 32; i++) entries.push({
  kind: 2, p: i, pw: i === 31 ? 400 : (i === 2 ? 480 : 320),
  title: `Plugin ${i}`, icon: `p${i}.png`, badge: i === 31 ? '9' : '',
  attention: i === 31
});

global_.torirsChromeRailSync({
  r: 4, g: 7, pg: 20, a: 31, l: 31, s: 31, x: 1, entries
});
let message = received[received.length - 1];
assert.strictEqual(message.type, 'rail.snapshot');
assert.strictEqual(message.protocol, 1);
assert.strictEqual(message.entries.length, 33, 'Manage and every plugin share one rail');
assert.strictEqual(message.entries[0].pluginIndex, -2, 'Manage sentinel survives translation');
assert.strictEqual(message.entries[32].iconAsset, 'p31.png');
assert.strictEqual(host.layoutMode, 'exclusive', 'compact web allocation replaces the game');
assert.strictEqual(built.game.hidden, true);
assert.strictEqual(built.mount.children[0], frame, 'rail updates never replace the iframe');

/* Once there is room for split mode, metadata from differently sized plugin
 * pages cannot resize either the chrome mount or the game allocation. */
built.app.clientWidth = built.layout.clientWidth = global_.innerWidth = 1200;
resize[0]();
assert.strictEqual(host.layoutMode, 'split');
assert.strictEqual(built.mount.style.width, '362px');
assert.strictEqual(
  built.document.documentElement.style['--torirs-dock-width'], '362px');
global_.torirsChromeRailSync({
  r: 4, g: 7, pg: 20, a: 2, l: 2, s: 2, x: 1, entries
});
assert.strictEqual(built.mount.style.width, '362px',
  'switching 400px to 480px metadata keeps the fixed 320px pane');
assert.strictEqual(
  built.document.documentElement.style['--torirs-dock-width'], '362px',
  'tab replacement does not change the game reservation');
global_.torirsChromeRailSync({
  r: 4, g: 7, pg: 20, a: 31, l: 31, s: 31, x: 1, entries
});
built.app.clientWidth = built.layout.clientWidth = global_.innerWidth = 900;
resize[0]();

assert.strictEqual(global_.torirsChromeOpen(), true);
assert.strictEqual(typeof global_.torirsChromeApplyBatch, 'function',
  'the Wasm executor has one-call retained transaction delivery');
global_.torirsChromeApply({ k: exported.CMD.SYNC_BEGIN });
global_.torirsChromeApply({ k: exported.CMD.CHECK_STYLE, p: -1, w: -1, v: 1 });
global_.torirsChromeApply({
  k: exported.CMD.PANEL_OPEN, p: 3, w: -1, v: 1, text: 'Plugin 31'
});
global_.torirsChromeApply({
  k: exported.CMD.WIDGET_ADD, p: 3, w: 5, tab: -1, v: exported.W.CHECKBOX,
  label: 'Enabled', s: 501
});
global_.torirsChromeApply({ k: exported.CMD.WIDGET_CHECKED, p: 3, w: 5, v: 1 });
global_.torirsChromeApply({ k: exported.CMD.SYNC_END });
message = received[received.length - 1];
assert.strictEqual(message.type, 'page.snapshot', 'first transaction is one atomic snapshot');
assert.strictEqual(message.pageGeneration, 20);
assert.strictEqual(message.checkStyle, 1);
assert.strictEqual(message.commands.find(command => command.w === 5).s, 501,
  'widget semantic serial crosses unchanged');
assert.strictEqual(message.commands.find(command => command.w === 5).b, -1,
  'an ADD that stated no position crosses as append');

/* A re-identified row is a REMOVE and an ADD between unchanged neighbours, so
 * the ADD's anchor is the only thing keeping it off the bottom of the page.
 * This adapter is a whitelist: a field it forgets is a field the frame never
 * sees, and nothing anywhere reports the loss. */
assert.strictEqual(global_.torirsChromeApplyBatch([
  { k: exported.CMD.SYNC_BEGIN },
  { k: exported.CMD.WIDGET_REMOVE, p: 3, w: 12 },
  { k: exported.CMD.WIDGET_ADD, p: 3, w: 12, tab: -1, v: exported.W.CHECKBOX,
    label: 'Verbose', s: 511, b: 5 },
  { k: exported.CMD.SYNC_END }
]), true);
message = received[received.length - 1];
assert.strictEqual(
  message.commands.find(command => command.k === exported.CMD.WIDGET_ADD).b, 5,
  'the insertion anchor crosses the one-frame host boundary unchanged');

assert.strictEqual(global_.torirsChromeApplyBatch([
  { k: exported.CMD.SYNC_BEGIN },
  { k: exported.CMD.WIDGET_LABEL, p: 3, w: 5, label: 'Live' },
  { k: exported.CMD.SYNC_END }
]), true);
message = received[received.length - 1];
assert.strictEqual(message.type, 'page.delta', 'later transaction is a retained delta');
assert.strictEqual(message.commands.length, 1);

assert.strictEqual(global_.torirsChromeApplyBatch([
  { k: exported.CMD.SYNC_BEGIN },
  { k: exported.CMD.WIDGET_OPTION, p: 3, w: 6, v: 1, x: 0,
    text: 'missing/frame', label: 'Same|label', detail: 'Provider is not installed' },
  { k: exported.CMD.SYNC_END }
]), true);
message = received[received.length - 1];
assert.deepStrictEqual({
  value: message.commands[0].text,
  label: message.commands[0].label,
  detail: message.commands[0].detail,
  enabled: message.commands[0].x
}, {
  value: 'missing/frame', label: 'Same|label',
  detail: 'Provider is not installed', enabled: 0
}, 'the web adapter preserves every structured option field independently');

const beforeOverflow = received.length;
assert.strictEqual(global_.torirsChromeApply({ k: exported.CMD.SYNC_BEGIN }), true);
let overflowRejected = false;
for (let i = 0; i < 49153; i++) global_.torirsChromeApply({
  k: exported.CMD.WIDGET_LABEL, p: 3, w: 5, label: `overflow ${i}`
}) === false && (overflowRejected = true);
assert.strictEqual(global_.torirsChromeApply({ k: exported.CMD.SYNC_END }), false);
assert.strictEqual(overflowRejected, true,
  'the Wasm-facing hook reports command-cap rejection to the C executor');
assert.strictEqual(received.length, beforeOverflow,
  'an oversized transaction drops atomically instead of committing its tail');
global_.torirsChromeApply({ k: exported.CMD.SYNC_BEGIN });
global_.torirsChromeApply({ k: exported.CMD.WIDGET_LABEL, p: 3, w: 5, label: 'Recovered' });
global_.torirsChromeApply({ k: exported.CMD.SYNC_END });
assert.strictEqual(received.length, beforeOverflow + 1,
  'the overflow latch resets at the next transaction');

rejectPage = true;
assert.strictEqual(global_.torirsChromeApplyBatch([
  { k: exported.CMD.SYNC_BEGIN },
  { k: exported.CMD.WIDGET_LABEL, p: 3, w: 5, label: 'Rejected by runtime' },
  { k: exported.CMD.SYNC_END }
]), false, 'runtime rejection propagates synchronously to the C batch commit');
assert.strictEqual(received.length, beforeOverflow + 1,
  'a rejected runtime transaction advances neither the recording nor host shadow');

global_.torirsChromeRailIcon(31, 3, 1, 1, 'ESIz/w==');
message = received[received.length - 1];
assert.deepStrictEqual({
  type: message.type, plugin: message.pluginIndex, revision: message.revision,
  width: message.width, height: message.height, rgba: message.rgbaBase64
}, { type: 'rail.icon', plugin: 31, revision: 3, width: 1, height: 1, rgba: 'ESIz/w==' });

rejectCustom = true;
assert.strictEqual(global_.torirsChromeCustom(3, 7, 20, 7007, 2000, 1, 1,
  new Uint32Array([0xff112233])), false,
  'a rejected custom bitmap reports delivery failure to the web executor');
assert(global_.torirsChromeCustom(3, 7, 20, 7007, 2000, 1, 1,
  new Uint32Array([0xff112233])));
message = received[received.length - 1];
assert.strictEqual(message.type, 'custom.bitmap');
assert.strictEqual(message.widgetSerial, 7007);
assert.deepStrictEqual([...Buffer.from(message.rgbaBase64, 'base64')], [0x11, 0x22, 0x33, 0xff],
  'call-scoped ARGB is copied into canonical RGBA order');
assert.strictEqual(global_.torirsChromeCustom(3, 7, 20, 7007, 1000,
  4096, 4096, new Uint32Array(0)), false,
  'custom products above the bounded pixel budget are rejected before allocation');

frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'rail.select', sequence: 1,
  pluginIndex: -2, selectionGeneration: 7
}));
assert.deepStrictEqual(selects, [{ plugin: -2, generation: 7 }]);
frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'widget.intent', sequence: 2,
  intent: { k: 3, p: 3, w: 5, v: 0, text: '', x: 0, y: 0, g: 20, s: 501 }
}));
assert.deepStrictEqual(JSON.parse(global_.torirsChromeTakeIntent()),
  { k: 3, p: 3, w: 5, v: 0, text: '', x: 0, y: 0, g: 20, s: 501 });
assert.strictEqual(global_.torirsChromeTakeIntent(), '');
frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'widget.intent', sequence: 3,
  intent: { k: 3, p: 3, w: 5, v: 1, text: '', x: 0, y: 0, g: 20, s: 500 }
}));
frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'widget.intent', sequence: 4,
  intent: { k: 3, p: 3, w: 5, v: 1, text: '', x: 0, y: 0, g: 19, s: 501 }
}));
assert.strictEqual(global_.torirsChromeTakeIntent(), '',
  'ordinary stale-generation and recycled-serial intents are rejected');
frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'layout', sequence: 5, selectionGeneration: 7,
  pageGeneration: 20, width: 400, height: 500, customWidth: 374, scaleMilli: 2000,
  sizeClass: 1, visible: true, gameVisible: true
}));
assert.deepStrictEqual(layouts[0], [7, 20, 400, 500, 374, 2000, 1, 1, 0],
  'outer presenter carries custom content width and corrects exclusive visibility');
frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'editor.focus', sequence: 6, focused: true, pageGeneration: 20
}));
assert.deepStrictEqual(focused, [{ value: true, generation: 20 }]);

/* Same sequence and stale rail generation are rejected at the outer boundary. */
frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'rail.select', sequence: 6,
  pluginIndex: 31, selectionGeneration: 7
}));
frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'rail.select', sequence: 7,
  pluginIndex: 31, selectionGeneration: 6
}));
assert.strictEqual(selects.length, 1);

frame.contentWindow.torirsPluginChromePostMessage(JSON.stringify({
  protocol: 1, type: 'widget.intent', sequence: 8,
  intent: { k: 3, p: 3, w: 5, v: 0, text: '', x: 0, y: 0, g: 20, s: 501 }
}));

global_.torirsChromeRailSync({
  r: 4, g: 8, pg: 20, a: 31, l: 31, s: 31, x: 0, entries
});
assert.strictEqual(host.layoutMode, 'collapsed');
assert.strictEqual(built.mount.style.width, '42px');
assert.strictEqual(built.game.hidden, false);
assert.strictEqual(built.mount.children.length, 1);
assert.strictEqual(built.mount.children[0], frame, 'collapse retains the one document');

global_.torirsChromeRailSync({
  r: 4, g: 9, pg: 21, a: 2, l: 2, s: 2, x: 1, entries
});
assert.strictEqual(global_.torirsChromeTakeIntent(), '',
  'page replacement discards intents queued by the prior generation');
global_.torirsChromeOpen();
global_.torirsChromeApply({ k: exported.CMD.SYNC_BEGIN });
global_.torirsChromeApply({ k: exported.CMD.PANEL_OPEN, p: 3, text: 'Plugin 2' });
global_.torirsChromeApply({
  k: exported.CMD.WIDGET_ADD, p: 3, w: 5, v: exported.W.BUTTON, text: 'Run', s: 900
});
global_.torirsChromeApply({ k: exported.CMD.SYNC_END });
message = received[received.length - 1];
assert.strictEqual(message.type, 'page.snapshot');
assert.strictEqual(message.pageGeneration, 21);
assert.strictEqual(built.mount.children[0], frame, 'selection replacement reuses the document');

for (let i = 0; i < 64; i++) assert.strictEqual(host.fromRuntime({
  protocol: 1, type: 'widget.intent', sequence: 100 + i,
  intent: { k: 1, p: 3, w: 5, v: i, text: '', x: 0, y: 0, g: 21, s: 900 }
}), true);
assert.strictEqual(host.fromRuntime({
  protocol: 1, type: 'widget.intent', sequence: 164,
  intent: { k: 1, p: 3, w: 5, v: 64, text: '', x: 0, y: 0, g: 21, s: 900 }
}), false, 'a full input queue rejects the newest action instead of deleting an older one');
assert.strictEqual(global_.torirsChromeTakeIntentOverflow(), true,
  'input loss is exposed to the C executor exactly once');
assert.strictEqual(global_.torirsChromeTakeIntentOverflow(), false);
assert.strictEqual(JSON.parse(global_.torirsChromeTakeIntent()).v, 0,
  'the accepted action prefix keeps FIFO order after overflow');

global_.torirsChromeClose();
assert.strictEqual(host.layoutMode, 'collapsed');
assert.strictEqual(built.mount.children[0], frame, 'executor shutdown retains the shared rail document');
assert.strictEqual(received[received.length - 2].type, 'page.close');
assert.strictEqual(received[received.length - 1].type, 'rail.snapshot');
assert.strictEqual(built.canvas.focused, true, 'collapse hands focus back to the game canvas');

/* The client's boot request for its plugin chrome. A desk keeps the docked
 * rail it already has; a touch device gets the corner tab, and the rail slides
 * out OVER the game instead of taking width beside it. */
built.app.clientWidth = built.layout.clientWidth = global_.innerWidth = 1200;
assert.strictEqual(global_.torirsPluginChromeShow(0), true, 'the sidebar style is accepted');
assert.strictEqual(built.ids['plugin-chrome-tab'], undefined, 'a desk gets no tab');
assert.strictEqual(global_.torirsPluginChromeShow(7), false, 'an unknown style is refused');

global_.torirsChromeRailSync({ r: 4, g: 21, pg: 40, a: -1, l: 2, s: 2, x: 0, entries });
assert.strictEqual(global_.torirsPluginChromeShow(1), true, 'the edge-tab style is accepted');
const tab = built.app.children.find(child => child.id === 'plugin-chrome-tab');
assert.ok(tab, 'a touch device gets the corner tab');
assert.strictEqual(tab.hidden, false, 'the tab shows once there are plugin buttons');
assert.strictEqual(built.mount.hidden, true, 'the drawer starts shut: the game keeps the screen');
assert.strictEqual(built.document.documentElement.style['--torirs-dock-width'], '0px',
  'the edge tab never docks beside the game');
assert.strictEqual(built.game.hidden, false);

/* The finger lifts over the canvas once the tab has slid away: unless the
 * tab cancels its touches, the browser clicks the game there. */
['touchstart', 'touchend', 'touchcancel'].forEach(type => {
  const touch = tab.fire(type);
  assert.ok(touch.defaultPrevented, `the tab cancels its ${type}: no click lands in the game`);
  assert.ok(touch.propagationStopped, `the tab keeps its ${type} from the page`);
});
assert.strictEqual(built.mount.hidden, true, 'a touch alone does not toggle: the down does');

tab.fire('click');
assert.strictEqual(built.mount.hidden, false, 'a tap slides the rail of plugin buttons out');
assert.ok(built.mount.classList.contains('torirs-chrome-overlay'), 'over the game, not beside it');
assert.strictEqual(built.mount.style.width, '42px', 'the shut page leaves only the rail');
assert.strictEqual(built.document.documentElement.style['--torirs-drawer-width'],
  'calc(42px + env(safe-area-inset-right, 0px))',
  'the tab rides the drawer edge');
assert.strictEqual(tab.getAttribute('aria-expanded'), 'true');

global_.torirsChromeRailSync({ r: 4, g: 22, pg: 40, a: 2, l: 2, s: 2, x: 1, entries });
assert.strictEqual(built.mount.style.width, '362px', 'a selected plugin opens its page in the drawer');
assert.strictEqual(built.game.hidden, false, 'and the game stays up under it');
assert.strictEqual(built.document.documentElement.style['--torirs-dock-width'], '0px');

tab.fire('click');
assert.strictEqual(built.mount.hidden, true, 'a second tap puts the drawer away');
assert.strictEqual(built.document.documentElement.style['--torirs-drawer-width'], '0px');
assert.strictEqual(tab.getAttribute('aria-expanded'), 'false');

/* The full-screen world map's close button is in the tab's corner: while the
 * client holds the corner (PlatformWindow_PluginCornerYield) the page marks
 * it, and index.html hides a SHUT tab under the mark. */
const html = built.document.documentElement;
assert.strictEqual(typeof global_.torirsPluginCornerYield, 'function', 'the client can claim the corner');
global_.torirsPluginCornerYield(true);
assert.ok(html.classList.contains('torirs-corner-yield'), 'the corner is the game\'s while the map is up');
global_.torirsPluginCornerYield(false);
assert.ok(!html.classList.contains('torirs-corner-yield'), 'and the tab has it back after');

console.log('web canonical plugin chrome adapter: ok');
