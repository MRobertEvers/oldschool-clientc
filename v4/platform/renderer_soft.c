/* v3's Soft3D, into the window's own pixels. It uploads nothing: textures, sprites and fonts it
 * reads from Scene as it draws, and of the commands it needs only which thing is where. */
#include "engine/boot_bar.h"
#include "engine/torirs_debug_font_baked.h"
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "platform/platform_renderer_soft3d.h"
#include "platform/renderer.h"
#include "platform/renderer_models.h"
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
    struct RendererModels models;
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

    RendererModels_Free(&self->models);
    ToriPlatform_Renderer_Soft3D_Free(self->soft);
    ToriMem_Free(ToriMem_Renderer(), self->scroll_scratch);
    ToriMem_Free(ToriMem_Renderer(), self);
}

static void
soft_set_workers(
    void* user,
    struct ToriDraw_FrameWorkers const* workers)
{
    ToriPlatform_Renderer_Soft3D_SetWorkers(((struct RendererSoft*)user)->soft, workers);
}

static void
soft_handle_command(
    void* user,
    struct SceneCommand const* command)
{
    struct RendererSoft* const self = user;

    if( command->kind == SCENE_RESET )
    {
        self->scene = command->u.reset.toridraw_scene;
        self->scrolled = ToriDraw_SceneTexState(self->scene)->scroll_cycles;
    }
    /* In the place of another one: v3 keeps what it has made for an outline or a shadow. */
    if( command->kind == SCENE_ADD_SPRITE )
        ToriPlatform_Renderer_Soft3D_Execute(
            self->soft,
            &(struct ToriRS_RenderCommand){ .kind = TORIRSRC_SPRITE_UNLOAD,
                                            .u.sprite_load.element_id = command->id });
    RendererModels_ApplyCommand(&self->models, command);
}

/* ---- draws ---- */

/* What plugins have marked on the ground, up to that of the entry `at`. */
static int
draw_ground_marks(
    struct RendererSoft* self,
    struct Picture const* picture,
    int from,
    int at)
{
    for( ; from < picture->ground_mark_count && picture->ground_marks[from].after_command == at;
         from++ )
    {
        struct ToriRS_Frame frame;
        struct ToriRS_RenderCommand command;

        ToriRS_FrameInit(&frame);
        ToriRS_FrameSetCanvas(&frame, picture->width, picture->height);
        ToriRS_FrameSetScene(&frame, self->scene);
        ToriRS_FrameSetEmit(&frame, &picture->ground_marks[from].draw_entry, 1);
        ToriRS_FrameBegin(&frame);
        while( ToriRS_FrameNextCommand(&frame, &command) )
            ToriPlatform_Renderer_Soft3D_Execute(self->soft, &command);
        ToriRS_FrameEnd(&frame);
    }
    return from;
}

static void
draw_picture(
    struct RendererSoft* self,
    struct Picture const* picture)
{
    struct ToriDraw_TextureState* const textures = ToriDraw_SceneTexState(self->scene);
    struct ToriRS_Frame frame = picture->v3_frame; /* a walk moves its cursors */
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
    /* Text alone is scaled in ToriDraw itself, which is told it for as long as this list is
     * drawn. */
    ToriDraw2D_FontSetOutputScale(
        PlatformWindow_Width(self->window),
        picture->width,
        PlatformWindow_Height(self->window),
        picture->height);
    ToriRS_FrameBegin(&frame);
    while( ToriRS_FrameNextCommand(&frame, &command) )
    {
        if( command.kind == TORIRSRC_END_3D )
            for( int i = 0; picture->world_order && i < picture->world_order->command_count; i++ )
            {
                if( RendererModels_MakeDrawCommand(&self->models, picture, &deck, i, &model) )
                    ToriPlatform_Renderer_Soft3D_Execute(self->soft, &model);
                marks = draw_ground_marks(self, picture, marks, i);
            }
        ToriPlatform_Renderer_Soft3D_Execute(self->soft, &command);
    }
    ToriRS_FrameEnd(&frame);
    ToriDraw2D_FontSetOutputScale(1, 1, 1, 1);
}

/* v3's baked font, for the cache's own are not there yet. */
static void
draw_loading_text(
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
        picture->loading_text,
        0xffffff,
        true,
        false,
        pixels);
}

/* So many pixels it fills for this picture: the window scales them to its own size. The loading bar
 * has no more than the canvas has. */
static void
resize_buffer(
    struct RendererSoft* self,
    struct Picture const* picture,
    bool loads)
{
    struct ClientScalePresent placed = { .render_w = picture->width, .render_h = picture->height };
    int width;
    int height;

    PlatformWindow_GameAreaPixels(self->window, &width, &height);
    if( !loads )
        ClientScale_Present(
            &picture->scaling, picture->width, picture->height, width, height, &placed);
    PlatformWindow_Resize(self->window, placed.render_w, placed.render_h);
}

static void
soft_draw(
    void* user,
    struct Picture const* picture)
{
    struct RendererSoft* const self = user;
    int const background = (int)TORIRS_SOFT3D_BG;
    bool const loads = picture->loading_percent >= 0 || picture->loading_text;
    int width;
    int height;
    int* pixels;

    resize_buffer(self, picture, loads);
    width = PlatformWindow_Width(self->window);
    height = PlatformWindow_Height(self->window);
    pixels = PlatformWindow_Pixels(self->window);
    assert(pixels);
    if( loads )
    {
        if( picture->loading_percent >= 0 )
            BootBar_Draw((uint32_t*)pixels, width, height, picture->loading_percent);
        else
            memset(pixels, 0, (size_t)width * (size_t)height * sizeof(*pixels));
        if( picture->loading_text )
            draw_loading_text(picture, pixels);
    }
    else
    {
        for( int i = 0; i < width * height; i++ )
            pixels[i] = background;
        ToriPlatform_Renderer_Soft3D_Init(self->soft, self->scene, pixels, width, height);
        ToriPlatform_Renderer_Soft3D_SetLayout(self->soft, picture->width, picture->height);
        ToriPlatform_Renderer_Soft3D_SetInterfaceScaleMode(self->soft, picture->interface_filter);
        ToriPlatform_Renderer_Soft3D_SetRsZBuffer(self->soft, picture->has_depth_test);
        draw_picture(self, picture);
    }
    PlatformWindow_Present(self->window);
}

static bool
soft_read_pixels(
    void* user,
    int* pixels,
    int width,
    int height)
{
    struct RendererSoft* const self = user;
    int const* const from = PlatformWindow_Pixels(self->window);
    int const from_width = PlatformWindow_Width(self->window);
    int const from_height = PlatformWindow_Height(self->window);

    if( !from )
        return false;
    for( int y = 0; y < height; y++ )
        for( int x = 0; x < width; x++ )
            pixels[y * width + x] =
                from[y * from_height / height * from_width + x * from_width / width];
    return true;
}

struct Renderer const Renderer_Soft = {
    .name = "soft",
    .kind = TORIRS_RENDERER_KIND_SOFTWARE,
    .features = { .scrolls_textures = true },
    .start = soft_start,
    .stop = soft_stop,
    .handle_command = soft_handle_command,
    .draw = soft_draw,
    .read_pixels = soft_read_pixels,
    .set_workers = soft_set_workers,
};
