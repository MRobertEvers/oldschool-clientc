#ifndef V4_PLATFORM_WEB_BROWSER_PAGE_H
#define V4_PLATFORM_WEB_BROWSER_PAGE_H

/* What C tells the page, and asks of it. The bodies are in lib_page.js. */

/* Which sort of renderer runs now: at the start, and when it is another one
 * (renderer_memory.js). */
void
BrowserPage_TellRenderer(int uses_gpu);
/* The GPU behind the WebGL context, cut to fit. 0: this browser does not say it. */
int
BrowserPage_ReadGpuName(
    char* out,
    int size);

/* What the page needs to go on with this session if it is loaded again (kept_session.js). `user`
 * "": nothing, and what it has is to be forgotten. */
void
BrowserPage_KeepSession(
    char const* user,
    char const* key);

/* ---- fullscreen (fullscreen.js) ---- */

enum BrowserFullscreen
{
    BROWSER_FULLSCREEN_OFFERED = 1, /* this browser has something to offer for it */
    BROWSER_FULLSCREEN_ON = 2
};
/* The rail of the plugins has the button for it from now on, and the page's own is gone. The page
 * calls WebClient_SetFullscreen (plugin_surfaces_web.c), first in this call. */
void
BrowserPage_PutFullscreenOnRail(void);
/* There is no rail any more: it is the page's again. */
void
BrowserPage_TakeFullscreenOffRail(void);
void
BrowserPage_ToggleFullscreen(void);

/* ---- the clipboard (hands.js) ---- */

void
BrowserPage_CopyText(char const* text);
/* What was pasted in the last second, once: its length in bytes, and a 0 behind it. 0: nothing. */
int
BrowserPage_TakePastedText(
    char* out,
    int size);

#endif
