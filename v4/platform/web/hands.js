/*
 * What the page does for a keyboard, a glass and a phone. Whether it is one, and the hidden field that brings up its
 * keyboard, are v3's (torirs_pagecore.js); v3's window asks for the rest by these names.
 */
'use strict';

torirsPageKeyboard(document.getElementById('torirs-keyboard'));

/* A field of the page's: the hidden one, or one over the login form. What is typed and pasted into it is its own. */
const isPageInput = (element) => element.tagName === 'INPUT';

/*
 * The clipboard. What is pasted is typed, for the game; into the hidden field it is typed already. The
 * plugins' window asks for it instead (clipboard_web.c), in the frame after its Ctrl+V.
 */
const clipboard = {
  pasted: '',
  pastedAt: -Infinity,

  copy(text) {
    if (navigator.clipboard) navigator.clipboard.writeText(text).catch((error) => console.warn(`not copied: ${error.message}`));
  },

  takePasted() {
    const text = performance.now() - this.pastedAt < 1000 ? this.pasted : '';

    this.pasted = '';
    return text;
  },
};
document.addEventListener('paste', (event) => {
  if (isPageInput(event.target) || !window.torirs4) return; /* no client yet */
  const text = event.clipboardData.getData('text/plain').replace(/[\r\n]+/g, ' ');
  clipboard.pasted = text;
  clipboard.pastedAt = performance.now();
  Module.ccall('torirs_web_text_input', null, ['string'], [text]);
});

/*
 * Ctrl+V, and what a Mac has Command for: select all, copy, cut, paste. SDL does not hear these letters.
 * With Ctrl it would keep the browser from pasting; and on a Mac a browser never says that a letter was
 * let go of while Command was held, so that SDL would take it for held for good. Command is Ctrl to the
 * game, as in the client on a Mac's desktop.
 */
const chordKeys = {
  isMac: /^Mac/.test(navigator.platform),
  down: new Set(),

  pushLetter(letter, isDown) {
    if (isDown) this.down.add(letter);
    else this.down.delete(letter);
    Module._torirs_web_chord_key(letter.charCodeAt(0), isDown);
  },

  handleKey(event) {
    const isDown = event.type === 'keydown';
    const letter = event.key.toLowerCase();

    if (isPageInput(event.target) || !window.torirs4) return;
    if (this.isMac && event.key === 'Meta') {
      if (!isDown) this.releaseLetters();
      if (!event.repeat) Module._torirs_web_chord_key(0, isDown);
    } else if (isDown && !event.altKey &&
        ((this.isMac && event.metaKey && 'acxv'.includes(letter)) || (event.ctrlKey && letter === 'v'))) {
      event.stopImmediatePropagation();
      if (event.repeat) return;
      if (this.down.has(letter)) this.pushLetter(letter, false);
      this.pushLetter(letter, true);
    } else if (!isDown && this.down.has(letter)) this.pushLetter(letter, false);
  },

  releaseLetters() {
    for (const letter of [...this.down]) this.pushLetter(letter, false);
  },
};
for (const kind of ['keydown', 'keyup']) addEventListener(kind, (event) => chordKeys.handleKey(event), { capture: true });

/* The canvas has the size that the page gives it, and a fixed picture is fitted into it. */
globalThis.torirsPageSizesCanvas = () => true;
globalThis.torirsClientScaling = (fit, filter) => {
  document.getElementById('canvas').style.imageRendering = filter === 0 ? 'pixelated' : 'auto';
};

/* Left, top, right, bottom, in the page's pixels: where a notch or the phone's own bar is. A script
 * cannot ask for env() but by an element that is padded with it. */
function readSafeArea() {
  const probe = getComputedStyle(document.getElementById('safe-area'));

  globalThis.torirsSafeArea = [probe.paddingLeft, probe.paddingTop, probe.paddingRight, probe.paddingBottom]
    .map((length) => parseFloat(length) || 0);
}
readSafeArea();
addEventListener('resize', readSafeArea);
