#ifndef V4_PLATFORM_RENDERER_GPU_H
#define V4_PLATFORM_RENDERER_GPU_H

/*
 * What renderer_gl3.c and es3/renderer_es3.c have in common: Scene's commands and uploads
 * (scene/commands.h), and the walk through the picture. The renderer of v3 below takes v3's
 * commands.
 *
 * A ZONE'S VERTICES come finished, and v3 still cuts the zone into its parts: 3rd/trspk asks its
 * renderer for the vertices of each thing (a "record") as a part goes up, and gets them from
 * RendererGpu_FindVertices. What only the renderer knows it writes in there: where a texture is on
 * the atlas.
 */
#include "platform/renderer.h"
#include "platform/renderer_models.h"

struct UploadedAsset;
struct VertexCheck;
struct ReleasedZone;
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
    void (*forget_instance)(
        void* driver,
        SceneId thing);

    /* Whether what is drawn in 2D is scaled to the window's size, if that is another. v3 does it
     * with a layer as large as the picture, once for each pass. */
    void (*scale_interface)(
        void* driver,
        bool scale);

    /* v3's scene, and the one element in it that is v4's: draw_moving. NULL before the first
     * SCENE_RESET. */
    struct ToriDraw_Scene* scene;
    int shared_element;

    struct RendererModels models;
    struct UploadedAsset* assets; /* by id */
    int asset_count;
    struct ReleasedZone* released_zones; /* a ring of FOUND_MOST. NULL: none was let go yet */
    uint32_t released_next;
    /* The map that its zones are drawn for. */
    int zone_x;
    int zone_z;
    int zones;
    bool has_no_window;               /* there is no window: nothing can be sent now */
    struct VertexCheck* vertex_check; /* NULL: it is not asked for */
    uint32_t chunks_sent;             /* uploaded so far */
};

void
RendererGpu_Free(struct RendererGpu* gpu);

/* The vertices of a thing whose zone is on its way to the GPU. */
void const*
RendererGpu_FindVertices(
    struct RendererGpu const* gpu,
    SceneId thing);

/* Once a frame, before the picture: frees the buffers of removed zones that no picture needs any
 * more, and of released zones over v3's limit. */
void
RendererGpu_FreeUnusedZones(void);

/* Which zones are drawn, and where the player is: when the GPU is full, the farthest zones go
 * first. */
void
RendererGpu_SetVisibleZones(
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

/* v3's built-in font for the loading screen: the cache's are not loaded yet. Once, at the start.
 */
void
RendererGpu_LoadLoadingFont(struct RendererGpu* gpu);

/* Copies what the driver says of the GPU into `out`, cut to fit. NULL: that is not said. What is
 * there already stays: a browser may have told the GPU's own name before (es3/es3_context.h). */
struct GpuDescription;
void
RendererGpu_CopyDescription(
    struct GpuDescription* out,
    char const* name,
    char const* driver);

/* struct Renderer's. */
void
RendererGpu_HandleCommand(
    void* user,
    struct SceneCommand const* command);
bool
RendererGpu_UploadData(
    void* user,
    struct SceneUploadRequest const* part);

/* TORIRS_BAKE_TRACE=1: compares our vertices with v3's as they go up. */
void
RendererGpu_StartVertexCheck(struct RendererGpu* gpu);
struct TRSPK_Triangles;
struct TRSPK_VBO;
void
RendererGpu_CheckVertices(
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
RendererGpu_GetVertexCheck(
    struct RendererGpu const* gpu,
    uint32_t* records,
    uint32_t* different);

#endif
