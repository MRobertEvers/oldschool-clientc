/*
 * What the page does for a keyboard, a glass and a phone. Whether it is one, and the hidden field that brings up its
 * keyboard, are v3's (torirs_pagecore.js); v3's window asks for the rest by these names.
 */
'use strict';

torirsPageKeyboard(document.getElementById('torirs-keyboard'));

/* What is pasted is typed. Into the hidden field it is typed already. */
document.addEventListener('paste', (event) => {
  if (event.target.id === 'torirs-keyboard' || !window.Module) return;
  const text = event.clipboardData.getData('text/plain').replace(/[\r\n]+/g, ' ');
  Module.ccall('torirs_web_text_input', null, ['string'], [text]);
});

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

/* The browser's bars go only in fullscreen, and only a tap may ask for that. An iPhone has none for
 * a page: there the canvas ends where the bars begin. */
if (torirsMobileDevice.mobile)
  document.addEventListener('pointerup', () => {
    const root = document.documentElement;
    if (!document.fullscreenElement && root.requestFullscreen)
      root.requestFullscreen({ navigationUI: 'hide' }).catch(() => {});
  }, { capture: true, passive: true });
