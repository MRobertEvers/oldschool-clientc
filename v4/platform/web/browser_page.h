#ifndef V4_PLATFORM_WEB_BROWSER_PAGE_H
#define V4_PLATFORM_WEB_BROWSER_PAGE_H

/* What C tells the page. The bodies are in lib_page.js. */

/* Which sort of renderer runs now: at the start, and when it is another one
 * (renderer_memory.js). */
void
BrowserPage_TellRenderer(int uses_gpu);

#endif
