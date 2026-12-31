#include "platform/renderer.h"

static void*
null_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    return window;
}

static void
null_stop(void* self)
{}

static void
null_draw(
    void* self,
    struct Picture const* picture)
{}

static bool
null_read(
    void* self,
    int* pixels,
    int width,
    int height)
{
    return false;
}

struct Renderer const Renderer_Null = {
    .name = "null",
    .kind = -1,
    .start = null_start,
    .stop = null_stop,
    .draw = null_draw,
    .read_pixels = null_read,
};
