/*
 * The check of the device, before the client starts: what this browser can do is measured in half a second, and the
 * player is asked for the renderer, the frame rate and low memory mode, with what suits it chosen already.
 *
 * It is v3's (src/web/torirs_devicecheck.js, whose head says how it came to be): the measurements, the advice, the panel
 * and the names in the storage are taken out of it at the build (device_check_rules.js, from_v3.py), so whoever has said
 * "Don't ask again" there is not asked here, and the site's Account page works for both. v4's own are the renderers that
 * there are to choose from, what the last session says of them, and:
 *
 *     torirs.device_check       { dont_ask }         ?devicecheck=1 asks all the same, ?devicecheck=0 does not
 *     torirs.device_check_tab   this tab was asked
 *     torirs.device_score       how fast its processor is: a quick desktop has 100
 *     torirs.compat             '1': flat colours, no textures and no plugins (TORIRS_COMPAT, platform/config.h), for a
 *                               machine that is too slow for the game as it is. No question then. ?compat=0 ends it, and
 *                               so does the choice of WebGL in the game's settings
 *
 * A browser without WebAssembly, or without its SIMD, cannot run the client, and is told so. So this file has no word
 * that such a browser does not know. (v3 has a client in plain JavaScript for it; v4 has none.)
 */
'use strict';

/* enum ToriRS_RendererKind; `gl`: it needs that WebGL. The first is no other renderer than Software, but a way in which
 * it draws. */
const WEBGL2 = 8;
const SOFTWARE = 0;
const RENDERERS = [
  { kind: COMPAT, gl: 0, name: 'Compatibility (flat colour, no textures)' },
  { kind: WEBGL2, gl: 2, name: 'WebGL 2' },
  { kind: SOFTWARE, gl: 0, name: 'Software' },
];

/* v3's panel shows it over the questions. */
function factList(wasm, found) {
  const list = el('dl', {});
  const add = (term, value) => list.append(el('dt', { text: term }), el('dd', { text: String(value) }));
  const gpu = found.gl2;

  if (!wasm.simd) add('WebAssembly', wasm.wasm ? 'yes, but without SIMD' : 'no');
  add('WebGL 2', !gpu.available ? 'not available'
    : gpu.usable ? `yes \u2014 ${gpu.name || 'GPU'}`
      : gpu.software ? `software only \u2014 ${gpu.name || 'no GPU'}` : `does not draw correctly \u2014 ${gpu.name || 'GPU'}`);
  add('CPU score', `${found.cpu.score} (a recent fast desktop is about 100)`);
  if (found.cores) add('CPU cores', found.cores);
  if (found.memory_gb) add('Memory', `${found.memory_gb} GB reported`);
  return list;
}

class DeviceCheck {
  constructor() {
    this.wasm = probeWasm();
    this.canRun = this.wasm.wasm && this.wasm.simd;
    this.asked = new URLSearchParams(location.search);
    if (!this.canRun) this.showCannotRun();
  }

  showCannotRun() {
    const box = panel();
    const say = (text) => box.append(el('p', { text }));

    box.append(el('h2', { id: 'device-check-title', text: 'This browser cannot run ToriRS' }));
    if (this.wasm.wasm)
      say('It is too old: the game needs WebAssembly SIMD (Chrome or Edge 91, Firefox 89, Safari 16.4, or newer).');
    else
      say('It has WebAssembly turned off, and the game is WebAssembly. So it is in e-readers, in the browsers inside some '
        + 'apps, and with some security settings; in Chrome it is the site setting \u201cV8 optimizer\u201d.');
    say('Open this page in Chrome, Edge, Firefox or Safari with their usual settings, on a computer, phone or tablet.');
  }

  /* Why nobody is asked. null: somebody is. */
  findReasonToSkip() {
    const forced = this.asked.get('devicecheck');
    const kept = DeviceCheck.readKept('torirs.device_check');

    if (forced === '1') return null;
    if (forced === '0') return '?devicecheck=0';
    if (kept && kept.dont_ask) return 'don\u2019t ask again';
    if (DeviceCheck.wasTabAsked()) return 'already asked in this tab';
    if (navigator.webdriver) return 'a program looks at this page';
    if (this.asked.has('recording')) return 'a recording is played';
    return window.parent !== window ? 'the page is in a frame' : null;
  }

  static readKept(name) {
    try { return JSON.parse(storage.get(name)); } catch (error) { return null; }
  }

  static wasTabAsked() {
    try { return !!sessionStorage.getItem('torirs.device_check_tab'); } catch (error) { return false; }
  }

  static noteTabAsked() {
    try { sessionStorage.setItem('torirs.device_check_tab', '1'); } catch (error) { /* it is asked again */ }
  }

  /* What the player wants of this start: { renderer, fps } (null: as it is in the settings), { flat }, and { score }
   * (null: it was never measured). `memory`: RendererMemory. `death`: LowMemory.findDeath of the last session. */
  async ask(memory, death) {
    const kept = DeviceCheck.readKept('torirs.device_score');
    const result = { renderer: null, fps: null, flat: false, score: kept && typeof kept.score === 'number' ? kept.score : null };
    const compat = this.asked.get('compat');
    const forced = this.asked.get('devicecheck') === '1';

    if (compat !== null) storage.set('torirs.compat', compat === '1' ? '1' : null);
    if (storage.get('torirs.compat') === '1' && !forced) return Object.assign(result, { flat: true });
    const why = this.findReasonToSkip();
    if (why) {
      console.log(`device check: not asked (${why})`);
      return result;
    }
    const found = await this.measure();
    const picked = await this.askPlayer(found, this.findRenderer(found, memory.why), death);

    result.score = found.cpu.score;
    result.fps = picked.fps;
    result.flat = picked.renderer === COMPAT;
    if (!result.flat) result.renderer = picked.renderer;
    storage.set('torirs.compat', result.flat ? '1' : null);
    memory.forget(); /* the player has read of it, and has chosen */
    return result;
  }

  async measure() {
    showChecking();
    /* That is to be seen first: the measurements hold everything up. */
    await new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve, 0)));
    const found = {
      gl2: probeGl('webgl2'),
      cpu: probeCpu(320),
      memory_gb: navigator.deviceMemory || null,
      cores: navigator.hardwareConcurrency || null,
    };
    storage.set('torirs.device_score', JSON.stringify({ score: found.cpu.score, at: Date.now() }));
    return found;
  }

  /* `failure`: why WebGL is not trusted here. null: it is. */
  findRenderer(found, failure) {
    const gpu = found.gl2;
    const name = gpu.name || 'unnamed';

    if (found.cpu.score < LOW_SCORE)
      return { kind: COMPAT, why: `A CPU this slow (score ${found.cpu.score}) is best given the least to draw: flat colours, no `
        + 'textures, no plugins.' };
    if (failure) return { kind: SOFTWARE, why: `WebGL 2 failed in this browser before (${failure}).` };
    if (gpu.usable) return { kind: WEBGL2, why: `Your GPU (${name}) runs WebGL 2.` };
    if (!gpu.available) return { kind: SOFTWARE, why: 'This browser has no WebGL 2.' };
    return { kind: SOFTWARE, why: gpu.software
      ? `The browser draws WebGL without the GPU (${name}): software is faster.`
      : `WebGL did not draw correctly here (${gpu.draw_why}).` };
  }

  async askPlayer(found, renderer, death) {
    const fps = recommendFps(found.cpu.score, renderer.kind, torirsMobileDevice.mobile);
    const kept = lowMemoryStored(storage.get('torirs.lowmem'));
    const suggestion = lowMemorySuggestion(found.memory_gb, death, kept);
    const isOn = kept.user ? kept.user === 'on' : !!suggestion;
    const picked = await new Promise((resolve) => {
      showChoice(this.wasm, found, renderer, fps, { suggestion, initial: isOn }, resolve);
    });
    const answer = lowMemoryAnswer(kept, suggestion, picked.low_memory, Date.now());

    hide();
    DeviceCheck.noteTabAsked();
    if (answer) storage.set('torirs.lowmem', JSON.stringify(answer));
    if (picked.dont_ask)
      storage.set('torirs.device_check', JSON.stringify({ v: 1, dont_ask: true, at: Date.now(), renderer: picked.renderer, fps: picked.fps }));
    return picked;
  }
}

const deviceCheck = new DeviceCheck();
