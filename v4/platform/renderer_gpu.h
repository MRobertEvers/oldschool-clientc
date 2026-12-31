#ifndef V4_PLATFORM_RENDERER_GPU_H
#define V4_PLATFORM_RENDERER_GPU_H

/*
 * What renderer_gl3.c and not_desktop/renderer_es3.c have in common: all that Scene tells a
 * renderer or asks of it (scene/scene_host.h), and the walk through the picture. The renderer of v3
 * below takes v3's commands.
 */
#include "platform/renderer.h"
#include "platform/renderer_things.h"

struct Asset;
struct Picture;
struct ToriRS_Frame;
struct ToriRS_RenderCommand;

/* First in a renderer's own struct: `user` of the table is either. */
struct RendererGpu
{
    void* driver; /* v3's */
    void (*execute)(
        void* driver,
        struct ToriRS_RenderCommand const* command);
    /* What it knows of the faces of the model that this thing had. */
    void (*forget)(
        void* driver,
        SceneId thing);

    /* Whether what is drawn in 2D is scaled to the window's size, if that is another. v3 does it
     * with a layer as large as the picture, once for each pass. */
    void (*scale_interface)(
        void* driver,
        bool scale);

    /* v3's scene, and the one element in it that is v4's: draw_moving. */
    struct ToriDraw_Scene* scene;
    int element;
    uint32_t poses; /* counted */

    struct RendererThings things;
    struct Asset* assets; /* by id */
    int asset_count;
    /* The map that its zones are drawn for. */
    int zone_x;
    int zone_z;
    int zones;
    bool away; /* there is no window: nothing can be sent now */
};

void
RendererGpu_Free(struct RendererGpu* gpu);

/* v3's scene is this one from now on. */
void
RendererGpu_UseScene(
    struct RendererGpu* gpu,
    struct ToriDraw_Scene* scene);

/* The vertices that this thing came with, while its zone is on its way to the GPU. NULL: there are
 * none, or it is baked again later. */
void const*
RendererGpu_FindVertices(
    struct RendererGpu const* gpu,
    SceneId thing);

/* Before each picture. What no picture on its way to the screen needs any more goes: the zones that
 * were dropped, and the buffers beyond what v3 keeps for the next ones. */
void
RendererGpu_FreeUnusedZones(void);

/* Which square of zones is drawn, and where the player is, from whom the farthest zones go first
 * when the GPU is full. */
void
RendererGpu_SetMap(
    struct RendererGpu* gpu,
    struct Picture const* picture);
/* All of the picture, between the renderer's own begin and end of a frame. */
void
RendererGpu_DrawPicture(
    struct RendererGpu* gpu,
    struct Picture const* picture,
    struct ToriRS_Frame* frame);

/* v3's baked font for the words of a loading picture: at startup the cache's own are not there yet.
 * Once, at the start. */
enum
{
    RENDERER_BAR_FONT = 0 /* no SceneId */
};
void
RendererGpu_LoadBarFont(struct RendererGpu* gpu);

/* struct SceneRenderer's. */
void
RendererGpu_GroupBegin(
    void* user,
    SceneId id,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner);
void
RendererGpu_GroupAdd(
    void* user,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
void
RendererGpu_Baked(
    void* user,
    SceneId id,
    void const* vertices);
void
RendererGpu_GroupEnd(
    void* user,
    SceneId id);
void
RendererGpu_GroupShow(
    void* user,
    SceneId group);
void
RendererGpu_GroupDrop(
    void* user,
    SceneId id);
void
RendererGpu_Posed(
    void* user,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
void
RendererGpu_Added(
    void* user,
    SceneId id,
    enum SceneKind kind,
    union SceneData const* data);
void
RendererGpu_Removed(
    void* user,
    SceneId id);
void
RendererGpu_Cleared(void* user);
int
RendererGpu_Parts(
    void* user,
    SceneId id,
    struct ScenePart const** out_parts);
void
RendererGpu_Bake(
    void* user,
    SceneId id,
    int part,
    uint32_t from,
    uint32_t count);
bool
RendererGpu_Buffer(
    void* user,
    SceneId id,
    int part);
bool
RendererGpu_Send(
    void* user,
    SceneId id,
    int part);

#define RENDERER_GPU_TOLD                                                                          \
    {                                                                                              \
        .group_begin = RendererGpu_GroupBegin,                                                     \
        .group_add = RendererGpu_GroupAdd,                                                         \
        .baked = RendererGpu_Baked,                                                                \
        .group_end = RendererGpu_GroupEnd,                                                         \
        .group_show = RendererGpu_GroupShow,                                                       \
        .group_drop = RendererGpu_GroupDrop,                                                       \
        .posed = RendererGpu_Posed,                                                                \
        .added = RendererGpu_Added,                                                                \
        .removed = RendererGpu_Removed,                                                            \
        .cleared = RendererGpu_Cleared,                                                            \
        .parts = RendererGpu_Parts,                                                                \
        .bake = RendererGpu_Bake,                                                                  \
        .buffer = RendererGpu_Buffer,                                                              \
        .send = RendererGpu_Send,                                                                  \
    }

#endif
