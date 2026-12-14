/*
 * The web map editor end to end through the session service
 * (tools/websession/websession.py, docs/MAPED_WEB.md), in headless Chromium:
 *
 *   1. the service's front page, entered with ?token= (cookie), lists the
 *      revconfigs; Open starts the revconfig's session on the host and its
 *      state reaches "running" with a game server;
 *   2. the editor page from the service's own origin boots the wasm editor,
 *      which takes its world from the editor server through the service;
 *   3. an edit in the World view (the Height tool, as a user does) and Save:
 *      the square lands in the content tree (the service's Changes list);
 *   4. Submit (Ctrl+Enter): the session's pair generation moves on;
 *   5. a play tab on the same origin logs into the session's game server;
 *   6. the Script panel opens an rs2 file of the world, an edit is saved to
 *      the server, and a reopen in a fresh page reads the saved text;
 *   7. (browse) through the command palette, as a person types into it: a
 *      second square opens, a catalog find lists records, a record opens.
 *
 * Throughout, the editor never waits for its server inside C (a page cannot
 * receive while C runs): the editor page logs no "web-sync-wait" line and
 * makes no synchronous read (Module.torirsMapedSyncReads stays 0). Run it
 * with the service's --test-latency-ms (WEBSESSION_E2E_LATENCY in the make
 * target) for a network's delay.
 *
 * Environment: WEBSESSION_URL (default http://localhost:48000/),
 * WEBSESSION_TOKEN, WEBSESSION_WORLD (torirs), WEBSESSION_SCRIPT (a world rs2
 * file, content-relative), PLAYWRIGHT_DIR (a folder whose node_modules holds
 * playwright), WEBSESSION_ANGLE (swiftshader default). Screenshots and the
 * console go to argv[2]. Prints SKIPPED and exits 0 without Playwright.
 */
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';

const OUT = path.resolve(process.argv[2] || 'websession_e2e');
fs.mkdirSync(OUT, { recursive: true });
const BASE = (process.env.WEBSESSION_URL || 'http://localhost:48000/').replace(/\/?$/, '/');
const TOKEN = process.env.WEBSESSION_TOKEN || '';
const WORLD = process.env.WEBSESSION_WORLD || 'torirs';
const SCRIPT = process.env.WEBSESSION_SCRIPT || '';
const PARTS = (process.env.WEBSESSION_PARTS || 'open,editor,edit,browse,submit,play,script').split(',');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

let chromium;
try {
  const req = createRequire(path.join(path.resolve(process.env.PLAYWRIGHT_DIR || process.cwd()), 'noop.js'));
  ({ chromium } = req('playwright'));
} catch (err) {
  console.log(`websession_e2e: SKIPPED: no playwright (${String(err.message).split('\n')[0]}); set PLAYWRIGHT_DIR`);
  process.exit(0);
}
const angle = process.env.WEBSESSION_ANGLE || 'swiftshader';
const args = [`--use-angle=${angle}`, '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'];
let browser;
try {
  browser = await chromium.launch({ headless: true, args });
} catch (err) {
  console.log(`websession_e2e: SKIPPED: playwright has no browser (${String(err.message).split('\n')[0]})`);
  process.exit(0);
}

let checks = 0;
let failures = 0;
const check = (ok, what, detail) => {
  checks++;
  if (!ok) { failures++; }
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}${detail ? `: ${detail}` : ''}`);
  return ok;
};
const ctx = await browser.newContext({ viewport: { width: 1600, height: 900 } });
const logs = { sessions: [], editor: [], play: [], script: [] };
const watch = (page, name) => {
  page.on('console', (m) => logs[name].push(`[${m.type()}] ${m.text()}`));
  page.on('pageerror', (e) => logs[name].push(`[pageerror] ${e.message}`));
};
const saveLogs = () => { for (const [k, v] of Object.entries(logs)) { fs.writeFileSync(path.join(OUT, `${k}_console.txt`), v.join('\n')); } };
const has = (name, re) => logs[name].some((l) => re.test(l));
const api = async (page, p, method) => page.evaluate(async ([p, method]) => {
  const r = await fetch(p, { method: method || 'GET', cache: 'no-store' });
  return { status: r.status, body: await r.json().catch(() => null) };
}, [p, method]);
const waitState = async (page, want, seconds) => {
  let s = null;
  for (let i = 0; i < seconds; i++) {
    s = (await api(page, `/api/sessions/${WORLD}`)).body;
    if (s && want(s)) { return s; }
    await sleep(1000);
  }
  return s;
};

/* The editor's own state and its command palette, through the hooks the
 * wasm exports for this test (app/app_editor_view.c). */
const edCall = async (page, fn, args) => page.evaluate(([fn, args]) => {
  const M = window.Module;
  if (!M || typeof M['_' + fn] !== 'function') { return null; }
  const types = args.map((a) => (typeof a === 'string' ? 'string' : 'number'));
  const ptr = M.ccall(fn, 'number', types, args);
  try { return JSON.parse(M.UTF8ToString(ptr)); } finally { M._free(ptr); }
}, [fn, args]);
const edState = (page) => edCall(page, 'torirs_editor_state', []);
/* Until nothing the window asked its server for is unanswered. */
const edSettled = async (page, seconds) => {
  let st = null;
  for (let i = 0; i < seconds * 4; i++) {
    st = await edState(page);
    if (st && st.editor && !st.busy) { return st; }
    await sleep(250);
  }
  return st;
};
const syncReads = (page) => page.evaluate(() => (window.Module && window.Module.torirsMapedSyncReads) || 0);
/* The palette's item kinds (enum Editor_CmdPalItemKind). */
const PAL = { action: 0, panel: 1, square: 2, record: 3 };
const palette = async (page, query, kind, seconds) => {
  let r = await edCall(page, 'torirs_editor_palette', [query, -1]);
  for (let i = 0; i < seconds * 4; i++) {
    if (r && r.rows && r.rows.some((row) => row.kind === kind)) { break; }
    await sleep(250);
    r = await edCall(page, 'torirs_editor_palette', ['', -1]);
  }
  const rows = (r && r.rows) || [];
  const ran = rows.some((row) => row.kind === kind) ? await edCall(page, 'torirs_editor_palette', ['', kind]) : null;
  return { rows, ran: !!(ran && ran.ran) };
};

try {
  /* 1. The front page and the session. */
  const front = await ctx.newPage();
  watch(front, 'sessions');
  const unauth = await front.goto(BASE);
  check(unauth.status() === 401, 'without the token the service answers 401', `${unauth.status()}`);
  await front.goto(`${BASE}?token=${encodeURIComponent(TOKEN)}`);
  await front.waitForSelector(`tr[data-world="${WORLD}"]`, { timeout: 15000 });
  const rows = await front.$$eval('tr[data-world]', (trs) => trs.map((t) => t.dataset.world));
  check(rows.includes(WORLD), `the front page lists the revconfigs (${rows.join(', ')})`);
  await front.screenshot({ path: path.join(OUT, 'ws_01_sessions.png') });
  let opened = null;
  if (PARTS.includes('open')) {
    opened = await front.evaluate(async (w) => {
      const r = await fetch(`/api/sessions/${w}/open`, { method: 'POST' });
      return r.json();
    }, WORLD);
    check(!!opened && !!opened.editor_url, `Open ${WORLD}: the editor server listens`, opened && `${opened.state} ${opened.reason || ''}`);
    const running = await waitState(front, (s) => s.server === 'running', 900);
    check(running && running.server === 'running', 'the session\'s game server runs (first pair built, booted)',
      running && `${running.state}/${running.server} pair ${running.pair_generation}`);
    await front.evaluate(() => window.torirsSessions.refresh());
    await sleep(500);
    await front.screenshot({ path: path.join(OUT, 'ws_02_sessions_running.png') });
  }
  const state0 = (await api(front, `/api/sessions/${WORLD}`)).body;
  if (!opened) { opened = (await api(front, `/api/sessions/${WORLD}/open`, 'POST')).body; }

  /* 2. The editor page from the service's origin. */
  const editor = await ctx.newPage();
  watch(editor, 'editor');
  if (PARTS.includes('editor')) {
    await editor.goto(new URL(opened.editor_url, BASE).href);
    await editor.waitForFunction(() => !!window.torirsEditorDaemon, null, { timeout: 120000 }).catch(() => {});
    for (let i = 0; i < 90 && !has('editor', /the server says serving world/); i++) { await sleep(1000); }
    await sleep(Number(process.env.WEBSESSION_SETTLE_MS || 15000));
    saveLogs();
    check(has('editor', new RegExp(`the server says serving world ${WORLD} \\(OWN, writable\\)`)),
      `the wasm editor takes world ${WORLD} from the editor server, through the service`);
    check(!has('editor', /memory access out of bounds|RuntimeError|Aborted\(/), 'no crash in the editor page');
    await editor.screenshot({ path: path.join(OUT, 'ws_03_editor.png') });

    /* 2b. A second load of the editor (the browser holds the first's caches):
     *     its first square within the boot budget, the boot panel gone, and
     *     no cache group fetched again -- the reference tables, the resident
     *     tables and the config store come from what the first load kept
     *     (app_boot.c, task_dat2_resident_load.c), the module from the HTTP
     *     cache. The budget is twice the warm boot measured on this test's
     *     own renderer (WEBSESSION_BOOT_BUDGET_MS overrides). */
    const again = await ctx.newPage();
    const againLog = [];
    again.on('console', (m) => againLog.push(m.text()));
    await again.goto(new URL(opened.editor_url, BASE).href);
    const square = await again.waitForFunction(() => {
      const m = performance.getEntriesByType('mark').find((e) => e.name === 'torirs:world_loaded');
      return m ? m.startTime : null;
    }, null, { timeout: 60000, polling: 100 }).then((h) => h.jsonValue()).catch(() => null);
    await sleep(1500);
    const budget = Number(process.env.WEBSESSION_BOOT_BUDGET_MS || 2000);
    check(square !== null && square < budget, `a second load shows its first square within ${budget} ms`,
      square === null ? 'no torirs:world_loaded mark in 60 s' : `${Math.round(square)} ms from navigation`);
    const tel = await again.evaluate(() => (window.__torirs_telemetry ? window.__torirs_telemetry() : null)).catch(() => null);
    const sent = tel && tel.js5 ? tel.js5.sent : -1;
    const written = tel && tel.idb ? tel.idb.written : -1;
    check(sent >= 0 && sent <= 1 && written === 0, 'a second load fetches no unchanged cache group (the master index at most)',
      `js5 groups sent ${sent}, database writes ${written}`);
    check(againLog.some((l) => /resident: table 12 held.*kept from an earlier boot/.test(l)) &&
      againLog.some((l) => /cfgstore: \d+ bytes kept from an earlier boot/.test(l)),
      'a second load takes the resident tables and the config store the first one kept');
    const panel = await again.evaluate(() => window.torirsEditorShell && window.torirsEditorShell.state().boot).catch(() => null);
    check(!!panel && panel.done && !panel.failed, 'the boot panel showed the boot and went at the first square', JSON.stringify(panel));
    check(!againLog.some((l) => /boot files MISSING/.test(l)), 'no boot file is missing');
    fs.writeFileSync(path.join(OUT, 'editor_again_console.txt'), againLog.join('\n'));
    await again.close();
  }

  /* 3. A play tab on the same origin, as the session's own account: in the
   *    world at once (no "Set display name"), before the edit. */
  let play = null;
  if (PARTS.includes('play')) {
    play = await ctx.newPage();
    watch(play, 'play');
    /* TORIRS_CACHE_INVALIDATE_DEBUG: the client says each invalidate it takes
     * (app_gameproto_exec.c), which is what this test watches for. */
    /* As the bar's Play asks: once the game server runs, so the account is
     * the session's. */
    const playUrl = (await api(front, `/api/sessions/${WORLD}/play`)).body.play_url;
    await play.goto(`${new URL(playUrl, BASE).href}&env=TORIRS_CACHE_INVALIDATE_DEBUG%3D1`);
    const user = /--user,([^,&]+)/.exec(decodeURIComponent(playUrl))[1];
    const serverLog = () => front.evaluate(async (w) => (await fetch(`/api/sessions/${w}/log?name=server`)).text(), WORLD);
    let logged = '';
    for (let i = 0; i < 120 && !logged; i++) {
      await sleep(1000);
      logged = (await serverLog()).split('\n').find((l) => l.includes(`${user} logged in`)) || '';
    }
    await sleep(8000);
    saveLogs();
    check(!!logged, 'the play tab logs into the session\'s game server (its log)', logged);
    check(/^maped\d+[b-z]?$/.test(user), 'it plays as a session account (maped<game port>, then b, c... for more tabs), whose save is the fixture\'s', user);
    check(!has('play', /memory access out of bounds|RuntimeError|Aborted\(/), 'no crash in the play tab');
    await play.screenshot({ path: path.join(OUT, 'ws_06_play.png') });
  }

  /* 3. An edit in the World view, then Save. */
  if (PARTS.includes('edit')) {
    /* What Save wrote is read back two ways: the saved file's own bytes in
     * the content tree (the file route: its SHA-1 before and after), which
     * needs nothing of the tree, and the Changes route, which needs the tree
     * to be a git checkout -- a copy that is not one has nothing to compare,
     * and the check says so instead of failing for no reason. */
    const squareFile = `maps/${WORLD}/m50_50.jm2`;
    const fileState = async () => (await api(front, `/api/sessions/${WORLD}/file?path=${encodeURIComponent(squareFile)}`)).body;
    const before = await fileState();
    const tree = (await api(front, '/api/revconfigs')).body;
    const canvas = await editor.$('canvas');
    const box = await canvas.boundingBox();
    const at = { x: box.x + box.width * 0.25, y: box.y + box.height * 0.45 };
    await editor.mouse.click(at.x, at.y);
    await editor.keyboard.press('3');
    await sleep(500);
    for (let i = 0; i < 10; i++) { await editor.mouse.click(at.x, at.y); await sleep(250); }
    await sleep(800);
    await editor.keyboard.press('Control+s');
    let after = before;
    for (let i = 0; i < 20 && !(after && after.exists && (!before.exists || after.sha1 !== before.sha1)); i++) {
      await sleep(1000);
      after = await fileState();
    }
    const wrote = !!after && after.exists && (!before.exists || after.sha1 !== before.sha1);
    const output = logs.editor.filter((l) => /Height|saved|Saving|nothing to save/.test(l)).slice(-3).join(' | ');
    check(wrote, `Save wrote the edited square into the content tree (${squareFile})`,
      wrote ? `${before.exists ? before.sha1.slice(0, 10) : 'new'} -> ${after.sha1.slice(0, 10)}, ${after.size} bytes`
        : `the file did not change (${before.exists ? 'it was there before' : 'not there'}); the edit may have changed nothing: ${output}`);
    if (tree && tree.content_git) {
      const changes = (await api(front, `/api/sessions/${WORLD}/changes`)).body;
      const squares = changes ? changes.changes.filter((c) => c.path.startsWith(`maps/${WORLD}/`)) : [];
      check(squares.length > 0, 'the Changes route lists the saved square (git status of the content tree)',
        squares.map((c) => `${c.state} ${c.path}`).join(', '));
    } else {
      console.log(`note: the content tree ${tree && tree.content_root} is not a git checkout: the Changes route is not checked`);
    }
    await editor.screenshot({ path: path.join(OUT, 'ws_04_after_save.png') });
  }

  /* 7. Browse: a second square, a catalog find, a record -- each through the
   *    command palette, as typed; the window settles (nothing unanswered). */
  if (PARTS.includes('browse')) {
    const st0 = await edSettled(editor, 60);
    const sq = await palette(editor, 'm51_50', PAL.square, 30);
    check(sq.ran, 'the palette offers square m51_50 and opens it', sq.rows.slice(0, 4).map((r) => r.label).join(' | '));
    const st1 = await edSettled(editor, 120);
    check(st1 && !st1.busy && st1.squares >= 1, 'the second square opened (its document in, nothing unanswered)',
      `${st0 && st0.squares} -> ${st1 && st1.squares} squares${st1 && st1.busy ? `, still: ${st1.busy}` : ''}`);
    const found = await palette(editor, 'crate', PAL.record, 60);
    check(found.rows.some((r) => r.kind === PAL.record), 'a catalog find (crate) lists records',
      `${found.rows.filter((r) => r.kind === PAL.record).length} record row(s), e.g. ${(found.rows.find((r) => r.kind === PAL.record) || {}).label}`);
    check(found.ran, 'a record row opens');
    const st2 = await edSettled(editor, 60);
    check(st2 && !st2.busy, 'the record opened (nothing unanswered)', st2 && st2.busy);
    await editor.screenshot({ path: path.join(OUT, 'ws_04b_browse.png') });
  }

  /* 4. Submit. */
  if (PARTS.includes('submit')) {
    const before = (await api(front, `/api/sessions/${WORLD}`)).body.pair_generation || 0;
    /* The page's bar (editor_shell.mjs): REQ_SUBMIT over its own link. */
    await editor.click('#shell-submit');
    const after = await waitState(front, (s) => (s.pair_generation || 0) > before && s.server === 'running', 600);
    check(after && after.pair_generation > before, 'Submit (the bar) built and loaded a new pair',
      `generation ${before} -> ${after && after.pair_generation}, server ${after && after.server}`);
    saveLogs();
    await editor.screenshot({ path: path.join(OUT, 'ws_05_after_submit.png') });
    if (play) {
      /* The play tab takes the rebuilt square live: its JS5 client refetches
       * what the server invalidated, and the scene is rebuilt. No reload. */
      let seen = false;
      for (let i = 0; i < 90 && !seen; i++) { await sleep(1000); seen = has('play', /cache invalidate: index 5,/); }
      await sleep(6000);
      saveLogs();
      check(seen, 'the play tab took the Submit live (cache invalidate, no reload)',
        logs.play.filter((l) => /cache invalidate/.test(l)).slice(0, 3).join(' | '));
      const reloadLine = (await front.evaluate(async (w) => (await fetch(`/api/sessions/${w}/log?name=server`)).text(), WORLD))
        .split('\n').filter((l) => /reload: client cache: .* send\(s\)/.test(l)).pop() || '';
      check(/[1-9]\d* send\(s\)/.test(reloadLine), 'the game server sent the invalidate to the connected play tab', reloadLine);
      const shotB = path.join(OUT, 'ws_06b_play_after_submit.png');
      await play.screenshot({ path: shotB });
      const a = fs.readFileSync(path.join(OUT, 'ws_06_play.png'));
      const b = fs.readFileSync(shotB);
      check(!a.equals(b), 'the play tab\'s picture changed after the Submit', `${a.length} -> ${b.length} bytes`);
    }
  }

  /* 6. The Script panel: open, edit, save on the server, reopen. */
  if (PARTS.includes('script') && SCRIPT) {
    const stamp = `// websession e2e ${Date.now()}`;
    const panelFrame = async (page) => {
      await page.evaluate(([p]) => window.torirsScriptOpenAt(p, 1, 1), [SCRIPT]);
      for (let i = 0; i < 60; i++) {
        const el = await page.$('#script-frame');
        const f = el && await el.contentFrame();
        const ready = f && await f.evaluate((p) => {
          const sp = window.torirsScriptPanel;
          return !!(sp && sp.tabs().some((t) => t.path === p && t.loaded));
        }, SCRIPT).catch(() => false);
        if (ready) { return f; }
        await sleep(500);
      }
      return null;
    };
    const frame = await panelFrame(editor);
    check(!!frame, `the Script panel opened ${SCRIPT}`);
    if (frame) {
      await frame.evaluate((line) => {
        const v = window.torirsScriptPanel.view;
        v.dispatch({ changes: { from: 0, insert: `${line}\n` } });
      }, stamp);
      await sleep(1200);
      await frame.evaluate(() => window.torirsScriptPanel.save());
      let status = '';
      for (let i = 0; i < 20 && !/saved/.test(status); i++) { await sleep(500); status = await frame.$eval('#status', (e) => e.textContent); }
      check(/saved .* on the server/.test(status), 'Save in the Script panel saved it on the server', status);
      await editor.screenshot({ path: path.join(OUT, 'ws_07_script_saved.png') });
      const other = await ctx.newPage();
      watch(other, 'script');
      await other.goto(new URL(opened.editor_url, BASE).href);
      await other.waitForFunction(() => !!window.torirsEditorDaemon, null, { timeout: 120000 }).catch(() => {});
      const f2 = await panelFrame(other);
      const text = f2 ? await f2.evaluate((p) => window.torirsScriptPanel.tabs().find((t) => t.path === p).text, SCRIPT) : '';
      check(text.startsWith(stamp), 'a fresh page reopens the file with the saved edit');
      await other.screenshot({ path: path.join(OUT, 'ws_08_script_reopened.png') });
      /* Put the file back as it was, through the same panel. */
      await f2.evaluate((line) => {
        const v = window.torirsScriptPanel.view;
        const at = v.state.doc.toString().indexOf(`${line}\n`);
        if (at === 0) { v.dispatch({ changes: { from: 0, to: line.length + 1, insert: '' } }); }
      }, stamp);
      await sleep(1200);
      await f2.evaluate(() => window.torirsScriptPanel.save());
      await sleep(1500);

      /* Stage 3: Files, the conflict rule, Submit scripts. */
      const files = await f2.evaluate(() => window.torirsScriptPanel.files());
      check(!!files && files.files.includes(SCRIPT) && !files.files.some((f) => !f.startsWith('server/scripts/')),
        'Files lists the revconfig\'s compile set', files && `${files.files.length} files, folders ${files.folders.join(' ')}`);
      /* The first page's copy was saved before the second page's revert: its
       * Save must now stop and ask. */
      await frame.evaluate(() => { const v = window.torirsScriptPanel.view; v.dispatch({ changes: { from: 0, insert: ' ' } }); });
      await sleep(800);
      await frame.evaluate(() => window.torirsScriptPanel.save());
      let conflict = null;
      for (let i = 0; i < 10 && !conflict; i++) { await sleep(500); conflict = await frame.evaluate(() => window.torirsScriptPanel.conflict()); }
      check(conflict === SCRIPT, 'Save of a file changed on the server since it was opened asks Reload / Overwrite', conflict);
      await editor.screenshot({ path: path.join(OUT, 'ws_09_conflict.png') });
      await frame.evaluate(() => window.torirsScriptPanel.reload());
      await sleep(2500);
      const after = await frame.evaluate((p) => window.torirsScriptPanel.tabs().find((t) => t.path === p), SCRIPT);
      check(after && !after.text.startsWith(' ') && !after.text.startsWith(stamp), 'Reload took the file on the server');
      await f2.evaluate(() => window.torirsScriptPanel.submit(true));
      let sub = null;
      for (let i = 0; i < 300; i++) {
        await sleep(1000);
        sub = await f2.evaluate(() => window.torirsScriptPanel.lastSubmit);
        if (sub && sub.state >= 4) { break; }
      }
      check(sub && sub.state === 4 && (sub.outcome === 1 || sub.outcome === 4), 'Submit scripts from the panel: live or no change',
        sub && `state ${sub.state} outcome ${sub.outcome} ${sub.message}`);
      await other.screenshot({ path: path.join(OUT, 'ws_10_submit_scripts.png') });

      /* Stage 4: the language server and the debugger through the service. */
      let diags = null;
      for (let i = 0; i < 20 && diags === null; i++) {
        await sleep(1000);
        diags = await f2.evaluate((p) => { const sp = window.torirsScriptPanel; return sp.lsp() ? sp.diagnostics(p) : null; }, SCRIPT);
        if (diags && !diags.length) { diags = (i > 10) ? diags : null; }
      }
      /* An unbuilt server says so over the socket and answers nothing: an
       * empty diagnostics list is then no proof it runs. */
      /* The service says it in the session's state too: the page's socket
       * notice is not always in its console. */
      const lspMissing = ((await api(front, `/api/sessions/${WORLD}`)).body || {}).language_server || '';
      const notBuilt = !!lspMissing || [...logs.editor, ...logs.script].some((l) => /is not built on this host/.test(l));
      check(Array.isArray(diags) && !notBuilt, 'the language server runs for the panel (diagnostics answered)',
        notBuilt ? 'runescript-lsp is not built (make -C tools/runescript-lsp)' : diags && `${diags.length} diagnostic(s)`);
      await f2.evaluate(() => window.torirsScriptPanel.attach());
      let dstate = '';
      for (let i = 0; i < 20 && dstate !== 'attached'; i++) { await sleep(500); dstate = await f2.$eval('#dbg-state', (e) => e.textContent); }
      check(dstate === 'attached', 'the debugger attaches through the service (token added there)', dstate);
      await f2.evaluate(() => { document.getElementById('debug').hidden = false; window.torirsScriptPanel.toggleBreakpoint(3); });
      let dl = '';
      for (let i = 0; i < 30 && !/breakpoint\(s\)/.test(dl); i++) { await sleep(500); dl = await f2.$eval('#dbg-log', (e) => e.textContent); }
      const dlog = await f2.$eval('#dbg-log', (e) => e.textContent);
      check(/breakpoint\(s\)/.test(dlog), 'a gutter breakpoint is sent to the game server',
        dlog.trim().split('\n').filter((l) => /breakpoint/.test(l)).pop());
      const kept = await front.evaluate(async (w) => (await fetch(`/api/sessions/${w}/breakpoints`)).json(), WORLD);
      check(Array.isArray(kept[SCRIPT]) && kept[SCRIPT].includes(3), 'the breakpoint is kept for the session (the service)', JSON.stringify(kept[SCRIPT]));
      let repackLine = '';
      for (let i = 0; i < 120 && !repackLine; i++) {
        repackLine = (await f2.$eval('#dbg-log', (e) => e.textContent)).split('\n').find((l) => /^repack: (applied|nothingToDo|failed|handedBack|restartNeeded|cancelled)/.test(l)) || '';
        if (!repackLine) { await sleep(500); }
      }
      check(/^repack: (applied|nothingToDo)/.test(repackLine), 'Attach repacked the scripts first (scripts-only Submit, origin debugger)', repackLine);
      const items = await f2.evaluate(async () => {
        const v = window.torirsScriptPanel.view;
        const at = v.state.doc.toString().indexOf('mes(');
        if (at >= 0) { v.dispatch({ selection: { anchor: at + 2 } }); }
        /* Bounded: a language server that never answers is a failed check,
         * not a run that never ends. */
        const t0 = performance.now();
        const got = await Promise.race([window.torirsScriptPanel.completion(), new Promise((r) => setTimeout(() => r(null), 30000))]);
        return got && { items: got, ms: performance.now() - t0 };
      });
      /* The session's one language server indexed the world for the first
       * page: this second page's first completion answers at once. */
      check(items && items.items.length > 0 && items.ms < 2000, 'completion from the language server within 2 s (the session\'s server, already indexed)',
        items && `${items.items.length} item(s) in ${Math.round(items.ms)} ms, e.g. ${items.items.slice(0, 3).map((x) => x.label).join(', ')}`);
      await other.screenshot({ path: path.join(OUT, 'ws_11_debug.png') });
    }
  }
  /* 7. A swap from the page's Session menu (WEBSESSION_PARTS=...,swap;
   *    WEBSESSION_SWAP_TO, default torirs_extras): the page opens that
   *    revconfig's session and loads its editor, whose server boots; the
   *    session left is stopped once no page uses it (this service started it).
   *    Builds the second world's first pair: minutes. */
  if (PARTS.includes('swap')) {
    const to = process.env.WEBSESSION_SWAP_TO || 'torirs_extras';
    const page = await ctx.newPage();
    watch(page, 'editor');
    await page.goto(new URL(opened.editor_url, BASE).href);
    await page.waitForSelector('#shell-session', { timeout: 60000 });
    for (const p of ctx.pages()) { if (p !== page && p !== front) { await p.close(); } }
    await sleep(5000);
    await page.click('#shell-session');
    await page.waitForSelector('#shell-menu .item', { timeout: 15000 });
    const items = await page.$$('#shell-menu .item');
    let clicked = false;
    for (const it of items) {
      if ((await it.textContent()).startsWith(to)) { await it.click(); clicked = true; break; }
    }
    check(clicked, `the Session menu offers ${to}`);
    await page.waitForURL(new RegExp(`/s/${to}/`), { timeout: 120000 }).catch(() => {});
    check(page.url().includes(`/s/${to}/`), 'the page loaded the other revconfig\'s editor', page.url());
    const other = await (async () => {
      for (let i = 0; i < 900; i++) {
        const st = (await api(front, `/api/sessions/${to}`)).body;
        if (st && st.server === 'running') { return st; }
        await sleep(1000);
      }
      return null;
    })();
    check(!!other, `${to}'s game server runs after the swap`, other && `pair ${other.pair_generation}`);
    const left = (await api(front, `/api/sessions/${WORLD}`)).body;
    check(left && left.state === 'stopped', `the session left (${WORLD}) was stopped: no page used it`, left && left.state);
    await page.screenshot({ path: path.join(OUT, 'ws_12_swapped.png') });
  }
  check(state0 && state0.state !== 'failed', 'the session never read as failed', state0 && state0.reason);
  /* The editor link never waited inside C: no synchronous read was made and
   * no request was refused for wanting one. */
  if (PARTS.includes('editor')) {
    saveLogs();
    const waits = [...logs.editor, ...logs.script].filter((l) => /web-sync-wait/.test(l));
    check(waits.length === 0, 'the editor never waited for its server inside C (no web-sync-wait line)', waits.slice(0, 3).join(' | '));
    const reads = await syncReads(editor).catch(() => -1);
    check(reads === 0, 'the editor page made no synchronous read', `${reads}`);
  }
} catch (err) {
  check(false, 'the run finished without an exception', String(err && err.stack || err));
} finally {
  saveLogs();
  await browser.close();
}
console.log(`websession_e2e: ${checks} checks, ${failures} failed`);
process.exit(failures ? 1 : 0);
