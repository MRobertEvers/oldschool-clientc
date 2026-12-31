/*
 * script_debug.mjs -- the Script panel's language server and debugger
 * clients (web only), over the session service's relays
 * (tools/websession/websession.py):
 *
 *   /s/<world>/lsp   one LSP message per WebSocket message, to a
 *                    `runescript-lsp --content-root <tree> --world <world>` of
 *                    this connection's own: diagnostics, hover, go to
 *                    definition (F12). Completion is not offered yet (the
 *                    vendored CodeMirror has no autocomplete package).
 *   /s/<world>/dap   one DAP message per WebSocket message, to the session's
 *                    game server debugger; the service adds the session's
 *                    token to attach, so it never reaches the page.
 *
 * The editor parts: a breakpoint gutter (click a line number's left), the
 * paused line, and diagnostics as underlined lines with the message as their
 * tooltip. A file is named to both servers by its content path
 * ("scripts/<feature>/<world>/..."): the debugger matches it by its path suffix
 * (docs/SCRIPT_DEBUGGER.md 3.1), the language server by the file URI under
 * the content root the service gives.
 */

import {
  gutter, GutterMarker, StateField, StateEffect, RangeSet, Decoration, EditorView, hoverTooltip
} from './vendor/codemirror.bundle.mjs';

/* ---- editor state: breakpoints, the paused line, diagnostics ----------------- */

export const toggleBreakpoint = StateEffect.define();
export const setPaused = StateEffect.define();
export const setDiagnostics = StateEffect.define();

class BreakpointMarker extends GutterMarker {
  toDOM() {
    const dot = document.createElement('span');
    dot.className = 'cm-bp';
    dot.textContent = '●';
    return dot;
  }
}
const breakpointMarker = new BreakpointMarker();

export const breakpointField = StateField.define({
  create: () => RangeSet.empty,
  update(set, tr) {
    let next = set.map(tr.changes);
    for (const e of tr.effects) {
      if (!e.is(toggleBreakpoint)) { continue; }
      const pos = tr.state.doc.line(Math.min(e.value, tr.state.doc.lines)).from;
      let had = false;
      next.between(pos, pos, () => { had = true; });
      next = had ? next.update({ filter: (from) => from !== pos }) : next.update({ add: [breakpointMarker.range(pos)] });
    }
    return next;
  }
});

/** 1-based lines with a breakpoint in `state`. */
export function breakpointLines(state) {
  const lines = [];
  const it = state.field(breakpointField).iter();
  while (it.value) { lines.push(state.doc.lineAt(it.from).number); it.next(); }
  return lines;
}

const pausedLine = Decoration.line({ class: 'cm-paused' });
const pausedField = StateField.define({
  create: () => Decoration.none,
  update(deco, tr) {
    for (const e of tr.effects) {
      if (e.is(setPaused)) {
        if (!e.value || e.value > tr.state.doc.lines) { return Decoration.none; }
        return Decoration.set([pausedLine.range(tr.state.doc.line(e.value).from)]);
      }
    }
    return deco.map(tr.changes);
  },
  provide: (f) => EditorView.decorations.from(f)
});

const diagnosticField = StateField.define({
  create: () => Decoration.none,
  update(deco, tr) {
    for (const e of tr.effects) {
      if (e.is(setDiagnostics)) {
        const ranges = [];
        for (const d of e.value) {
          if (d.line < 1 || d.line > tr.state.doc.lines) { continue; }
          ranges.push(Decoration.line({
            class: d.severity === 1 ? 'cm-diag-error' : 'cm-diag-warning',
            attributes: { title: d.message }
          }).range(tr.state.doc.line(d.line).from));
        }
        ranges.sort((a, b) => a.from - b.from);
        return Decoration.set(ranges, true);
      }
    }
    return deco.map(tr.changes);
  },
  provide: (f) => EditorView.decorations.from(f)
});

/** The extensions a tab's editor gets: `onToggle(lines)` after a click. */
export function debugExtensions(onToggle, hover) {
  return [
    breakpointField, pausedField, diagnosticField,
    gutter({
      class: 'cm-bp-gutter',
      markers: (v) => v.state.field(breakpointField),
      initialSpacer: () => breakpointMarker,
      domEventHandlers: {
        mousedown(view, line) {
          view.dispatch({ effects: toggleBreakpoint.of(view.state.doc.lineAt(line.from).number) });
          onToggle(breakpointLines(view.state));
          return true;
        }
      }
    }),
    ...(hover ? [hoverTooltip(hover)] : []),
    EditorView.theme({
      '.cm-bp-gutter': { width: '14px', cursor: 'pointer' },
      '.cm-bp': { color: '#FF4D4D', fontSize: '11px', paddingLeft: '2px' },
      '.cm-paused': { backgroundColor: 'rgba(255,255,0,0.18) !important' },
      '.cm-diag-error': { textDecoration: 'underline wavy #FF5C5C', textUnderlineOffset: '3px' },
      '.cm-diag-warning': { textDecoration: 'underline wavy #E0B030', textUnderlineOffset: '3px' },
      '.cm-tooltip-hover': { backgroundColor: '#000', color: '#FFF', border: '1px solid #3E3529', padding: '3px 6px',
        maxWidth: '520px', whiteSpace: 'pre-wrap', font: '11px ui-monospace, Menlo, Consolas, monospace' }
    })
  ];
}

/* ---- a JSON-per-message WebSocket with request/response by seq or id ---------- */

function socketUrl(path) {
  const scheme = window.location.protocol === 'https:' ? 'wss://' : 'ws://';
  return scheme + window.location.host + path;
}

/* ---- the debugger (DAP) --------------------------------------------------------- */

export class DebugClient {
  /**
   * hooks.log(text), hooks.state(text) the panel's debug pane;
   * hooks.stopped({ path, line, frames, variables }) / hooks.continued();
   * hooks.breakpoints() -> Map(path -> [lines]) for every open file.
   */
  constructor(world, hooks) {
    this.world = world;
    this.hooks = hooks;
    this.seq = 1;
    this.waiting = new Map();
    this.ws = null;
    this.attached = false;
    this.threadId = 0;
  }

  request(command, args) {
    return new Promise((resolve) => {
      const seq = this.seq++;
      this.waiting.set(seq, resolve);
      this.ws.send(JSON.stringify({ seq, type: 'request', command, arguments: args || {} }));
    });
  }

  /** Attach. `repack` true (the default, design "The debugger-launch
   *  flow"): the editor server's scripts-only Submit runs first, so the
   *  session debugs what was just saved; refused when other edits are
   *  unsubmitted (handedBack) or the compile fails, which the log says --
   *  then Attach without repack debugs the scripts as built. */
  async attach(repack = true) {
    if (this.ws) { return; }
    this.ws = new WebSocket(socketUrl(`/s/${this.world}/dap`));
    this.ws.onmessage = (ev) => this.onMessage(JSON.parse(ev.data));
    this.ws.onclose = () => {
      this.ws = null;
      this.attached = false;
      this.hooks.state('detached');
      this.hooks.continued();
    };
    await new Promise((resolve, reject) => { this.ws.onopen = resolve; this.ws.onerror = reject; });
    const init = await this.request('initialize', { clientID: 'torirs-web', adapterID: 'torirs', linesStartAt1: true,
      columnsStartAt1: true, pathFormat: 'path' });
    if (!init.success) { this.hooks.log(`initialize: ${init.message}`); return; }
    this.hooks.state(repack ? 'repacking scripts...' : 'attaching...');
    const attach = await this.request('attach', { repack });
    const rp = attach.body && attach.body.repack;
    if (rp) {
      this.hooks.log(`repack: ${rp.outcome}${rp.generation ? `, generation ${rp.generation}` : ''}${rp.message ? `: ${rp.message}` : ''}`);
      for (const d of rp.diagnostics || []) { this.hooks.log(`  ${d.file}:${d.line}: ${d.message}`); }
      for (const p of rp.pending || []) { this.hooks.log(`  unsubmitted: ${p}`); }
    }
    if (!attach.success) {
      this.hooks.log(`attach refused: ${attach.message}`);
      this.refused = true;
      this.ws.close();
      return;
    }
    this.refused = false;
    this.attached = true;
    for (const [path, lines] of this.hooks.breakpoints()) { await this.setBreakpoints(path, lines); }
    await this.request('configurationDone', {});
    this.hooks.state('attached');
  }

  async setBreakpoints(path, lines) {
    if (!this.attached) { return null; }
    const r = await this.request('setBreakpoints', { source: { path, name: path.split('/').pop() },
      breakpoints: lines.map((line) => ({ line })) });
    const bad = (r.body && r.body.breakpoints || []).filter((b) => !b.verified);
    this.hooks.log(`${path}: ${lines.length} breakpoint(s)${bad.length ? `, ${bad.length} unverified: ${bad[0].message || ''}` : ''}`);
    return r;
  }

  async control(command) {
    if (!this.attached) { return; }
    await this.request(command, { threadId: this.threadId || 0 });
  }

  async detach() {
    if (!this.ws) { return; }
    await this.request('disconnect', { terminateDebuggee: false }).catch(() => {});
    if (this.ws) { this.ws.close(); }
  }

  onMessage(msg) {
    if (msg.type === 'response') {
      const resolve = this.waiting.get(msg.request_seq);
      this.waiting.delete(msg.request_seq);
      if (resolve) { resolve(msg); }
      return;
    }
    if (msg.type !== 'event') { return; }
    const body = msg.body || {};
    if (msg.event === 'stopped') { this.threadId = body.threadId || this.threadId; this.onStopped(body); }
    else if (msg.event === 'continued') { this.hooks.continued(); this.hooks.state('running'); }
    else if (msg.event === 'output') { this.hooks.log(String(body.output || '').replace(/\n$/, '')); }
    else if (msg.event === 'torirs/scriptsReloaded') {
      this.hooks.log(`scripts reloaded: generation ${body.generation}${(body.threadsOnOld || body.threads_on_old) ? `; ${body.threadsOnOld || body.threads_on_old} thread(s) still run the previous build` : ''}`);
      if (this.hooks.reloaded) { this.hooks.reloaded(body); }
      for (const [path, lines] of this.hooks.breakpoints()) { this.setBreakpoints(path, lines); }
    } else if (msg.event === 'terminated' || msg.event === 'exited') { this.hooks.continued(); }
  }

  async onStopped(body) {
    const trace = await this.request('stackTrace', { threadId: this.threadId, startFrame: 0, levels: 20 });
    const frames = (trace.body && trace.body.stackFrames) || [];
    let variables = [];
    if (frames.length) {
      const scopes = await this.request('scopes', { frameId: frames[0].id });
      for (const scope of (scopes.body && scopes.body.scopes) || []) {
        const v = await this.request('variables', { variablesReference: scope.variablesReference });
        variables.push(`${scope.name}:`);
        variables = variables.concat(((v.body && v.body.variables) || []).map((x) => `  ${x.name} = ${x.value}`));
      }
    }
    const top = frames[0] || {};
    const path = top.source && (top.source.path || top.source.name) || '';
    this.hooks.state(`paused (${body.reason || 'stopped'}) thread ${this.threadId}`);
    this.hooks.stopped({ path, line: top.line || 0, frames, variables });
  }
}

/* ---- the language server (LSP) ------------------------------------------------- */

export class LspClient {
  /** hooks.diagnostics(path, [{ line, severity, message }]), hooks.log(text). */
  constructor(world, contentRoot, hooks) {
    this.world = world;
    this.root = contentRoot.replace(/\/$/, '');
    this.hooks = hooks;
    this.id = 1;
    this.waiting = new Map();
    this.versions = new Map();
    this.ready = null;
    this.ws = null;
  }

  uri(path) { return `file://${this.root.startsWith('/') ? '' : '/'}${this.root}/${path}`; }

  pathOf(uri) {
    const p = decodeURIComponent(uri.replace(/^file:\/\//, '')).replace(/^\/([A-Za-z]:)/, '$1');
    return p.startsWith(`${this.root}/`) ? p.slice(this.root.length + 1) : null;
  }

  start() {
    if (this.ready) { return this.ready; }
    this.ws = new WebSocket(socketUrl(`/s/${this.world}/lsp`));
    this.ws.onmessage = (ev) => this.onMessage(JSON.parse(ev.data));
    this.ws.onclose = (ev) => {
      this.hooks.log(`language server: disconnected${ev.code && ev.code !== 1000 && ev.code !== 1005 ? ` (code ${ev.code}: the service's log says why)` : ''}`);
      this.ready = null;
    };
    this.ready = new Promise((resolve, reject) => { this.ws.onopen = resolve; this.ws.onerror = reject; })
      .then(() => this.request('initialize', { processId: null, rootUri: this.uri('').replace(/\/$/, ''),
        capabilities: { textDocument: { publishDiagnostics: {}, hover: { contentFormat: ['plaintext', 'markdown'] },
          definition: {} } } }))
      .then(() => { this.notify('initialized', {}); this.hooks.log('language server: ready'); });
    return this.ready;
  }

  request(method, params) {
    return new Promise((resolve) => {
      const id = this.id++;
      this.waiting.set(id, resolve);
      this.ws.send(JSON.stringify({ jsonrpc: '2.0', id, method, params }));
    });
  }

  notify(method, params) { this.ws.send(JSON.stringify({ jsonrpc: '2.0', method, params })); }

  onMessage(msg) {
    if (msg.id !== undefined && !msg.method) {
      const resolve = this.waiting.get(msg.id);
      this.waiting.delete(msg.id);
      if (resolve) { resolve(msg.result); }
      return;
    }
    if (msg.method === 'window/showMessage' || msg.method === 'window/logMessage') {
      this.hooks.log(String(msg.params && msg.params.message || ''));
      return;
    }
    if (msg.method === 'textDocument/publishDiagnostics') {
      const path = this.pathOf(msg.params.uri);
      if (path) {
        this.hooks.diagnostics(path, (msg.params.diagnostics || []).map((d) => ({
          line: d.range.start.line + 1, severity: d.severity || 1, message: d.message })));
      }
    }
  }

  async open(path, text) {
    await this.start();
    this.versions.set(path, 1);
    this.notify('textDocument/didOpen', { textDocument: { uri: this.uri(path), languageId: path.endsWith('.rs2') ? 'runescript' : 'runeconfig', version: 1, text } });
  }

  async change(path, text) {
    if (!this.versions.has(path)) { return this.open(path, text); }
    await this.start();
    const version = this.versions.get(path) + 1;
    this.versions.set(path, version);
    this.notify('textDocument/didChange', { textDocument: { uri: this.uri(path), version }, contentChanges: [{ text }] });
    return null;
  }

  async hover(path, line, character) {
    await this.start();
    const r = await this.request('textDocument/hover', { textDocument: { uri: this.uri(path) }, position: { line, character } });
    if (!r || !r.contents) { return ''; }
    const c = r.contents;
    return typeof c === 'string' ? c : Array.isArray(c) ? c.map((x) => x.value || x).join('\n') : c.value || '';
  }

  async completion(path, line, character) {
    await this.start();
    const r = await this.request('textDocument/completion', { textDocument: { uri: this.uri(path) }, position: { line, character } });
    const items = Array.isArray(r) ? r : (r && r.items) || [];
    return items.map((x) => ({ label: x.label, detail: x.detail || '', insert: x.insertText || (x.textEdit && x.textEdit.newText) || x.label }));
  }

  async definition(path, line, character) {
    await this.start();
    const r = await this.request('textDocument/definition', { textDocument: { uri: this.uri(path) }, position: { line, character } });
    const loc = Array.isArray(r) ? r[0] : r;
    if (!loc) { return null; }
    const uri = loc.uri || loc.targetUri;
    const range = loc.range || loc.targetSelectionRange || loc.targetRange;
    return { path: this.pathOf(uri), line: range.start.line + 1, col: range.start.character + 1 };
  }
}

/* ---- a small completion popup (the vendored CodeMirror has no autocomplete) --- */

/**
 * Ctrl+Space (and typing after one of ~ @ ^ $ %) asks the language server and
 * shows its items under the cursor; Up/Down pick, Enter or Tab insert the word
 * the cursor is in, Escape closes.
 */
export class CompletionPopup {
  constructor(view, ask) {
    this.view = view;
    this.ask = ask;
    this.items = [];
    this.at = 0;
    this.el = document.createElement('div');
    this.el.className = 'cm-completion';
    this.el.hidden = true;
    document.body.append(this.el);
    view.dom.addEventListener('keydown', (ev) => this.key(ev), true);
    view.dom.addEventListener('blur', () => setTimeout(() => this.close(), 150), true);
  }

  wordBefore() {
    const st = this.view.state;
    const head = st.selection.main.head;
    const line = st.doc.lineAt(head);
    const before = line.text.slice(0, head - line.from);
    const m = /[A-Za-z0-9_:]*$/.exec(before);
    return { from: head - m[0].length, to: head, text: m[0] };
  }

  async open() {
    const w = this.wordBefore();
    const items = await this.ask(this.view.state.selection.main.head);
    const want = w.text.toLowerCase();
    this.items = items.filter((x) => !want || x.label.toLowerCase().startsWith(want)).slice(0, 60);
    if (!this.items.length) { this.close(); return; }
    this.at = 0;
    this.render();
    const c = this.view.coordsAtPos(this.view.state.selection.main.head);
    if (c) { this.el.style.left = `${c.left}px`; this.el.style.top = `${c.bottom + 2}px`; }
    this.el.hidden = false;
  }

  render() {
    this.el.textContent = '';
    this.items.forEach((x, i) => {
      const row = document.createElement('div');
      row.className = i === this.at ? 'on' : '';
      const a = document.createElement('span');
      a.textContent = x.label;
      const b = document.createElement('span');
      b.className = 'detail';
      b.textContent = x.detail;
      row.append(a, b);
      row.onmousedown = (ev) => { ev.preventDefault(); this.at = i; this.accept(); };
      this.el.append(row);
    });
    const on = this.el.children[this.at];
    if (on) { on.scrollIntoView({ block: 'nearest' }); }
  }

  accept() {
    const x = this.items[this.at];
    if (!x) { return; }
    const w = this.wordBefore();
    this.view.dispatch({ changes: { from: w.from, to: w.to, insert: x.insert }, selection: { anchor: w.from + x.insert.length } });
    this.close();
  }

  close() { this.el.hidden = true; this.items = []; }

  shown() { return !this.el.hidden; }

  key(ev) {
    if (ev.key === ' ' && (ev.ctrlKey || ev.metaKey)) { ev.preventDefault(); ev.stopPropagation(); this.open(); return; }
    if (!this.shown()) {
      if ('~@^$%'.includes(ev.key) && !ev.ctrlKey && !ev.metaKey) { setTimeout(() => this.open(), 30); }
      return;
    }
    if (ev.key === 'ArrowDown' || ev.key === 'ArrowUp') {
      ev.preventDefault(); ev.stopPropagation();
      this.at = (this.at + (ev.key === 'ArrowDown' ? 1 : this.items.length - 1)) % this.items.length;
      this.render();
    } else if (ev.key === 'Enter' || ev.key === 'Tab') {
      ev.preventDefault(); ev.stopPropagation();
      this.accept();
    } else if (ev.key === 'Escape') {
      ev.preventDefault(); ev.stopPropagation();
      this.close();
    } else if (ev.key.length === 1 || ev.key === 'Backspace') {
      setTimeout(() => this.open(), 30);
    }
  }
}
