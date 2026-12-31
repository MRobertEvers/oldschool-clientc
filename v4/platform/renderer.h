#ifndef V4_PLATFORM_RENDERER_H
#define V4_PLATFORM_RENDERER_H

/*
 * A renderer: one table of functions over one of v3's. Which one runs is chosen in config.c
 * and nowhere else. It draws and that is all.
 *
 * What there is to be drawn it hears from Scene, by Scene's own table (scene/scene_host.h); in
 * which order, from the picture (game/picture.h).
 */
#include "game/platform_features.h"
#include "platform/platform_window.h"
#include "scene/scene_host.h"

#include <stdbool.h>
#include <stdint.h>

struct Picture;
struct ToriDraw_FrameWorkers;
struct ToriDraw_Scene;

struct Renderer
{
    char const* name; /* --renderer */
    int kind;         /* v3's name for it: enum ToriRS_RendererKind. -1: it has none */
    /* The window shows OpenGL. False: the window's own pixels. */
    bool gl;
    struct RendererFeatures features;

    /* NULL: this machine cannot. */
    void* (*start)(
        struct PlatformWindow* window,
        int width,
        int height);
    void (*stop)(void* self);
    /* Scene_ToriDraw, once there is a Scene and before it tells anything: textures, sprites and
     * fonts are read there. It outlives every call but `stop`. */
    void (*use)(
        void* self,
        struct ToriDraw_Scene* scene);
    /* Draws and shows. */
    void (*draw)(
        void* self,
        struct Picture const* picture);
    /* NULL: it always can. A phone's window is gone, or there again: without one nothing can be
     * sent to its GPU. False: it missed something meanwhile, and has to be told everything. */
    bool (*show)(
        void* self,
        bool can);
    /* NULL: never. The GPU has lost all that it had, and this renderer with it: another one is
     * started in its place. */
    bool (*lost)(void* self);
    /* What is shown now, rows from the top. False: nothing to read. */
    bool (*read)(
        void* self,
        int* pixels,
        int width,
        int height);
    /* NULL: it draws alone. From now on with these too (toridraw_frame_kernel.h), which outlive
     * it. */
    void (*draw_together)(
        void* self,
        struct ToriDraw_FrameWorkers const* workers);
    /* For Scene_New, but for `user`, which is what `start` answered. */
    struct SceneRenderer told;
};

extern struct Renderer const Renderer_Soft;
/* The one of this system's OpenGL. */
#if defined(TORIRS_PLATFORM_ANDROID)
extern struct Renderer const Renderer_GLES3;
#define RENDERER_USUAL Renderer_GLES3
#else
extern struct Renderer const Renderer_GL3;
#define RENDERER_USUAL Renderer_GL3
#endif
/* Draws nothing: the game's own time alone. */
extern struct Renderer const Renderer_Null;

#endif
