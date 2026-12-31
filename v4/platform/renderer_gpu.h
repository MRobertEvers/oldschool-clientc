#ifndef V4_PLATFORM_RENDERER_GPU_H
#define V4_PLATFORM_RENDERER_GPU_H

/*
 * What renderer_gl3.c and not_desktop/renderer_es3.c have in common: Scene's commands and uploads
 * (scene/commands.h), and the walk through the picture. The renderer of v3 below takes v3's
 * commands.
 *
 * A ZONE'S VERTICES come finished, and v3 still cuts the zone into its parts: 3rd/trspk asks its
 * renderer for the vertices of each thing (a "record") as a part goes up, and gets them from
 * RendererGpu_FindVertices. What only the renderer knows it writes in there: where a texture is on
 * the atlas.
 */
#include "platform/renderer.h"
#include "platform/renderer_things.h"

struct Asset;
struct BakeCheck;
struct Found;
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

    /* v3's scene, and the one element in it that is v4's: draw_moving. NULL before the first
     * SCENE_BEGIN. */
    struct ToriDraw_Scene* scene;
    int element;

    struct RendererThings things;
    struct Asset* assets; /* by id */
    int asset_count;
    struct Found* found; /* a ring of FOUND_MOST. NULL: none was let go yet */
    uint32_t found_next;
    /* The map that its zones are drawn for. */
    int zone_x;
    int zone_z;
    int zones;
    bool away;               /* there is no window: nothing can be sent now */
    struct BakeCheck* check; /* NULL: it is not asked for */
    uint32_t parts;          /* uploaded so far */
};

void
RendererGpu_Free(struct RendererGpu* gpu);

/* The vertices of a thing whose zone is on its way to the GPU. */
void const*
RendererGpu_FindVertices(
    struct RendererGpu const* gpu,
    SceneId thing);

/* Once in each frame, before its picture. What no picture on its way to the screen needs any more
 * goes: the zones that were dropped, and of those that are held what is over v3's budget. */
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

/* struct Renderer's. */
void
RendererGpu_Handle(
    void* user,
    struct SceneCommand const* command);
bool
RendererGpu_Upload(
    void* user,
    struct SceneUploadPart const* part);

/* TORIRS_BAKE_TRACE=1, asked at the start: `made`, a record's vertices as they go up, against v3's
 * own bake of it. */
void
RendererGpu_StartCheck(struct RendererGpu* gpu);
struct TRSPK_Triangles;
struct TRSPK_VBO;
void
RendererGpu_CheckRecord(
    struct RendererGpu* gpu,
    int format, /* enum TRSPK_VertexFormat */
    void (*bake)(
        void* driver,
        uint32_t part,
        int record,
        struct TRSPK_VBO* vertices,
        struct TRSPK_Triangles* triangles),
    uint32_t part,
    int record,
    void const* made,
    uint32_t count);
/* False: it is not asked for. */
bool
RendererGpu_ReadCheck(
    struct RendererGpu const* gpu,
    uint32_t* records,
    uint32_t* different);

#endif
