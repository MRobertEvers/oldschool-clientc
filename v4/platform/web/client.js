/*
 * The page: it makes the heap, brings the files that startup reads by name, and starts the client.
 *
 *     ?manifest=manifests/x.ini     what is played
 *     &ws=wss://host/path           where its server is, if not where the manifest says; the cache
 *                                   comes from there too, or from &js5=...
 *     &arg=--renderer&arg=soft      the command line, and &env=NAME=VALUE; both may repeat
 */
'use strict';

const page = {
  asked: new URLSearchParams(location.search),
  words: document.getElementById('words'),

  say(text) {
    this.words.textContent = text;
    this.words.hidden = !text;
  },
};

/* As large as a renderer is known to need: to grow a heap a browser may need the old one and the new
 * one for a moment, and a phone has not got both. It grows if it must, and never shrinks. A phone's
 * GPU renderer begins with more for that reason (v3's numbers). heap_most is a test's. */
function makeHeap(isSoftware) {
  const pages = (megabytes) => megabytes * 16;
  const first = Number(page.asked.get('heap')) || (torirsMobileDevice.mobile && !isSoftware ? 512 : 256);
  const most = Number(page.asked.get('heap_most')) || 4096;

  for (let megabytes = first; ; megabytes = Math.max(128, megabytes - 128))
    try {
      return new WebAssembly.Memory({ initial: pages(megabytes), maximum: pages(Math.max(most, megabytes)) });
    } catch (error) {
      if (megabytes <= 128) throw new Error('This browser has not enough memory for the game.');
    }
}

/* It cannot go on: what it had in its memory is not to be trusted. */
function offerRestart(why, memory) {
  const again = (words, before) => {
    const button = document.createElement('button');

    button.textContent = words;
    button.onclick = () => {
      before();
      location.reload();
    };
    page.words.append(button);
  };

  memory.failed('the client stopped', false);
  page.say(/OOM|memory|out of bounds/i.test(why)
    ? 'The game needed more memory than this browser gives it, and has stopped.'
    : `The game has stopped. ${why}`);
  if (!memory.why) {
    again('Start again', () => {});
    return;
  }
  again('Start again, without the graphics card', () => {});
  again('Start again as before', () => memory.forget());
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
 * whether the background thread is wanted (platform/config.c). The game reads them itself. */
async function bringSettings(client) {
  const names = (await ToriRS_IDB.fileKeysUnder('own/')).filter((name) => name.endsWith('.ini'));

  await Promise.all(names.map(async (name) => {
    const path = name.slice('own/'.length);
    const folder = path.slice(0, path.lastIndexOf('/'));
    if (folder) client.FS.mkdirTree(folder);
    client.FS.writeFile(path, await ToriRS_IDB.fileGet(name));
  }));
}

async function startClient() {
  const manifest = page.asked.get('manifest');
  const reads = new Reads();
  const memory = new RendererMemory();
  const screen = new Screen(document.getElementById('canvas'), memory);
  const environment = page.asked.getAll('env').map((pair) => pair.split(/=(.*)/s));
  const server = page.asked.get('ws');
  const cache = page.asked.get('js5') || server;

  reads.delayMs = Number(page.asked.get('js5_delay')) || 0;
  if (!manifest) throw new Error('no ?manifest=');
  if (cache) environment.push(['TORIRS_JS5_URL', cache]);
  if (torirsMobileDevice.mobile) environment.push(['TORIRS_REVCONFIG_PLATFORM', 'mobile']);
  page.say('Loading...');
  await memory.begin();
  if (memory.why) environment.push(['TORIRS_RENDERER_FAILED', '1']);
  const client = await ToriRS4({
    canvas: screen.canvas,
    wasmMemory: makeHeap(memory.why || page.asked.getAll('arg').includes('soft')),
    reads,
    rendererMemory: memory,
    websocket: server ? { url: server } : undefined, /* for emscripten, whose sockets these are */
    print: (line) => console.log(line),
    printErr: (line) => console.log(line),
    preRun: [(module) => environment.forEach(([name, value]) => { module.ENV[name] = value; })],
    onAbort: (why) => {
      if (window.torirs4) torirs4.frames.stop();
      offerRestart(String(why), memory);
    },
  });
  window.Module = client; /* v3's files of the page call it so */
  screen.setClient(client);
  await bringFiles(client, manifest);
  await bringSettings(client);
  if (page.asked.has('recording')) await bringRecording(client);
  const frames = new Frames(client);
  /* v3's worker library reads these: its thread opens the same store, and says when it answers. */
  reads.onCache = (store) => { client.torirsWorkerStore = store; };
  client.torirsWorkerLanded = () => frames.wake();
  reads.onAnswer = () => frames.wake();
  frames.onEnd = () => page.say('The client has ended.');
  window.torirs4 = { client, reads, frames, page, screen, memory }; /* for whoever looks at it from the console */
  if (client.callMain(['--manifest', manifest, ...page.asked.getAll('arg')]) !== 0)
    throw new Error('the client did not start; the console says why');
  page.say('');
  if (memory.why) memory.showNotice();
  memory.onFailed = () => {
    client._WebClient_GiveUpRenderer();
    memory.showNotice();
  };
  /* A page that goes is hidden first; but not every browser says both. */
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) client._WebClient_Save();
  });
  addEventListener('pagehide', () => client._WebClient_Save());
  frames.start();
}

startClient().catch((error) => {
  console.error(error);
  if (!page.words.querySelector('button')) page.say(error.message); /* or it has been said */
});
