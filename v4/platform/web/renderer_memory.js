/*
 * Whether the GPU is to be trusted on this machine: v3's rule (docs/platform_quirks.md,
 * RENDER-DEFAULT-001). A renderer that has failed is remembered, and from then on the client starts
 * with the software renderer, until the player picks another in the settings or presses "Switch
 * back".
 *
 * It has failed if its context was not given back or was lost again and again (screen.js), if the
 * client aborted, if it drew black or could not have its buffers, or if the tab ended while it was
 * looked at and did not say goodbye: the browser had killed it.
 */
'use strict';

class RendererMemory {
  static #FAILED = 'torirs4.renderer_failed';
  #notes;
  #isGpu = false;
  why = storage.get(RendererMemory.#FAILED); /* it failed. null: it has not */
  onFailed = () => {};

  /* `notes`: SessionNotes, which have begun. */
  constructor(notes) {
    this.#notes = notes;
    if (notes.ended.some((note) => !note.end && note.gpu && note.seen)) this.#remember('the browser ended the page');
  }

  #remember(why) {
    this.why = why;
    storage.set(RendererMemory.#FAILED, why);
  }

  /* By the client: which one runs now. One that uses the GPU though it had failed is the player's
   * own choice. */
  tell(isGpu) {
    this.#isGpu = isGpu;
    this.#notes.put({ gpu: isGpu });
    if (isGpu && this.why) this.forget();
    if (isGpu) storage.set('torirs.compat', null); /* flat colours are the software renderer's (device_check.js) */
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
    storage.set(RendererMemory.#FAILED, null);
  }

  showNotice() {
    page.notice(`Drawn without the graphics card, because that failed: ${this.why}.`, 'Switch back', () => this.forget());
  }
}
