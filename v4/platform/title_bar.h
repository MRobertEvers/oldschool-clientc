#ifndef V4_PLATFORM_TITLE_BAR_H
#define V4_PLATFORM_TITLE_BAR_H

/*
 * The bar at the window's top in the look of the plugins' rail: its colour, its letters, its icons.
 * On Windows 10 and later and on Linux it is drawn here; a Mac keeps its own, with its three
 * buttons, in that colour. Where the system has none (a phone, a page), and on a Windows before 10,
 * nothing is changed. TORIRS_TITLE_BAR_DRAWN=1 draws it on a Mac too, for a test.
 */
#include <stdint.h>

struct PlatformTitleBarState;
struct PlatformWindow;

/* Before the window is opened. */
void
TitleBar_InstallInWindow(struct PlatformWindow* window);
/* After the window was freed. */
void
TitleBar_Close(void);

/* What the window asks (struct PlatformTitleBar). Here for the test. */
int
TitleBar_FindButton(
    struct PlatformTitleBarState const* state,
    int x,
    int y);
void
TitleBar_PaintPixels(
    struct PlatformTitleBarState const* state,
    uint32_t* argb);

#endif
