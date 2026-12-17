/*
 * editor_shell.mjs -- the map editor's page on the session service
 * (/s/<world>/index.html?shell=editor; tools/websession/websession.py makes
 * the URL). index.html stays the one page; this turns it into the editor:
 *
 *   - one slim bar (editor_shell.css #shell-bar): the revconfig and its state
 *     (building n% from the editor server's RUN progress, running, restart
 *     needed, failed), Submit, Submit scripts, Play (a play tab of this
 *     session), Debugger (attached / detached), Script, the Session menu
 *     (Open revconfig..., Close session, dock, pop out) and Developer;
 *   - the canvas fills the window under the bar (index.html's full canvas:
 *     the client's backbuffer follows the element, as a native window);
 *   - the Script panel docks right or bottom behind a draggable splitter,
 *     hidden until a script opens or Script is pressed, and pops out into
 *     its own tab of the same session;
 *   - the developer shell (heap line, IO log, client log) only with Developer.
 *
 * The bar is one more client of the editor server (maped_wire.mjs over the
 * service's /s/<world>/maped/ws): it hears every Submit's progress and
 * outcome, and its Submit buttons queue one (REQ_SUBMIT, origin window).
 */

import { MapedLink, REQ, FACT, Reader, encodeSubmit, decodeFactSubmit, SUBMIT_SCOPE, SUBMIT_OUTCOME } from './maped_wire.mjs';

const root = document.documentElement;
const params = new URLSearchParams(window.location.search);
const worldMatch = /^\/s\/([^/]+)\//.exec(window.location.pathname);

if (root.classList.contains('editor-shell') && worldMatch) {
  start(worldMatch[1]);
}

function el(tag, attrs, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (k === 'on') { for (const [ev, fn] of Object.entries(v)) { e.addEventListener(ev, fn); } }
    else if (k === 'class') { e.className = v; }
    else { e.setAttribute(k, v); }
  }
  for (const k of kids) { e.append(k); }
  return e;
}

function start(world) {
  const api = `/api/sessions/${world}`;
  const PANE_KEY = `torirs.shell.pane.${world}`;
  const prefs = (() => { try { return JSON.parse(localStorage.getItem(PANE_KEY) || '{}'); } catch (e) { return {}; } })();
  const savePrefs = () => { try { localStorage.setItem(PANE_KEY, JSON.stringify(prefs)); } catch (e) { /* private */ } };

  /* ---- the bar ---------------------------------------------------------- */
  const state = el('span', { class: 'state wait', id: 'shell-state' }, 'starting...');
  const btnSubmit = el('button', { class: 'primary', id: 'shell-submit', title: 'Save everything, build the pair and reload it live (Ctrl+Enter)' }, 'Submit');
  const btnScripts = el('button', { id: 'shell-submit-scripts', title: 'Save the changed scripts, compile them and swap them into the running game server' }, 'Submit scripts');
  const btnPlay = el('button', { id: 'shell-play', title: 'A play client of this world in a new tab, logged in as this session\'s account' }, 'Play');
  const btnDebug = el('button', { id: 'shell-debug', title: 'The script debugger in the Script panel' }, 'Debugger: detached');
  const btnScript = el('button', { id: 'shell-script', 'aria-pressed': 'false', title: 'The Script panel (rs2 files of this world)' }, 'Script');
  const btnSession = el('button', { id: 'shell-session', title: 'Open another revconfig, close this session, the Script panel\'s place' }, 'Session ▾');
  const btnDev = el('button', { id: 'shell-dev', 'aria-pressed': 'false', title: 'The developer shell: heap line, IO log, client log' }, 'Developer');
  const bar = el('div', { id: 'shell-bar', role: 'toolbar', 'aria-label': 'Map editor' },
    el('span', { class: 'title' }, 'ToriRS Map Editor'),
    el('span', { class: 'rev', id: 'shell-rev' }, world),
    el('span', { class: 'sep' }), state, el('span', { class: 'grow' }),
    btnSubmit, btnScripts, el('span', { class: 'sep' }), btnPlay, btnDebug, btnScript, el('span', { class: 'sep' }),
    btnSession, btnDev);
  const menu = el('div', { id: 'shell-menu', hidden: '' });
  document.body.prepend(bar);
  document.body.append(menu);

  /* Full canvas always: the bar replaces the developer header. */
  const fullCanvas = (on) => {
    const b = document.getElementById('btn-fullcanvas');
    if (b && document.body.classList.contains('fullcanvas') !== on) { b.click(); }
  };
  fullCanvas(true);
  setTimeout(() => fullCanvas(!root.classList.contains('shell-dev')), 0);

  btnDev.onclick = () => {
    const on = !root.classList.contains('shell-dev');
    root.classList.toggle('shell-dev', on);
    btnDev.setAttribute('aria-pressed', String(on));
    fullCanvas(!on);
  };

  /* ---- the Script pane: dock, splitter, pop out --------------------------- */
  const mount = document.getElementById('script-mount');
  const splitter = el('div', { id: 'shell-splitter', hidden: '', role: 'separator', title: 'Drag to resize the Script panel' });
  mount.parentNode.insertBefore(splitter, mount);
  const dock = (where) => {
    root.classList.toggle('shell-dock-bottom', where === 'bottom');
    prefs.dock = where;
    savePrefs();
    window.dispatchEvent(new Event('resize'));
  };
  dock(prefs.dock === 'bottom' ? 'bottom' : 'right');
  if (prefs.w) { root.style.setProperty('--shell-pane-w', `${prefs.w}px`); }
  if (prefs.h) { root.style.setProperty('--shell-pane-h', `${prefs.h}px`); }
  const paneShown = () => {
    const shown = !mount.hidden;
    splitter.hidden = !shown;
    btnScript.setAttribute('aria-pressed', String(shown || (window.torirsScriptPane && window.torirsScriptPane.popped())));
  };
  window.addEventListener('torirs-script-pane', paneShown);
  splitter.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    splitter.setPointerCapture(ev.pointerId);
    splitter.classList.add('dragging');
    root.classList.add('shell-dragging');
    const bottom = root.classList.contains('shell-dock-bottom');
    const move = (e) => {
      if (bottom) {
        const h = Math.max(120, Math.min(window.innerHeight - 160, window.innerHeight - e.clientY));
        prefs.h = Math.round(h);
        root.style.setProperty('--shell-pane-h', `${prefs.h}px`);
      } else {
        const w = Math.max(280, Math.min(window.innerWidth - 240, window.innerWidth - e.clientX));
        prefs.w = Math.round(w);
        root.style.setProperty('--shell-pane-w', `${prefs.w}px`);
      }
      window.dispatchEvent(new Event('resize'));
    };
    const up = () => {
      splitter.removeEventListener('pointermove', move);
      splitter.classList.remove('dragging');
      root.classList.remove('shell-dragging');
      savePrefs();
    };
    splitter.addEventListener('pointermove', move);
    splitter.addEventListener('pointerup', up, { once: true });
    splitter.addEventListener('pointercancel', up, { once: true });
  });
  btnScript.onclick = () => {
    const pane = window.torirsScriptPane;
    if (!pane) { return; }
    pane.show(!pane.shown() || pane.popped());
  };

  /* ---- the Session menu ------------------------------------------------------ */
  const closeMenu = () => { menu.hidden = true; };
  const item = (label, note, fn) => el('div', { class: 'item', on: { click: () => { closeMenu(); fn(); } } },
    el('span', {}, label), el('span', { class: 'note' }, note || ''));
  btnSession.onclick = async (ev) => {
    ev.stopPropagation();
    if (!menu.hidden) { closeMenu(); return; }
    menu.textContent = '';
    menu.append(el('div', { class: 'head' }, 'Open revconfig'));
    try {
      const list = await (await fetch('/api/revconfigs', { cache: 'no-store' })).json();
      for (const r of list.revconfigs) {
        if (r.name === world) { continue; }
        const st = r.session && r.session.state !== 'stopped' ? r.session.state : '';
        menu.append(item(r.name, `${r.kind}${st ? `, ${st}` : ''}`, () => window.torirsOpenRevconfig(r.name)));
      }
    } catch (e) { menu.append(el('div', { class: 'item' }, 'the service did not answer')); }
    menu.append(el('div', { class: 'rule' }));
    menu.append(item('Script panel at the right', prefs.dock !== 'bottom' ? '✓' : '', () => dock('right')));
    menu.append(item('Script panel at the bottom', prefs.dock === 'bottom' ? '✓' : '', () => dock('bottom')));
    menu.append(item('Pop out the Script panel', 'own tab', () => window.torirsScriptPane && window.torirsScriptPane.popOut()));
    menu.append(el('div', { class: 'rule' }));
    menu.append(item('All revconfigs...', 'the front page', () => { window.location.href = '/'; }));
    menu.append(item(`Close session ${world}`, 'stops its servers', async () => {
      await fetch(`${api}/close`, { method: 'POST' });
      window.location.href = '/';
    }));
    const r = btnSession.getBoundingClientRect();
    menu.style.left = `${Math.max(4, Math.min(window.innerWidth - 260, r.left))}px`;
    menu.hidden = false;
  };
  document.addEventListener('click', (ev) => { if (!menu.contains(ev.target)) { closeMenu(); } });

  /* ---- the boot: what the page is doing until the first square shows --------- */
  const boot = bootPanel(world);

  /* ---- state: the service's session, the editor server's Submit facts ------------ */
  let session = null;
  let progress = null;
  let lastSubmit = null;
  let debugState = 'detached';
  const paint = () => {
    let text = 'starting...';
    let cls = 'wait';
    if (progress && progress.percent < 100) {
      text = `building ${progress.percent}%${progress.detail ? ` · ${progress.detail}` : ''}`;
    } else if (lastSubmit && lastSubmit.state < 4) {
      text = `${lastSubmit.scope === SUBMIT_SCOPE.SCRIPTS ? 'submitting scripts' : 'submitting'}...`;
    } else if (session) {
      const server = session.server || session.state;
      if (session.state === 'failed') { text = `failed: ${session.reason || 'see the log'}`; cls = 'bad'; }
      else if (lastSubmit && lastSubmit.state === 4 && lastSubmit.outcome === 2) { text = 'restart needed'; cls = 'bad'; }
      else if (server === 'running') {
        text = `running${session.pair_generation ? ` · pair ${session.pair_generation}` : ''}`;
        cls = 'ok';
        if (lastSubmit && lastSubmit.state === 4) {
          text += ` · last Submit: ${SUBMIT_OUTCOME[lastSubmit.outcome] || lastSubmit.outcome}`;
          if (lastSubmit.outcome === 3) { cls = 'bad'; }
        }
      } else if (server === 'building' || server === 'booting') { text = `${server}...`; }
      else { text = server || 'stopped'; }
    }
    state.textContent = text;
    state.className = `state ${cls}`;
    state.title = (lastSubmit && lastSubmit.message) || (session && session.progress) || '';
    btnDebug.textContent = `Debugger: ${debugState}`;
    btnDebug.classList.toggle('dbg-on', debugState !== 'detached' && debugState !== 'not attached');
    document.title = `${world} – ToriRS Map Editor`;
  };
  const poll = async () => {
    try {
      session = await (await fetch(api, { cache: 'no-store' })).json();
      boot.session(session);
    } catch (e) {
      boot.unreachable();
    }
    paint();
  };
  poll();
  setInterval(poll, 2000);

  let link = null;
  const connect = (daemon) => {
    link = new MapedLink({
      base: new URL(daemon.base, window.location.href).href, port: daemon.port,
      onFrame: (type, payload) => {
        if (type === FACT.SUBMIT) {
          lastSubmit = decodeFactSubmit(payload);
          if (lastSubmit.state >= 4) { progress = null; poll(); }
          paint();
        } else if (type === 180) {
          /* FACT_RUN_PROGRESS: step, index, count, percent, ... detail. */
          const r = new Reader(payload);
          const p = { step: r.u32(), index: r.u32(), count: r.u32(), percent: r.u32() };
          r.u32(); r.u32(); r.u32();
          p.detail = r.string();
          progress = r.bad ? null : p;
          paint();
        }
      },
      onClose: () => { link = null; }
    });
    link.open().catch(() => { link = null; });
  };
  if (window.torirsEditorDaemon) { connect(window.torirsEditorDaemon); }
  else { window.addEventListener('torirs-editor-daemon', (ev) => connect(ev.detail), { once: true }); }

  let nonce = (Date.now() & 0xffff) << 8;
  const submit = (scope) => {
    if (!link) { state.textContent = 'not connected to the editor server'; state.className = 'state bad'; return; }
    lastSubmit = { state: 1, scope };
    link.send(REQ.SUBMIT, encodeSubmit(scope, ++nonce));
    paint();
  };
  btnSubmit.onclick = () => submit(SUBMIT_SCOPE.EVERYTHING);
  btnScripts.onclick = () => submit(SUBMIT_SCOPE.SCRIPTS);
  btnPlay.onclick = async () => {
    /* Opened in the click (a popup blocker allows that), sent where the
     * service says once it answered. */
    const tab = window.open('about:blank', '_blank');
    try {
      const body = await (await fetch(`${api}/play`, { cache: 'no-store' })).json();
      if (tab) { tab.location.href = body.play_url; } else { window.open(body.play_url, '_blank'); }
    } catch (e) { if (tab) { tab.close(); } }
  };
  btnDebug.onclick = () => {
    const pane = window.torirsScriptPane;
    if (!pane) { return; }
    pane.show(true);
    pane.post({ op: 'debug-pane' });
  };
  window.addEventListener('torirs-script-message', (ev) => {
    if (ev.detail.op === 'debug') { debugState = ev.detail.state || 'detached'; paint(); }
  });
  window.torirsEditorShell = { submit: (scripts) => submit(scripts ? SUBMIT_SCOPE.SCRIPTS : SUBMIT_SCOPE.EVERYTHING),
    state: () => ({ text: state.textContent, session, lastSubmit, progress, debugState, boot: boot.state() }) };
}

/*
 * The boot panel: over the canvas from the first paint until the first square
 * is drawn, in the editor's own colours, saying in plain words what the page
 * is doing -- downloading, starting, connecting, loading the map -- with a bar
 * that moves through those steps. The steps are the client's boot marks
 * (performance.mark "torirs:*": index.html's module fetch and compile,
 * boot_telemetry.c's marks from main() on) and the session's own state (a
 * session still building its pair says so). It goes once the first frame
 * after the map's first scene is on screen.
 *
 * A boot that cannot go on says why and what to do, here, instead of a blank
 * canvas: the service not answering, the session failed, the module or the
 * editor server refused (torirs_host.js dispatches torirs-boot-failed), and
 * no WebGL (the editor still runs, on the software renderer, slower).
 */

function bootPanel(world) {
  /* (Here, not at module level: start() runs before the module's later consts exist.) */
  const BOOT_STEPS = [
    /* mark, fraction of the bar when it is reached, the words once it is */
    ['torirs:wasm_fetch', 0.05, 'Downloading the editor'],
    ['torirs:wasm_compiled', 0.30, 'Starting the editor'],
    ['torirs:app_init', 0.40, 'Starting the editor'],
    ['torirs:frame_loop', 0.50, 'Connecting to the editor server'],
    ['torirs:resident:start', 0.55, 'Loading the client’s tables'],
    ['torirs:cfgstore:gather', 0.70, 'Loading the configs'],
    ['torirs:world_load', 0.85, 'Loading the map'],
  ];
  const phase = el('div', { class: 'phase', id: 'shell-boot-phase' }, 'Downloading the editor');
  const fill = el('div', { class: 'fill' });
  const detail = el('div', { class: 'detail', id: 'shell-boot-detail' }, '');
  const panel = el('div', { id: 'shell-boot', role: 'status', 'aria-live': 'polite' },
    el('div', { class: 'card' },
      el('div', { class: 'head' }, el('span', { class: 'title' }, 'Opening '), el('span', { class: 'rev' }, world)),
      phase, el('div', { class: 'bar' }, fill), detail));
  document.body.append(panel);
  const st = { step: -1, done: false, failed: null, building: null, t0: performance.now() };
  const show = () => {
    if (st.failed) { return; }
    const s = BOOT_STEPS[Math.max(0, st.step)];
    let words = st.step < 0 ? 'Downloading the editor' : s[2];
    let frac = st.step < 0 ? 0.02 : s[1];
    if (st.building && st.step < 3) {
      words = st.building;
    }
    phase.textContent = `${words}…`;
    fill.style.width = `${Math.round(frac * 100)}%`;
  };
  const reach = (name) => {
    const i = BOOT_STEPS.findIndex(([n]) => n === name);
    if (i > st.step) { st.step = i; show(); }
    if (name === 'torirs:world_loaded' && !st.done) {
      /* The scene is built; the next frame draws it. */
      fill.style.width = '100%';
      requestAnimationFrame(() => requestAnimationFrame(finish));
    }
  };
  const finish = () => {
    if (st.done || st.failed) { return; }
    st.done = true;
    st.ms = Math.round(performance.now());
    panel.classList.add('gone');
    setTimeout(() => { panel.hidden = true; }, 250);
  };
  const fail = (title, what, todo, kind) => {
    if (st.done) { return; }
    st.failed = { title, what, kind: kind || 'stop' };
    panel.classList.add('failed');
    phase.textContent = title;
    detail.textContent = '';
    detail.append(el('div', { class: 'what' }, what || ''), el('div', { class: 'todo' }, todo || ''));
  };
  try {
    for (const m of performance.getEntriesByType('mark')) { reach(m.name); }
    new PerformanceObserver((list) => { for (const e of list.getEntries()) { reach(e.name); } })
      .observe({ entryTypes: ['mark'] });
  } catch (e) { /* no observer: the panel goes with the first square below */ }
  /* A boot that loads no map (an editor without a square) still ends. */
  const watch = setInterval(() => {
    if (st.done || st.failed) { clearInterval(watch); return; }
    const marks = performance.getEntriesByType('mark').map((m) => m.name);
    if (marks.includes('torirs:ready:game') && performance.now() - st.t0 > 1500 && !marks.includes('torirs:world_load')) {
      finish();
    }
  }, 500);
  /* No WebGL2: not a stop (the client falls back), but it is why the editor is slow. */
  try {
    if (!document.createElement('canvas').getContext('webgl2')) {
      detail.textContent = 'This browser gives no WebGL2: the editor draws with the software renderer, which is '
        + 'slower. Turn on hardware acceleration in the browser’s settings and reload.';
    }
  } catch (e) { /* the check itself is optional */ }
  const failed = (ev) => {
    const d = ev.detail || {};
    if (d.kind === 'module') {
      fail('The editor could not start in this browser', d.detail,
        'Reload the page. If it fails again, the web build may be incomplete: run make -C src web on the host.');
    } else if (d.kind === 'daemon') {
      fail('The editor server does not answer', d.detail,
        'Open the session again from the front page (All revconfigs), or restart the session service.');
    } else {
      fail('The editor stopped while starting', d.detail, 'Reload the page; the Developer button shows the client log.');
    }
  };
  window.addEventListener('torirs-boot-failed', failed);
  if (window.torirsBootFailure) { failed({ detail: window.torirsBootFailure }); }
  return {
    state: () => ({ step: st.step, done: st.done, ms: st.ms || null, failed: st.failed, phase: phase.textContent }),
    unreachable: () => {
      if (!st.done) {
        fail('The session service does not answer', 'The page cannot reach the service that runs this world’s servers.',
          'Check that tools/websession/websession.py is still running on the host, then reload.', 'unreachable');
      }
    },
    session: (s) => {
      if (st.done || !s) { return; }
      /* The service answers again: the boot goes on where it was. */
      if (st.failed && st.failed.kind === 'unreachable') {
        st.failed = null;
        panel.classList.remove('failed');
        detail.textContent = '';
      }
      if (s.state === 'failed') {
        fail(`The ${world} session failed to start`, s.reason || 'its editor server stopped',
          'Session ▾ > All revconfigs, then Open it again; its log is under build/sessions/ on the host.');
        return;
      }
      const server = s.server || s.state;
      st.building = server === 'building' ? `Building ${world}’s world${s.progress ? ` (${s.progress})` : ''}`
        : server === 'booting' ? `Starting ${world}’s game server` : null;
      show();
    },
  };
}
