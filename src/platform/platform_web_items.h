#ifndef SRC_PLATFORM_PLATFORM_WEB_ITEMS_H
#define SRC_PLATFORM_PLATFORM_WEB_ITEMS_H

struct ToriRSChromeItems;

/**
 * The page's own controls, on the plugin chrome's rail: full canvas, fullscreen
 * and, in a MEMTRACE=1 build, the heap profile. The page keeps them in its
 * header wherever this is not called -- no plugins, low memory mode, a page
 * without them (compat.html).
 */
void
PlatformWebItems_Open(struct ToriRSChromeItems* items);

/** Before `items` goes: the page takes its controls back. */
void
PlatformWebItems_Close(void);

#endif
