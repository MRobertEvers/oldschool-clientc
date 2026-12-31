/*
 * The canvas. A browser may take a WebGL context away whenever it likes, and gives it back later.
 * Until then the client has no surface: the game goes on, and nothing is drawn. When there is one
 * again its renderer starts anew on a fresh canvas, and is told everything again.
 */
'use strict';

class Screen {
  static #WAIT_MS = 15000; /* for it, while the page is seen */
  static #SOON_MS = 60000; /* lost again so soon after it was given back: */
  static #SOON_MOST = 2; /* so often, and it is not to be trusted */
  #client = null;
  #memory;
  #timer = 0;
  #backAt = -Infinity;
  #soon = 0;
  losses = 0;

  constructor(canvas, memory) {
    this.#memory = memory;
    this.#watch(canvas);
    /* v3's window (platform_sdl2.c) puts another one in its place for another renderer. */
    window.addEventListener('torirs-canvas-replaced', (event) => this.#watch(event.detail.canvas));
    /* v3's renderer says so when its GPU refuses a buffer, or when all that it drew was black. */
    window.__torirs_tel = (kind, detail) => this.#hear(kind, String(detail));
  }

  setClient(client) {
    this.#client = client;
  }

  #watch(canvas) {
    this.canvas = canvas;
    canvas.addEventListener('webglcontextlost', (event) => {
      event.preventDefault(); /* or it is never given back */
      if (canvas === this.canvas) this.#lost();
    });
    canvas.addEventListener('webglcontextrestored', () => {
      if (canvas === this.canvas && this.#timer) this.#back();
    });
  }

  #lost() {
    this.losses++;
    console.warn('the browser took the WebGL context away');
    this.#client._torirs_web_gl_lost(1);
    this.#soon += performance.now() - this.#backAt < Screen.#SOON_MS;
    if (this.#soon >= Screen.#SOON_MOST) {
      this.#giveUp('its WebGL context was lost again and again');
      return;
    }
    let left = Screen.#WAIT_MS;
    this.#timer = setInterval(() => {
      left -= document.hidden ? 0 : 500;
      if (left <= 0) this.#giveUp('its WebGL context was not given back');
    }, 500);
  }

  #back() {
    clearInterval(this.#timer);
    this.#timer = 0;
    this.#backAt = performance.now();
    this.#client._torirs_web_gl_lost(0);
  }

  #giveUp(why) {
    this.#memory.failed(why);
    this.#back(); /* the other renderer has a canvas of its own */
  }

  #hear(kind, detail) {
    if (this.#timer) return; /* all fails while there is no context */
    if (kind === 'gpu_world_alloc' && detail.includes('"ok":0') && !this.#client._torirs_web_gpu_degrade())
      this.#memory.failed('its GPU has no memory for the world');
    if (kind === 'gpu_world_black') this.#memory.failed('it drew nothing');
  }
}
