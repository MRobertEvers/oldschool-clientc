/* The bodies of browser_page.h. */
addToLibrary({
  BrowserPage_TellRenderer: (usesGpu) => Module.rendererMemory.tell(!!usesGpu),

  BrowserPage_PutFullscreenOnRail: () => Module.fullscreen.putOnRail((state) => Module._WebClient_SetFullscreen(state)),
  BrowserPage_TakeFullscreenOffRail: () => Module.fullscreen.takeOffRail(),
  BrowserPage_ToggleFullscreen: () => Module.fullscreen.toggle(),

  BrowserPage_CopyText: (text) => clipboard.copy(UTF8ToString(text)),
  BrowserPage_TakePastedText: (out, size) => stringToUTF8(clipboard.takePasted(), out, size),
});
