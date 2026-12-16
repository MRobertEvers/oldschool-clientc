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
 *   open    DOC_OPEN  (TEXT, "rs2:<path below EDITOR_RS2_ROOT>" | "sources:<world>")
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
 *                  path is content-relative ("scripts/<feature>/<world>/x.rs2",
 *                  "pack/<world>/script.packsources", "configs/...") or a doc key
 *   panel -> page  { type: 'torirs-script', op: 'ready' }
 *                  { type: 'torirs-script', op: 'state', open, dirty }
 *
 * WITH THE SESSION SERVICE (tools/websession/websession.py; the page is served
 * at /s/<world>/): Files lists what the revconfig compiles (its
 * script.packsources) and makes a New file where the tree's layout puts a
 * feature's script of the world (scripts/<feature>/<world>/<name>.rs2,
 * home() below, tools/content_layout.py's); Save first asks the service for the file as it is on disk,
 * and a file changed there since it was opened (VS Code, git) is a prompt --
 * Reload from the server or Overwrite -- never a silent overwrite; Submit
 * scripts and Submit queue the editor server's Submit (REQ_SUBMIT).
 *
 * READ-ONLY: a file that is not the open world's (an official script of a
 * revision, scripts/<feature>/osrs<N>/, every world on the revision compiles,
 * or another world's) opens read-only, with Make <world>'s own file for an .rs2,
 * as the Triggers panel's Make world's own file: the panel asks the editor
 * server, REQ_LINKS op MAKE_COPY with `file` the script's content path, and
 * the server answers (FACT_LINKS) where the world's own file goes, with the
 * script's bytes. The panel never works that path out. OK: the server has
 * noted that its `copy` is the world's own file made from `official`, so the save
 * that makes it names it in pack/<world>/script.packsources in place of
 * `official`, with the version note (`// version of <official> hash <h>`)
 * above its line; the panel puts the bytes in the document of `copy` (keyFor),
 * unsaved until Save, and opens it. ALREADY: the world's own file exists; it is
 * opened. REFUSED: the server's reason is said.
 */

import {
  EditorState, EditorView, keymap, lineNumbers, highlightActiveLine, highlightActiveLineGutter,
  drawSelection, highlightSpecialChars, defaultKeymap, indentWithTab, search, searchKeymap,
  highlightSelectionMatches, gotoLine, openSearchPanel, Annotation, ChangeSet, EditorSelection, Text,
  bracketMatching, indentUnit
} from './vendor/codemirror.bundle.mjs';
import {
  MapedLink, REQ, FACT, DOC, STATUS, Writer, encodeSplice, decodeFactCmd, decodeDocText, decodeSaved,
  decodeStatus, splicesFor, charIndexOfByte, bytesEqual, utf8, encodeSubmit, decodeFactSubmit,
  SUBMIT_SCOPE, SUBMIT_STATE, SUBMIT_OUTCOME, CAP, LINKS_OP, COPY, encodeLinks, decodeFactLinks, decodeFactHello
} from './maped_wire.mjs';
import { treeSitterHighlight, highlightTheme, grammarFor } from './script_highlight.mjs';
import {
  debugExtensions, breakpointLines, toggleBreakpoint, setPaused, setDiagnostics, DebugClient, LspClient, CompletionPopup
} from './script_debug.mjs';

const $ = (id) => document.getElementById(id);
const FLUSH_MS = 400;
const host = window.parent !== window ? window.parent : window.opener;

/* ---- paths and keys ------------------------------------------------------- */

/* The folder the editor server reads an "rs2:<path>" TEXT key below (the
 * TEXT branch of the key -> file switch in src/editor/editor_host_local.c).
 * WAITS ON PK8: once the editor server reads an rs2: key as a path from the
 * content root, this is '' and a key is "rs2:" + the list's own path; until
 * then a file of the moved tree (scripts/...) has no key the server opens. */
const EDITOR_RS2_ROOT = 'server/scripts/';

/* The tree's layout, as tools/content_layout.py states it (its home() and
 * split()): a feature's files of one world are scripts/<feature>/<world>/. */
const SCRIPTS = 'scripts';
const REVISION = /^osrs\d+$/;

/** content_layout.home(): where a feature's file of a world goes. */
export function home(feature, world, name) {
  return `${SCRIPTS}/${feature}/${world}/${name}`;
}

/** content_layout.split(): [feature, world, name] of a feature's file, or
 * null. `isWorld(folder)` says which folders are worlds. */
export function split(path, isWorld) {
  const parts = path.split('/');
  if (parts[0] !== SCRIPTS || parts[1] === '_unpack') { return null; }
  for (let i = 2; i < parts.length - 1; i++) {
    if (isWorld(parts[i])) { return [parts.slice(1, i).join('/'), parts[i], parts.slice(i + 1).join('/')]; }
  }
  return null;
}

/** The world a listed file is shown as: the first of its folders named for
 * `world` or for a revision (osrs<N>); '' for neither (another world's, or a
 * file of no world). Display only: what a world builds is its lists'. */
export function fileWorld(path, world) {
  const folders = path.split('/').slice(0, -1);
  return folders.find((f) => f === world || REVISION.test(f)) || '';
}

/** A content path or a doc key -> { key, path } or { error }. */
export function keyFor(path) {
  if (/^(rs2|sources):/.test(path)) {
    const key = path;
    const shown = key.startsWith('rs2:') ? `${EDITOR_RS2_ROOT}${key.slice(4)}` : `pack/${key.slice(8)}/script.packsources`;
    return { key, path: shown };
  }
  const rel = path.replace(/^\.?\//, '');
  const sources = /^pack\/([^/]+)\/script\.packsources$/.exec(rel);
  if (sources) { return { key: `sources:${sources[1]}`, path: rel }; }
  if (rel.startsWith(EDITOR_RS2_ROOT)) { return { key: `rs2:${rel.slice(EDITOR_RS2_ROOT.length)}`, path: rel }; }
  /* The editor server opens a record of a record file by record
   * (npc:<name>@world:...), not the file whole: there is no text document of
   * a whole record file, so it cannot be shown here yet. */
  return { error: `${rel}: the editor server has no text document for this file (only files below ${EDITOR_RS2_ROOT || 'the content root'} and pack/<world>/script.packsources open whole)` };
}

/** Whether `key` is the world's own, and why not when it is not. */
export function ownership(key, world) {
  if (key.startsWith('sources:')) {
    return key === `sources:${world}` ? { own: true } : { own: false, why: `another world's script list` };
  }
  const of = fileWorld(keyFor(key).path, world);
  if (of === world) { return { own: true }; }
  if (of) {
    return { own: false, official: true, rev: of,
      why: `official ${of} script: every world built on ${of} compiles it` };
  }
  return { own: false, why: `another world's file` };
}

/* ---- the panel ---------------------------------------------------------- */

const remote = Annotation.define();
const tabs = [];
let active = null;
let link = null;
let world = '';
let connected = false;
/** FACT_HELLO's TORIRSMAPED_CAP_* bits. */
let capabilities = 0;
const pendingOpens = [];
/** Our CMD requests in flight, in order: { tab, splice, echoed }. */
const cmdQueue = [];
/** Requests that answer with FACT_STATUS, in order: what to do on it. */
const statusQueue = [];

function say(text, bad, good) {
  $('status').textContent = text;
  $('status').className = bad ? 'bad' : good ? 'good' : '';
}

/* ---- the session service (files on disk, the compile set) ---------------- */

/** The service's API for this world, or null when the page is not served by
 *  it (io_server's /maped/ proxy has no such routes). */
function serviceApi() {
  const where = host ? host.location.pathname : window.location.pathname;
  return world && /^\/s\/[^/]+\//.test(where) ? `/api/sessions/${world}` : null;
}

/** The file as it is on disk now: { exists, sha1, size[, text] }, or null. */
async function diskState(path, withText) {
  const api = serviceApi();
  if (!api) { return null; }
  try {
    const r = await fetch(`${api}/file?path=${encodeURIComponent(path)}${withText ? '&text=1' : ''}`, { cache: 'no-store' });
    return r.ok ? await r.json() : null;
  } catch (e) { return null; }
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
/* Completion from the language server (script_debug.mjs CompletionPopup). */
new CompletionPopup(view, async (pos) => {
  if (!lsp || !active) { return []; }
  const line = view.state.doc.lineAt(pos);
  if (active.lspTimer) { clearTimeout(active.lspTimer); await lsp.change(active.path, view.state.doc.toString()).catch(() => {}); }
  return lsp.completion(active.path, line.number - 1, pos - line.from).catch(() => []);
});

function extensionsFor(tab) {
  const grammar = grammarFor(tab.path);
  return [
    lineNumbers(), highlightActiveLineGutter(), highlightSpecialChars(), drawSelection(),
    highlightActiveLine(), bracketMatching(), highlightSelectionMatches(), search({ top: true }),
    indentUnit.of('    '),
    /* The server's bytes round-trip: a '\r' stays in the line it is on. */
    EditorState.lineSeparator.of('\n'),
    keymap.of([
      { key: 'F12', run: () => { goToDefinition(tab); return true; }, preventDefault: true },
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
    ...(grammar ? [treeSitterHighlight(grammar)] : []),
    ...(serviceApi() ? debugExtensions((lines) => onBreakpoints(tab, lines), (v, pos) => hoverAt(tab, v, pos)) : [])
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
  /* Any read-only script: the editor server says whether the world may have
   * its version of it (Make copy's plan refuses what it may not). */
  $('btn-copy').hidden = !(t && t.readOnly && t.key.startsWith('rs2:') && t.path.endsWith('.rs2'));
  $('btn-copy').textContent = `Make ${world || 'this world'}'s own file`;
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
    diskState(tab.path).then((d) => { tab.disk = d ? d.sha1 : null; });
    restoreBreakpoints(tab);
    if (startLsp()) { lsp.open(tab.path, text).catch(() => {}); }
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
  clearTimeout(tab.lspTimer);
  tab.lspTimer = setTimeout(() => { if (lsp) { lsp.change(tab.path, stateOf(tab).doc.toString()).catch(() => {}); } }, 500);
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

async function save(tab, force) {
  if (!tab || tab.readOnly) { return; }
  flush(tab);
  if (!force && tab.disk !== undefined) {
    const now = await diskState(tab.path);
    if (now && tab.disk !== null && now.sha1 !== tab.disk) {
      showConflict(tab, now.exists ? 'changed on the server since you opened it' : 'deleted on the server since you opened it');
      return;
    }
  }
  hideConflict();
  request(REQ.SAVE, docRef(tab), (st) => {
    say(st.status === 0 ? `saved ${tab.path} on the server` : `save ${tab.path}: ${STATUS[st.status] || st.status}`, st.status !== 0, st.status === 0);
    if (st.status === 0) { diskState(tab.path).then((d) => { tab.disk = d ? d.sha1 : null; }); }
  });
}

let conflictTab = null;
function showConflict(tab, why) {
  conflictTab = tab;
  $('conflict-text').textContent = `${tab.path}: ${why}. Reload takes the file on the server (your edits here are dropped); Overwrite saves yours over it.`;
  $('conflict').className = 'shown';
  say(`${tab.path}: not saved: ${why}`, true);
}
function hideConflict() { conflictTab = null; $('conflict').className = ''; }

/** Take the file as it is on disk: the document becomes its text (one undo
 *  step on the server), then saves, which leaves it clean. */
async function reloadFromDisk(tab) {
  const d = await diskState(tab.path, true);
  if (!d) { say(`${tab.path}: the service did not answer`, true); return; }
  flush(tab);
  const text = d.exists ? d.text : '';
  const splices = splicesFor(tab.confirmed, 0, tab.confirmed.length, text);
  request(REQ.STROKE, new Writer().u32(1).done());
  for (const s of splices) {
    tab.inflight.push(s);
    cmdQueue.push({ tab, splice: s, echoed: false });
    request(REQ.CMD, encodeSplice(DOC.TEXT, tab.key, s.offset, s.before, s.after), (st) => onCmdStatus(st));
  }
  request(REQ.STROKE, new Writer().u32(0).done());
  tab.base = text;
  setText(tab, text);
  tab.disk = d.sha1;
  hideConflict();
  save(tab, true);
}

/* ---- the language server and the debugger (script_debug.mjs) ------------------- */

let lsp = null;
let lspFailed = false;
let contentRoot = '';
let dbg = null;

function dbgLog(text) {
  const out = $('dbg-log');
  out.textContent = `${out.textContent}${text}\n`.split('\n').slice(-200).join('\n');
  out.scrollTop = out.scrollHeight;
}

/** The language server for this world, once the service said where the
 *  content root is; false where there is no service. */
function startLsp() {
  if (lsp) { return true; }
  if (lspFailed || !serviceApi() || !contentRoot) { return false; }
  lsp = new LspClient(world, contentRoot, {
    log: (t) => dbgLog(t),
    diagnostics: (path, list) => {
      const tab = tabs.find((t) => t.path === path);
      if (!tab) { return; }
      tab.diagnostics = list;
      const spec = { effects: setDiagnostics.of(list) };
      if (tab === active) { view.dispatch(spec); } else { tab.state = tab.state.update(spec).state; }
      const errors = list.filter((d) => d.severity === 1).length;
      if (tab === active && list.length) { say(`${path}: ${errors} error(s), ${list.length - errors} other (language server)`, errors > 0); }
    }
  });
  lsp.start().catch(() => {
    lspFailed = true;
    lsp = null;
    dbgLog('language server: the service\'s /lsp socket did not open (its log has the relay\'s error)');
  });
  return true;
}

async function hoverAt(tab, v, pos) {
  if (!lsp) { return null; }
  const line = v.state.doc.lineAt(pos);
  const text = await lsp.hover(tab.path, line.number - 1, pos - line.from).catch(() => '');
  if (!text) { return null; }
  return { pos, create: () => { const dom = document.createElement('div'); dom.textContent = text; return { dom }; } };
}

async function goToDefinition(tab) {
  if (!lsp) { say('go to definition needs the language server (the session service runs it)', true); return; }
  const pos = view.state.selection.main.head;
  const line = view.state.doc.lineAt(pos);
  const loc = await lsp.definition(tab.path, line.number - 1, pos - line.from).catch(() => null);
  if (!loc || !loc.path) { say('no definition found here'); return; }
  open(loc.path, loc.line, loc.col);
}

function onBreakpoints(tab, lines) {
  tab.breakpoints = lines;
  if (dbg && dbg.attached) { dbg.setBreakpoints(tab.path, lines); }
  saveBreakpoints();
}

/* Breakpoints are kept per file for the session by the service (every page
 * of the session sees one set; a reopened file gets its own back). */
let sessionBreakpoints = null;
async function loadBreakpoints() {
  if (sessionBreakpoints || !serviceApi()) { return sessionBreakpoints || {}; }
  try { sessionBreakpoints = await (await fetch(`${serviceApi()}/breakpoints`, { cache: 'no-store' })).json(); }
  catch (e) { sessionBreakpoints = {}; }
  return sessionBreakpoints;
}
async function restoreBreakpoints(tab) {
  const all = await loadBreakpoints();
  const lines = all[tab.path] || [];
  if (!lines.length) { return; }
  const effects = lines.map((l) => toggleBreakpoint.of(l));
  if (tab === active) { view.dispatch({ effects }); } else { tab.state = tab.state.update({ effects }).state; }
  tab.breakpoints = lines;
}
function saveBreakpoints() {
  if (!serviceApi()) { return; }
  sessionBreakpoints = sessionBreakpoints || {};
  for (const t of tabs) { sessionBreakpoints[t.path] = t.breakpoints || []; }
  fetch(`${serviceApi()}/breakpoints`, { method: 'PUT', body: JSON.stringify(sessionBreakpoints) }).catch(() => {});
}

function debugClient() {
  if (dbg) { return dbg; }
  dbg = new DebugClient(world, {
    log: dbgLog,
    state: (t) => { $('dbg-state').textContent = t; tell({ op: 'debug', state: t }); },
    breakpoints: () => {
      /* Every file the session has breakpoints in, open here or not. */
      const all = Object.assign({}, sessionBreakpoints || {});
      for (const t of tabs) { all[t.path] = t.breakpoints || []; }
      return new Map(Object.entries(all).filter(([, l]) => l.length));
    },
    reloaded: () => {
      if ($('dbg-stack').textContent) {
        $('dbg-stack').textContent = `(scripts reloaded: the frames below run the previous build)\n${$('dbg-stack').textContent}`;
      }
    },
    stopped: (where) => {
      const lines = where.frames.map((f, i) => `${i === 0 ? '>' : ' '} ${f.name}  ${(f.source && (f.source.path || f.source.name)) || '?'}:${f.line}`);
      $('dbg-stack').textContent = `${lines.join('\n')}\n\n${where.variables.join('\n')}`;
      const rel = where.path.replace(/^.*?(server\/scripts\/)/, '$1');
      if (rel) { open(rel, where.line); }
      for (const t of tabs) {
        const spec = { effects: setPaused.of(t.path === rel ? where.line : 0) };
        if (t === active) { view.dispatch(spec); } else { t.state = t.state.update(spec).state; }
      }
      say(`paused at ${rel}:${where.line}`);
    },
    continued: () => {
      $('dbg-stack').textContent = '';
      for (const t of tabs) {
        const spec = { effects: setPaused.of(0) };
        if (t === active) { view.dispatch(spec); } else { t.state = t.state.update(spec).state; }
      }
    }
  });
  return dbg;
}

/* ---- Submit ------------------------------------------------------------------- */

let submitNonce = (Date.now() & 0xffff) << 8;
const mySubmits = new Map();
function submit(scope) {
  if (!connected) { say('not connected to the editor server', true); return; }
  for (const t of tabs) { flush(t); }
  const nonce = ++submitNonce;
  mySubmits.set(nonce, scope);
  link.send(REQ.SUBMIT, encodeSubmit(scope, nonce));
  say(scope === SUBMIT_SCOPE.SCRIPTS ? 'Submit scripts: queued...' : 'Submit: queued...');
}

function onFactSubmit(payload) {
  const f = decodeFactSubmit(payload);
  if (f.bad) { return; }
  const what = f.scope === SUBMIT_SCOPE.SCRIPTS ? 'Submit scripts' : 'Submit';
  const mine = mySubmits.has(f.nonce);
  const state = f.state === 4 ? (SUBMIT_OUTCOME[f.outcome] || `outcome ${f.outcome}`) : (SUBMIT_STATE[f.state] || `state ${f.state}`);
  const text = `${what} #${f.id}${mine ? '' : ' (another window)'}: ${state}${f.generation ? `, pair ${f.generation}` : ''}`
    + `${f.message ? ` -- ${f.message}` : ''}${f.rows.length ? ` (${f.rows.slice(0, 3).join('; ')})` : ''}`;
  say(text, f.state === 4 && (f.outcome === 3 || f.outcome === 2 || f.outcome === 5), f.state === 4 && f.outcome === 1);
  if (f.state >= 4) { mySubmits.delete(f.nonce); }
  window.torirsScriptPanel.lastSubmit = f;
}

/* ---- Files and New file ---------------------------------------------------------- */

let compileSet = null;
async function loadFiles() {
  const api = serviceApi();
  if (!api) { $('file-count').textContent = 'no file list: this page is not served by the session service'; return; }
  try {
    const r = await fetch(`${api}/files`, { cache: 'no-store' });
    compileSet = r.ok ? await r.json() : null;
  } catch (e) { compileSet = null; }
  renderFiles();
  updateNewWhere();
}

function renderFiles() {
  const list = $('file-list');
  list.textContent = '';
  if (!compileSet) { $('file-count').textContent = 'the file list did not load'; return; }
  const words = $('file-filter').value.trim().toLowerCase().split(/\s+/).filter(Boolean);
  const own = (f) => fileWorld(f, world) === world;
  const hits = compileSet.files.filter((f) => words.every((w) => f.toLowerCase().includes(w)))
    .sort((a, b) => (own(b) - own(a)) || a.localeCompare(b));
  const shown = hits.slice(0, 400);
  for (const f of shown) {
    const row = document.createElement('div');
    row.textContent = f.startsWith(`${SCRIPTS}/`) ? f.slice(SCRIPTS.length + 1) : f;
    row.title = f;
    row.className = `${own(f) ? 'own' : ''}${tabs.some((t) => t.path === f) ? ' open' : ''}`;
    row.onclick = () => open(f);
    list.append(row);
  }
  $('file-count').textContent = `${hits.length} of ${compileSet.files.length} files ${world} compiles`
    + (hits.length > shown.length ? ` (first ${shown.length} shown: type to narrow)` : '');
}

function newFilePath() {
  const feature = $('new-feature').value.trim().replace(/^\/+|\/+$/g, '');
  const name = $('new-name').value.trim().replace(/\.rs2$/, '');
  if (!world || !/^[a-z0-9_]+(\/[a-z0-9_]+)*$/.test(feature) || !/^[a-z0-9_]+$/.test(name)) { return null; }
  return home(feature, world, `${name}.rs2`);
}

/** Whether the world's script.packsources names `path` (it names every file). */
function compiled(path) {
  return !!compileSet && compileSet.files.includes(path);
}

function updateNewWhere() {
  const path = newFilePath();
  $('btn-new').disabled = !path || !connected;
  $('new-where').textContent = !path ? `lower-case letters, digits and _: ${home('<feature>', '<world>', '<name>.rs2')}`
    : compiled(path) ? `${path} (compiled: ${world}'s script.packsources names it)`
      : `${path} (saving it adds its line to pack/${world}/script.packsources)`;
}

async function newFile() {
  const path = newFilePath();
  if (!path) { return; }
  const d = await diskState(path);
  if (d && d.exists) { say(`${path} exists; opened it`); open(path); return; }
  open(path);
  say(`new file ${path}: Save creates it on the server${compiled(path) ? '' : `, and its line in pack/${world}/script.packsources`}`);
  if (compileSet && !compileSet.files.includes(path)) { compileSet.files.push(path); renderFiles(); }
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

/** REQ_LINKS questions in flight, in order: FACT_LINKS answers them in the
 *  order they were asked (only the asker hears its answer). */
const linksWaiters = [];
function askLinks(query) {
  return new Promise((resolve) => {
    linksWaiters.push({ op: query.op, resolve });
    link.send(REQ.LINKS, encodeLinks(query));
  });
}

/**
 * Make this world's own file of the read-only script in `tab` (the file
 * comment, READ-ONLY): the editor server's plan (REQ_LINKS MAKE_COPY) names
 * the world's file and carries the script's bytes; on OK they go into that
 * file's document (keyFor) as one undo step, and Save writes it with its list
 * line and version note. The world's path is only ever the server's answer.
 */
async function makeCopy(tab) {
  if (!connected) { say('not connected to the editor server', true); return; }
  if (!(capabilities & CAP.LINKS)) {
    say(`Make ${world}'s own file: this editor server answers no link questions (no CAP_LINKS)`, true);
    return;
  }
  const line = tab === active ? view.state.doc.lineAt(view.state.selection.main.head).number : 0;
  const answer = await askLinks({ op: LINKS_OP.MAKE_COPY, file: tab.path });
  if (!answer || answer.bad) { say(`Make ${world}'s own file of ${tab.path}: no readable answer from the editor server`, true); return; }
  if (answer.status !== 0) {
    say(`Make ${world}'s own file of ${tab.path}: ${answer.why || STATUS[answer.status] || answer.status}`, true);
    return;
  }
  const plan = answer.copy;
  const who = answer.world || world;
  if (plan.status === COPY.REFUSED) { say(`Make ${who}'s own file refused: ${plan.why}`, true); return; }
  const where = keyFor(plan.copy);
  if (where.error) { say(`Make ${who}'s own file: ${where.error}`, true); return; }
  const key = where.key;
  const at = line || plan.line || 1;
  if (plan.status === COPY.ALREADY) { say(`${plan.why || `${plan.copy} is ${who}'s own file of ${plan.official}`}; opened it`); open(key, at); return; }
  if (!plan.officialText) { say(`Make ${who}'s own file: the editor server could not read ${plan.official}`, true); return; }
  const existing = await fetchDoc(key);
  if (existing) { say(`${plan.copy} already has text on the editor server; opened it, not overwritten`, true); open(key, at); return; }
  request(REQ.STROKE, new Writer().u32(1).done());
  for (const s of splicesFor('', 0, 0, utf8.decode(plan.officialText))) {
    request(REQ.CMD, encodeSplice(DOC.TEXT, key, s.offset, s.before, s.after), (st) => onForeignCmdStatus(st, plan.copy));
  }
  request(REQ.STROKE, new Writer().u32(0).done());
  say(`made ${plan.copy}, ${who}'s own file made from ${plan.official} (unsaved: Save writes it, and its line in `
    + `pack/${who}/script.packsources in place of ${plan.official}'s, under a note naming it)`);
  open(key, at);
}

function onForeignCmdStatus(st, what) {
  if (st.status !== 0) { say(`${what}: the editor server ${STATUS[st.status] || st.status} the edit`, true); }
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
    capabilities = decodeFactHello(payload).capabilities;
    say(`connected to the editor server${world ? ` (world ${world})` : ''}`);
    for (const o of pendingOpens.splice(0)) { open(o.path, o.line, o.col); }
    $('side-world').textContent = world;
    loadFiles();
    if (serviceApi()) {
      fetch(serviceApi(), { cache: 'no-store' }).then((r) => r.json()).then((s) => {
        contentRoot = s.content_root || '';
        for (const t of tabs) { if (t.loaded && startLsp()) { lsp.open(t.path, stateOf(t).doc.toString()).catch(() => {}); } }
      }).catch(() => {});
    } else {
      $('btn-debug').hidden = true;
    }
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
  if (type === FACT.LINKS) {
    const w = linksWaiters.shift();
    if (w) { w.resolve(decodeFactLinks(w.op, payload)); }
    return;
  }
  if (type === FACT.SUBMIT) { onFactSubmit(payload); return; }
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
    onClose: (why) => {
      connected = false;
      for (const w of linksWaiters.splice(0)) { w.resolve(null); }
      say(`editor server: ${why}`, true);
    }
  });
  link.open().catch((err) => say(`editor server: ${err.message}`, true));
}

window.addEventListener('message', (ev) => {
  if (ev.origin !== window.location.origin || !ev.data || ev.data.type !== 'torirs-script') { return; }
  if (ev.data.op === 'open') { open(String(ev.data.path), ev.data.line | 0, ev.data.col | 0); }
  if (ev.data.op === 'debug-pane') { $('debug').hidden = false; }
});

$('btn-save').onclick = () => save(active);
$('btn-save-all').onclick = () => saveAll();
$('btn-undo').onclick = () => undoRedo(REQ.UNDO);
$('btn-redo').onclick = () => undoRedo(REQ.REDO);
$('btn-goto').onclick = () => { if (active) { view.focus(); gotoLine(view); } };
$('btn-copy').onclick = () => { if (active) { makeCopy(active); } };
$('btn-files').onclick = () => { $('side').hidden = !$('side').hidden; $('btn-files').setAttribute('aria-pressed', String(!$('side').hidden)); };
$('file-filter').addEventListener('input', renderFiles);
$('new-feature').addEventListener('input', updateNewWhere);
$('new-name').addEventListener('input', updateNewWhere);
$('btn-new').onclick = () => newFile();
$('btn-reload').onclick = () => { if (conflictTab) { reloadFromDisk(conflictTab); } };
$('btn-overwrite').onclick = () => { if (conflictTab) { const t = conflictTab; hideConflict(); save(t, true); } };
$('btn-submit-scripts').onclick = () => submit(SUBMIT_SCOPE.SCRIPTS);
$('btn-submit').onclick = () => submit(SUBMIT_SCOPE.EVERYTHING);
$('btn-debug').onclick = () => { $('debug').hidden = !$('debug').hidden; };
/* Pop out: only from the docked frame; the page opens this panel in its own
 * tab of the same session and routes the editor's links there. */
$('btn-popout').hidden = !(window.parent !== window);
$('btn-popout').onclick = () => tell({ op: 'popout' });
$('dbg-attach').onclick = async () => {
  await loadBreakpoints();
  const d = debugClient();
  const repack = !d.refused;
  await d.attach(repack).catch((e) => dbgLog(`attach: ${e && e.message ? e.message : 'the relay refused'}`));
  /* Refused (other edits unsubmitted, or a compile error): the next press
   * debugs the scripts as built, as the design's second choice. */
  $('dbg-attach').textContent = d.refused ? 'Attach without repack' : 'Attach';
};
$('dbg-continue').onclick = () => dbg && dbg.control('continue');
$('dbg-next').onclick = () => dbg && dbg.control('next');
$('dbg-in').onclick = () => dbg && dbg.control('stepIn');
$('dbg-out').onclick = () => dbg && dbg.control('stepOut');
$('dbg-pause').onclick = () => dbg && dbg.control('pause');
$('dbg-detach').onclick = () => dbg && dbg.detach();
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
  makeCopy: () => active && makeCopy(active), view,
  submit: (scripts) => submit(scripts ? SUBMIT_SCOPE.SCRIPTS : SUBMIT_SCOPE.EVERYTHING),
  files: () => compileSet, newFile: (feature, name) => { $('new-feature').value = feature; $('new-name').value = name; updateNewWhere(); return newFile(); },
  conflict: () => conflictTab && conflictTab.path, reload: () => conflictTab && reloadFromDisk(conflictTab),
  overwrite: () => { if (conflictTab) { const t = conflictTab; hideConflict(); save(t, true); } },
  lastSubmit: null,
  debug: () => dbg, lsp: () => lsp, attach: (repack) => loadBreakpoints().then(() => debugClient().attach(repack !== false)),
  completion: async () => {
    if (!lsp || !active) { return []; }
    const pos = view.state.selection.main.head;
    const line = view.state.doc.lineAt(pos);
    return lsp.completion(active.path, line.number - 1, pos - line.from);
  },
  breakpoints: () => sessionBreakpoints,
  diagnostics: (p) => { const t = tabs.find((x) => x.path === p); return t ? t.diagnostics || [] : null; },
  toggleBreakpoint: (line) => { if (!active) { return; } view.dispatch({ effects: toggleBreakpoint.of(line) }); onBreakpoints(active, breakpointLines(view.state)); }
};
tell({ op: 'ready' });
