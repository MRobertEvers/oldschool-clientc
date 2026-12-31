#ifndef SRC_PLATFORM_PLATFORM_WEB_CHROME_H
#define SRC_PLATFORM_PLATFORM_WEB_CHROME_H

/*
 * The browser's executor of the chrome protocol (docs/CHROME_PROTOCOL.md), and
 * the strip its rail and page stand in beside the game: struct
 * ToriRSChromeNativeWindow's functions (ui/torirs_chrome_exec_native.h). The
 * strip is the page's to make and not SDL's, so these are not PlatformWindow_'s.
 */

#include "ui/torirs_chrome_protocol.h"

#include <stdbool.h>

struct PlatformWindow;

struct ToriRSChromeExecutor
PlatformWebChrome_Executor(struct PlatformWindow* window);

bool
PlatformWebChrome_RailOpen(struct PlatformWindow* window, int width, char const* title);
bool
PlatformWebChrome_PageOpen(struct PlatformWindow* window, int width, int height, char const* title);
void
PlatformWebChrome_PageClose(struct PlatformWindow* window);
int
PlatformWebChrome_RailWidth(struct PlatformWindow const* window);
int
PlatformWebChrome_PageWidth(struct PlatformWindow const* window);

#endif
