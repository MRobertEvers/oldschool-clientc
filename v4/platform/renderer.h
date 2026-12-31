#ifndef V4_PLATFORM_RENDERER_H
#define V4_PLATFORM_RENDERER_H

/*
 * A renderer: one table of functions over one of v3's. Which one runs is chosen in config.c
 * and nowhere else. It draws and that is all.
 *
 * What there is to be drawn it reads from Scene's commands and requests (scene/commands.h); in
 * which order, from the picture (game/picture.h). It alone calls the GPU: when it is handed one of
 * those, between two pictures, and when it draws.
 */
#include "game/platform_features.h"
#include "platform/platform_window.h"
#include "scene/commands.h"

#include <stdbool.h>
#include <stdint.h>

struct Picture;
struct ToriDraw_FrameWorkers;

struct Renderer
{
    char const* name; /* --renderer */
    int kind;         /* v3's name for it: enum ToriRS_RendererKind. -1: it has none */
    /* The window shows OpenGL. False: the window's own pixels. */
    bool uses_opengl;
    struct RendererFeatures features;

    /* NULL: this machine cannot. */
    void* (*start)(
        struct PlatformWindow* window,
        int width,
        int height);
    void (*stop)(void* self);
    /* The first one is a SCENE_RESET. NULL: it cares for none. */
    void (*handle_command)(
        void* self,
        struct SceneCommand const* command);
    /* One request, all of it. For a renderer with RendererFeatures.needs_uploads. False: there is
     * nothing to send it to now; it is asked again. */
    bool (*upload)(
        void* self,
        struct SceneUploadRequest const* part);
    /* Draws and shows. */
    void (*draw)(
        void* self,
        struct Picture const* picture);
    /* Instead of a picture, in a frame that has none (a page that is hidden, for hours): what the
     * GPU needs no more is freed. NULL: there is nothing. */
    void (*skip_frame)(void* self);
    /* NULL: it always can. A phone's window is gone, or there again: without one nothing can be
     * sent to its GPU. False: it missed something meanwhile, and has to be told everything. */
    bool (*set_window_available)(
        void* self,
        bool can);
    /* NULL: never. The GPU has lost all that it had, and this renderer with it: another one is
     * started in its place. */
    bool (*is_lost)(void* self);
    /* What is shown now, rows from the top. False: nothing to read. */
    bool (*read_pixels)(
        void* self,
        int* pixels,
        int width,
        int height);
    /* NULL: it draws alone. From now on with these too (toridraw_frame_kernel.h), which outlive
     * it. */
    void (*set_workers)(
        void* self,
        struct ToriDraw_FrameWorkers const* workers);
};

extern struct Renderer const Renderer_Soft;
/* Of this system's OpenGL there is one, which platform/features.h names. */
extern struct Renderer const Renderer_GL3; /* a desktop's */
extern struct Renderer const Renderer_ES3; /* a phone's, and a browser's */
/* Draws nothing: the game's own time alone. */
extern struct Renderer const Renderer_Null;

#endif
