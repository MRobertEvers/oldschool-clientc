#ifndef V4_PLATFORM_PLUGIN_HANDLE_H
#define V4_PLATFORM_PLUGIN_HANDLE_H

/*
 * The handle at the edge of a phone's screen that opens the window of the plugins. It is to stand
 * on nothing of the game's own interface: so whatever that has near an edge is measured, whenever
 * its list is another, and the surfaces are told, which move the handle to the nearest free place
 * (v3: ui/torirs_chrome_handle.h).
 */
#include "ui/torirs_chrome_exec_native.h"

#include <stdbool.h>
#include <stdint.h>

struct Picture;
struct UITreeEmitBuffer;

struct PluginHandle
{
    uint32_t measured; /* Picture::interface_version */
    int width;         /* and for this window */
    int height;
    int unchanged; /* so many pictures the boxes were the same: an interface that opens does not
                      push the handle about */
    int count;
    struct ToriRSChromeHandleBox covered[NATIVE_BLOCKED_MAX]; /* in the window's pixels */
};

/* The boxes at the edges of a window of width x height that `interface` covers; it was laid out for
 * a canvas of canvas_width x canvas_height. Their number. */
int
PluginHandle_FindCovered(
    struct UITreeEmitBuffer const* interface,
    int canvas_width,
    int canvas_height,
    int width,
    int height,
    struct ToriRSChromeHandleBox covered[NATIVE_BLOCKED_MAX]);
/* With each picture. Where there is no handle it does nothing. */
void
PluginHandle_KeepClear(
    struct PluginHandle* h,
    struct Picture const* picture);

#endif
