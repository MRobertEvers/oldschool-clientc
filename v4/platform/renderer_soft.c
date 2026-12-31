/* v3's Soft3D, into the window's own pixels. It uploads nothing: textures, sprites and fonts it
 * reads from Scene as it draws, and of what is told it needs only which thing is where. */
#include "engine/boot_bar.h"
#include "engine/torirs_debug_font_baked.h"
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "platform/platform_renderer_soft3d.h"
#include "platform/renderer.h"
#include "platform/renderer_things.h"
#include "render/torirs_renderer_kind.h"
#include "toridraw.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

struct RendererSoft
{
    struct PlatformWindow* window;
    struct ToriDraw_Scene* scene;
    struct ToriPlatform_Renderer_Soft3D* soft;
    struct RendererThings things;
    /* Water and fire: the scene's clock, as far as their texels are moved. */
    uint32_t scrolled;
    int* scroll_scratch;
};

static void*
soft_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    struct RendererSoft* const self = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*self));

    assert(self);
    self->window = window;
    self->soft = ToriPlatform_Renderer_Soft3D_New();
    self->scroll_scratch = ToriMem_Calloc(
        ToriMem_Renderer(), TORIDRAW_TEXTURE_ANIM_SCRATCH_INTS, sizeof(*self->scroll_scratch));
    assert(self->scroll_scratch);
    return self;
}

static void
soft_stop(void* user)
{
    struct RendererSoft* const self = user;

    RendererThings_Free(&self->things);
    ToriPlatform_Renderer_Soft3D_Free(self->soft);
    ToriMem_Free(ToriMem_Renderer(), self->scroll_scratch);
    ToriMem_Free(ToriMem_Renderer(), self);
}

static void
soft_use(
    void* user,
    struct ToriDraw_Scene* scene)
{
    struct RendererSoft* const self = user;

    assert(scene);
    self->scene = scene;
    self->scrolled = ToriDraw_SceneTexState(scene)->scroll_cycles;
}

static void
soft_draw_together(
    void* user,
    struct ToriDraw_FrameWorkers const* workers)
{
    ToriPlatform_Renderer_Soft3D_SetWorkers(((struct RendererSoft*)user)->soft, workers);
}

/* ---- told ---- */

static void
soft_group_begin(
    void* user,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    (void)RendererThings_Group(&((struct RendererSoft*)user)->things, group, kind, corner);
}

static void
soft_group_add(
    void* user,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    (void)RendererThings_Add(&((struct RendererSoft*)user)->things, group, id, model, place);
}

static void
soft_group_show(
    void* user,
    SceneId group)
{
    RendererThings_Get(&((struct RendererSoft*)user)->things, group)->shown = true;
}

static void
soft_group_drop(
    void* user,
    SceneId group)
{
    RendererThings_Remove(&((struct RendererSoft*)user)->things, group);
}

static void
soft_posed(
    void* user,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct Told* const thing = RendererThings_Get(&((struct RendererSoft*)user)->things, id);

    thing->model = model;
    thing->place = *place;
}

/* Of assets it was told nothing that it kept. */
static void
soft_removed(
    void* user,
    SceneId id)
{
    struct RendererThings* const things = &((struct RendererSoft*)user)->things;

    if( RendererThings_IsKnown(things, id) )
        RendererThings_Remove(things, id);
}

static void
soft_cleared(void* user)
{
    RendererThings_RemoveWithGroup(&((struct RendererSoft*)user)->things);
}

/* ---- draws ---- */

/* What plugins have marked on the ground, up to that of the entry `at`. */
static int
draw_marks(
    struct RendererSoft* self,
    struct Picture const* picture,
    int from,
    int at)
{
    for( ; from < picture->mark_count && picture->marks[from].after == at; from++ )
    {
        struct ToriRS_Frame frame;
        struct ToriRS_RenderCommand command;

        ToriRS_FrameInit(&frame);
        ToriRS_FrameSetCanvas(&frame, picture->width, picture->height);
        ToriRS_FrameSetScene(&frame, self->scene);
        ToriRS_FrameSetEmit(&frame, &picture->marks[from].drawn, 1);
        ToriRS_FrameBegin(&frame);
        while( ToriRS_FrameNextCommand(&frame, &command) )
            ToriPlatform_Renderer_Soft3D_Execute(self->soft, &command);
        ToriRS_FrameEnd(&frame);
    }
    return from;
}

static void
draw_list(
    struct RendererSoft* self,
    struct Picture const* picture)
{
    struct ToriDraw_TextureState* const textures = ToriDraw_SceneTexState(self->scene);
    struct ToriRS_Frame frame = picture->frame; /* a walk moves its cursors */
    struct ToriRS_RenderCommand command;
    struct ToriRS_RenderCommand model;
    int deck = 0;
    int marks = 0;

    ToriDraw_TextureMapAnimate(
        &textures->texture_map,
        (int)(textures->scroll_cycles - self->scrolled),
        self->scroll_scratch,
        TORIDRAW_TEXTURE_ANIM_SCRATCH_INTS);
    self->scrolled = textures->scroll_cycles;
    ToriRS_FrameSetScene(&frame, self->scene);
    ToriRS_FrameBegin(&frame);
    while( ToriRS_FrameNextCommand(&frame, &command) )
    {
        if( command.kind == TORIRSRC_END_3D )
            for( int i = 0; picture->world && i < picture->world->command_count; i++ )
            {
                if( RendererThings_MakeDraw(&self->things, picture, &deck, i, &model) )
                    ToriPlatform_Renderer_Soft3D_Execute(self->soft, &model);
                marks = draw_marks(self, picture, marks, i);
            }
        ToriPlatform_Renderer_Soft3D_Execute(self->soft, &command);
    }
    ToriRS_FrameEnd(&frame);
}

/* v3's baked font, for the cache's own are not there yet. */
static void
draw_words(
    struct Picture const* picture,
    int* pixels)
{
    int const width = picture->width;
    int const height = picture->height;
    struct ToriDraw_ViewPort view = { .width = width,
                                      .height = height,
                                      .stride = width,
                                      .x_center = width / 2,
                                      .y_center = height / 2,
                                      .clip_right = width,
                                      .clip_bottom = height };

    (void)ToriDraw2D_DrawString(
        ToriRSChromeFont_Menu(),
        &view,
        BootBar_OriginX(width) + BOOT_BAR_W / 2,
        BootBar_OriginY(height) + BOOT_BAR_TEXT_BASELINE,
        picture->loading_words,
        0xffffff,
        true,
        false,
        pixels);
}

static void
soft_draw(
    void* user,
    struct Picture const* picture)
{
    struct RendererSoft* const self = user;
    int const width = picture->width;
    int const height = picture->height;
    int const background = (int)TORIRS_SOFT3D_BG;
    int* pixels;

    PlatformWindow_Resize(self->window, width, height);
    pixels = PlatformWindow_Pixels(self->window);
    assert(pixels);
    if( picture->loading_percent >= 0 || picture->loading_words )
    {
        if( picture->loading_percent >= 0 )
            BootBar_Draw((uint32_t*)pixels, width, height, picture->loading_percent);
        else
            memset(pixels, 0, (size_t)width * (size_t)height * sizeof(*pixels));
        if( picture->loading_words )
            draw_words(picture, pixels);
    }
    else
    {
        for( int i = 0; i < width * height; i++ )
            pixels[i] = background;
        ToriPlatform_Renderer_Soft3D_Init(self->soft, self->scene, pixels, width, height);
        ToriPlatform_Renderer_Soft3D_SetRsZBuffer(self->soft, picture->with_depth);
        draw_list(self, picture);
    }
    PlatformWindow_Present(self->window);
}

static bool
soft_read(
    void* user,
    int* pixels,
    int width,
    int height)
{
    struct RendererSoft* const self = user;

    if( PlatformWindow_Width(self->window) != width ||
        PlatformWindow_Height(self->window) != height )
        return false;
    memcpy(
        pixels,
        PlatformWindow_Pixels(self->window),
        (size_t)width * (size_t)height * sizeof(*pixels));
    return true;
}

struct Renderer const Renderer_Soft = {
    .name = "soft",
    .kind = TORIRS_RENDERER_KIND_SOFTWARE,
    .features = { .scrolls_textures = true },
    .start = soft_start,
    .stop = soft_stop,
    .use = soft_use,
    .draw = soft_draw,
    .read = soft_read,
    .draw_together = soft_draw_together,
    .told = {
        .group_begin = soft_group_begin,
        .group_add = soft_group_add,
        .group_show = soft_group_show,
        .group_drop = soft_group_drop,
        .posed = soft_posed,
        .removed = soft_removed,
        .cleared = soft_cleared,
    },
};
