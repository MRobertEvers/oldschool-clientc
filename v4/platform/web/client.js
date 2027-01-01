/*
 * The page: it makes the heap, brings the files that startup reads by name, and starts the client.
 *
 *     ?manifest=manifests/x.ini     what is played
 *     &ws=wss://host/path           where its server is, if not where the manifest says; the cache
 *                                   comes from there too, or from &js5=...
 *     &arg=--renderer&arg=soft      the command line, and &env=NAME=VALUE; both may repeat
 *     &lowmem=1 or 0                low_memory.js
 *     &devicecheck=1 or 0, &compat=1 or 0      device_check.js
 */
'use strict';

const page = {
  asked: new URLSearchParams(location.search),
  words: document.getElementById('words'),

  say(text) {
    this.words.textContent = text;
    this.words.hidden = !text;
  },

  /* A bar over the picture, with something that the player can do about it. The page starts again then. */
  notice(text, action, act) {
    const bar = document.getElementById('notice');
    const button = (words, onclick) => bar.append(Object.assign(document.createElement('button'), { textContent: words, onclick }));

    bar.textContent = `${text} `;
    button(action, () => {
      act();
      location.reload();
    });
    button('\u00d7', () => { bar.hidden = true; });
    bar.hidden = false;
  },
};

/* As large as a renderer is known to need: to grow a heap a browser may need the old one and the new
 * one for a moment, and a phone has not got both. It grows if it must, and never shrinks. A phone's
 * GPU renderer begins with more for that reason (v3's numbers). heap_most is a test's. */
function makeHeap(isSoftware, notes) {
  const pages = (megabytes) => megabytes * 16;
  const first = Number(page.asked.get('heap')) || (torirsMobileDevice.mobile && !isSoftware ? 512 : 256);
  const most = Number(page.asked.get('heap_most')) || 4096;

  for (let megabytes = first; ; megabytes = Math.max(128, megabytes - 128))
    try {
      const heap = new WebAssembly.Memory({ initial: pages(megabytes), maximum: pages(Math.max(most, megabytes)) });
      notes.watchHeap(heap);
      return heap;
    } catch (error) {
      if (megabytes <= 128) throw new Error('This browser has not enough memory for the game.');
      notes.put({ refused: true });
    }
}

/* It cannot go on: what it had in its memory is not to be trusted. */
function offerRestart(why, notes, memory, lowMemory) {
  const again = (words, before) => {
    const button = document.createElement('button');

    button.textContent = words;
    button.onclick = () => {
      before();
      location.reload();
    };
    page.words.append(button);
  };

  const isMemory = LowMemory.isOutOfMemory(why);

  notes.put({ end: why });
  memory.failed('the client stopped', false);
  page.say(isMemory
    ? 'The game needed more memory than this browser gives it, and has stopped.'
    : `The game has stopped. ${why}`);
  if (isMemory && lowMemory.comesByItself) again('Start again in low memory mode', () => {});
  else if (memory.why && !lowMemory.on) again('Start again, without the graphics card', () => {});
  else {
    again('Start again', () => {});
    return;
  }
  again('Start again as before', () => {
    memory.forget();
    notes.forget();
  });
}

/* The manifest, and what it names: read by name before there is a game that could ask. The server
 * says which those are (serve.py). */
async function bringFiles(client, manifest) {
  const list = await (await fetch(`boot?manifest=${encodeURIComponent(manifest)}`)).json();

  await Promise.all(list.map(async (path) => {
    const reply = await fetch(`files/${path}`);
    if (!reply.ok) throw new Error(`${path}: ${reply.status}`);
    const bytes = new Uint8Array(await reply.arrayBuffer());
    client.FS.mkdirTree(`/${path.slice(0, path.lastIndexOf('/'))}`);
    client.FS.writeFile(`/${path}`, bytes);
  }));
}

/* A recorded session is the server (--replay). It is a test's, and on this machine alone. */
async function bringRecording(client) {
  const reply = await fetch('recording');

  if (!reply.ok) throw new Error('serve.py was given no --recording');
  client.FS.writeFile('/recording.bin', new Uint8Array(await reply.arrayBuffer()));
  page.asked.append('arg', '--replay');
  page.asked.append('arg', '/recording.bin');
}

/* The player's own settings, as far as they are read before there is a game: which renderer, and
 * whether the background thread is wanted (platform/config.c). The game reads them itself. They have
 * v3's names in v3's store: who has played with v3 on this site keeps them. What the server gives out
 * lies in the same store, in folders. */
async function bringSettings(client) {
  const names = (await ToriRS_IDB.fileKeysUnder('')).filter((name) => /^[^/]+\.ini$/.test(name));

  await Promise.all(names.map(async (name) => client.FS.writeFile(name, await ToriRS_IDB.fileGet(name))));
}

/* '1' or '0': what the address tells the client about low memory mode. undefined: nothing. */
function findToldLowMemory() {
  const variable = page.asked.getAll('env').filter((pair) => pair.startsWith('TORIRS_LOW_MEMORY=')).pop();

  if (page.asked.getAll('arg').includes('--low-memory')) return '1';
  return variable && variable.split('=')[1].charAt(0);
}

async function startClient() {
  const manifest = page.asked.get('manifest');
  const reads = new Reads();
  const notes = new SessionNotes();
  await notes.begin();
  const last = notes.ended.at(-1);
  const memory = new RendererMemory(notes);
  const chosen = await deviceCheck.ask(memory, LowMemory.findDeath(last));
  const lowMemory = new LowMemory(last, page.asked.get('lowmem'), findToldLowMemory()); /* it reads the answer */
  /* After the question: on a phone every tap asks for it. */
  const fullscreen = new Fullscreen(
    document.getElementById('fullscreen'), document.getElementById('fullscreen-hint'), torirsMobileDevice);
  const screen = new Screen(document.getElementById('canvas'), memory);
  /* What is asked for comes last, and wins. SDL would bring even the software renderer's picture to
   * the canvas with WebGL; with this it does without. */
  const environment = [
    ...(lowMemory.on ? [['TORIRS_LOW_MEMORY', '1']] : []),
    ...(chosen.flat ? [['TORIRS_COMPAT', '1']] : []),
    ...(lowMemory.on || chosen.flat ? [['SDL_RENDER_DRIVER', 'software']] : []),
    ...(chosen.score !== null ? [['TORIRS_DEVICE_SCORE', Math.max(1, Math.round(chosen.score * 10))]] : []), /* game/device_lock.h */
    ...(chosen.fps ? [['TORIRS_DEVICE_CHECK_FPS', chosen.fps]] : []),
    ...(chosen.renderer !== null ? [['TORIRS_DEVICE_CHECK_RENDERER', chosen.renderer + 1]] : []),
    ['TORIRS_LOW_MEMORY_WHY', lowMemory.why.slice(0, 48)], /* for the page "Status"; v3's name, and its length */
    ['TORIRS_AUTH_URL', location.origin], /* platform/account_server.h: a world with accounts has them where its page is */
    ...page.asked.getAll('env').map((pair) => pair.split(/=(.*)/s)),
  ];
  const server = page.asked.get('ws');
  const cache = page.asked.get('js5') || server;
  const keptSession = new KeptSession(`${manifest} ${server || ''}`);

  reads.manifestFolder = manifest ? manifest.slice(0, manifest.lastIndexOf('/') + 1) : '';
  reads.delayMs = Number(page.asked.get('js5_delay')) || 0;
  if (!manifest) throw new Error('no ?manifest=');
  if (cache) environment.push(['TORIRS_JS5_URL', cache]);
  if (torirsMobileDevice.mobile) environment.push(['TORIRS_REVCONFIG_PLATFORM', 'mobile']);
  page.say('Loading...');
  notes.put({});
  console.log(`low memory mode: ${lowMemory.on ? 'on' : 'off'} (${lowMemory.why})`);
  if (memory.why) environment.push(['TORIRS_RENDERER_FAILED', '1']);
  const client = await ToriRS4({
    canvas: screen.canvas,
    wasmMemory: makeHeap(
      lowMemory.on || chosen.flat || chosen.renderer === SOFTWARE || memory.why || page.asked.getAll('arg').includes('soft'), notes),
    reads,
    rendererMemory: memory,
    keptSession,
    fullscreen,
    torirsCredentialForm: (form) => loginFields.update(form), /* v3's window calls it so */
    websocket: server ? { url: server } : undefined, /* for emscripten, whose sockets these are */
    print: (line) => console.log(line),
    printErr: (line) => console.log(line),
    preRun: [(module) => environment.forEach(([name, value]) => { module.ENV[name] = value; })],
    onAbort: (why) => {
      if (window.torirs4) torirs4.frames.stop();
      offerRestart(String(why), notes, memory, lowMemory);
    },
  });
  window.Module = client; /* v3's files of the page call it so */
  notes.put({ build: client.torirsWorkerStamp });
  notes.hasPlayed = () => !!client._WebClient_HasPlayed();
  screen.setClient(client);
  await bringFiles(client, manifest);
  await bringSettings(client);
  if (page.asked.has('recording')) await bringRecording(client);
  const frames = new Frames(client);
  /* v3's worker library reads these: its thread opens the same store, and says when it answers. */
  reads.onCache = (store) => { client.torirsWorkerStore = store; };
  if (window.BroadcastChannel) { /* an old Safari has none: its thread does without the network, as v3's */
    const groups = `torirs4.groups.${Math.random().toString(36).slice(2)}`; /* this page's alone */
    client.torirsWorkerUrl = `torirs_worker.js?groups=${groups}`;
    reads.serveThread(new BroadcastChannel(groups));
  }
  reads.sumOf = (table, group) => client._WebClient_GetGroupChecksum(table, group) >>> 0;
  client.torirsWorkerLanded = () => frames.wake();
  reads.onAnswer = () => frames.wake();
  frames.onEnd = () => page.say('The client has ended.');
  window.torirs4 = { client, reads, frames, page, screen, notes, memory, lowMemory }; /* for whoever looks at it from the console */
  const typed = page.asked.getAll('arg');
  if (client.callMain(['--manifest', manifest, ...typed, ...await keptSession.findArguments(typed)]) !== 0)
    throw new Error('the client did not start; the console says why');
  page.say('');
  if (lowMemory.source === 'previous_death')
    page.notice('Low memory mode, because a session here ran out of memory.', 'Turn it off', () => {
      lowMemory.turnOff();
      memory.forget();
    });
  else if (memory.why && !lowMemory.on) memory.showNotice();
  memory.onFailed = () => {
    client._WebClient_GiveUpRenderer();
    memory.showNotice();
  };
  /* A page that goes is hidden first; but not every browser says both. */
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) client._WebClient_SaveChanges();
  });
  addEventListener('pagehide', () => client._WebClient_SaveChanges());
  frames.start();
}

if (deviceCheck.canRun) startClient().catch((error) => {
  console.error(error);
  if (!page.words.querySelector('button')) page.say(error.message); /* or it has been said */
});
