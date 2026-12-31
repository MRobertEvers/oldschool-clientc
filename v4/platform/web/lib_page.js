/* The bodies of browser_page.h. */
addToLibrary({
  BrowserPage_TellRenderer: (usesGpu) => Module.rendererMemory.tell(!!usesGpu),
});
