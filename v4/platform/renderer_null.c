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
null_use(
    void* self,
    struct ToriDraw_Scene* scene)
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
    .use = null_use,
    .draw = null_draw,
    .read = null_read,
};
