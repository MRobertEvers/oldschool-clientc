/*
 * Whether the GPU is to be trusted on this machine: v3's rule (docs/platform_quirks.md,
 * RENDER-DEFAULT-001). A renderer that has failed is remembered, and from then on the client starts
 * with the software renderer, until the player picks another in the settings or presses "Switch
 * back".
 *
 * It has failed if its context was not given back or was lost again and again (screen.js), if the
 * client aborted, if it drew black or could not have its buffers, or if the tab ended while it was
 * looked at and did not say goodbye: the browser had killed it.
 *
 * For that last one each page writes down that it runs, and strikes it out as it goes. It holds a
 * lock of the same name too, which a dead page does not: so another tab that is alive is no corpse.
 */
'use strict';

class RendererMemory {
  static #FAILED = 'torirs4.renderer_failed';
  static #SESSION = 'torirs4.session.';
  #name = RendererMemory.#SESSION + Math.random().toString(36).slice(2);
  #isGpu = false;
  why = null; /* it failed. null: it has not */
  onFailed = () => {};

  static #get(key) {
    try { return localStorage.getItem(key); } catch (error) { return null; } /* no storage: no memory */
  }

  static #set(key, value) {
    try {
      if (value === null) localStorage.removeItem(key);
      else localStorage.setItem(key, value);
    } catch (error) { /* the same */ }
  }

  /* Before the client starts. */
  async begin() {
    this.why = RendererMemory.#get(RendererMemory.#FAILED);
    if (navigator.locks) {
      await this.#findDead();
      navigator.locks.request(this.#name, () => new Promise(() => {}));
    }
    document.addEventListener('visibilitychange', () => this.#note());
    addEventListener('pageshow', () => this.#note());
    addEventListener('pagehide', () => RendererMemory.#set(this.#name, null));
  }

  async #findDead() {
    const alive = new Set((await navigator.locks.query()).held.map((lock) => lock.name));

    for (const name of Object.keys(localStorage)) {
      if (!name.startsWith(RendererMemory.#SESSION) || alive.has(name)) continue;
      const was = RendererMemory.#get(name);
      RendererMemory.#set(name, null);
      if (was === 'gpu seen') this.#remember('the browser ended the page');
    }
  }

  #note() {
    RendererMemory.#set(this.#name, `${this.#isGpu ? 'gpu' : 'software'} ${document.hidden ? 'hidden' : 'seen'}`);
  }

  #remember(why) {
    this.why = why;
    RendererMemory.#set(RendererMemory.#FAILED, why);
  }

  /* By the client: which one runs now. One that uses the GPU though it had failed is the player's
   * own choice. */
  tell(isGpu) {
    this.#isGpu = isGpu;
    this.#note();
    if (isGpu && this.why) this.forget();
  }

  /* `goesOn`: the client can change to the other one by itself. */
  failed(why, goesOn = true) {
    if (!this.#isGpu) return;
    console.warn(`the GPU renderer has failed: ${why}`);
    this.#remember(why);
    if (goesOn) this.onFailed();
  }

  forget() {
    this.why = null;
    RendererMemory.#set(RendererMemory.#FAILED, null);
  }

  showNotice() {
    const bar = document.getElementById('notice');
    const button = (words, action) => {
      const made = document.createElement('button');
      made.textContent = words;
      made.onclick = action;
      bar.append(made);
    };

    bar.textContent = `Drawn without the graphics card, because that failed: ${this.why}. `;
    button('Switch back', () => {
      this.forget();
      location.reload();
    });
    button('\u00d7', () => { bar.hidden = true; });
    bar.hidden = false;
  }
}
