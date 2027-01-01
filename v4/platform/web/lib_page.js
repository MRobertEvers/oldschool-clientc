/* The bodies of browser_page.h. */
addToLibrary({
  BrowserPage_TellRenderer: (usesGpu) => Module.rendererMemory.tell(!!usesGpu),

  /* Chrome and Edge wrap the name up, v3's main_monitor.c knows how: "ANGLE (Apple, ANGLE Metal Renderer: Apple M4 Max,
   * Unspecified Version)" and "ANGLE (NVIDIA, NVIDIA GeForce RTX 3070 Direct3D11 vs_5_0 ps_5_0, D3D11)". */
  BrowserPage_ReadGpuName: (out, size) => {
    const gl = typeof GLctx === 'undefined' ? null : GLctx;
    const says = gl && gl.getExtension('WEBGL_debug_renderer_info');
    const whole = says ? String(gl.getParameter(says.UNMASKED_RENDERER_WEBGL) || '') : '';
    const wrapped = /^ANGLE \([^,]*,\s*(?:[^,]*Renderer:\s*)?([^,)]*)/.exec(whole);
    stringToUTF8((wrapped ? wrapped[1] : whole).trim(), out, size);
    return whole ? 1 : 0;
  },
  BrowserPage_KeepSession: (user, key) => Module.keptSession.keep(UTF8ToString(user), UTF8ToString(key)),

  BrowserPage_PutFullscreenOnRail: () => Module.fullscreen.putOnRail((state) => Module._WebClient_SetFullscreen(state)),
  BrowserPage_TakeFullscreenOffRail: () => Module.fullscreen.takeOffRail(),
  BrowserPage_ToggleFullscreen: () => Module.fullscreen.toggle(),

  BrowserPage_CopyText: (text) => clipboard.copy(UTF8ToString(text)),
  BrowserPage_TakePastedText: (out, size) => stringToUTF8(clipboard.takePasted(), out, size),
});
