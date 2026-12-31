/*
 * Fullscreen: the button for it, and who asks for it.
 *
 * The button is the last one on the rail of the plugins (plugin_surfaces_web.c). Where there is no
 * rail the page has one of its own, in the corner; but not on a phone, where every tap asks for it
 * already: a browser's bars go only in fullscreen, and only a tap may ask for that. It asks until the
 * player has left by the button, and again when the browser has left by itself.
 *
 * An iPhone has no fullscreen for a page. There the button says how to do without the bars. A game
 * that was opened from the Home Screen has none, and no button.
 */
'use strict';

class Fullscreen {
  /* enum BrowserFullscreen */
  static #OFFERED = 1;
  static #ON = 2;
  static #ONE_TAP_MS = 600; /* the tap on the button has asked by itself already */
  #corner;
  #hint;
  #isPhone;
  #hintIsAll; /* that is all that this browser has */
  #offered;
  #onRailState = null;
  #requestsAtTaps;
  #requestedAt = -Infinity;

  constructor(corner, hint, device) {
    const opened = navigator.standalone === true ||
      ['fullscreen', 'standalone'].some((mode) => matchMedia(`(display-mode: ${mode})`).matches);
    const has = !!(document.fullscreenEnabled || document.webkitFullscreenEnabled);

    this.#corner = corner;
    this.#hint = hint;
    this.#isPhone = device.mobile;
    this.#requestsAtTaps = device.mobile && has;
    this.#hintIsAll = !has && device.ios;
    this.#offered = !opened && (has || device.ios);
    corner.onclick = () => this.toggle();
    hint.querySelector('button').onclick = () => { hint.hidden = true; };
    for (const kind of ['fullscreenchange', 'webkitfullscreenchange'])
      document.addEventListener(kind, () => this.#showState());
    document.addEventListener('pointerup', () => this.#requestAtTap(), { capture: true, passive: true });
    this.#showState();
  }

  get #isOn() {
    return !!(document.fullscreenElement || document.webkitFullscreenElement);
  }

  get state() {
    return (this.#offered ? Fullscreen.#OFFERED : 0) | (this.#isOn ? Fullscreen.#ON : 0);
  }

  putOnRail(onState) {
    this.#onRailState = onState;
    this.#showState();
  }

  takeOffRail() {
    this.#onRailState = null;
    this.#showState();
  }

  #showState() {
    this.#corner.hidden = !!this.#onRailState || !this.#offered || this.#isPhone;
    this.#corner.setAttribute('aria-pressed', String(this.#isOn));
    if (this.#onRailState) this.#onRailState(this.state);
  }

  /* All of the page, so that the rail and its button are on the screen too. */
  #request() {
    const root = document.documentElement;
    const asked = root.requestFullscreen
      ? root.requestFullscreen({ navigationUI: 'hide' })
      : root.webkitRequestFullscreen();

    this.#requestedAt = performance.now();
    if (asked) asked.catch(() => {}); /* refused: the next tap may ask again */
  }

  #requestAtTap() {
    if (this.#requestsAtTaps && !this.#isOn) this.#request();
  }

  toggle() {
    if (this.#hintIsAll) this.#hint.hidden = !this.#hint.hidden;
    else if (performance.now() - this.#requestedAt < Fullscreen.#ONE_TAP_MS) return;
    else if (this.#isOn) {
      this.#requestsAtTaps = false;
      (document.exitFullscreen || document.webkitExitFullscreen).call(document);
    } else this.#request();
  }
}
