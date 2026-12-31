// Host harness for the emscripten build of src/.
//
// Three things a browser has to supply that a desktop host gets for free:
//
//   1. Boot parameters. main() still parses argv and reads getenv, so the page
//      turns its query string into Module.arguments and ENV rather than
//      inventing a second configuration path.
//
//   2. The files main() opens by name. A manifest is named on the command
//      line, which here means the query string — so it cannot be decided at
//      link time. They are fetched from the IO server's /boot/ route into the
//      virtual filesystem before main() runs, which is why any manifest works
//      against any build.
//
//   3. The cache. The client has no disk: its reads go on the IO queue and
//      are answered by platform/platform_web_io.js (the executor), which reads
//      IndexedDB and, on a miss, a producer this file creates -- JS5 for a
//      dat2 world, the dat1 on-demand proxy on io_server for a dat1 one. A
//      task is not resumed until the item it queued is filled (the item's
//      own `pending` word), so no read is ever observed half-done.
//
// Load this BEFORE torirs.js: it defines the Module object the runtime reads.
//
// Query string — the page's command line:
//   ?arg=--manifest&arg=manifests/manifest_rs254lc.ini&arg=--offline   one arg per param
//   ?args=--manifest,manifests/manifest_rs254lc.ini,--offline          same, comma-joined
//   ?env=TORIRS_TASK_LOG=1&env=TORIRS_NET_DEBUG=1          environment
//   ?io=http://host:port/io       io_server; /boot, /stats and the dat1 proxy
//                                 derive from it (default: this page's directory)
//   ?ws=wss://host/path | ?ws=ws  the game socket's URL; JS5 follows it
//   ?js5_host= ?js5_port= ?js5_url=   where JS5 is, when not the page's host
//   ?editor_view=1&maped=wss://host/path&group=N[&camera=x,z,level,yaw,pitch,zoom][&panel=<module>]
//                                 a map-editor VIEW tab (docs/MAPED_DESIGN.html
//                                 #windows): the editor manifest booted with
//                                 --editor-view, joined to Client N on the
//                                 torirsmaped daemon at `maped` -- see
//                                 editorViewBoot; `manifest=` picks another
//                                 editor manifest
//
// A tab that is already logged in appends its own `--user`/`--pass` to that
// command line when the page is reloaded -- see createResumeSession.
//
// Repeated `arg=` is the form run-live.sh generates and the one to prefer:
// each value is percent-encoded on its own, so an argument may contain a comma,
// a space or an `&` — a password, a TORIRS_NET_CHEAT string. The comma-joined
// `args=` form stays because it is far easier to type by hand.

/*
 * One function wrapped around the file, because these load as plain <script>
 * tags and classic scripts share a single global lexical scope -- everything
 * below would otherwise collide with the other two page scripts by name. Only
 * `window.Module` leaves the wrapper, which is the whole interface torirs.js
 * reads. Not a build artifact: there is no build step here, and nothing in this
 * directory is minified.
 */
(function () {
  'use strict';

  const params = new URLSearchParams(window.location.search);

  const DEFAULT_ARGS = ['--manifest', 'manifests/manifest_rs254lc.ini', '--offline'];

  function readArgs() {
    const repeated = params.getAll('arg');
    if (repeated.length > 0) { return repeated; }
    if (params.has('args')) {
      return params.get('args').split(',').filter(s => s.length > 0);
    }
    return DEFAULT_ARGS;
  }

  // Accepts both `env=A=1&env=B=2` and the single `env=A=1;B=2` form. Splitting
  // on the FIRST `=` only, so a value may itself contain one.
  function readEnv() {
    const out = [];
    params.getAll('env').forEach(group => {
      group.split(';').forEach(pair => {
        const eq = pair.indexOf('=');
        if (eq > 0) { out.push([pair.substring(0, eq), pair.substring(eq + 1)]); }
      });
    });
    return out;
  }

  /*
   * The session a refresh comes back to.
   *
   * A browser tab is reloaded all the time -- F5, a dropped wifi, a phone that
   * killed the page while it was in the background -- and each one takes the
   * whole client with it: the wasm heap, the socket, and everything the player
   * typed into the login form. What came back was the title screen with two
   * empty boxes, in the middle of a fight.
   *
   * What comes back is the SAME session, not a new login. The client hands the
   * page a resume token after every successful handshake -- the cipher seed
   * the session authenticated with and the slot it was given
   * (app_session_resume_token) -- and the next boot passes it as `--resume`
   * beside the name it belongs to, so its first dial is a GAMERECONNECT
   * presenting that seed. A plain GAMELOGIN looked, to the server, like a
   * second player arriving under the same name.
   *
   * WHAT THE PLAYER SEES. Not a login form. The boot's loading bar simply
   * carries on into "Reconnecting to server..." and the world comes back
   * behind it; the form is never filled and never shown, because nobody asked
   * to log in -- they asked for the page they already had. If the server no
   * longer has the session (logged out, saved, slot reused, or older than it
   * keeps one), the bar comes down and the login form appears EMPTY.
   *
   * WHICH IS WHY NO PASSWORD IS KEPT. One is only good for a silent second
   * login attempt, and a silent login is the thing this must not do. The
   * entry is a name and a session key; when the key stops working there is
   * nothing here that could log anybody in, and the player types.
   *
   * WHAT IS KEPT, AND FOR HOW LONG. sessionStorage, not localStorage: the
   * entry is scoped to this tab and this origin, survives a reload, and is
   * gone when the tab closes. A session key that outlives the tab is a key
   * nobody asked us to keep, and localStorage would also hand one tab's
   * session to another's.
   *
   * WHEN IT IS WRITTEN. Only on a handshake the server accepted (app_title.c),
   * so a boot can never present a key that has never worked. Every handshake
   * re-keys the session, so the newest token replaces the last.
   *
   * WHEN IT IS DROPPED. On a logout (app_net.c App_Logout), because the player
   * ended that session on purpose and coming back into it is the one thing
   * they did not ask for -- and on a refused reconnect, because the key it
   * holds names a session that is gone and a second refresh would present the
   * same dead key.
   *
   * WHICH BOOT MAY HAVE IT. The manifest the entry was written under, and only
   * that one: a page opened on another profile is another world, and one
   * world's session key means nothing to another's server.
   */
  function createResumeSession(storage) {
    const KEY = 'torirs.session';
    /* app_session_resume_token's own shape: four signed seed words and the
     * local index. Checked rather than trusted because the entry can be a
     * page's own older format, another script's key, or a hand-edited string
     * -- and what the client does with a token it cannot parse is log the
     * boot as broken, having already decided not to show a login form. */
    const TOKEN = /^-?\d+(?:,-?\d+){4}$/;

    function manifestOf(argv) {
      const at = argv.indexOf('--manifest');
      return at >= 0 && at + 1 < argv.length ? argv[at + 1] : '';
    }

    return {
      /* Which profile this page booted, filled in by boot() and quoted back
       * into every entry written afterwards. */
      manifest: '',

      /*
       * The client's command line, with a resumable session appended.
       *
       * Appended rather than inserted: main.c applies the manifest's
       * `[client:args]` first and the process argv second, and within a layer
       * the last value of a flag is the one that stands -- so the tail is the
       * one position that wins over both without having to know what either
       * said.
       */
      boot(argv) {
        this.manifest = manifestOf(argv);
        /* An explicit credential on the page's command line is the operator's
         * and outranks anything this tab remembers -- including the case where
         * the two disagree, which is somebody deliberately logging in as
         * somebody else. */
        if (argv.indexOf('--user') >= 0) { return argv; }

        const held = this.read();
        if (!held || held.manifest !== this.manifest) { return argv; }
        /* Both, always. The name is not a prefill for a form -- the client
         * never shows one on this boot -- it is the identity GAMERECONNECT
         * carries in its body, beside the key that replaces the password. */
        return argv.concat(['--user', held.user, '--resume', held.resume]);
      },

      /* The client says a handshake was accepted, and hands over the key it
       * authenticated on. */
      remember(user, resume) {
        if (!storage || typeof user !== 'string' || user === '') { return false; }
        /* A session with no key is not resumable, and an entry claiming to be
         * one would put the next boot on a reconnect it cannot perform.
         * Nothing is better than that: the boot shows a login form, which is
         * what a client without this feature always did. */
        if (typeof resume !== 'string' || !TOKEN.test(resume)) { return false; }
        try {
          storage.setItem(KEY, JSON.stringify({ manifest: this.manifest, user, resume }));
          return true;
        } catch (e) {
          /* A quota or a browser that refuses storage: the session simply is
           * not resumable, which is where the client was before this existed. */
          return false;
        }
      },

      /* The client says the player logged out, or that the server would not
       * hand this session back. */
      forget() {
        if (!storage) { return; }
        try { storage.removeItem(KEY); } catch (e) { /* see remember() */ }
      },

      read() {
        if (!storage) { return null; }
        let raw;
        try { raw = storage.getItem(KEY); } catch (e) { return null; }
        if (!raw) { return null; }
        let held;
        /* Anything but an entry this file wrote -- a truncated string, an
         * older shape, another script's key -- is not a session. An entry
         * from the build that also stored a password is one of those: its
         * token is checked like any other, and the password is simply not
         * read. */
        try { held = JSON.parse(raw); } catch (e) { return null; }
        if (!held || typeof held.user !== 'string' || held.user === '' ||
            typeof held.manifest !== 'string' ||
            typeof held.resume !== 'string' || !TOKEN.test(held.resume)) {
          return null;
        }
        return held;
      }
    };
  }

  /* Reading it can throw outright: a browser configured to block site data
   * fails on the property itself, not on the get. */
  function sessionStorageOrNull() {
    try { return window.sessionStorage || null; } catch (e) { return null; }
  }

  /*
   * A password in the console log is a password on a screenshot, and a session
   * key is as good as one until the session it names ends. The argv line is
   * worth keeping -- it is the first thing to ask about a boot -- so the value
   * is replaced rather than the line dropped. `--pass` stays in the list
   * because an operator may still type one on the page's own command line.
   */
  function redactArgs(argv) {
    const out = argv.slice();
    for (let i = 0; i + 1 < out.length; i++) {
      if (out[i] === '--pass' || out[i] === '--resume') { out[i + 1] = '****'; }
    }
    return out;
  }

  /*
   * A map-editor VIEW tab (docs/MAPED_DESIGN.html #windows, editor/editor_view.h).
   *
   * ?editor_view=1&maped=<url>&group=<id>[&camera=<pose>] boots the page the
   * way the launch service boots a native viewer: the editor manifest (or
   * `manifest=`, or whatever arg=/args= say) plus
   *
   *     --editor-view --maped <url> --maped-group <id> [--camera <pose>]
   *
   * so main() opens no game connection and joins Client <id> on the
   * torirsmaped daemon as a viewer. A browser has no TCP: emscripten turns the
   * client's connect() into a WebSocket, so a ws:// or wss:// `maped` is also
   * handed to the runtime as the socket's URL (Module.websocket, below), which
   * reaches a daemon behind a reverse proxy by path. A relative `maped`
   * resolves against this page like `ws=` does. tcp://host:port is passed
   * through as written (a page on the daemon's own host, dialled at its port).
   *
   * Returns { args, socketUrl, error }: the command line, the socket URL the
   * runtime should dial (null to leave it alone), and why the request is
   * unusable (the args then boot the editor manifest without a view, which
   * main() refuses with its own message -- the page says so as well).
   */
  function resolveSocketUrl(given, location) {
    if (/^wss?:\/\//.test(given)) { return given; }
    const scheme = location.protocol === 'https:' ? 'wss://' : 'ws://';
    return scheme + location.host + new URL(given, location.href).pathname;
  }

  const EDITOR_VIEW_MANIFEST = 'manifests/manifest_osrs243_mapeditor.ini';

  function editorViewBoot(query, argv, location) {
    if (query.get('editor_view') !== '1') { return { args: argv, socketUrl: null, error: null }; }
    const explicit = query.getAll('arg').length > 0 || query.has('args');
    const out = explicit ? argv.slice()
                         : ['--manifest', query.get('manifest') || EDITOR_VIEW_MANIFEST];
    const maped = query.get('maped');
    if (!maped) {
      return { args: out, socketUrl: null,
               error: 'editor_view=1 needs maped=<the torirsmaped daemon\'s ws:// or wss:// URL>' };
    }
    let socketUrl = null;
    let mapedArg = maped;
    if (!/^tcp:\/\//.test(maped)) {
      socketUrl = resolveSocketUrl(maped, location);
      mapedArg = socketUrl;
    }
    out.push('--editor-view', '--maped', mapedArg);
    const group = query.get('group');
    if (group && /^[1-9][0-9]*$/.test(group)) { out.push('--maped-group', group); }
    const camera = query.get('camera');
    if (camera) { out.push('--camera', camera); }
    /* A popped-out editor panel: the tab shows that one panel, filling it
     * ("world": the World panel, editing with the Client's tool). */
    const panel = query.get('panel');
    if (panel && /^[a-z0-9_]{1,31}$/.test(panel)) { out.push('--editor-panel', panel); }
    return { args: out, socketUrl, error: null };
  }

  /*
   * The URL of a new view tab of this editor session: this page with the view
   * query, carrying over where this page finds its servers (io, JS5, env) and
   * which manifest it booted, so the tab boots the same world.
   */
  function editorViewUrl(pageHref, query, manifest, maped, group, camera, panel) {
    const url = new URL(pageHref);
    const next = new URLSearchParams();
    ['io', 'js5_host', 'js5_port', 'js5_url', 'js5_revision', 'js5_delay', 'env'].forEach(key => {
      query.getAll(key).forEach(value => next.append(key, value));
    });
    next.set('editor_view', '1');
    next.set('maped', maped);
    if (group) { next.set('group', String(group)); }
    if (camera) { next.set('camera', camera); }
    if (panel) { next.set('panel', panel); }
    if (manifest) { next.set('manifest', manifest); }
    url.search = next.toString();
    url.hash = '';
    return url.toString();
  }

  const resumeSession = createResumeSession(sessionStorageOrNull());
  /* The page's own command line, plus whatever session this tab is still in.
   * `--resume` is what makes it a reconnect rather than a login, and the
   * client's title screen keeps its loading bar up for it. An editor view tab
   * replaces it with the viewer's (editorViewBoot). */
  const editorView = editorViewBoot(params, resumeSession.boot(readArgs()), window.location);
  const args = editorView.args;
  /* C -> page, from app/app_session_resume.c. Both are one-liners here because
   * the rules about what may be kept are the comment above createResumeSession,
   * and the rules about WHEN belong to the client. */
  window.torirsSessionRemember = (user, resume) => resumeSession.remember(user, resume);
  window.torirsSessionForget = () => resumeSession.forget();
  // "Sign out" on the title's accounts screen (app_session_site_sign_out):
  // leave the site login through the gate, which clears its cookie and lands
  // on its sign-in page. A moment's grace first: the same click emptied the
  // device's saved accounts, and that write is still on its way to IndexedDB.
  window.torirsSiteSignOut = () => {
    resumeSession.forget();
    setTimeout(() => { window.location.href = '/logout'; }, 400);
  };
  /*
   * The directory this page was served from, with its trailing slash: `/` at
   * the root, `/torirs/` behind a reverse proxy that mounts io_server under a
   * prefix. Every default endpoint below hangs off it, so the same page works
   * at either without a query string saying where it is.
   */
  const pageDir = window.location.pathname.replace(/\/[^/]*$/, '/');
  const ioUrl = params.get('io') || (pageDir + 'io');
  const bootUrl = ioUrl.replace(/\/io$/, '/boot');
  const statsUrl = ioUrl.replace(/\/io$/, '/stats');
  /*
   * The ETags of the boot's script files, asked once at the start (the
   * session service's /boot-etags; a server without the route answers 404
   * and nothing changes): the plugin loader reads plugins.ini and then each
   * plugin's file one after another, and each first read in a session used
   * to revalidate on its own -- eleven round trips before the map loads. A
   * stored copy whose ETag is listed is used without asking again
   * (torirs_hostio.js readFile). Started here, in parallel with the boot
   * files, so it has answered long before the client reads a plugin.
   */
  /* index.html's one boot request (/boot-start) carries this listing, the
   * boot's reads, the boot files and the editor server's answer; a page
   * without it asks each on its own. */
  const bootStart = window.torirsBootStart || null;
  window.torirsBootEtags = bootStart
    ? bootStart.then(j => (j ? j.etags : null))
    : fetch(`${bootUrl}-etags?root=script/plugins`, { cache: 'no-store' })
      .then(r => (r.ok ? r.json() : null))
      .catch(() => null);
  /*
   * The reads an earlier boot of this manifest had to ask the network for
   * (torirs_hostio.js "THE BOOT'S READS"), as the session service keeps
   * them: asked here, at once, and handed to the cache producer to fetch
   * together while the module starts (heapReady). After this boot's first
   * scene, its own list goes back (bootReadsReport). Keyed by the manifest:
   * the editor and a play tab read different things. A server without the
   * route answers 404 and nothing changes.
   */
  const bootReadsKey = (() => {
    const a = readArgs();
    const at = a.indexOf('--manifest');
    return at >= 0 && at + 1 < a.length ? a[at + 1] : '';
  })();
  const bootReadsUrl = `${bootUrl}-reads?key=${encodeURIComponent(bootReadsKey)}`;
  const bootReadsList = bootStart ? bootStart.then(j => (j ? j.reads : null))
    : bootReadsKey
      ? fetch(bootReadsUrl, { cache: 'no-store' }).then(r => (r.ok ? r.json() : null)).catch(() => null)
      : Promise.resolve(null);
  /* io_server's origin, which is also where the dat1 proxy answers. Derived
   * from the one endpoint the page was given rather than configured again, so
   * all four routes are the same server by construction. */
  const cacheBase = ioUrl.replace(/\/io$/, '');

  // Where the IndexedDB build reaches JS5. Defaults to this page's host, which
  // is right when the client and the cache server are served from one machine
  // (the usual local setup) and overridable when they are not.
  const js5Host = params.get('js5_host') || window.location.hostname || 'localhost';
  const js5Port = parseInt(params.get('js5_port') || '43594', 10);
  /*
   * There is no dat1 endpoint to configure here, and that is the point.
   *
   * A page cannot reach a LostCity cache: the on-demand protocol is raw TCP on
   * the game port, and the jag archives are HTTP with no CORS. io_server holds
   * that client on the page's behalf and answers over its own origin, so where
   * the SERVER is stays where it belongs -- the manifest's `[net:boot]`, read
   * by io_server, which is also the process that has to reach it.
   */

  /*
   * Which cache this manifest names, and which generation it is.
   *
   * Read here rather than asked of C, because there is no longer any C to ask:
   * both producers are JavaScript and the metadata barrier they needed is
   * gone. The cache key separates one generation's groups from another's in
   * the database; the revision is what the JS5 handshake announces (a mismatch
   * is answered with status 6, so guessing it is not an option).
   *
   * Nothing about the SERVER is read here. Where a dat1 cache comes from is
   * io_server's business, off the same manifest -- see onDemandProducer.
   *
   * The manifest is fetched by boot.load below in any case, so this is a second
   * read of bytes the page already has rather than a second request.
   */
  let cacheKey = '';
  let cacheRevision = 0;
  /* `[cache:boot] dir_for_revision`: where another revision's cache lives, as a
   * pattern with `{revision}` in it. A replay of an older recording swaps to it
   * (main.c does the same from the same key). */
  let cacheDirForRevision = '';
  /* The manifest's directory, which its paths -- dir among them -- are
   * relative to (main.c joins them the same way). */
  let manifestDir = '';
  /* The manifest states an `[editor:boot]` (a map-editor boot), and the
   * daemon port it names (TORIRSMAPED_DEFAULT_PORT when it names none). */
  let editorManifest = false;
  let editorPort = 43610;
  /* The world the manifest's client revconfig names (revconfig/<world>/...):
   * the Script panel opens files outside its folders read-only. */
  let editorWorld = '';

  function readBootIdentity(bytes) {
    const text = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
    let section = '';
    text.split('\n').forEach(raw => {
      const line = raw.replace(/\r$/, '').replace(/^[ \t]+/, '');
      if (line.charAt(0) === ';' || line.charAt(0) === '#') { return; }
      if (line.charAt(0) === '[') {
        const close = line.indexOf(']');
        if (close > 0) { section = line.substring(1, close); }
        if (section === 'editor:boot') { editorManifest = true; }
        return;
      }
      {
        const named = /^client_revconfig\s*=.*revconfig\/([^/]+)\/client_revconfig_/.exec(line);
        if (named) { editorWorld = named[1]; }
      }
      if (section === 'editor:boot') {
        const eq = line.indexOf('=');
        if (eq > 0 && line.substring(0, eq).trim() === 'port') {
          editorPort = parseInt(line.substring(eq + 1).trim(), 10) || editorPort;
        }
        return;
      }
      if (section !== 'cache:boot') { return; }
      const eq = line.indexOf('=');
      if (eq < 0) { return; }
      const key = line.substring(0, eq).trim();
      const value = line.substring(eq + 1).trim();
      if (key === 'dir') { cacheKey = value; }
      else if (key === 'revision') { cacheRevision = parseInt(value, 10) || 0; }
      else if (key === 'dir_for_revision') { cacheDirForRevision = value; }
    });
  }

  /* An explicit ?js5_revision= wins, for a server announcing something the
   * manifest does not state. */
  const js5Revision = () =>
    parseInt(params.get('js5_revision') || '', 10) || cacheRevision;
  const cacheReset = params.get('cache_reset') === '1';

  const FRAME_MS = 1000 / 60;

  // ------------------------------------------------------------------- log

  let logEl = null;
  let statusEl = null;
  let ioLogEl = null;
  const logLines = [];
  const LOG_MAX = 400;

  /*
   * The pane is written once per animation frame, not once per line.
   *
   * Rewriting a 400-line pane's textContent and then reading scrollHeight
   * forces a synchronous layout, about 2 ms a line on a laptop. The client
   * logs in bursts -- a level-up's three plugin lines, a tick's worth of
   * narration in a debug build -- and each burst landed inside one rAF
   * callback: with narration on, 14 lines turned an 8 ms frame into 90 ms
   * (long-animation-frame attributed 92 ms of it to forced layout). Deferring
   * the write to hostFrame bounds the cost at one layout per frame.
   */
  let logDirty = false;
  function log(line, isError) {
    if (isError) { console.error(line); } else { console.log(line); }
    /* Errors also go to the black box (torirs_telemetry.js): on a tablet
     * this pane is the only place they would otherwise be. */
    if (isError && window.ToriRS_Telemetry) { window.ToriRS_Telemetry.stderr(line); }
    logLines.push(line);
    if (logLines.length > LOG_MAX) { logLines.shift(); }
    logDirty = true;
  }

  function flushLog() {
    if (!logDirty) { return; }
    logDirty = false;
    if (!logEl) { logEl = document.getElementById('log'); }
    if (logEl) {
      logEl.textContent = logLines.join('\n');
      logEl.scrollTop = logEl.scrollHeight;
    }
  }

  /* A boot that stopped (the map editor's daemon is not up) keeps its one
   * line in the status bar: the frame's heap/cache line must not replace it. */
  /* A boot that cannot go on, said to the page's own UI (the editor page's
   * boot panel, editor_shell.mjs) as well as in the log: `kind` is module,
   * daemon, config or start. Kept for a listener that comes later. */
  function bootFailed(kind, detail) {
    window.torirsBootFailure = { kind, detail };
    window.dispatchEvent(new CustomEvent('torirs-boot-failed', { detail: window.torirsBootFailure }));
  }

  let haltedStatus = null;
  function setStatus(text) {
    if (haltedStatus) { text = haltedStatus; }
    if (!statusEl) { statusEl = document.getElementById('status'); }
    if (statusEl) { statusEl.textContent = text; }
  }

  function kb(bytes) {
    if (bytes >= 1048576) { return `${(bytes / 1048576).toFixed(1)}MB`; }
    return `${(bytes / 1024).toFixed(1)}KB`;
  }

  // ------------------------------------------------------------ boot files
  //
  // The files main() opens with fopen: the manifest named on the command line,
  // and the RevConfig INIs that manifest names. Fetched into the virtual
  // filesystem at the same relative paths the client will use, because
  // BootManifest resolves its values against the manifest's own directory.

  //
  // TWO STEPS, because the module's HEAP is sized from one of these files
  // (RevConfig `[memory]`, heapReserve below) and has to exist before the
  // module does: gather() fetches every file into `pending` the moment this
  // script runs, before torirs.js is loaded; load() -- after the runtime is up
  // -- writes them into MEMFS. A fetch after load() writes at once.

  /*
   * The client build this page runs, '' when nothing says: the module's ETag,
   * which index.html has from the download it began; a page that began none asks.
   */
  const clientBuild = (async () => {
    const versionOf = r => (r.ok ? r.headers.get('ETag') || r.headers.get('Last-Modified') || '' : '');
    const begun = window.torirsWasm && window.torirsWasm.tag ? await window.torirsWasm.tag : '';
    if (begun) { return begun; }
    try {
      const url = window.torirsAsset ? window.torirsAsset('torirs.wasm') : 'torirs.wasm';
      return versionOf(await fetch(url, { method: 'HEAD', credentials: 'same-origin' }));
    } catch (err) { return ''; }
  })();
  const bootPause = ms => new Promise(resolve => setTimeout(resolve, ms));
  const BOOT_RETRY_MS = 2000;
  const BOOT_RETRY_MAX_MS = 15000;

  const boot = {
    loaded: [],
    missing: [],
    absent: [],
    /** Files the server confirmed unchanged (304), and files served from the
     *  stored copy because nothing answered. */
    revalidated: 0,
    offline: 0,
    /** Paths nobody answers for, asked again until somebody does. */
    waiting: new Set(),
    /** Fetched before the filesystem existed: [path, bytes], written by load(). */
    pending: [],
    /** Every boot file's bytes by path, for the reads the page makes itself
     *  (memory()). */
    files: new Map(),
    /** load() has written `pending`; a later fetch writes at once. */
    flushed: false,
    /** The manifest's path and the RevConfig sources as main() will pick them
     *  (bootmanifest.c: the manifest's keys win over --revconfig /
     *  --revconfig-cache), filled by gather(). */
    manifestPath: null,
    sourceUi: null,
    sourceCache: null,
    gathering: null,

    keep(path, bytes) {
      this.files.set(path, bytes);
      if (this.flushed) { this.write(path, bytes); } else { this.pending.push([path, bytes]); }
    },

    write(path, bytes) {
      const parts = path.split('/').filter(s => s.length > 0);
      let dir = '';
      for (let i = 0; i < parts.length - 1; i++) {
        dir += `/${parts[i]}`;
        try { Module.FS.mkdir(dir); } catch (err) { /* already there */ }
      }
      Module.FS.writeFile(`/${parts.join('/')}`, bytes);
    },

    /*
     * One boot file: the bytes, or null when it is not there.
     *
     * These are the client's configuration -- the manifest and the RevConfig
     * INIs it names -- and a build and its files go together: a client refuses
     * a key it does not know. So the page runs on what the server says now, or,
     * when the server says nothing, on what THIS build was given before. With
     * neither it says so on the page and asks again until it is answered.
     */
    async fetch(path, optional) {
      /* The page's /boot-start answer has this file (or knows it is not
       * there): no request of its own. */
      const started = bootStart ? await bootStart : null;
      if (started && started.files && Object.prototype.hasOwnProperty.call(started.files, path)) {
        const entry = started.files[path];
        if (!entry) { return this.notThere(path, optional); }
        const raw = atob(entry.b64);
        const bytes = new Uint8Array(raw.length);
        for (let i = 0; i < raw.length; i++) { bytes[i] = raw.charCodeAt(i); }
        this.store(path, bytes, entry.etag, await ToriRS_IDB.bootGet(path));
        this.keep(path, bytes);
        this.loaded.push(`${path} (with the boot)`);
        return bytes;
      }
      for (let tries = 0; ; tries++) {
        const answer = await this.ask(path, optional);
        if (answer !== undefined) {
          if (this.waiting.delete(path) && !this.waiting.size) { setStatus('loading\u2026'); }
          return answer;
        }
        const wait = Math.min(BOOT_RETRY_MS * 2 ** tries, BOOT_RETRY_MAX_MS);
        if (!this.waiting.size) { log(`torirs: the server does not answer for ${path}; asking again`, true); }
        this.waiting.add(path);
        setStatus(`The server is not answering. Trying again in ${Math.round(wait / 1000)} s\u2026`);
        await bootPause(wait);
      }
    },

    notThere(path, optional) {
      /* An optional file (a lane's generated roles INI) that is not there
       * is how that lane boots; only a file main() needs is "missing". */
      if (optional) { this.absent.push(path); } else { this.missing.push(path); }
      return null;
    },

    /* Kept for a boot the server does not answer, as this build's. Only when it
     * changed: a write on every boot would contend with the boot's own reads. */
    store(path, bytes, etag, held) {
      clientBuild.then(build => {
        if (!build || (held && held.etag && held.etag === etag && held.build === build)) { return null; }
        return ToriRS_IDB.bootPut(path, bytes, etag, build);
      }).catch(() => null);
    },

    /*
     * One round of asking: the bytes, null when the server has no such file,
     * undefined when nobody answered and this build has no copy.
     *
     *   200  the file changed (or is new): take it and remember the validator
     *   304  unchanged: the stored copy, whichever build kept it, is what the
     *        server has now
     *   else the stored copy if this build kept it, and it is said
     *
     * The IO server's /boot/ route is tried first and the bare path second: the
     * IndexedDB build has no IO server, and its page may be served by anything
     * that hands out files. A refusal by the bare path alone is no answer, and
     * neither is a 5xx: that is a proxy whose server is away.
     */
    async ask(path, optional) {
      const held = await ToriRS_IDB.bootGet(path);
      let refused = false;

      /* The bare path is tried beside the page: bootUrl's own directory, so
       * a page mounted under a prefix does not fall back to the site root. */
      for (const url of [`${bootUrl}/${path}`, `${bootUrl.replace(/\/boot$/, '/')}${path}`]) {
        let response;
        try {
          const headers = held && held.etag ? { 'If-None-Match': held.etag } : undefined;
          response = await fetch(url, { cache: 'no-store', headers });
        } catch (err) {
          /* Network-level failure on this route. The other may still answer. */
          continue;
        }
        if (response.status >= 500) { continue; }
        if (response.status === 304 && held) {
          this.store(path, held.bytes, held.etag, held);
          this.keep(path, held.bytes);
          this.loaded.push(`${path} (unchanged)`);
          this.revalidated++;
          return held.bytes;
        }
        if (response.ok) {
          const bytes = new Uint8Array(await response.arrayBuffer());
          this.store(path, bytes, response.headers.get('ETag'), null);
          this.keep(path, bytes);
          this.loaded.push(path + (held ? ' (changed)' : ''));
          return bytes;
        }
        if (url.startsWith(`${bootUrl}/`)) { refused = true; }
        /* The session service's boot route says it looked in the repository
         * and the file is not there: the bare path beside the page cannot
         * have it either, and asking costs a round trip. */
        if (response.status === 404 && response.headers.get('X-Torirs-Boot') === 'absent') { break; }
      }

      if (held && held.build && held.build === await clientBuild) {
        this.keep(path, held.bytes);
        this.loaded.push(`${path} (offline copy)`);
        if (!refused) { this.offline++; }
        return held.bytes;
      }
      return refused ? this.notThere(path, optional) : undefined;
    },

    // `client_revconfig_ui` / `client_revconfig` out of an INI, comments stripped.
    revconfigPaths(bytes) {
      const text = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
      const out = [];
      text.split('\n').forEach(line => {
        line = line.split(';')[0].split('#')[0].trim();
        const eq = line.indexOf('=');
        if (eq < 0) { return; }
        const key = line.substring(0, eq).trim();
        if (key === 'client_revconfig_ui' || key === 'client_revconfig') {
          out.push(line.substring(eq + 1).trim());
        }
      });
      return out;
    },

    // One top-level key's value (`client_revconfig_ui`, `client_revconfig`), comments
    // stripped as revconfigPaths does. Null when the INI does not say.
    iniValue(bytes, wanted) {
      const text = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
      let out = null;
      text.split('\n').forEach(line => {
        line = line.split(';')[0].split('#')[0].trim();
        const eq = line.indexOf('=');
        if (eq < 0) { return; }
        if (line.substring(0, eq).trim() === wanted) { out = line.substring(eq + 1).trim(); }
      });
      return out;
    },

    // Every key of the sections called exactly `name`, later lines winning
    // (revconfig_load.c reads the same way). Whole-line comments only, as the
    // C reader: a value keeps everything after its `=`, trimmed.
    iniSection(bytes, name, into) {
      const text = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
      let inside = false;
      text.split('\n').forEach(raw => {
        const line = raw.replace(/\r$/, '').trim();
        if (!line || line.charAt(0) === ';' || line.charAt(0) === '#') { return; }
        if (line.charAt(0) === '[') {
          const close = line.indexOf(']');
          inside = close > 0 && line.substring(1, close) === name;
          return;
        }
        if (!inside) { return; }
        const eq = line.indexOf('=');
        if (eq < 0) { return; }
        into[line.substring(0, eq).trim()] = line.substring(eq + 1).trim();
      });
      return into;
    },

    /*
     * RevConfig `[memory]`, merged as RevConfigProfile_LoadSources merges it:
     * the ui INI, the cache INI, then the manifest's own `[revconfig:memory]`,
     * later keys winning, and of each in low memory mode its
     * `[memory@lowmemory]` after its `[memory]`. `isLowMemory`: the player's
     * switch; `--low-memory`, in the manifest or in ?arg=, turns it on as well.
     * Numbers, in MB; null when a key is not stated (the
     * caller refuses to boot then, as App_Init would abort). No `@mobile`
     * variant: the page reads this before it knows the platform.
     */
    memory(isLowMemory) {
      const merged = {};
      const read = (path, section) => {
        const bytes = path && this.files.get(path);
        if (!bytes) { return; }
        this.iniSection(bytes, section, merged);
        if (isLowMemory || this.hasLowMemoryOption) { this.iniSection(bytes, `${section}@lowmemory`, merged); }
      };
      read(this.sourceUi, 'memory');
      read(this.sourceCache, 'memory');
      read(this.manifestPath, 'revconfig:memory');
      const out = {};
      ['heap_mb', 'heap_mb_webgl1', 'heap_mb_min', 'worker_heap_mb',
       'archive_resident_mb'].forEach(key => {
        /* 0 is a value (worker_heap_mb=0: no worker thread); only an
         * absent or unreadable key is unstated. */
        const value = parseInt(merged[key] === undefined ? '' : merged[key], 10);
        out[key] = Number.isFinite(value) && value >= 0 ? value : null;
      });
      return out;
    },

    // `[client:args]` is intentionally one exact argv token per `arg=` line,
    // matching the repeated query-string form above. Do not trim or interpret
    // quotes/comments: the C INI reader does neither for a value.
    clientArgs(bytes) {
      const text = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
      const out = [];
      let section = '';
      text.split('\n').forEach(raw => {
        const line = raw.replace(/\r$/, '');
        // The C reader skips indentation before each element, but preserves
        // everything after `=` as the value. Use a separate structural view
        // so leading whitespace is ignored without altering the argv token.
        const structural = line.replace(/^[ \t]+/, '');
        if (structural.charAt(0) === '[') {
          const close = structural.indexOf(']');
          if (close < 0) { return; }
          section = structural.substring(1, close);
          return;
        }
        if (section !== 'client:args') { return; }
        if (structural.substring(0, 4) !== 'arg=') { return; }
        out.push(structural.substring(4));
      });
      return out;
    },

    /* Fetch every boot file, once; the module need not exist. */
    gather() {
      if (!this.gathering) { this.gathering = this.gatherFiles(); }
      return this.gathering;
    },

    /* After the runtime is up: everything gathered goes into MEMFS. */
    async load() {
      await this.gather();
      this.flushed = true;
      this.pending.forEach(([path, bytes]) => this.write(path, bytes));
      this.pending = [];
    },

    async gatherFiles() {
      const seen = {};
      const self = this;
      let cliUi = null;
      let cliCache = null;

      const take = async (path, optional) => {
        if (!path || path.charAt(0) === '/' || seen[path]) { return null; }
        seen[path] = true;
        return await this.fetch(path, optional);
      };

      function argumentTakesValue(argument) {
        return argument === '--manifest' || argument === '--port' ||
          argument === '--revconfig' || argument === '--revconfig-cache' ||
          argument === '--connect' || argument === '--user' ||
          argument === '--pass' || argument === '--rev' ||
          argument === '--windowmode' || argument === '--window' ||
          argument === '--replay' || argument === '--maped' ||
          argument === '--maped-group' || argument === '--camera';
      }

      async function takeArgFiles(argv) {
        for (let j = 0; j < argv.length; j++) {
          const flag = argv[j];
          const value = argv[j + 1];
          if (flag === '--low-memory') { self.hasLowMemoryOption = true; }
          if ((flag === '--revconfig' || flag === '--revconfig-cache') &&
              j + 1 < argv.length) {
            if (flag === '--revconfig') { cliUi = value; } else { cliCache = value; }
            await take(value);
            // main.c probes for a sibling _cache.ini when only the _ui.ini was
            // given; fetch it so the probe finds it or honestly does not.
            if (/_ui\.ini$/.test(value)) {
              const sibling = value.replace(/_ui\.ini$/, '_cache.ini');
              if ((await take(sibling)) && !cliCache) { cliCache = sibling; }
            }
          }
          if (argumentTakesValue(flag) && j + 1 < argv.length) { j++; }
        }
      }

      for (let i = 0; i < args.length; i++) {
        const flag = args[i];
        const value = args[i + 1];
        if (flag === '--manifest' && i + 1 < args.length) {
          const bytes = await take(value);
          if (bytes) {
            self.manifestPath = value;
            /* Which cache, and which generation. Both are needed before the
             * first read: the key addresses the records, the revision is what
             * the JS5 handshake announces. */
            readBootIdentity(bytes);
            const dir = value.includes('/') ? value.replace(/\/[^/]*$/, '/') : '';
            manifestDir = dir;
            const ui = this.iniValue(bytes, 'client_revconfig_ui');
            const cache = this.iniValue(bytes, 'client_revconfig');
            if (ui) { self.sourceUi = dir + ui; }
            if (cache) { self.sourceCache = dir + cache; }
            /* Every RevConfig INI the manifest names, together: they are
             * independent, and one after another they cost a round trip
             * each before the module could start. */
            const wanted = [];
            for (const rel of this.revconfigPaths(bytes)) {
              wanted.push(take(dir + rel));
              /* A dat2 lane's cache INI chains its generated sibling, the
               * [iface:] and [role:] sections of client_revconfig_<rev>_roles.gen.ini
               * (revconfig/revconfig_refs.c, engine/uitree_role_load.c), which
               * main() opens by the derived name. Not fetched, the page booted
               * without the 81 roles it names (chat_modal_host, the dialog
               * rows) that the plugin drive and dialog_continue read. A lane
               * with none 404s here and boots as before: optional. */
              if (/(^|\/)client_revconfig_[^/]*\.ini$/.test(rel) && !/_ui\.ini$/.test(rel)) {
                wanted.push(take(dir + rel.replace(/\.ini$/, '_roles.gen.ini'), true));
              }
            }
            await Promise.all(wanted);
            // Additional CLI paths keep CLI/CWD semantics; unlike typed
            // revconfig keys they are not relative to the manifest directory.
            await takeArgFiles(this.clientArgs(bytes));
          }
          break; // main.c bootstraps from the first real --manifest option.
        }
        if (argumentTakesValue(flag) && i + 1 < args.length) { i++; }
      }
      await takeArgFiles(args);
      /* main() takes the manifest's keys over the command line's. */
      if (!this.sourceUi) { this.sourceUi = cliUi; }
      if (!this.sourceCache) { this.sourceCache = cliCache; }
    }
  };

  // --------------------------------------------------------------- boot
  //
  // main() is started here rather than by the runtime, because preRun set
  // noInitialRun.
  //
  // THERE IS NO METADATA BARRIER ANY MORE. There was one, and it was load
  // bearing: App_Init opened a dat2 disk and decoded its reference tables
  // itself, so JS5 had to have installed them before main() ran, and the wait
  // could not happen inside main() because a WebSocket cannot deliver to a
  // thread that is spinning on it.
  //
  // Both halves of that are gone. A browser opens no cache now -- the platform
  // IO executor answers cache reads out of the database -- and a reference
  // table is fetched on demand like any other container, by an executor that
  // can await it. So there is nothing to install before main() and nothing to
  // wait for.
  const REPLAY_PATH = 'replay/session.bin';

  /*
   * The replay's controls, for a page that embeds this one (rsprox-index's
   * replay view reaches them as iframe.contentWindow.ToriRS_Replay). All are
   * quiet until the client has made its replay transport: the verbs answer
   * false and status() / timeline() null, and the caller polls.
   *
   * seek(tick), step(ticks), hold() and run() drive the scrubber
   * (src/replay/replay_scrub.h): a tick is a position, every packet before it
   * executed. step holds afterwards; seek keeps the hold / run state.
   * timeline() is the recording's tick table and marker lanes, which do not
   * change: parse it once.
   */
  function replayVerb(name, ...args) {
    try {
      return typeof Module[name] === 'function' && Module[name](...args) === 1;
    } catch (err) { return false; }
  }
  function replayJson(name) {
    try {
      if (typeof Module[name] !== 'function') { return null; }
      const ptr = Module[name]();
      if (!ptr) { return null; }
      const text = Module.UTF8ToString(ptr);
      Module._free(ptr);
      return JSON.parse(text);
    } catch (err) { return null; }
  }
  window.ToriRS_Replay = {
    setUnlocked(on) { return replayVerb('_torirs_replay_set_unlocked', on ? 1 : 0); },
    // x times the recording's own pace while locked (1, 1.5, 2, 4); status().speed
    // is the setting in thousandths. Unlocked overrides it.
    setSpeed(x) { return replayVerb('_torirs_replay_set_speed', Math.round(x * 1000)); },
    seek(tick) { return replayVerb('_torirs_replay_seek', tick | 0); },
    step(ticks) { return replayVerb('_torirs_replay_step', ticks | 0); },
    hold() { return replayVerb('_torirs_replay_hold'); },
    run() { return replayVerb('_torirs_replay_run'); },
    status() { return replayJson('_torirs_replay_status_json'); },
    timeline() { return replayJson('_torirs_replay_timeline_json'); },
  };

  /*
   * A recording of another revision reads that revision's cache: its packets
   * name that cache's ids, and the rev-242 one answers a rev-223 obj id with
   * something else or nothing. The header's second int is the revision
   * (rsprox_recording.c); the database key and the JS5 handshake both follow
   * it, so the groups land apart from the boot cache's and the server is asked
   * for the right ones. main() makes the same swap from the same manifest key.
   * Before callMain, so no read has used the old key yet.
   */
  async function replayCache(bytes) {
    let head = bytes;
    if (head.length >= 2 && head[0] === 0x1f && head[1] === 0x8b) {
      const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('gzip'));
      const reader = stream.getReader();
      const { value } = await reader.read();
      reader.cancel().catch(() => null);
      head = value || new Uint8Array(0);
    }
    if (head.length < 8) { return; }
    const revision = new DataView(head.buffer, head.byteOffset, head.byteLength).getInt32(4);
    if (!cacheDirForRevision || revision === cacheRevision) { return; }
    cacheKey = cacheDirForRevision.split('{revision}').join(String(revision));
    cacheRevision = revision;
    log(`torirs: replay is revision ${revision}; cache ${cacheKey}`);
    /* Below 237 the map locs are XTEA-encrypted. The recording's REBUILD keys
     * open only the squares that have not been re-keyed since; the cache's own
     * keys open all of them. app.c reads them where main() resolves the cache
     * directory: the manifest's directory joined with this key. */
    if (revision < 237 && !(await boot.fetch(`${manifestDir}${cacheKey}/xteas.json`))) {
      log(`torirs: no ${cacheKey}/xteas.json beside the manifest — map locs open only ` +
          'where the recording\'s own keys still fit', true);
    }
  }

  /*
   * The map editor on the web is a client of the NATIVE torirsmaped daemon,
   * always (owner, 2026-11-02): a page has no filesystem, so an in-page
   * server could not save the content tree, hold its lock, build packs or
   * RUN. A boot of an editor manifest therefore attaches to the daemon --
   * whatever its `server=` says -- through this page's own io_server, which
   * proxies `/maped/` to the daemon on its machine (io_server --maped-port,
   * src/ioserver/io_maped_proxy.c). Not over the daemon's WebSocket: the
   * editor's client half waits for each answer inside a C call, and a page
   * without ASYNCIFY or threads only receives WebSocket bytes after it
   * returns to the event loop; its link is synchronous XHRs instead
   * (editor/editor_host_remote.c maped_web_io). One origin, no second port.
   *
   * Pop-out tabs and RUN's play tab follow from the same proxy. Nothing
   * answering is said in one line with the command that starts it, and the
   * page stops: there is no read-only in-memory editor to fall back to.
   * Returns false when the boot must stop.
   */
  const EDITOR_DAEMON_HINT = './launch run osrs243-mapeditor-web';
  /* `--maped` for this boot's editor windows: the daemon on io_server's own
   * machine, at the manifest's port. */
  let editorMapedArg = null;
  window.torirsMapedProxyBase = `${cacheBase}/maped`;
  /* The ping, when the page asked it while the module started (heapReady). */
  let editorEarlyPing = null;

  async function editorDaemonBoot() {
    if (!editorManifest || editorView.socketUrl || args.indexOf('--maped') >= 0) {
      const at = args.indexOf('--maped');
      if (at >= 0 && at + 1 < args.length) { editorMapedArg = args[at + 1]; }
      return true;
    }
    const ping = `${window.torirsMapedProxyBase}/ping?port=${editorPort}`;
    let answer = null;
    let detail = '';
    try {
      const started = bootStart ? await bootStart : null;
      if (started && started.maped) {
        /* /boot-start asked the editor server already. */
        answer = { status: started.maped.ok ? 200 : 502 };
        detail = started.maped.detail;
      } else {
        answer = await (editorEarlyPing || fetch(ping, { cache: 'no-store' }));
        detail = (await answer.text()).trim();
      }
    } catch (err) {
      detail = String(err && err.message ? err.message : err);
    }
    if (!answer || answer.status !== 200) {
      const why = answer && answer.status === 404
        ? 'this io_server does not proxy the map-editor daemon (it runs without --maped-port)'
        : (answer && detail ? detail : `no torirsmaped daemon answers on port ${editorPort}`);
      const line = `map editor: ${why} -- start it with ${EDITOR_DAEMON_HINT}, then reload`;
      log(line, true);
      haltedStatus = line;
      setStatus(line);
      bootFailed('daemon', why);
      return false;
    }
    editorMapedArg = `tcp://127.0.0.1:${editorPort}`;
    args.push('--maped', editorMapedArg);
    /* The Script panel (script_panel.html) opens its own connection to the
     * same daemon through the same proxy; index.html shows its button. */
    window.torirsEditorDaemon = { base: window.torirsMapedProxyBase, port: editorPort, world: editorWorld };
    window.dispatchEvent(new CustomEvent('torirs-editor-daemon', { detail: window.torirsEditorDaemon }));
    log(`map editor: editor server = the native torirsmaped daemon (${detail}), through ` +
        `${window.torirsMapedProxyBase}/ -- it saves the content tree, builds and RUNs; this tab is one ` +
        'of its windows');
    return true;
  }

  const clientBoot = {
    async start() {
      /*
       * Stage the files main() opens BY NAME before calling it.
       *
       * These are the one thing that does not go through the IO queue: the boot
       * manifest and the RevConfig INIs it names are read with fopen, against
       * MEMFS, which starts empty. Everything else the client reads is a queue
       * item the platform executor answers, and needs no staging at all -- the
       * plugin manifest, its scripts and its assets used to be pre-staged here
       * and are not any more, because the executor fetches each on the read
       * that wants it.
       *
       * Awaited rather than raced: main() parses the manifest almost
       * immediately, and a file still in flight is one main() will not find.
       */
      try {
        await boot.load();
        if (boot.loaded.length) { log(`torirs: boot files ${boot.loaded.join(' ')}`); }
        if (boot.missing.length) {
          log(`torirs: boot files MISSING ${boot.missing.join(' ')} — main() will ` +
              'not find them', true);
        }
        if (boot.offline) {
          log(`torirs: ${boot.offline} boot file(s) served from the stored copy; ` +
              'the config server did not answer', true);
        }
      } catch (err) {
        log(`torirs: boot files could not be staged — ${err && err.message}`, true);
      }

      if (!(await editorDaemonBoot())) { return; }
      installEditorViewButton();

      /*
       * ?replay=<url>: an RSProx recording (.bin or .bin.gz -- the client
       * detects gzip itself) played back as the server, the way rsprox-index's
       * replay view boots this page. Staged into MEMFS like a boot file, because
       * --replay opens it by name before anything else runs; ?unlocked=1 starts
       * it unlocked, ?speed=2 (1.5, 4, ...) at that multiple of its own pace
       * (--replay-speed). A recording that cannot be fetched is said so here and the
       * client boots without it, to its login screen.
       */
      const replayUrl = params.get('replay');
      if (replayUrl) {
        try {
          const response = await fetch(replayUrl, { cache: 'no-store' });
          if (!response.ok) { throw new Error(`HTTP ${response.status}`); }
          const bytes = new Uint8Array(await response.arrayBuffer());
          boot.write(REPLAY_PATH, bytes);
          args.push('--replay', `/${REPLAY_PATH}`);
          if (params.get('unlocked') === '1') { args.push('--unlocked'); }
          const speed = params.get('speed');
          if (speed && /^[0-9]+(\.[0-9]+)?$/.test(speed) && speed !== '1') {
            args.push('--replay-speed', speed);
          }
          log(`torirs: replay ${replayUrl} (${kb(bytes.length)})`);
          await replayCache(bytes);
        } catch (err) {
          log(`torirs: replay ${replayUrl} could not be fetched — ${err && err.message}`, true);
        }
      }

      try {
        Module.callMain(args);
      } catch (err) {
        log(`torirs: main() did not start — ${err && err.message ? err.message : err}`, true);
        bootFailed('start', String(err && err.message ? err.message : err));
      }
    },
  };


  // ------------------------------------------------------------------- UI

  function heapMb() {
    try { return (Module.HEAPU8.length / 1048576).toFixed(0); } catch (err) { return '?'; }
  }

  /*
   * The harness's own animation frame.
   *
   * It pumps nothing. It used to: the wire lane parked its request batch in
   * wasm memory and needed somebody to carry it, and a pump that only ran when
   * the client ran could deadlock waiting on IO the client was blocked on. The
   * platform executor awaits its own reads now, so a frame here is only a
   * status line.
   */
  function hostFrame() {
    flushLog();
    const js5 = js5Client ? js5Client.stats() : null;
    const od = onDemandClient ? onDemandClient.stats() : null;

    setStatus(
      `heap ${heapMb()}MB` +
      (cacheKey ? `  ·  cache ${cacheKey}` : '') +
      (js5 ? `  ·  js5 ${js5.groups} groups ${kb(js5.bytes)}` +
             (js5.inflight ? ` (${js5.inflight} in flight)` : '') +
             (js5.drops ? `  ·  js5 reconnected ${js5.drops}x` : '') +
             (js5.failed || js5.down ? '  ·  JS5 DOWN' : '') : '') +
      (od ? `  ·  ondemand ${od.files} files ${kb(od.bytes)}` +
            (od.failed ? '  ·  ONDEMAND DOWN' : '') : '')
    );
    window.requestAnimationFrame(hostFrame);
  }

  // --------------------------------------------------------------- Module

  /*
   * The object the emscripten runtime reads.
   *
   * torirs.js is a plain script (-sMODULARIZE=0), and its first act is to
   * adopt a `Module` global if one is already there. This file is loaded
   * before it for exactly that reason, so defining it is this file's job --
   * every hook below hangs off this object.
   */
  const Module = {};
  window.Module = Module;

  /*
   * main() is this file's to start, and the flag saying so has to be set HERE.
   *
   * Everything main() opens by name -- the boot manifest, the RevConfig INIs it
   * names -- is staged into MEMFS asynchronously by clientBoot.start, so the
   * runtime must init and then STOP, leaving main() to be called once the
   * staging is done.
   *
   * Not in preRun, which is where this used to be and where it does nothing.
   * The generated runtime reads the flag at module scope, before run():
   *
   *     var shouldRunNow = true;
   *     if (Module["noInitialRun"]) shouldRunNow = false;
   *     run();                       // <- preRun executes in here
   *
   * so a preRun assignment lands after the decision it is trying to make.
   * main() then ran with an empty filesystem, printed "bootmanifest: cannot
   * open", and booted an unconfigured client -- no [net:boot], therefore not
   * networked, therefore the offline default of map 50,50 loaded and the
   * gameframe mounted against nothing. That is what a manifest-less boot looks
   * like, and it looks nothing like the missing flag that caused it. Worse,
   * clientBoot.start then called callMain a second time, so a run that
   * appeared to work was two mains deep.
   */
  Module.noInitialRun = true;

  /*
   * The module the page started compiling while it loaded (index.html,
   * window.torirsWasm: a streaming compile begun before the device check,
   * the boot files and torirs.js, which used to come one after another
   * first). Instantiated here with the runtime's imports. A page without
   * it, or a compile the browser refused, falls back to the runtime's own
   * streaming instantiation of torirs.wasm.
   */
  /* The module's version (its ETag), for the records the client keeps
   * derived from its own work (TORIRS_MODULE_TAG: app_boot.c's kept config
   * store): a rebuilt module never reads what an older one wrote. Known
   * before the module runs: the headers arrive before the body is compiled. */
  let moduleTag = '';
  if (window.torirsWasm && window.torirsWasm.tag) { window.torirsWasm.tag.then(tag => { moduleTag = tag; }); }
  if (window.torirsWasm && window.torirsWasm.module) {
    Module.instantiateWasm = (imports, receive) => {
      window.torirsWasm.module
        .then(module => WebAssembly.instantiate(module, imports).then(instance => receive(instance, module)))
        .catch(err => {
          log(`torirs: the early compile of torirs.wasm failed (${err && err.message}); fetching it again`, true);
          WebAssembly.instantiateStreaming(fetch(window.torirsAsset ? window.torirsAsset('torirs.wasm') : 'torirs.wasm',
            { credentials: 'same-origin' }), imports)
            .then(out => receive(out.instance, out.module))
            .catch(err2 => {
              log(`torirs: torirs.wasm could not be instantiated -- ${err2 && err2.message}`, true);
              bootFailed('module', String(err2 && err2.message));
            });
        });
      return {};
    };
  }

  /*
   * Where the game socket goes, when the manifest's host and port cannot say.
   *
   * emscripten turns the client's connect() into a WebSocket to
   * ws://<ws_host>:<ws_port>/, which is right on a LAN and wrong from a page
   * served over HTTPS through a reverse proxy: the browser refuses ws: from an
   * https: page, and the proxy reaches the server by a path, not a port. A
   * `ws=` query parameter names the socket URL instead. Absolute (`wss://...`)
   * is used as given; anything else is a path resolved against this page's
   * directory, with wss: when the page is https: -- so `ws=ws` on
   * https://host/torirs/ dials wss://host/torirs/ws. Absent, nothing changes:
   * the runtime keeps dialling the manifest's endpoint.
   */
  const gameWsUrl = (() => {
    const given = params.get('ws');
    if (!given) { return null; }
    if (/^wss?:\/\//.test(given)) { return given; }
    const scheme = window.location.protocol === 'https:' ? 'wss://' : 'ws://';
    return scheme + window.location.host + new URL(given, window.location.href).pathname;
  })();
  if (gameWsUrl) { Module.websocket = { url: gameWsUrl }; }
  /* A view tab opens no game socket (main() refuses one beside --editor-view),
   * so the runtime's one socket URL is the daemon's. ws= still wins: it names
   * the socket explicitly. */
  else if (editorView.socketUrl) { Module.websocket = { url: editorView.socketUrl }; }

  /*
   * JS5 rides the same socket. The game server serves JS5 and the game on one
   * port, choosing by the first byte, so when the game socket has been named
   * by URL and nothing named JS5 separately, JS5 dials that URL too. An
   * explicit ?js5_url= (absolute or page-relative, like ws=) or ?js5_host=
   * /?js5_port= still wins.
   */
  const js5Url = (() => {
    const given = params.get('js5_url');
    if (given) {
      if (/^wss?:\/\//.test(given)) { return given; }
      const scheme = window.location.protocol === 'https:' ? 'wss://' : 'ws://';
      return scheme + window.location.host + new URL(given, window.location.href).pathname;
    }
    if (gameWsUrl && !params.has('js5_host') && !params.has('js5_port')) { return gameWsUrl; }
    return null;
  })();

  /*
   * The two cache producers, built on the first read that needs one.
   *
   * Lazy, not eager: a boot uses exactly one of them -- which one is decided
   * by the container the client phrases its read in (dat2 -> JS5, dat1 -> the
   * 2004 on-demand protocol) -- and building both up front would open a
   * second WebSocket to a port nothing is listening on, whose failure reads
   * as an outage rather than as the unused half it is.
   */
  let js5Client = null;
  let onDemandClient = null;

  const js5Producer = () => {
    if (!js5Client) {
      js5Client = window.ToriRS_CreateJs5(js5Host, js5Port, js5Revision(), js5Url);
      /* ?js5_delay=<ms>: a loopback server made to answer like a remote one. */
      js5Client.delayMs = parseInt(params.get('js5_delay') || '0', 10) || 0;
    }
    return js5Client;
  };

  const onDemandProducer = () => {
    if (!onDemandClient) {
      onDemandClient = window.ToriRS_CreateOnDemand(cacheBase);
    }
    return onDemandClient;
  };

  /*
   * Where the platform IO executor gets its bytes
   * (platform/platform_web_io.js reads it as Module.torirsHostIO).
   *
   * This file supplies the deployment knowledge -- which database, which
   * server, which producer -- and torirs_hostio.js supplies the queue
   * mechanics. Guarded so the page still loads, and can still say what is
   * wrong, when torirs_hostio.js was not included.
   *
   * cacheKey is passed as a function: the provider is built here, while the
   * page is still assembling Module, and which generation the archives belong
   * to is not read until boot.load parses the manifest.
   */
  if (typeof window.ToriRS_CreateHostIO === 'function') {
    Module.torirsHostIO = window.ToriRS_CreateHostIO(
      () => cacheKey, bootUrl, { js5: js5Producer, onDemand: onDemandProducer }, pageDir);
  }

  /*
   * The low-memory decision, pure (the lowMemory block below feeds it and
   * writes `store`: a string to keep, null to forget, undefined to leave).
   *
   * `stored` is what localStorage `torirs.lowmem` holds. Three pages write it
   * (this one, the device check -- torirs_devicecheck.js lowMemoryChoice --
   * and the site's Account page, website_site.c "Low memory mode"):
   *   { v: 2,
   *     user: 'on' | 'off',           the player's own choice; absent: nobody chose
   *     user_at, user_where,          when, and where ('device check', 'account page')
   *     suggested: '<reason>',        the choice answered the device check's
   *                                   suggestion: 'on' accepted it, 'off' declined it
   *     death: { why, memory, at, build, clean, legacy } }
   *                                   a session here died of memory; absent: none kept
   * A v1 record ({v: 1, why, memory, at, build, clean}) is a v2 `death`; an
   * older page's bare string is a death whose reason is unknown (legacy).
   *
   * Returns { on, why, source, store, sticky (the death kept), user, suggested };
   * `source` is mem_class's: url, user_on, user_off, declined, previous_death,
   * default (and `option`: --low-memory, known only when the manifest is read,
   * applied where the heap is made).
   */
  function lowMemoryDecide(inp) {
    const LOWMEM_CLEAN_SESSIONS = 3;
    let rec = { v: 2 };
    if (inp.stored) {
      let parsed = null;
      try { parsed = JSON.parse(inp.stored); } catch (err) { parsed = null; }
      if (parsed && typeof parsed === 'object' && parsed.v === 2) { rec = parsed; }
      else if (parsed && typeof parsed === 'object' && parsed.v === 1) { rec = { v: 2, death: parsed }; }
      else {
        rec = { v: 2, death: { why: `an older page kept "${String(inp.stored).slice(0, 40)}"`, memory: null, at: 0, build: null, clean: 0, legacy: true } };
      }
    }
    const user = rec.user === 'on' || rec.user === 'off' ? rec.user : null;
    const suggested = user && typeof rec.suggested === 'string' ? rec.suggested : null;
    let death = rec.death && typeof rec.death === 'object' ? rec.death : null;
    let changed = false;
    let forgot = null;
    const result = (on, why, source) => {
      let store;
      if (!changed) { store = undefined; }
      else if (!user && !death) { store = null; }
      else {
        const next = Object.assign({}, rec, { v: 2 });
        if (death) { next.death = death; } else { delete next.death; }
        store = JSON.stringify(next);
      }
      return { on, why, source, store, sticky: death, user, suggested };
    };

    /* ?env=TORIRS_LOW_MEMORY= has the last word, because the client reads the
     * variable itself. Nothing kept is touched. */
    if (typeof inp.env === 'string') { return result(inp.env.charAt(0) === '1', `?env=TORIRS_LOW_MEMORY=${inp.env}`, 'url'); }

    /* The URL wins for this session. ?lowmem=0 also forgets a death kept, as
     * it always has; the player's own choice stays theirs. */
    if (inp.forced === '0') {
      changed = !!death;
      death = null;
      return result(false, '?lowmem=0', 'url');
    }
    if (inp.forced === '1') { return result(true, '?lowmem=1', 'url'); }

    /* The safety net: a session that died of MEMORY is kept, with why, when
     * and the build, and goes again by itself (below). Kept even when the
     * player turned the mode off -- it does not override them, but the device
     * check shows it as the reason for its suggestion. */
    if (inp.death && inp.death.memory) {
      death = { why: inp.death.why, memory: true, at: inp.now, build: inp.previousBuild || null, clean: 0 };
      changed = true;
    } else if (death) {
      /* The build that died is not the build the last session ran. */
      if (death.build && inp.previousBuild && death.build !== inp.previousBuild) { forgot = 'kept for another build'; }
      /* Plenty of memory, and the death was not an out-of-memory. */
      else if (inp.deviceMemory && inp.deviceMemory >= 8 && death.memory !== true) { forgot = `${inp.deviceMemory} GB device`; }
      else if (death.legacy && inp.previousClean) { forgot = 'an older page\'s mark, a clean session since'; }
      else if (inp.previousClean) {
        const clean = (death.clean || 0) + 1;
        if (clean >= LOWMEM_CLEAN_SESSIONS) { forgot = `${clean} clean sessions`; }
        else { death = Object.assign({}, death, { clean }); changed = true; }
      }
      if (forgot) { death = null; changed = true; }
    }

    if (user === 'on') {
      return result(true, suggested ? `turned on by the player (suggested: ${suggested})` : 'turned on by the player', 'user_on');
    }
    if (user === 'off') {
      return suggested ? result(false, `suggested, declined (${suggested})`, 'declined')
        : result(false, 'turned off by the player', 'user_off');
    }
    if (death) { return result(true, `a session here ran out of memory (${death.why})`, 'previous_death'); }
    return result(false, forgot ? `default (${forgot})` : 'default', 'default');
  }

  /*
   * Is this device short of memory?
   *
   * A rebuild makes the next scene beside the drawn one. A 2018 iPad (2 GB)
   * was killed inside that peak twice on 2026-11-16. TORIRS_LOW_MEMORY=1
   * has a software renderer draw, whatever was picked
   * (render/renderer_launch.h): no GPU context, no GPU memory. A GPU
   * renderer whose memory is refused goes to software whatever the mode is
   * (rendererMemory.failed).
   *
   * Off unless something says otherwise. Being a phone or a tablet is NOT
   * one of those things (owner, 2026-12-14: a modern iPhone with ~300 MB of
   * its 512 MB heap free lost background scene builds to it, and a 75 ms
   * frame at every scene change). It is the player's toggle -- the device
   * check (torirs_devicecheck.js) and the site's Account page -- and the
   * device check only SUGGESTS it, with its reason: a browser reporting 2 GB
   * or less, or a session here that died of memory.
   *
   * Decided by lowMemoryDecide (above, tested in node: web/test/
   * lowmem_decide_test.js), in this order:
   *   1. ?lowmem=1 / ?lowmem=0, for this session (=0 also forgets a death kept);
   *   2. the player's choice, on or off -- never overridden;
   *   3. nobody chose: a session that died of MEMORY -- an out-of-memory
   *      abort, or a tab killed while visible after its heap grew or its
   *      reservation was refused (torirs_telemetry.js previousDeathDetail) --
   *      turns it on by itself, the safety net for a player who never sees
   *      the check ("Don't ask again"). Kept (localStorage `torirs.lowmem`,
   *      `death`, with why, when and the build) but not forever: it goes when
   *      the build has changed, after LOWMEM_CLEAN_SESSIONS clean sessions
   *      that built worlds, at once on a device reporting 8 GB or more unless
   *      it was an out-of-memory, and a value an older page kept (no reason
   *      recorded) goes on the first clean session. Any other death -- an
   *      assertion, a bug's abort -- sets nothing: one such abort marked the
   *      owner's 32 GB Mac low-memory for good
   *      (2026-12-02, DEFECTS WEB-LOWMEM-STICKY-AFTER-ANY-ABORT);
   *   4. otherwise off ('default').
   * ?env=TORIRS_LOW_MEMORY=0 or =1 is before all of these, and --low-memory
   * (?arg=, or the manifest's [client:args]) turns the mode on whatever they say.
   */
  const lowMemory = (() => {
    const STICKY_KEY = 'torirs.lowmem';
    const tel = window.ToriRS_Telemetry || null;
    let stored = null;
    try { stored = window.localStorage.getItem(STICKY_KEY); } catch (err) { /* private mode */ }
    const decided = lowMemoryDecide({
      env: (readEnv().filter(pair => pair[0] === 'TORIRS_LOW_MEMORY').pop() || [])[1],
      forced: params.get('lowmem'),
      deviceMemory: window.navigator.deviceMemory || null,
      death: tel ? tel.previousDeathDetail : null,
      previousClean: tel ? tel.previousCleanRebuilt : false,
      previousBuild: tel ? tel.previousBuild : null,
      stored,
      now: Date.now(),
    });
    try {
      if (decided.store === null) { window.localStorage.removeItem(STICKY_KEY); }
      else if (typeof decided.store === 'string') { window.localStorage.setItem(STICKY_KEY, decided.store); }
    } catch (err) { /* private mode: this boot still knows */ }
    return decided;
  })();

  /*
   * Which renderer this boot will run, and what failed before.
   *
   * Two things are decided here, before the client exists, and both need to
   * know the renderer: how big a heap to reserve (heapReserve below), and
   * whether to start on Soft3D because a GPU renderer failed on this device.
   * The client's own saved pick is in its preferences, which it has not read
   * yet -- so the page keeps its own note of the renderer the client last
   * reported running (window.torirsRendererActive, from main.c
   * MainRenderer_Publish) in localStorage.
   *
   * THE RULE (owner, 2026-11-16): if a renderer ever fails, fall back to
   * software. "Fails" is any of:
   *   - its WebGL context is lost;
   *   - the GL refuses its world buffer (the client's gpu_world_alloc ok:0);
   *   - the client aborts while it is running (out of memory is the abort
   *     this build has) -- the page reloads, see abortRecover;
   *   - the tab is killed while it is running (the black box's verdict on
   *     the last session, torirs_telemetry.js previousDeath);
   *   - it will not start: the client itself starts Soft3D (main.c).
   * The first two switch at once (torirs_web_renderer_request). All of them
   * leave a note, and while the note stands every boot adds --soft3d (last on
   * the line, so it clears every GPU flag before it): a flagged launch does not
   * follow the saved pick. The note goes ONLY when the player asks for a
   * renderer again: a pick in Client Settings, the device check's OK, or
   * "Switch back" on the page's notice. A clean session on Soft3D does not
   * clear it. While it stands the page says so, with the reason, and every
   * boot logs it.
   *
   * RENDERER_FAILURE_ONE_STEP (below, default false) is a variant awaiting the
   * owner's decision (asked 2026-12-13): true makes the note start ONE step
   * down (WebGL 2 z-buffer -> WebGL 1 z-buffer, WebGL 2 -> WebGL 1, the OSRS
   * kinds -> the WebGL 2 painter, WebGL 1 -> Soft3D) and expire once a session
   * that booted under it ends cleanly. Switching is that one line; the device
   * check (torirs_devicecheck.js) reads the same flag.
   *
   * Not this rule: the client's START-UP chain (render/renderer_launch.c
   * ToriRS_RendererLaunchFallback, WebGL 2 -> WebGL 1 -> Soft3D), which picks
   * the next renderer when one cannot even be created at launch (no WebGL 2 in
   * this browser). That is availability, not failure, and leaves no note.
   *
   * "Killed" is only a tab that ended VISIBLE with no pagehide while a GPU
   * renderer ran: a close, a reload, a navigation and a browser quit all fire
   * pagehide (this page's pagehide/visibilitychange listeners also keep
   * Chrome from its fast shutdown, which would skip them), and a tab the
   * browser discarded in the background ended hidden (document.wasDiscarded
   * on the reload says so too). A tab restored from the back/forward cache
   * starts a new session record (torirs_telemetry.js pageshow).
   *
   * Kinds are enum ToriRS_RendererKind (render/torirs_renderer_kind.h).
   */
  /* Awaiting the owner (see THE RULE above): false is the owner's rule,
   * software until the player asks again; true steps one renderer down and
   * expires. Read by torirs_devicecheck.js too. */
  const RENDERER_FAILURE_ONE_STEP = false;
  window.TORIRS_RENDERER_FAILURE_ONE_STEP = RENDERER_FAILURE_ONE_STEP;

  /*
   * The fallback, said where the player can see it, with the way back:
   * "Switch back" clears the note and reloads on the default.
   */
  function rendererNotice(memory) {
    if (document.getElementById('torirs-renderer-notice')) { return; }
    const bar = document.createElement('div');
    bar.id = 'torirs-renderer-notice';
    bar.setAttribute('role', 'status');
    bar.style.cssText = 'position:fixed;left:50%;top:6px;transform:translateX(-50%);z-index:50;' +
      'background:#3a2a12;color:#f0dcb0;border:1px solid #8a6a2a;border-radius:4px;padding:4px 8px;' +
      'font:12px system-ui,sans-serif;display:flex;gap:8px;align-items:center;max-width:90vw';
    const text = document.createElement('span');
    const f = memory.fallback;
    text.textContent = `Using ${memory.name(memory.boot)} because ${memory.name(f.kind)} failed in the last ` +
      `session (${f.why}).`;
    const back = document.createElement('button');
    back.textContent = 'Switch back';
    back.onclick = () => {
      try { window.localStorage.removeItem('torirs.renderer_fallback'); } catch (err) { /* private mode */ }
      log(`torirs: renderer fallback cleared: Switch back pressed; reloading on the default`);
      window.location.reload();
    };
    const close = document.createElement('button');
    close.textContent = '\u00d7';
    close.title = RENDERER_FAILURE_ONE_STEP
      ? 'Hide (the step down stays until a clean session or Switch back)'
      : 'Hide (software stays until you pick a renderer in Client Settings or Switch back)';
    close.onclick = () => bar.remove();
    bar.append(text, back, close);
    document.body.appendChild(bar);
  }

  const rendererMemory = (() => {
    const ACTIVE_KEY = 'torirs.renderer';
    const FALLBACK_KEY = 'torirs.renderer_fallback';
    const GPU = { 7: 'webgl2', 8: 'webgl2-zbuffer', 9: 'webgl1', 10: 'webgl1-zbuffer', 15: 'webgl2-os235sailing', 17: 'webgl2-os241tfa' };
    const FLAGS = {
      '--webgl2': 7, '--webgl2-zbuffer': 8, '--webgl1': 9, '--webgl1-zbuffer': 10, '--webgl2-os235sailing': 15, '--webgl2-os241tfa': 17,
      '--soft3d': 0, '--soft3d-zbuffer': 13, '--soft3d-rszbuffer': 14,
    };
    /* One step down from a failed kind (ToriRS_RendererLaunchFallback's
     * order); anything not listed steps to software. */
    const STEP = RENDERER_FAILURE_ONE_STEP ? { 8: 10, 7: 9, 15: 7, 17: 7, 10: 0, 9: 0 } : {};
    const stepFlag = kind => Object.keys(FLAGS).find(name => FLAGS[name] === (STEP[kind] || 0));
    const read = key => { try { return window.localStorage.getItem(key); } catch (err) { return null; } };
    const write = (key, value) => {
      try {
        if (value === null) { window.localStorage.removeItem(key); }
        else { window.localStorage.setItem(key, value); }
      } catch (err) { /* private mode: this session still knows */ }
    };

    const stored = parseInt(read(ACTIVE_KEY) || '', 10);
    let fallback = null;
    try { fallback = JSON.parse(read(FALLBACK_KEY) || 'null'); } catch (err) { fallback = null; }
    /* The renderer the device check's OK just confirmed (torirs_devicecheck.js
     * window.torirsDeviceChoice; null when it did not ask). The player saw
     * the failure note and the last session's death there, and chose anyway,
     * so neither turns this boot into software behind their back. */
    const checked = window.torirsDeviceChoice && Number.isInteger(window.torirsDeviceChoice.renderer)
      ? window.torirsDeviceChoice.renderer : null;
    const telemetry = window.ToriRS_Telemetry || null;
    /* The last session died with a GPU renderer running. A page the browser
     * discarded and is now reloading is not a death. */
    const death = telemetry && !document.wasDiscarded ? telemetry.previousDeath : null;
    /* The note expires: the session that booted under it (applied_sid) ended
     * cleanly, so the renderer it stepped down from gets another go. */
    if (RENDERER_FAILURE_ONE_STEP && fallback && fallback.applied_sid && telemetry && telemetry.previousSid === fallback.applied_sid &&
        telemetry.previousClean && !death) {
      log(`torirs: renderer fallback expired: the last session ran ${GPU[STEP[fallback.kind]] || 'software'} ` +
          `and ended cleanly; ${GPU[fallback.kind] || fallback.kind} gets another go`);
      fallback = null;
      write(FALLBACK_KEY, null);
    }
    if (!fallback && death && GPU[stored] && checked === null) {
      fallback = { kind: stored, why: death === 'abort' ? 'the client aborted' : 'the tab was killed', at: Date.now() };
      write(FALLBACK_KEY, JSON.stringify(fallback));
    }

    /* The renderer flag the command line ends on, if it names one. */
    let flagged = null;
    args.forEach(argument => { if (Object.prototype.hasOwnProperty.call(FLAGS, argument)) { flagged = FLAGS[argument]; } });
    /* No flag of its own: the device check's pick boots, as a flag, so the
     * heap below is sized for it and the saved pick does not move it
     * (RS_CS2Host_RendererRequest). app_boot.c stores it as the pick. */
    let checkedApplied = false;
    if (flagged === null && checked !== null) {
      const flag = Object.keys(FLAGS).find(name => FLAGS[name] === checked);
      if (flag) {
        args.push(flag);
        flagged = checked;
        checkedApplied = true;
      }
    }

    const isSoftwareFlagged = flagged === 0 || flagged === 13 || flagged === 14;
    let boot;
    let why;
    if (fallback) {
      /* Last on the line: the last renderer flag wins, and --soft3d clears
       * every GPU flag before it (main_args.c). */
      const step = STEP[fallback.kind] || 0;
      args.push(stepFlag(fallback.kind));
      boot = step;
      why = RENDERER_FAILURE_ONE_STEP
        ? `${GPU[step] || 'software'}, one step down: ${GPU[fallback.kind] || fallback.kind} failed ` +
          `(${fallback.why}); a session that ends cleanly here restores it`
        : `software: ${GPU[fallback.kind] || fallback.kind} failed (${fallback.why}); ` +
          'until a renderer is picked in Client Settings or Switch back is pressed';
      /* This session is the one whose clean end expires the note (the
       * one-step variant only). */
      if (RENDERER_FAILURE_ONE_STEP && telemetry) {
        fallback.applied_sid = telemetry.sid;
        write(FALLBACK_KEY, JSON.stringify(fallback));
      }
    } else if (lowMemory.on && !isSoftwareFlagged) {
      /* The client's own rule (render/renderer_launch.h): said here because the
       * heap is made for the renderer before the client exists. No flag for it. */
      boot = 0;
      why = 'software: low memory mode';
    } else if (flagged !== null) {
      boot = flagged;
      why = checkedApplied ? 'the device check' : 'the command line';
    } else if (!Number.isNaN(stored)) {
      boot = stored;
      why = 'the renderer last run here';
    } else {
      boot = null;
      why = 'not known yet';
    }

    let active = null;
    let pageAsked = false;
    const self = {
      boot, why, fallback, checkedApplied,
      isGpu: kind => !!GPU[kind],
      name: kind => GPU[kind] || (kind === null ? 'unknown' : 'software'),
      active: () => active,
      /** --low-memory was found after this was decided: software, as with lowMemory.on above. */
      applyLowMemoryOption() {
        if (self.fallback || isSoftwareFlagged) { return; }
        self.boot = 0;
        self.why = 'software: low memory mode';
      },
      /** main/main_renderer.c MainRenderer_Publish. */
      report(kind, picked) {
        if (kind === active && !picked) { return; }
        active = kind;
        /* Not low memory mode's: the one before it is back when it is off. */
        if (!lowMemory.on) { write(ACTIVE_KEY, String(kind)); }
        /* A pick the player made (not the page's own fallback request). */
        if (picked && !pageAsked && self.fallback) {
          self.fallback = null;
          write(FALLBACK_KEY, null);
          log('torirs: renderer fallback cleared: a renderer was picked in settings');
        }
        pageAsked = false;
        if (window.ToriRS_Telemetry) {
          window.ToriRS_Telemetry.record('renderer_active', { kind, picked: !!picked });
        }
      },
      /** A GPU renderer failed: remember it, and go to software now if the
       *  client is still able to. Nothing to do when software is running. */
      failed(reason, switchNow) {
        if (!GPU[active]) { return false; }
        self.fallback = { kind: active, why: reason, at: Date.now() };
        write(FALLBACK_KEY, JSON.stringify(self.fallback));
        log(`torirs: renderer ${GPU[active]} failed (${reason}); falling back to software now, ` +
            `next boot ${GPU[STEP[active]] || 'software'}`, true);
        if (window.ToriRS_Telemetry) {
          window.ToriRS_Telemetry.record('renderer_fallback', { kind: active, why: reason, now: !!switchNow }, true);
        }
        if (switchNow && typeof Module._torirs_web_renderer_request === 'function') {
          pageAsked = true;
          try { Module._torirs_web_renderer_request(1); } catch (err) { pageAsked = false; }
        }
        return true;
      },
    };
    return self;
  })();
  window.torirsRendererActive = (kind, picked) => rendererMemory.report(kind, picked);

  /*
   * The heap, reserved once, at the size the renderer needs.
   *
   * Made HERE, because growing is what a tablet cannot do: Safari grows a
   * wasm memory by making a new block and copying, so the old and the new
   * are both resident for the copy. A 2 GB iPad was killed in a 464 -> 557
   * MB grow and refused the next two (2026-11-16). Pages nobody has written
   * cost nothing, so this is address space, not footprint.
   *
   * HOW MUCH is the revision's: RevConfig `[memory]` (src/revconfig/
   * revconfig.h struct RevConfigMemoryItem), read from the manifest's
   * RevConfig INIs before the module exists -- which is why this waits on
   * boot.gather() and why torirs.js is loaded only after it (torirsModuleReady
   * below). An OldSchool world states 512 / 640 / 384 (its measured peaks:
   * logs/taskq/heap512/BUDGET_NOTES.md, logs/taskq/painter_nocopy/NOTES.md); a
   * 2004 world far less. A boot whose RevConfig states no `[memory]` does not
   * start -- the client itself would abort (RevConfigProfile_RequireMemory).
   *
   *   software, every WebGL2 renderer   heap_mb, then heap_mb_min
   *   WebGL1, WebGL1 z-buffer           heap_mb_webgl1, heap_mb, heap_mb_min
   *     (they keep a CPU copy of the world)
   *
   * The first size the browser grants is used; when it grants none the
   * module makes its own (its link-time 256 MB). Growth past the reservation
   * stays allowed.
   *
   * The renderer is rendererMemory's: the command line's, else the one last
   * run here; in low memory mode it is software. A renderer picked mid-session
   * runs in the heap this boot made, which grows if it must; the next boot
   * makes the right one.
   *
   * ?heapmax=<MB> caps how far the heap may grow (the module allows 4 GB):
   * how a test finds what a phone-sized heap runs out of first, without a
   * build of its own.
   * ?heap=<MB> names the size outright (256 or more: the module's memory
   * import asks for its link-time INITIAL_MEMORY at least).
   * Needs a module linked with -sIMPORTED_MEMORY (platform.mk); an older
   * cached one ignores Module.wasmMemory and nothing is lost but the try.
   */
  const heapReserve = { mb: 0, why: '', refused: null, memory: null };
  const heapReady = (async () => {
    const PAGES_PER_MB = 16;
    await boot.gather();
    /* A page told its JS5 endpoint (the editor page: ?js5_url=) reads a
     * dat2 cache: its socket, handshake and the master index -- which the
     * first reference table read waits for (torirs_js5.js referenceServed) --
     * are asked now, while the module starts, not a few round trips into
     * main(). The revision is the manifest's, known from here on. */
    if (params.get('js5_url')) {
      const started = bootStart ? await bootStart : null;
      const master = started && started.js5_master;
      try {
        if (master && master.revision === js5Revision()) {
          /* Handed over with the boot: a warm boot checks what it holds
           * without opening the socket at all. */
          const raw = atob(master.b64);
          const bytes = new Uint8Array(raw.length);
          for (let i = 0; i < raw.length; i++) { bytes[i] = raw.charCodeAt(i); }
          js5Producer().seedMaster(bytes);
          /* The socket is still opened now, as an unseeded boot's master
           * request opens it: a cold database fills over it at once, and on
           * a near link its handshake is free beside the module's start. */
          js5Producer().ready().catch(() => null);
        } else {
          js5Producer().masterIndex().catch(() => null);
        }
      } catch (err) { /* the read itself will say */ }
    }
    /* The groups and files an earlier boot of this manifest read, all asked
     * now (the cache key is the manifest's, known from here on). */
    bootReadsList.then(list => {
      /* Not in a browser that already holds them: a boot here reached its
       * first scene before (bootReadsReport), and asking for every listed
       * group's presence would only make its reads queue behind the scans. */
      if (bootReadsHeld()) { return; }
      /* Only over a slow link: on a near one the boot's own reads cost a few
       * milliseconds each, and asking hundreds more at once only competes
       * with them (the round trip is the boot request's own: its answer
       * came before this). */
      const rtt = bootRequestRttMs();
      if (rtt < BOOT_READS_MIN_RTT_MS) { return; }
      if (list && Module.torirsHostIO && typeof Module.torirsHostIO.prefetchBoot === 'function') {
        const asked = Module.torirsHostIO.prefetchBoot(list);
        if (asked) { log(`torirs: asked ${asked} boot read(s) ahead, as an earlier boot of this manifest made them`); }
      }
    });
    /* The editor server's ping too (editorDaemonBoot): one round trip that
     * main() used to wait for after the module was up. */
    if (!bootStart && editorManifest && !editorView.socketUrl && args.indexOf('--maped') < 0) {
      editorEarlyPing = fetch(`${window.torirsMapedProxyBase}/ping?port=${editorPort}`, { cache: 'no-store' });
      editorEarlyPing.catch(() => null);
    }
    /* The option turns the mode on in the client whatever the player chose
     * (main_args.c), so the page has to know it as on too: for the heap, and so
     * that the software renderer is not kept as the player's (report above). */
    if (boot.hasLowMemoryOption && !lowMemory.on) {
      Object.assign(lowMemory, { on: true, why: '--low-memory', source: 'option' });
      rendererMemory.applyLowMemoryOption();
    }
    const memory = boot.memory(lowMemory.on);
    heapReserve.memory = memory;
    const unstated = Object.keys(memory).filter(key => memory[key] === null);
    if (unstated.length) {
      const line = `torirs: this boot's RevConfig states no [memory] ${unstated.join(', ')} ` +
        `(cache INI ${boot.sourceCache || '(none)'}, ui INI ${boot.sourceUi || '(none)'}, ` +
        `manifest ${boot.manifestPath || '(none)'}) -- not starting`;
      log(line, true);
      haltedStatus = line;
      setStatus(line);
      bootFailed('config', line);
      return false;
    }
    const forced = parseInt(params.get('heap') || '', 10);
    const heapMaxMb = parseInt(params.get('heapmax') || '', 10) || 0;
    const kind = rendererMemory.boot;
    const budget = [memory.heap_mb, memory.heap_mb_min];
    const webgl1 = [memory.heap_mb_webgl1, memory.heap_mb, memory.heap_mb_min];
    let ladder = budget;
    let why = 'software';
    if (forced >= 256) { ladder = [forced]; why = '?heap'; }
    else if (kind === 7 || kind === 8 || kind === 15 || kind === 17) { ladder = budget; why = rendererMemory.name(kind); }
    else if (kind === 9 || kind === 10) { ladder = webgl1; why = rendererMemory.name(kind); }
    /* The module's memory import asks for its link-time INITIAL_MEMORY at
     * least (platform.mk -sINITIAL_MEMORY): a smaller memory is a LinkError at
     * instantiation, not a fallback. Raised to it, and said. */
    const MODULE_MIN_MB = 256;
    if (ladder.some(mb => mb < MODULE_MIN_MB)) {
      log(`torirs: [memory] asks for ${ladder.join('/')} MB; the module needs ${MODULE_MIN_MB} at least`, true);
      ladder = ladder.map(mb => Math.max(mb, MODULE_MIN_MB));
    }
    ladder = ladder.filter((mb, i) => ladder.indexOf(mb) === i);
    heapReserve.why = why;
    for (let i = 0; i < ladder.length; i++) {
      try {
        Module.wasmMemory = new WebAssembly.Memory({
          initial: ladder[i] * PAGES_PER_MB,
          maximum: heapMaxMb >= ladder[i] ? heapMaxMb * PAGES_PER_MB : 65536,
        });
        heapReserve.mb = ladder[i];
        return true;
      } catch (err) {
        heapReserve.refused = `${ladder[i]} MB: ${err && err.message}`;
      }
    }
    return true;
  })().catch(err => {
    log(`torirs: boot files could not be read before the module -- ${err && err.message}`, true);
    return true;
  });
  /* The loaders (index.html, compat.html) start torirs.js when this says
   * true: the heap above has to be the module's before the module runs. */
  window.torirsModuleReady = heapReady;

  /*
   * A client that aborted is a frozen picture: the wasm will never run
   * another frame. So the page reloads, and the reload comes back to the
   * same session (createResumeSession). When a GPU renderer was running, it
   * is recorded as failed first, so the reload starts on software.
   *
   * At most twice in five minutes: a client that aborts on every boot must
   * end as a page that says so, not as a loop.
   */
  function abortRecover(what) {
    const KEY = 'torirs.abort_reloads';
    const WINDOW_MS = 5 * 60 * 1000;
    rendererMemory.failed('the client aborted', false);
    let recent = [];
    try { recent = JSON.parse(window.localStorage.getItem(KEY) || '[]'); } catch (err) { recent = []; }
    const now = Date.now();
    recent = recent.filter(at => now - at < WINDOW_MS);
    if (recent.length >= 2) {
      haltedStatus = 'The client stopped and has already reloaded twice. Reload the page to try again.';
      setStatus(haltedStatus);
      log(`torirs: aborted (${what}); not reloading again`, true);
      return;
    }
    recent.push(now);
    try { window.localStorage.setItem(KEY, JSON.stringify(recent)); } catch (err) { /* reload anyway */ }
    haltedStatus = 'The client stopped. Reloading\u2026';
    setStatus(haltedStatus);
    log(`torirs: aborted (${what}); reloading`, true);
    /* A moment for the black box to post what it holds. */
    setTimeout(() => { window.location.reload(); }, 1500);
  }

  Module.arguments = args;
  /* The black box (torirs_telemetry.js, absent under ?telemetry=0): what this
   * boot was asked to run, how big its heap is, and how it died if it did. */
  const telemetry = window.ToriRS_Telemetry || null;
  if (telemetry) {
    telemetry.setArgs(redactArgs(args));
  }
  if (telemetry) heapReady.then(() => {
    /* `source`: why it is on or off, as one word (lowMemoryDecide): url,
     * user_on, user_off, declined (the device check suggested it, the player
     * said no), previous_death, option (--low-memory), default. */
    telemetry.record('mem_class', { low_memory: lowMemory.on, why: lowMemory.why,
      source: lowMemory.source, user: lowMemory.user, user_suggested: lowMemory.suggested,
      device_memory_gb: window.navigator.deviceMemory || null,
      previous_death: telemetry.previousDeath, previous_death_detail: telemetry.previousDeathDetail,
      sticky_why: lowMemory.sticky ? lowMemory.sticky.why : null,
      sticky_at: lowMemory.sticky ? lowMemory.sticky.at : null,
      sticky_clean: lowMemory.sticky ? lowMemory.sticky.clean : null, heap_reserved_mb: heapReserve.mb,
      heap_why: heapReserve.why, heap_refused: heapReserve.refused,
      renderer_boot: rendererMemory.boot, renderer_why: rendererMemory.why,
      renderer_fallback: rendererMemory.fallback });
  });
  Module.onAbort = what => {
    if (telemetry) {
      telemetry.record('wasm_abort', { what: String(what) }, true);
      /* What held the heap when it died. The tree is a few small mallocs, so
       * it usually still works after a large one was refused. */
      telemetry.memTreeNow('abort');
    }
    abortRecover(String(what));
  };
  /* The client's own events reach the black box through window.__torirs_tel
   * (platform_web_telemetry.c). Two of them are a renderer failing: the GL
   * refused the world's buffer, or the renderer found itself drawing black
   * (gpu_world_black); either way that renderer will draw no world. */
  /*
   * What a WebGL context loss does, decided (glLoss below runs it; tested in
   * node: web/test/gl_loss_decide_test.js). Pure: `state` in (null for a new
   * session), `{ state, action }` out. Events:
   *   lost      the canvas being drawn to lost its context
   *   tick      time passed while lost; visibleMs of it with the tab visible
   *   restored  the browser gave the context back
   *   reported  the client reports running a renderer: gpu (a GPU kind or
   *             not), activeGpu (whether the one it ran before was)
   * Actions: pause (no surface: torirs_web_gl_lost(1)), resume (surface back:
   * the client re-bakes its renderer as itself), fail (a renderer failure,
   * rendererMemory.failed(reason, switchNow)), none.
   */
  function glLossDecide(state, ev) {
    const RESTORE_DEADLINE_MS = 15000;
    const QUICK_MS = 60000;
    const QUICK_LIMIT = 2;
    const REBAKE_WATCH_MS = 10000;
    const s = Object.assign({ lost: false, failing: false, losses: 0, restores: 0, quick: 0,
      restoredAt: null, waited: 0, rebakeUntil: null }, state || {});
    const none = { k: 'none' };
    if (ev.k === 'lost') {
      if (s.lost || s.failing) { return { state: s, action: none }; }
      s.lost = true;
      s.losses++;
      s.waited = 0;
      if (s.restoredAt !== null && ev.now - s.restoredAt < QUICK_MS) { s.quick++; }
      if (s.quick >= QUICK_LIMIT) {
        s.failing = true;
        const reason = `its WebGL context was lost again within ${QUICK_MS / 1000} s of a restore, ${s.quick} times`;
        return { state: s, action: { k: 'fail', reason, switchNow: true, log: `${reason}; that is a renderer failure` } };
      }
      return { state: s, action: { k: 'pause', log: `lost (${s.losses} this session); ${ev.renderer || 'the renderer'} paused until the browser restores it` } };
    }
    if (ev.k === 'tick') {
      if (!s.lost || s.failing) { return { state: s, action: none }; }
      s.waited += ev.visibleMs;
      if (s.waited < RESTORE_DEADLINE_MS) { return { state: s, action: none }; }
      s.failing = true;
      const reason = `its WebGL context was lost and not restored in ${RESTORE_DEADLINE_MS / 1000} s`;
      return { state: s, action: { k: 'fail', reason, switchNow: true, log: `${reason}; that is a renderer failure` } };
    }
    if (ev.k === 'restored') {
      if (!s.lost || s.failing) { return { state: s, action: none }; }
      s.lost = false;
      s.restores++;
      s.restoredAt = ev.now;
      s.rebakeUntil = ev.now + REBAKE_WATCH_MS;
      return { state: s, action: { k: 'resume', log: `restored; ${ev.renderer || 'the renderer'} re-made on a fresh canvas` } };
    }
    if (ev.k === 'reported') {
      if (ev.gpu) { return { state: s, action: none }; }
      /* The failure's switch to software has happened: a surface again. */
      if (s.failing) {
        s.failing = false;
        s.lost = false;
        return { state: s, action: { k: 'resume' } };
      }
      /* The re-bake could not start the renderer again and the client went
       * to software on its own (MainRenderer_Rebake): that one is a failure. */
      if (s.rebakeUntil !== null && ev.now < s.rebakeUntil && ev.activeGpu) {
        s.rebakeUntil = null;
        const reason = 'its WebGL context came back but the renderer would not start again';
        return { state: s, action: { k: 'fail', reason, switchNow: false, log: reason } };
      }
      return { state: s, action: none };
    }
    return { state: s, action: none };
  }

  /*
   * A lost WebGL context is survived, not failed.
   *
   * Browsers lose contexts routinely: the GPU process restarts, a driver
   * resets, a phone backgrounds the tab, a page holds too many contexts. Each
   * of those used to end the GPU renderer for this session and the next ones
   * (THE RULE above) although nothing was wrong with it. Now:
   *   - lost (webglcontextlost on the canvas being drawn to): preventDefault,
   *     which is how a page asks the browser to give the context back, and tell
   *     the client it has no surface (torirs_web_gl_lost(1)): the world, the
   *     network and the UI run on, nothing is drawn;
   *   - restored (webglcontextrestored): tell the client the surface is back.
   *     Its first frame restarts the SAME renderer on a fresh canvas -- every
   *     program, buffer, texture and vertex array made again -- and replays the
   *     scene into it (main_renderer.c MainRenderer_Rebake);
   *   - it is a renderer failure, and goes to rendererMemory.failed like any
   *     other, only when the context is not back after RESTORE_DEADLINE_MS of
   *     the tab being visible (a hidden tab is given its context back when it
   *     is shown again), when the renderer will not start again on the
   *     restored GPU, or when the context is lost again within QUICK_MS of a
   *     restore twice in a session (a GPU that keeps falling over under it).
   * While the context is lost the GL reports every allocation and every draw
   * as failed; those reports are the loss, not the renderer's own failures,
   * and are not counted (__torirs_tel below).
   */
  const glLoss = (() => {
    const tell = lost => {
      if (typeof Module._torirs_web_gl_lost === 'function') { Module._torirs_web_gl_lost(lost ? 1 : 0); }
    };
    let state = glLossDecide(null, { k: 'init' }).state;
    let timer = null;
    let last = 0;
    const self = {};
    Object.defineProperty(self, 'state', { get: () => state });
    const stopTimer = () => { if (timer) { clearInterval(timer); timer = null; } };
    /* One event through the decision, and what it says to do. */
    const step = ev => {
      const out = glLossDecide(state, ev);
      state = out.state;
      const act = out.action;
      if (act.log) { log(`torirs: webgl context: ${act.log}`, true); }
      if (act.k === 'pause') {
        tell(true);
        last = ev.now;
        stopTimer();
        timer = setInterval(() => {
          const at = performance.now();
          const visibleMs = document.visibilityState === 'visible' ? at - last : 0;
          last = at;
          step({ k: 'tick', now: at, visibleMs });
        }, 250);
      } else if (act.k === 'resume') {
        stopTimer();
        tell(false);
      } else if (act.k === 'fail') {
        stopTimer();
        /* Still no surface until the client reports the software renderer it
         * switches to ('reported'): a GPU renderer re-baked onto a fresh
         * canvas first would be the renderer this gives up on. Nothing to
         * switch from when software already runs. */
        if (!rendererMemory.failed(act.reason, act.switchNow)) { step({ k: 'reported', now: ev.now, gpu: false, activeGpu: false }); }
      }
    };
    self.onLost = () => {
      step({ k: 'lost', now: performance.now(), renderer: rendererMemory.name(rendererMemory.active()) });
    };
    self.onRestored = () => {
      step({ k: 'restored', now: performance.now(), renderer: rendererMemory.name(rendererMemory.active()) });
    };
    /** What the client reports running (main_renderer.c MainRenderer_Publish),
     *  before rendererMemory hears it. */
    self.reported = kind => {
      step({ k: 'reported', now: performance.now(), gpu: rendererMemory.isGpu(kind),
        activeGpu: rendererMemory.isGpu(rendererMemory.active()) });
    };
    /** Is a GL failure report the loss's? The event arrives after the GL has
     *  already started failing, so the context is asked too. */
    self.explains = () => {
      if (state.lost || state.failing) { return true; }
      try {
        return typeof GL !== 'undefined' && !!GL.currentContext && GL.currentContext.GLctx.isContextLost();
      } catch (err) { return false; }
    };
    return self;
  })();
  {
    const report = window.torirsRendererActive;
    window.torirsRendererActive = (kind, picked) => { glLoss.reported(kind); report(kind, picked); };
  }
  {
    const tel = window.__torirs_tel;
    /* A refused world buffer is first answered by the renderer carrying on in
     * less GPU memory (platform_sdl2.c torirs_web_gpu_degrade: re-made as
     * itself holding one world build); the refusals the old renderer reports
     * until the re-bake has run are that same one. Only a refusal by the
     * re-made renderer fails it. */
    const DEGRADE_SETTLE_MS = 3000;
    let degradedAt = 0;
    window.__torirs_tel = (kind, detail) => {
      if (typeof tel === 'function') { tel(kind, detail); }
      if (kind === 'gpu_world_alloc' && /"ok":0/.test(String(detail)) && !glLoss.explains()) {
        const at = performance.now();
        if (degradedAt && at - degradedAt < DEGRADE_SETTLE_MS) {
          /* the old renderer, until the re-bake */
        } else if (!degradedAt && typeof Module._torirs_web_gpu_degrade === 'function' && Module._torirs_web_gpu_degrade()) {
          degradedAt = at;
          log(`torirs: the GL refused a world buffer (${String(detail).slice(0, 120)}); ` +
              `${rendererMemory.name(rendererMemory.active())} carries on holding one world build`, true);
          if (window.ToriRS_Telemetry) { window.ToriRS_Telemetry.record('gpu_degrade', { kind: rendererMemory.active() }, true); }
        } else {
          rendererMemory.failed('the GL refused the world buffer', true);
        }
      }
      /* The renderer saw itself draw a black canvas (core/trspk_world_watch.h):
       * a whole world it drew nothing of, or frames of nothing at all. */
      if (kind === 'gpu_world_black' && !glLoss.explains()) {
        rendererMemory.failed('it drew a black canvas: ' + String(detail).slice(0, 200), true);
      }
    };
  }
  // Without this a lost WebGL context fails silently and the page just stops
  // painting, which looks exactly like a hung client.
  const watchContextLoss = canvas => {
    canvas.addEventListener('webglcontextlost', e => {
      e.preventDefault();
      /* Only the canvas being drawn to: a switch or a re-bake leaves the old
       * one behind, and what happens to it afterwards is nobody's concern. */
      if (e.target === Module.canvas) { glLoss.onLost(); }
      else { log('webgl context lost on a canvas no longer drawn to', false); }
    }, false);
    canvas.addEventListener('webglcontextrestored', e => {
      if (e.target === Module.canvas) { glLoss.onRestored(); }
    }, false);
    return canvas;
  };
  window.torirsGlLoss = glLoss;
  Module.canvas = watchContextLoss(document.getElementById('canvas'));
  // A renderer switch replaces the element (platform_sdl2.c web_canvas_replace).
  window.addEventListener('torirs-canvas-replaced', e => { watchContextLoss(e.detail.canvas); });

  Module.print = text => { log(text, false); };
  Module.printErr = text => { log(text, true); };

  /* The environment, which is all preRun is for here: it runs before
   * initRuntime, so nothing in it may call into wasm, and the one flag that
   * used to live here had to move -- see Module.noInitialRun above. */
  Module.preRun = [() => {
    if (lowMemory.on) { ENV.TORIRS_LOW_MEMORY = '1'; }
    /* The Status page's "Memory class" row says why (client_settings.c). */
    ENV.TORIRS_LOW_MEMORY_WHY = lowMemory.why.slice(0, 48);
    if (moduleTag) { ENV.TORIRS_MODULE_TAG = moduleTag; }
    /* The device check's OK (torirs_devicecheck.js), for app_boot.c to store
     * as the Limit Framerate and renderer picks. The renderer only when its
     * flag is the one booting: a command-line flag outranks the check. */
    const choice = window.torirsDeviceChoice;
    if (choice && Number.isInteger(choice.fps)) { ENV.TORIRS_DEVICE_CHECK_FPS = String(choice.fps); }
    if (choice && rendererMemory.checkedApplied) { ENV.TORIRS_DEVICE_CHECK_RENDERER = String(choice.renderer + 1); }
    /* The CPU score in tenths, for the device lock: the client reports it to
     * the server after login (app/app_device_lock.h). */
    if (choice && typeof choice.score === 'number') { ENV.TORIRS_DEVICE_SCORE = String(Math.round(choice.score * 10)); }
    /* Compatibility mode (compat.html): flat software raster, no plugins. */
    if (choice && choice.compat) { ENV.TORIRS_COMPAT = '1'; }
    /* ?telemetry=0: the client's own telemetry off too, not only the black
     * box's posts -- the runtime master (src/telemetry/telemetry.h). An
     * ?env=TORIRS_TELEMETRY=... below still has the last word. */
    if (params.get('telemetry') === '0') { ENV.TORIRS_TELEMETRY = '0'; }
    readEnv().forEach(pair => { ENV[pair[0]] = pair[1]; });
  }];

  /* Nothing to flush on the way out. Records are written straight through to
   * IndexedDB as they arrive (torirs_idb.js), so a tab that goes away loses
   * nothing -- which is what the write-behind batch used to risk. */

  /*
   * Everything measurable about this boot, in one object.
   *
   * The C side's marks and runner counters (torirs_telemetry_json), the
   * executor's counters (platform_web_io.js), the JS5 wire's and the
   * database writer's. tools/web/browser_probe.py --summary prints it; it
   * is also the thing to paste when a boot is slow, because it says WHICH
   * gap was slow rather than that the total was.
   */
  window.__torirs_telemetry = () => {
    let native = null;
    try {
      if (typeof Module._torirs_telemetry_json === 'function') {
        const ptr = Module._torirs_telemetry_json();
        native = JSON.parse(Module.UTF8ToString(ptr));
        Module._free(ptr);
      }
    } catch (err) { native = { error: String(err && err.message) }; }
    return {
      native,
      io: window.__torirs_io_telemetry || null,
      js5: js5Client ? js5Client.stats() : null,
      ondemand: onDemandClient ? onDemandClient.stats() : null,
      idb: window.ToriRS_IDB && window.ToriRS_IDB.writeStats ? window.ToriRS_IDB.writeStats() : null,
    };
  };

  /* This boot's reads, given to the service once the first scene is in (or
   * after a minute: a boot that never loads one still teaches what it read). */
  /* Below this round trip to the service the learned reads are not asked
   * ahead (bootReadsList above). */
  const BOOT_READS_MIN_RTT_MS = 60;
  /* The boot request's round trip (request sent to first byte back), from
   * the page's own resource timing; Infinity when it cannot say. */
  function bootRequestRttMs() {
    try {
      const entry = performance.getEntriesByType('resource').find(e => /\/boot-(start|reads)\b/.test(e.name));
      return entry && entry.responseStart > 0 ? entry.responseStart - entry.requestStart : Infinity;
    } catch (err) { return Infinity; }
  }
  let bootReadsReported = false;
  const bootReadsMark = () => `torirs.boot_reads|${cacheKey}|${bootReadsKey}`;
  function bootReadsHeld() {
    try { return !!window.localStorage.getItem(bootReadsMark()); } catch (err) { return false; }
  }
  function bootReadsReport() {
    try { window.localStorage.setItem(bootReadsMark(), String(Date.now())); } catch (err) { /* private mode */ }
    if (bootReadsReported || !bootReadsKey || !Module.torirsHostIO ||
        typeof Module.torirsHostIO.bootReadsTake !== 'function') { return; }
    bootReadsReported = true;
    const list = Module.torirsHostIO.bootReadsTake();
    if (!list.cache.length && !list.files.length) { return; }
    fetch(bootReadsUrl, { method: 'POST', cache: 'no-store', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(list) }).catch(() => null);
  }
  try {
    new PerformanceObserver((entries) => {
      if (entries.getEntries().some(e => e.name === 'torirs:world_loaded')) { setTimeout(bootReadsReport, 1000); }
    }).observe({ entryTypes: ['mark'] });
  } catch (err) { /* no observer: the minute below */ }
  setTimeout(bootReadsReport, 60000);

  Module.onRuntimeInitialized = () => {
    /* For a page that shows its own loading line (compat.html). */
    window.torirsRuntimeUp = true;
    /* Safari may hide no tab before it closes it. */
    window.addEventListener('pagehide', () => { Module._torirs_web_save_pending(); });
    log(`torirs: runtime up, cache in IndexedDB` +
        (cacheKey ? ` (${cacheKey})` : '') +
        `, js5 ${js5Url || `ws://${js5Host}:${js5Port}`}` +
        (gameWsUrl ? `, game ${gameWsUrl}` : ''));
    log(`torirs: argv ${JSON.stringify(redactArgs(args))}`);
    // Which cache the server has open. Changing the manifest in the URL
    // changes the client but not the server, and a client booting one
    // generation against another's cache just fails to decode anything —
    // so both halves say what they are, side by side, before that happens.
    fetch(statsUrl, { cache: 'no-store' })
      .then(r => r.ok ? r.text() : '')
      .then(text => {
        const match = /serving=(.*?)\s+served=/.exec(text);
        if (match) { log(`torirs: io server has ${match[1]} open`); }
      })
      .catch(() => { /* older server, or none: not worth a message */ });
    if (telemetry) {
      telemetry.setHeapProvider(() => (Module.HEAPU8 ? Module.HEAPU8.buffer.byteLength : 0));
      if (typeof Module._torirs_mem_tree_json === 'function') {
        telemetry.setMemTreeProvider((walk) => {
          /* One walk of the allocator for both numbers: each of
           * torirs_heap_in_use and torirs_heap_peak walks every chunk
           * (10-16 ms on a grown heap), and this runs in a frame. */
          let used = null;
          let peak = null;
          if (!walk) {
            /* the tree alone: no walk of the allocator in this frame */
          } else if (typeof Module._torirs_heap_measure === 'function') {
            used = Module._torirs_heap_measure();
            peak = Module._torirs_heap_peak_measured();
          } else {
            used = typeof Module._torirs_heap_in_use === 'function' ? Module._torirs_heap_in_use() : null;
            peak = typeof Module._torirs_heap_peak === 'function' ? Module._torirs_heap_peak() : null;
          }
          const ptr = Module._torirs_mem_tree_json();
          try { return { used, peak, tree: JSON.parse(Module.UTF8ToString(ptr)) }; } finally { Module._free(ptr); }
        });
      }
      log(`torirs: telemetry session ${telemetry.sid}`);
      log(`torirs: memory ${lowMemory.on ? 'low' : 'normal'} (${lowMemory.why}), heap ` +
          (heapReserve.mb ? `${heapReserve.mb} MB reserved` : 'the module\'s own 256 MB') +
          ` (${heapReserve.why})`);
      if (rendererMemory.fallback) {
        log(`torirs: renderer ${rendererMemory.why}`, true);
        rendererNotice(rendererMemory);
      }
    }
    installMemtraceButton();
    window.requestAnimationFrame(hostFrame);
    // The runtime is up, so native calls are legal — and main() has not run,
    // because preRun set noInitialRun. This is the window the barrier needs.
    clientBoot.start();
  };

  // ------------------------------------------------------------------ memtrace
  //
  // MEMTRACE=1 builds only. The page never exits, so nothing ever runs the
  // tracer's atexit flush — the button *is* the flush, and because flushing
  // closes the trace file, it also ends recording for the session. That is why
  // this is a deliberate click and not something wired to beforeunload.
  //
  // The controls stay hidden on an untraced build rather than erroring when
  // pressed, so the page looks the same as it always did unless the tracer is
  // actually linked in.

  // Flush once, then read the bytes out of MEMFS. Repeat presses re-read the
  // same closed file instead of flushing again (which would be a no-op anyway).
  let memtraceBytes = null;

  function memtraceRead() {
    if (memtraceBytes) { return memtraceBytes; }
    Module._torirs_memtrace_web_flush();
    // UTF8ToString is not in EXPORTED_RUNTIME_METHODS; HEAPU8 is, and the path
    // is plain ASCII, so read the C string out of the heap directly.
    let addr = Module._torirs_memtrace_web_path();
    let path = '';
    while (Module.HEAPU8[addr]) { path += String.fromCharCode(Module.HEAPU8[addr++]); }
    memtraceBytes = Module.FS.readFile(path);
    log(`memtrace: flushed ${memtraceBytes.length} bytes from ${path} (recording has stopped)`);
    return memtraceBytes;
  }

  // Hand the trace to viewer.html in a new tab.
  //
  // The bytes go over postMessage as a transferable ArrayBuffer rather than
  // through a URL or storage: a trace is tens to hundreds of MB, which no query
  // string or localStorage will hold, and transferring costs no copy. The
  // viewer announces itself with 'memtrace-ready' and confirms with
  // 'memtrace-acked'; the retry loop covers the case where it finished loading
  // before this tab attached its listener.
  function memtraceOpenViewer() {
    let bytes;
    try {
      bytes = memtraceRead();
    } catch (e) {
      log(`memtrace: cannot read the trace — ${e}`, true);
      return;
    }

    const viewer = window.open('./viewer.html', '_blank');
    if (!viewer) {
      log('memtrace: the viewer tab was blocked — allow popups for this site, ' +
          'or use "save .bin" and open viewer.html by hand', true);
      return;
    }

    const origin = window.location.origin;
    let acked = false;
    let retries = 0;
    let timer = null;

    function send() {
      if (acked) { return; }
      // A transfer neuters the buffer, so each attempt sends its own copy —
      // otherwise a retry would post an empty one.
      const copy = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
      try {
        viewer.postMessage({ type: 'memtrace-bytes', buffer: copy }, origin, [copy]);
      } catch (e) {
        /* viewer not ready yet; the retry below covers it */
      }
    }

    function onMessage(ev) {
      if (ev.source !== viewer || ev.origin !== origin || !ev.data) { return; }
      if (ev.data.type === 'memtrace-ready') {
        send();
      } else if (ev.data.type === 'memtrace-acked') {
        acked = true;
        window.clearInterval(timer);
        window.removeEventListener('message', onMessage);
        log('memtrace: viewer loaded the trace');
      }
    }

    window.addEventListener('message', onMessage);
    timer = window.setInterval(() => {
      if (acked) { return; }
      send();
      if (++retries >= 20) {
        window.clearInterval(timer);
        window.removeEventListener('message', onMessage);
        log('memtrace: the viewer never acknowledged the trace — is ' +
            'viewer.html served next to this page?', true);
      }
    }, 100);
    send();
  }

  function memtraceDownload() {
    let bytes;
    try {
      bytes = memtraceRead();
    } catch (e) {
      log(`memtrace: cannot read the trace — ${e}`, true);
      return;
    }
    const url = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = 'memtrace.bin';
    link.click();
    URL.revokeObjectURL(url);
    log('memtrace: saved memtrace.bin — summarize with ' +
        'python3 tools/memtrace/summarize.py memtrace.bin');
  }

  function installMemtraceButton() {
    const controls = document.getElementById('memtrace');
    if (!controls) { return; }
    if (typeof Module._torirs_memtrace_web_flush !== 'function'
        || typeof Module._torirs_memtrace_web_path !== 'function'
        || !Module.FS) {
      return; // not a MEMTRACE build — leave the controls hidden
    }
    document.getElementById('btn-memtrace-view').onclick = memtraceOpenViewer;
    document.getElementById('btn-memtrace-download').onclick = memtraceDownload;
    controls.hidden = false;
    // The same two on the plugin chrome's rail (platform_web_items.c).
    globalThis.torirsMemtrace = { view: memtraceOpenViewer, save: memtraceDownload };
    log('memtrace: heap tracing is on — "heap profile" opens the viewer');
  }

  // ------------------------------------------------------------- editor views

  /*
   * "Spawn view": open a new view tab of this editor session (design #windows:
   * a page cannot start a process, so on the web a view is a tab). Called
   * from C (editor/editor_view.c EditorView_AppSpawn, through
   * torirs_editor_view_spawn for the header button) with the pose as
   * x,z,level,yaw,pitch,zoom, the Client id, and this boot's own maped
   * address for a page that was not given one in its query.
   */
  window.torirsSpawnEditorView = (camera, group, fallbackMaped, panel) => {
    const maped = params.get('maped') || editorMapedArg || editorView.socketUrl ||
      (Module.websocket && Module.websocket.url) || fallbackMaped;
    if (!maped) {
      log('editor view: this page does not know its torirsmaped address (maped=)', true);
      return false;
    }
    const at = args.indexOf('--manifest');
    const manifest = at >= 0 && at + 1 < args.length ? args[at + 1] : null;
    const tab = window.open(
      editorViewUrl(window.location.href, params, manifest, maped, group, camera, panel), '_blank');
    if (!tab) {
      log('editor view: the view tab was blocked -- allow popups for this site', true);
      return false;
    }
    log(`editor view: opened a ${panel ? `${panel} panel` : 'view'} of Client ${group || '(new)'}` +
        (camera ? ` at ${camera}` : ''));
    return true;
  };

  /* The header button: shown on an editor boot that talks to a daemon (the
   * only kind a second tab can join). C picks the pose and the Client; a
   * build without the export falls back to the page's own group= and no pose. */
  function installEditorViewButton() {
    const controls = document.getElementById('editorview');
    const mapedBoot = args.indexOf('--maped') >= 0 || params.has('maped');
    if (!controls || !mapedBoot) { return; }
    document.getElementById('btn-spawn-view').onclick = () => {
      if (typeof Module._torirs_editor_view_spawn === 'function') {
        if (!Module._torirs_editor_view_spawn()) {
          log('editor view: no editor session in this tab to open a view of', true);
        }
        return;
      }
      window.torirsSpawnEditorView('', params.get('group'), null);
    };
    controls.hidden = false;
  }

  if (editorView.error) { log(`torirs: ${editorView.error}`, true); }
  installEditorViewButton();

  Module.setStatus = text => { if (text) { setStatus(text); } };
})();
