/*
 * script_panel.mjs -- the web map editor's Script panel: rs2 and config text
 * in CodeMirror 6, documents held by the editor server.
 *
 * Web only (owner's ruling: the desktop opens files in the user's own editor).
 * Saves stay on the server; nothing is committed or pushed from here.
 *
 * MESSAGES, panel <-> editor server (the maped wire, maped_wire.mjs; one
 * connection of this panel's own through the page's /maped/ proxy):
 *
 *   open    DOC_OPEN  (TEXT, "rs2:<path under server/scripts>" | "sources:<world>")
 *           -> FACT_DOC_TEXT: status, dirty, the text
 *   splice  CMD TEXT_SPLICE (offset, before, after; UTF-8 bytes, <= 1024 each
 *           command), several in one STROKE when one burst of typing touched
 *           more than one place -- one undo step on the server
 *   fact    FACT_CMD, broadcast: every window's splices (this panel's own come
 *           back as echoes), UNDO's inverse ones and REDO's; FACT_SAVED clears
 *           dirty; FACT_STATUS answers each request in order
 *   save    SAVE (this document) or SAVE_ALL (every dirty document: the
 *           editor's own Save)
 *   undo    UNDO / REDO: the server's one history (map edits included)
 *   close   DOC_CLOSE (a statement of interest; the server keeps the doc)
 *   error   a refused request, or a fact this panel could not place, reloads
 *           the document from the server and says so in the status line
 *
 * The panel's typing is applied at once and sent after a short pause; the
 * server's facts are the truth. An echo of the panel's own splice confirms it.
 * A splice from another window lands in the text, mapped over what the panel
 * has not sent yet. When the two collide (another window's edit arrives while
 * the panel's own is in flight, or the server refuses one), the panel throws
 * its guess away and takes the server's text.
 *
 * MESSAGES, page <-> panel (postMessage, same origin; index.html):
 *
 *   page -> panel  { type: 'torirs-script', op: 'open', path, line, col }
 *                  path is content-relative ("server/scripts/...",
 *                  "pack/<world>/scripts.sources", "configs/...") or a doc key
 *   panel -> page  { type: 'torirs-script', op: 'ready' }
 *                  { type: 'torirs-script', op: 'state', open, dirty }
 *
 * READ-ONLY: a file outside the open world's own folders (an official
 * server/scripts/<rev>/ script every world on the revision compiles, or
 * another world's) opens read-only, with Make this world's copy for an
 * official .rs2 (as the Triggers panel's: the file copied under
 * server/scripts/<world>/replaces/, its arrow appended to
 * pack/<world>/scripts.sources, both unsaved until Save).
 */

import {
  EditorState, EditorView, keymap, lineNumbers, highlightActiveLine, highlightActiveLineGutter,
  drawSelection, highlightSpecialChars, defaultKeymap, indentWithTab, search, searchKeymap,
  highlightSelectionMatches, gotoLine, openSearchPanel, Annotation, ChangeSet, EditorSelection, Text,
  bracketMatching, indentUnit
} from './vendor/codemirror.bundle.mjs';
import {
  MapedLink, REQ, FACT, DOC, STATUS, Writer, encodeSplice, decodeFactCmd, decodeDocText, decodeSaved,
  decodeStatus, splicesFor, charIndexOfByte, bytesEqual, linksFileHash, utf8
} from './maped_wire.mjs';
import { treeSitterHighlight, highlightTheme, grammarFor } from './script_highlight.mjs';

const $ = (id) => document.getElementById(id);
const FLUSH_MS = 400;
const host = window.parent !== window ? window.parent : window.opener;

/* ---- paths and keys ------------------------------------------------------- */

/** A content path or a doc key -> { key, path } or { error }. */
export function keyFor(path) {
  if (/^(rs2|sources):/.test(path)) {
    const key = path;
    const shown = key.startsWith('rs2:') ? `server/scripts/${key.slice(4)}` : `pack/${key.slice(8)}/scripts.sources`;
    return { key, path: shown };
  }
  const rel = path.replace(/^\.?\//, '');
  if (rel.startsWith('server/scripts/')) { return { key: `rs2:${rel.slice(15)}`, path: rel }; }
  const sources = /^pack\/([^/]+)\/scripts\.sources$/.exec(rel);
  if (sources) { return { key: `sources:${sources[1]}`, path: rel }; }
  /* The editor server opens a record of configs/<world>/*.npc by record
   * (npc:<name>@world:...), not the file whole: there is no text document of
   * a whole configs/ file, so it cannot be shown here yet. */
  return { error: `${rel}: the editor server has no text document for this file (only server/scripts/** and pack/<world>/scripts.sources open whole)` };
}

/** Whether `key` is the world's own, and why not when it is not. */
export function ownership(key, world) {
  if (key.startsWith('sources:')) {
    return key === `sources:${world}` ? { own: true } : { own: false, why: `another world's script list` };
  }
  const first = key.slice(4).split('/')[0];
  if (first === world) { return { own: true }; }
  if (/^osrs\d+$/.test(first)) {
    return { own: false, official: true, rev: first,
      why: `official ${first} script: every world built on ${first} compiles it` };
  }
  return { own: false, why: `${first}'s file: another world's folder` };
}

/* ---- the panel ---------------------------------------------------------- */

const remote = Annotation.define();
const tabs = [];
let active = null;
let link = null;
let world = '';
let connected = false;
const pendingOpens = [];
/** Our CMD requests in flight, in order: { tab, splice, echoed }. */
const cmdQueue = [];
/** Requests that answer with FACT_STATUS, in order: what to do on it. */
const statusQueue = [];

function say(text, bad) {
  $('status').textContent = text;
  $('status').className = bad ? 'bad' : '';
}

function tell(msg) {
  if (host) { host.postMessage(Object.assign({ type: 'torirs-script' }, msg), window.location.origin); }
}

function tellState() {
  tell({ op: 'state', open: tabs.length, dirty: tabs.filter((t) => t.dirty).length });
}

/** Send one request; every type but DOC_OPEN (answered by FACT_DOC_TEXT)
 *  is answered by a FACT_STATUS, in order. */
function request(type, payload, onStatus) {
  link.send(type, payload);
  if (type !== REQ.DOC_OPEN) { statusQueue.push({ type, onStatus: onStatus || null }); }
}

function docRef(tab) {
  return new Writer().u32(DOC.TEXT).string(tab.key).done();
}

/* ---- tabs ----------------------------------------------------------------- */

const view = new EditorView({ parent: $('editor') });

function extensionsFor(tab) {
  const grammar = grammarFor(tab.path);
  return [
    lineNumbers(), highlightActiveLineGutter(), highlightSpecialChars(), drawSelection(),
    highlightActiveLine(), bracketMatching(), highlightSelectionMatches(), search({ top: true }),
    indentUnit.of('    '),
    /* The server's bytes round-trip: a '\r' stays in the line it is on. */
    EditorState.lineSeparator.of('\n'),
    keymap.of([
      { key: 'Mod-z', run: () => { undoRedo(REQ.UNDO); return true; }, preventDefault: true },
      { key: 'Mod-y', run: () => { undoRedo(REQ.REDO); return true; }, preventDefault: true },
      { key: 'Mod-Shift-z', run: () => { undoRedo(REQ.REDO); return true; }, preventDefault: true },
      { key: 'Mod-s', run: () => { save(tab); return true; }, preventDefault: true },
      { key: 'Mod-g', run: gotoLine, preventDefault: true },
      ...searchKeymap, ...defaultKeymap, indentWithTab
    ]),
    EditorState.readOnly.of(tab.readOnly),
    EditorView.updateListener.of((u) => onUpdate(tab, u)),
    highlightTheme,
    EditorView.theme({
      '&': { height: '100%', fontSize: '13px', backgroundColor: 'var(--code-bg)', color: 'var(--text)' },
      '.cm-scroller': { fontFamily: 'ui-monospace, Menlo, Consolas, monospace' },
      '.cm-gutters': { backgroundColor: 'var(--gutter)', color: 'var(--dim)', borderRight: '1px solid #000' },
      '.cm-activeLine': { backgroundColor: 'rgba(255,152,31,0.07)' },
      '.cm-activeLineGutter': { backgroundColor: 'rgba(255,152,31,0.15)' },
      '&.cm-focused .cm-cursor': { borderLeftColor: 'var(--title)' },
      '.cm-panels': { backgroundColor: '#000', color: '#FFF' }
    }, { dark: true }), /* the page's chrome is dark only (index.html, panel.html) */
    ...(grammar ? [treeSitterHighlight(grammar)] : [])
  ];
}

function renderTabs() {
  const bar = $('tabs');
  bar.textContent = '';
  for (const tab of tabs) {
    const el = document.createElement('div');
    el.className = `tab${tab === active ? ' active' : ''}${tab.dirty ? ' is-dirty' : ''}`;
    el.title = tab.path + (tab.readOnly ? ` (read-only: ${tab.why})` : '');
    el.dataset.key = tab.key;
    const name = document.createElement('span');
    name.textContent = tab.path.split('/').pop();
    const dirty = document.createElement('span');
    dirty.className = 'dirty';
    dirty.textContent = '●';
    el.append(dirty, name);
    if (tab.readOnly) {
      const ro = document.createElement('span');
      ro.className = 'ro';
      ro.textContent = 'read-only';
      el.append(ro);
    }
    const x = document.createElement('span');
    x.className = 'x';
    x.textContent = '×';
    x.title = 'Close (the server keeps unsaved changes; Save all writes them)';
    x.onclick = (ev) => { ev.stopPropagation(); closeTab(tab); };
    el.append(x);
    el.onclick = () => activate(tab);
    bar.append(el);
  }
  const t = active;
  $('editor').hidden = !t;
  $('empty').hidden = !!t;
  $('banner').className = t && t.readOnly ? 'shown' : '';
  $('banner-text').textContent = t && t.readOnly ? `${t.path}: read-only, ${t.why}.` : '';
  $('btn-copy').hidden = !(t && t.readOnly && t.official && t.path.endsWith('.rs2'));
  $('btn-save').disabled = !t || t.readOnly;
  tellState();
}

function activate(tab) {
  /* The view holds the active tab's live state; tab.state is only its copy
   * while another tab is shown. Re-activating the shown tab keeps the view. */
  if (active && active !== tab) {
    flush(active);
    active.state = view.state;
    if (tab) { view.setState(tab.state); }
  } else if (!active && tab) {
    view.setState(tab.state);
  }
  active = tab;
  renderTabs();
  if (tab) { view.focus(); }
}

function closeTab(tab) {
  flush(tab);
  const at = tabs.indexOf(tab);
  tabs.splice(at, 1);
  if (connected) { request(REQ.DOC_CLOSE, docRef(tab)); }
  if (active === tab) {
    active = null;
    activate(tabs[Math.min(at, tabs.length - 1)] || null);
  } else {
    renderTabs();
  }
}

function stateOf(tab) {
  return tab === active ? view.state : tab.state;
}

function goTo(tab, line, col) {
  const doc = stateOf(tab).doc;
  const l = doc.line(Math.max(1, Math.min(line || 1, doc.lines)));
  const pos = Math.min(l.from + Math.max(0, (col || 1) - 1), l.to);
  const spec = { selection: EditorSelection.cursor(pos), effects: EditorView.scrollIntoView(pos, { y: 'center' }) };
  if (tab === active) { view.dispatch(spec); } else { tab.state = tab.state.update(spec).state; }
}

/* ---- opening ---------------------------------------------------------------- */

function open(path, line, col) {
  const where = keyFor(path);
  if (where.error) { say(where.error, true); return; }
  const existing = tabs.find((t) => t.key === where.key);
  if (existing) {
    activate(existing);
    if (line) { goTo(existing, line, col); }
    return;
  }
  if (!connected) { pendingOpens.push({ path, line, col }); return; }
  const own = ownership(where.key, world);
  const tab = {
    key: where.key, path: where.path, readOnly: !own.own, official: !!own.official, rev: own.rev || '',
    why: own.why || '', dirty: false, loaded: false, line, col,
    /* confirmed: the server's text as its facts say. base: confirmed plus
     * what is in flight. buffered: typed here, not sent yet (on base). */
    confirmed: '', base: '', buffered: null, inflight: [], resync: false, timer: 0, state: null
  };
  tab.state = EditorState.create({ doc: '', extensions: extensionsFor(tab) });
  tabs.push(tab);
  request(REQ.DOC_OPEN, docRef(tab));
  activate(tab);
  say(`opening ${tab.path}...`);
}

function onDocText(payload) {
  const fact = decodeDocText(payload);
  const tab = tabs.find((t) => t.key === fact.key && fact.kind === DOC.TEXT);
  if (!tab) { return; }
  const okStatus = fact.status === 0;
  if (!okStatus && fact.status !== 1) {
    say(`${tab.path}: the editor server ${STATUS[fact.status] || fact.status} it`, true);
    return;
  }
  const text = fact.parts[0] ? utf8.decode(fact.parts[0]) : '';
  tab.dirty = !!fact.dirty;
  if (tab.inflight.length) { tab.resync = true; return; } /* reopened after the queue drains */
  const first = !tab.loaded;
  tab.loaded = true;
  tab.confirmed = text;
  tab.base = text;
  const lost = !!tab.buffered;
  tab.buffered = null;
  tab.resync = false;
  setText(tab, text);
  if (first) {
    goTo(tab, tab.line || 1, tab.col || 1);
    say(fact.status === 1 ? `${tab.path}: a new file (saving creates it)` : `${tab.path} (${utf8.encode(text).length} bytes)${tab.dirty ? ', unsaved changes on the server' : ''}`);
  } else if (lost) {
    say(`${tab.path}: another window changed it while this edit was on its way; took the server's text`, true);
  }
  renderTabs();
}

/** Replace the editor's text with `text` without sending it anywhere. */
function setText(tab, text) {
  const state = stateOf(tab);
  if (state.doc.toString() === text) { return; }
  const sel = state.selection.main.head;
  const spec = {
    changes: { from: 0, to: state.doc.length, insert: text },
    selection: EditorSelection.cursor(Math.min(sel, text.length)),
    annotations: remote.of(true)
  };
  if (tab === active) { view.dispatch(spec); } else { tab.state = state.update(spec).state; }
}

/* ---- typing ---------------------------------------------------------------- */

function onUpdate(tab, update) {
  if (tab !== active || !update.docChanged) { return; }
  if (update.transactions.some((tr) => tr.annotation(remote))) { return; }
  tab.buffered = tab.buffered ? tab.buffered.compose(update.changes) : update.changes;
  tab.dirty = true;
  clearTimeout(tab.timer);
  tab.timer = setTimeout(() => flush(tab), FLUSH_MS);
  renderTabs();
}

/** Send what was typed: one STROKE when it touched more than one place. */
function flush(tab) {
  clearTimeout(tab.timer);
  if (!tab.buffered || !connected || tab.resync) { return; }
  const changes = [];
  tab.buffered.iterChanges((fromA, toA, fromB, toB, inserted) => {
    changes.push({ fromA, toA, insert: inserted.toString() });
  });
  /* Highest first: each splice's offset is in `base`'s bytes, which a later
   * (higher) splice does not move. */
  const splices = [];
  for (let i = changes.length - 1; i >= 0; i--) {
    splices.push(...splicesFor(tab.base, changes[i].fromA, changes[i].toA, changes[i].insert));
  }
  tab.base = tab.buffered.apply(Text.of(tab.base.split('\n'))).toString();
  tab.buffered = null;
  if (!splices.length) { return; }
  const stroke = splices.length > 1;
  if (stroke) { request(REQ.STROKE, new Writer().u32(1).done()); }
  for (const s of splices) {
    tab.inflight.push(s);
    cmdQueue.push({ tab, splice: s, echoed: false });
    request(REQ.CMD, encodeSplice(DOC.TEXT, tab.key, s.offset, s.before, s.after), (st) => onCmdStatus(st));
  }
  if (stroke) { request(REQ.STROKE, new Writer().u32(0).done()); }
}

function onCmdStatus(st) {
  const head = cmdQueue.shift();
  if (!head || head.echoed) { return; }
  /* Refused: the server did not take the splice (its `before` was not where
   * it said). Whatever followed it was built on it: reload. */
  head.tab.inflight.shift();
  head.tab.resync = true;
  say(`${head.tab.path}: the editor server ${STATUS[st.status] || st.status} an edit; reloading its text`, true);
  maybeResync(head.tab);
}

function maybeResync(tab) {
  if (tab.resync && tab.inflight.length === 0) {
    request(REQ.DOC_OPEN, docRef(tab));
  }
}

/** Apply a splice (direction 0 forward, 1 inverse) to a string of text. */
function applySplice(text, splice, direction) {
  const removed = direction === 0 ? splice.before : splice.after;
  const added = direction === 0 ? splice.after : splice.before;
  const from = charIndexOfByte(text, splice.offset);
  const removedText = utf8.decode(removed);
  if (text.slice(from, from + removedText.length) !== removedText) { return null; }
  return { text: text.slice(0, from) + utf8.decode(added) + text.slice(from + removedText.length),
    from, to: from + removedText.length, insert: utf8.decode(added) };
}

function onFactCmd(payload) {
  const fact = decodeFactCmd(payload);
  if (fact.bad || fact.kind !== DOC.TEXT || !fact.splice) { return; }
  const head = cmdQueue.find((c) => !c.echoed);
  const tab = tabs.find((t) => t.key === fact.key);
  if (head && head.tab.key === fact.key && fact.direction === 0 && head.splice.offset === fact.splice.offset
      && bytesEqual(head.splice.before, fact.splice.before) && bytesEqual(head.splice.after, fact.splice.after)) {
    head.echoed = true;
    head.tab.inflight.shift();
    const next = applySplice(head.tab.confirmed, fact.splice, 0);
    if (next) { head.tab.confirmed = next.text; } else { head.tab.resync = true; }
    head.tab.dirty = true;
    maybeResync(head.tab);
    renderTabs();
    return;
  }
  if (!tab) { return; }
  tab.dirty = true;
  const next = applySplice(tab.confirmed, fact.splice, fact.direction);
  if (!next) { tab.resync = true; maybeResync(tab); return; }
  tab.confirmed = next.text;
  if (tab.inflight.length || tab.resync || (head && head.tab === tab)) {
    /* Another window's edit crossed this panel's in flight: the server
     * applied it first, so this panel's guess no longer holds. */
    tab.resync = true;
    maybeResync(tab);
    return;
  }
  /* base == confirmed before this fact; map it over what is unsent. */
  let change = ChangeSet.of([{ from: next.from, to: next.to, insert: next.insert }], tab.base.length);
  tab.base = next.text;
  if (tab.buffered) {
    const mine = tab.buffered;
    tab.buffered = mine.map(change, true);
    change = change.map(mine);
  }
  const state = stateOf(tab);
  const spec = { changes: change, annotations: remote.of(true) };
  if (tab === active) { view.dispatch(spec); } else { tab.state = state.update(spec).state; }
  renderTabs();
}

/* ---- save, undo, make copy -------------------------------------------------- */

function save(tab) {
  if (!tab || tab.readOnly) { return; }
  flush(tab);
  request(REQ.SAVE, docRef(tab), (st) => {
    say(st.status === 0 ? `saved ${tab.path} on the server` : `save ${tab.path}: ${STATUS[st.status] || st.status}`, st.status !== 0);
  });
}

function saveAll() {
  for (const t of tabs) { flush(t); }
  request(REQ.SAVE_ALL, null, (st) => {
    say(st.status === 0 ? `saved ${st.extra} document(s) on the server` : `save all: ${STATUS[st.status] || st.status}`, st.status !== 0);
  });
}

function undoRedo(type) {
  for (const t of tabs) { flush(t); }
  request(type, null, (st) => {
    say(st.extra ? `${type === REQ.UNDO ? 'undid' : 'redid'} ${st.extra} change(s)` : `nothing to ${type === REQ.UNDO ? 'undo' : 'redo'}`);
  });
}

/**
 * Make this world's copy of the official script in `tab`: the bytes the
 * server has for it go to server/scripts/<world>/replaces/<path below the
 * revision folder>, and the arrow (with the official file's hash, as
 * torirs_maped_links.c ToriRSMapEd_LinksPlanCopy writes it) is appended to
 * pack/<world>/scripts.sources. One undo step; Save writes both.
 */
async function makeCopy(tab) {
  if (!world) { say('no world: the page did not say which world it edits', true); return; }
  const below = tab.key.slice(4).split('/').slice(1).join('/');
  const official = `server/scripts/${tab.key.slice(4)}`;
  const copyKey = `rs2:${world}/replaces/${below}`;
  const copyPath = `server/scripts/${world}/replaces/${below}`;
  const sources = await fetchDoc(`sources:${world}`);
  if (sources === null) { say(`pack/${world}/scripts.sources could not be opened`, true); return; }
  if (sources.includes(`${official} -> `)) {
    say(`${world} already compiles its copy of ${official}; opened it`);
    open(copyKey, view.state.doc.lineAt(view.state.selection.main.head).number);
    return;
  }
  const officialText = tab.confirmed;
  const existing = await fetchDoc(copyKey);
  if (existing) { say(`${copyPath} already exists; not overwritten`, true); open(copyKey); return; }
  const hash = linksFileHash(utf8.encode(officialText));
  const arrow = `${sources.length && !sources.endsWith('\n') ? '\n' : ''}// official-hash ${hash} of ${official} when the copy was made\n${official} -> ${copyPath}\n`;
  request(REQ.STROKE, new Writer().u32(1).done());
  for (const s of splicesFor('', 0, 0, officialText)) {
    request(REQ.CMD, encodeSplice(DOC.TEXT, copyKey, s.offset, s.before, s.after), (st) => onForeignCmdStatus(st, copyPath));
  }
  for (const s of splicesFor(sources, sources.length, sources.length, arrow)) {
    request(REQ.CMD, encodeSplice(DOC.TEXT, `sources:${world}`, s.offset, s.before, s.after), (st) => onForeignCmdStatus(st, `pack/${world}/scripts.sources`));
  }
  request(REQ.STROKE, new Writer().u32(0).done());
  say(`made ${copyPath} and its arrow in pack/${world}/scripts.sources (unsaved: Save all writes them)`);
  open(copyKey, view.state.doc.lineAt(view.state.selection.main.head).number);
}

function onForeignCmdStatus(st, what) {
  if (st.status !== 0) { say(`${what}: the editor server ${STATUS[st.status] || st.status} the copy`, true); }
}

/** One document's current text, without a tab: null when refused, '' when absent. */
const docWaiters = [];
function fetchDoc(key) {
  return new Promise((resolve) => {
    docWaiters.push({ key, resolve });
    request(REQ.DOC_OPEN, new Writer().u32(DOC.TEXT).string(key).done());
  });
}

/* ---- the connection ---------------------------------------------------------- */

function onFrame(type, payload) {
  if (type === FACT.HELLO) {
    connected = true;
    say(`connected to the editor server${world ? ` (world ${world})` : ''}`);
    for (const o of pendingOpens.splice(0)) { open(o.path, o.line, o.col); }
    return;
  }
  if (type === FACT.DOC_TEXT) {
    const fact = decodeDocText(payload);
    const waiter = docWaiters.findIndex((w) => w.key === fact.key);
    if (waiter >= 0 && !tabs.find((t) => t.key === fact.key && !t.loaded)) {
      const w = docWaiters.splice(waiter, 1)[0];
      w.resolve(fact.status === 0 ? utf8.decode(fact.parts[0] || new Uint8Array(0)) : fact.status === 1 ? '' : null);
      return;
    }
    onDocText(payload);
    return;
  }
  if (type === FACT.CMD) { onFactCmd(payload); return; }
  if (type === FACT.SAVED) {
    const saved = decodeSaved(payload);
    for (const d of saved) {
      const tab = tabs.find((t) => t.key === d.key && d.kind === DOC.TEXT);
      if (tab && !tab.buffered && !tab.inflight.length) { tab.dirty = false; }
    }
    renderTabs();
    return;
  }
  if (type === FACT.STATUS) {
    const st = decodeStatus(payload);
    const at = statusQueue.findIndex((q) => q.type === st.request);
    if (at < 0) { return; }
    const q = statusQueue.splice(at, 1)[0];
    if (q.onStatus) { q.onStatus(st); }
  }
}

function connect(daemon) {
  world = daemon.world || '';
  link = new MapedLink({
    base: new URL(daemon.base, host ? host.location.href : window.location.href).href,
    port: daemon.port,
    onFrame,
    onClose: (why) => { connected = false; say(`editor server: ${why}`, true); }
  });
  link.open().catch((err) => say(`editor server: ${err.message}`, true));
}

window.addEventListener('message', (ev) => {
  if (ev.origin !== window.location.origin || !ev.data || ev.data.type !== 'torirs-script') { return; }
  if (ev.data.op === 'open') { open(String(ev.data.path), ev.data.line | 0, ev.data.col | 0); }
});

$('btn-save').onclick = () => save(active);
$('btn-save-all').onclick = () => saveAll();
$('btn-undo').onclick = () => undoRedo(REQ.UNDO);
$('btn-redo').onclick = () => undoRedo(REQ.REDO);
$('btn-goto').onclick = () => { if (active) { view.focus(); gotoLine(view); } };
$('btn-copy').onclick = () => { if (active) { makeCopy(active); } };
$('open-path').addEventListener('keydown', (ev) => {
  if (ev.key === 'Enter' && ev.target.value.trim()) {
    const m = /^(.*?)(?::(\d+))?(?::(\d+))?$/.exec(ev.target.value.trim());
    open(m[1], m[2] | 0, m[3] | 0);
  }
});
window.addEventListener('pagehide', () => { for (const t of tabs) { flush(t); } });

/* The page names the daemon (torirs_host.js, once its proxy answered). A
 * panel opened before that waits for the event. */
const daemon = host && host.torirsEditorDaemon;
if (daemon) {
  connect(daemon);
} else if (host) {
  host.addEventListener('torirs-editor-daemon', (ev) => connect(ev.detail), { once: true });
  say('waiting for the editor server...');
} else {
  say('open this panel from the map editor page', true);
}
/* For tests and the console: the panel's state as data. */
window.torirsScriptPanel = {
  open,
  tabs: () => tabs.map((t) => ({ key: t.key, path: t.path, dirty: t.dirty, readOnly: t.readOnly, loaded: t.loaded,
    text: stateOf(t).doc.toString(), confirmed: t.confirmed, inflight: t.inflight.length })),
  active: () => active && active.key,
  save: () => save(active), saveAll, undo: () => undoRedo(REQ.UNDO), redo: () => undoRedo(REQ.REDO),
  makeCopy: () => active && makeCopy(active), view
};
tell({ op: 'ready' });
