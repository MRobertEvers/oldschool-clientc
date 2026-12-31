/*
 * What v3's OpenGL renderers are told of, for all of them (renderer_gpu.h). A still group is one of
 * its zones (3rd/trspk/core/trspk_host.h): told of, it is written down; baked and sent, a part at a
 * time, when Scene asks. What moves is only written down, and goes up with each picture that shows
 * it.
 */
#include "platform/renderer_gpu.h"

#include "core/trspk_bake.h"
#include "core/trspk_host.h"
#include "core/trspk_zone.h"
#include "engine/torirs_debug_font_baked.h"
#include "game/picture.h"
#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "render/trspk_toridraw.h"
#include "toridraw_font.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stddef.h>

/* As v3's loads want it: 128 x 128. */
#define TEXTURE_BYTES (128 * 128 * 4)

enum
{
    BUFFERS_FREED_A_PICTURE = 4 /* a map has some 300: they are gone after two seconds */
};

/* An asset that is sent: a texture, a font or a sprite. By id. */
struct Asset
{
    enum SceneKind kind;
    union SceneData data;
    struct ScenePart*
        parts; /* NULL: there is none by this id. A sprite has one for each of its frames */
    int part_count;
};

_Static_assert(
    sizeof(struct ScenePart) == sizeof(struct TRSPK_ZonePart),
    "a part is one thing");
_Static_assert(
    offsetof(
        struct ScenePart,
        vertices) ==
        offsetof(
            struct TRSPK_ZonePart,
            vertices),
    "a part is one thing");

void
RendererGpu_Free(struct RendererGpu* gpu)
{
    assert(gpu);
    RendererThings_Free(&gpu->things);
    for( int i = 0; i < gpu->asset_count; i++ )
        ToriMem_Free(ToriMem_Renderer(), gpu->assets[i].parts);
    ToriMem_Free(ToriMem_Renderer(), gpu->assets);
}

/* ---- told of groups ---- */

static void
zone_command(
    struct RendererGpu* gpu,
    enum ToriRS_RenderCommandKind kind,
    struct Told const* group)
{
    struct ToriRS_RenderCommand const command = {
        .kind = kind,
        .u.zone = { .zone_x = group->zone_x, .zone_z = group->zone_z, .tag = group->number },
    };

    gpu->execute(gpu->driver, &command);
}

void
RendererGpu_GroupBegin(
    void* user,
    SceneId id,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    struct RendererGpu* const gpu = user;
    struct Told const* const group = RendererThings_Group(&gpu->things, id, kind, corner);

    if( kind == SCENE_STILL )
        zone_command(gpu, TORIRSRC_ZONE_BEGIN, group);
}

void
RendererGpu_GroupAdd(
    void* user,
    SceneId group_id,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct RendererGpu* const gpu = user;
    struct Told* const thing = RendererThings_Add(&gpu->things, group_id, id, model, place);
    struct Told const* const group = RendererThings_Get(&gpu->things, group_id);
    struct ToriRS_RenderCommand add = { .kind = TORIRSRC_BATCH3D_MODEL_ADD };

    /* One too large for v3's buffers, or without a face, is none of the zone's. */
    thing->loose =
        group->kind == SCENE_STILL && !trspk_zone_record_fits(trspk_toridraw_face_count(model));
    thing->pose = ++gpu->poses;
    if( group->kind == SCENE_MOVING || thing->loose )
        return;
    add.u.batch = (struct ToriRS_RenderCommand_Batch){
        .element_id = id,
        .model = model,
        .world_position = *place,
        .zone_x = group->zone_x,
        .zone_z = group->zone_z,
    };
    add.u.batch.world_position.x -= group->zone_x * TRSPK_ZONE_UNITS;
    add.u.batch.world_position.z -= group->zone_z * TRSPK_ZONE_UNITS;
    gpu->execute(gpu->driver, &add);
}

void
RendererGpu_Baked(
    void* user,
    SceneId id,
    void const* vertices)
{
    RendererThings_Get(&((struct RendererGpu*)user)->things, id)->baked = vertices;
}

void const*
RendererGpu_FindVertices(
    struct RendererGpu const* gpu,
    SceneId thing)
{
    struct Told const* const told = RendererThings_Get(&gpu->things, thing);

    return RendererThings_Get(&gpu->things, told->group)->shown ? NULL : told->baked;
}

void
RendererGpu_GroupEnd(
    void* user,
    SceneId id)
{
    struct RendererGpu* const gpu = user;
    struct Told const* const group = RendererThings_Get(&gpu->things, id);

    if( group->kind == SCENE_STILL )
        zone_command(gpu, TORIRSRC_ZONE_END, group);
}

void
RendererGpu_GroupShow(
    void* user,
    SceneId group)
{
    RendererThings_Get(&((struct RendererGpu*)user)->things, group)->shown = true;
}

void
RendererGpu_GroupDrop(
    void* user,
    SceneId id)
{
    struct RendererGpu* const gpu = user;
    struct Told const* const group = RendererThings_Get(&gpu->things, id);

    if( group->kind == SCENE_STILL )
        zone_command(gpu, TORIRSRC_ZONE_DROP, group);
    RendererThings_Remove(&gpu->things, id);
}

/* The GPU has nothing of it any more. */
static void
unload(
    struct RendererGpu* gpu,
    SceneId thing)
{
    struct ToriRS_RenderCommand const command = { .kind = TORIRSRC_MODEL_UNLOAD,
                                                  .u.model_load.element_id = thing };

    gpu->execute(gpu->driver, &command);
}

void
RendererGpu_Posed(
    void* user,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct RendererGpu* const gpu = user;
    struct Told* const thing = RendererThings_Get(&gpu->things, id);

    thing->model = model;
    thing->place = *place;
    thing->pose = ++gpu->poses;
}

/* ---- told of assets ---- */

static uint32_t
font_bytes(struct ToriDraw_Font const* font)
{
    uint32_t bytes = 0;

    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
        bytes += (uint32_t)(font->glyph_width[i] * font->glyph_height[i]) * 4u;
    return bytes;
}

static uint32_t
part_bytes(
    enum SceneKind kind,
    union SceneData const* data,
    int part)
{
    if( kind == SCENE_TEXTURE )
        return TEXTURE_BYTES;
    if( kind == SCENE_FONT )
        return font_bytes(data->font);
    return (uint32_t)(data->sprite.frames[part]->width * data->sprite.frames[part]->height) * 4u;
}

void
RendererGpu_Added(
    void* user,
    SceneId id,
    enum SceneKind kind,
    union SceneData const* data)
{
    struct RendererGpu* const gpu = user;
    int count = gpu->asset_count ? gpu->asset_count : 1024;
    struct Asset* asset;

    /* A model is drawn as a thing of a group, an animation not at all. */
    if( kind != SCENE_TEXTURE && kind != SCENE_FONT && kind != SCENE_SPRITE )
        return;
    while( count <= id )
        count *= 2;
    if( count > gpu->asset_count )
    {
        gpu->assets =
            ToriMem_Realloc(ToriMem_Renderer(), gpu->assets, (size_t)count * sizeof(*gpu->assets));
        assert(gpu->assets);
        for( int i = gpu->asset_count; i < count; i++ )
            gpu->assets[i] = (struct Asset){ 0 };
        gpu->asset_count = count;
    }
    asset = &gpu->assets[id];
    assert(!asset->parts);
    *asset = (struct Asset){ .kind = kind,
                             .data = *data,
                             .part_count = kind == SCENE_SPRITE ? data->sprite.count : 1 };
    asset->parts =
        ToriMem_Calloc(ToriMem_Renderer(), (size_t)asset->part_count + 1, sizeof(*asset->parts));
    assert(asset->parts);
    for( int i = 0; i < asset->part_count; i++ )
        asset->parts[i].bytes = part_bytes(kind, data, i);
}

/* v3 sends a sprite when it is first drawn, and has no other way in. So it is drawn, one pixel of
 * it and that one invisible, between two pictures: in a picture each one would break off what the
 * GPU is drawing. (What is made of it for an outline or a shadow still goes up with the
 * picture.) */
static void
send_sprite(
    struct RendererGpu* gpu,
    SceneId id,
    int frame)
{
    struct ToriRS_RenderCommand const begin = { .kind = TORIRSRC_BEGIN_2D };
    struct ToriRS_RenderCommand const end = { .kind = TORIRSRC_END_2D };
    struct ToriRS_RenderCommand const draw = {
        .kind = TORIRSRC_SPRITE,
        .u.sprite = { .scene_id = id,
                     .atlas_index = frame,
                     .scissor_w = 1,
                     .scissor_h = 1,
                     .trans = 255 },
    };

    /* Or each sprite cost a phone two passes over the whole picture, 30 ms. */
    gpu->scale_interface(gpu->driver, false);
    gpu->execute(gpu->driver, &begin);
    gpu->execute(gpu->driver, &draw);
    gpu->execute(gpu->driver, &end);
    gpu->scale_interface(gpu->driver, true);
}

static void
forget_asset(
    struct RendererGpu* gpu,
    SceneId id)
{
    ToriMem_Free(ToriMem_Renderer(), gpu->assets[id].parts);
    gpu->assets[id] = (struct Asset){ 0 };
}

static void
asset_command(
    struct RendererGpu* gpu,
    SceneId id,
    bool load)
{
    struct Asset const* const asset = &gpu->assets[id];
    struct ToriRS_RenderCommand command = { .kind = TORIRSRC_NONE };

    if( asset->kind == SCENE_TEXTURE )
    {
        command.kind = load ? TORIRSRC_TEX_LOAD : TORIRSRC_TEX_UNLOAD;
        command.u.tex_load.texture_id = asset->data.texture.name;
        command.u.tex_load.texture = asset->data.texture.pixels;
    }
    else if( asset->kind == SCENE_SPRITE )
    {
        assert(!load);
        command.kind = TORIRSRC_SPRITE_UNLOAD;
        command.u.sprite_load.element_id = id;
    }
    else
    {
        command.kind = load ? TORIRSRC_FONT_LOAD : TORIRSRC_FONT_UNLOAD;
        command.u.font_load.font_id = id;
        command.u.font_load.font = asset->data.font;
    }
    gpu->execute(gpu->driver, &command);
}

void
RendererGpu_LoadBarFont(struct RendererGpu* gpu)
{
    struct ToriRS_RenderCommand command = { .kind = TORIRSRC_FONT_LOAD };

    command.u.font_load.font_id = RENDERER_BAR_FONT;
    command.u.font_load.font = ToriRSChromeFont_Menu();
    gpu->execute(gpu->driver, &command);
}

void
RendererGpu_Removed(
    void* user,
    SceneId id)
{
    struct RendererGpu* const gpu = user;

    if( id < gpu->asset_count && gpu->assets[id].parts )
    {
        asset_command(gpu, id, false);
        forget_asset(gpu, id);
    }
    else if( RendererThings_IsKnown(&gpu->things, id) )
    {
        RendererThings_Remove(&gpu->things, id);
        unload(gpu, id);
    }
    /* Else a model or an animation, of which nothing is kept. */
}

void
RendererGpu_Cleared(void* user)
{
    struct RendererGpu* const gpu = user;
    struct ToriRS_RenderCommand const zones = { .kind = TORIRSRC_WORLD_CLEAR,
                                                .u.world_clear.scene_reset = true };

    for( SceneId id = 1; id < gpu->asset_count; id++ )
        if( gpu->assets[id].parts )
        {
            asset_command(gpu, id, false);
            forget_asset(gpu, id);
        }
    gpu->execute(gpu->driver, &zones);
    RendererThings_RemoveWithGroup(&gpu->things);
}

/* ---- asked for work ---- */

static bool
is_asset(
    struct RendererGpu const* gpu,
    SceneId id)
{
    return id < gpu->asset_count && gpu->assets[id].parts;
}

int
RendererGpu_Parts(
    void* user,
    SceneId id,
    struct ScenePart const** out_parts)
{
    struct RendererGpu* const gpu = user;
    struct Told const* group;
    int count;

    if( is_asset(gpu, id) )
    {
        *out_parts = gpu->assets[id].parts;
        return gpu->assets[id].part_count;
    }
    /* An asset that does not go up. (A moving group is not asked for.) */
    if( !RendererThings_IsKnown(&gpu->things, id) )
        return 0;
    group = &gpu->things.told[id];
    count = trspk_host_zone_parts(
        group->zone_x, group->zone_z, group->number, (struct TRSPK_ZonePart const**)out_parts);
    assert(count >= 0);
    return count;
}

void
RendererGpu_Bake(
    void* user,
    SceneId id,
    int part,
    uint32_t from,
    uint32_t count)
{
    struct Told const* const group = RendererThings_Get(&((struct RendererGpu*)user)->things, id);

    trspk_host_zone_bake(group->zone_x, group->zone_z, group->number, part, from, count);
}

bool
RendererGpu_Buffer(
    void* user,
    SceneId id,
    int part)
{
    struct RendererGpu* const gpu = user;
    struct Told const* group;

    if( gpu->away )
        return false;
    if( is_asset(gpu, id) )
        return true;
    group = RendererThings_Get(&gpu->things, id);
    return trspk_host_zone_buffer(group->zone_x, group->zone_z, group->number, part);
}

bool
RendererGpu_Send(
    void* user,
    SceneId id,
    int part)
{
    struct RendererGpu* const gpu = user;
    struct Told const* group;

    if( gpu->away )
        return false;
    if( is_asset(gpu, id) )
    {
        if( gpu->assets[id].kind == SCENE_SPRITE )
            send_sprite(gpu, id, part);
        else
            asset_command(gpu, id, true);
        return true;
    }
    group = RendererThings_Get(&gpu->things, id);
    return trspk_host_zone_send(group->zone_x, group->zone_z, group->number, part);
}

/* ---- draws ---- */

static uint64_t
no_clock(void* user)
{
    (void)user;
    return 0;
}

void
RendererGpu_FreeUnusedZones(void)
{
    /* v3 counts its pictures here. Without it each buffer that was ever drawn from is taken to be
     * in use still, and none is free again. */
    struct Ledger ledger;

    Ledger_Init(&ledger, no_clock, NULL);
    Ledger_SetCounted(&ledger, true);
    ledger.kind[LEDGER_BUFFER].counted_amount = BUFFERS_FREED_A_PICTURE;
    trspk_bake_host_step(&ledger, true);
}

void
RendererGpu_SetMap(
    struct RendererGpu* gpu,
    struct Picture const* picture)
{
    struct ToriRS_RenderCommand const present = {
        .kind = TORIRSRC_WORLD_PRESENT,
        .u.zone = { .zone_x = picture->zone_x,
                   .zone_z = picture->zone_z,
                   .size_zones = picture->zones },
    };

    trspk_host_player(picture->player_zone_x, picture->player_zone_z);
    if( gpu->zone_x == picture->zone_x && gpu->zone_z == picture->zone_z &&
        gpu->zones == picture->zones )
        return;
    gpu->zone_x = picture->zone_x;
    gpu->zone_z = picture->zone_z;
    gpu->zones = picture->zones;
    gpu->execute(gpu->driver, &present);
}

void
RendererGpu_UseScene(
    struct RendererGpu* gpu,
    struct ToriDraw_Scene* scene)
{
    assert(scene);
    gpu->scene = scene;
    gpu->element = ToriDraw_SceneElementAdd(scene); /* it goes with the scene */
}

/* What moves is baked with each picture. But v3 keeps the last vertices (render/trspk_pose_pool.h),
 * and copies them when the same comes again at the same place: one who stands holds each frame of
 * his animation for some pictures. It knows a pose by an element of its scene. So there is one,
 * which has a thing's model while that is drawn, and whose revision is the number of the pose. */
static void
draw_moving(
    struct RendererGpu* gpu,
    struct ToriRS_RenderCommand* draw,
    uint32_t pose)
{
    struct ToriDraw_SceneElement* const element =
        ToriDraw_SceneElementGet(gpu->scene, gpu->element);

    draw->u.model.element_id = gpu->element;
    element->model = draw->u.model.model;
    element->model_revision = pose;
    element->posed_primary = 0;
    gpu->forget(gpu->driver, gpu->element); /* the faces of the one before */
    gpu->execute(gpu->driver, draw);
    element->model = (struct ToriDraw_ModelHandle){ 0 }; /* the scene would free it */
}

void
RendererGpu_DrawPicture(
    struct RendererGpu* gpu,
    struct Picture const* picture,
    struct ToriRS_Frame* frame)
{
    struct ToriRS_RenderCommand command;
    struct ToriRS_RenderCommand model;
    int deck = 0;

    while( ToriRS_FrameNextCommand(frame, &command) )
    {
        if( command.kind == TORIRSRC_END_3D )
            for( int i = 0; picture->world && i < picture->world->command_count; i++ )
                if( RendererThings_MakeDraw(&gpu->things, picture, &deck, i, &model) )
                {
                    if( model.u.model.dynamic )
                        draw_moving(
                            gpu,
                            &model,
                            RendererThings_Get(&gpu->things, model.u.model.element_id)->pose);
                    else
                        gpu->execute(gpu->driver, &model);
                }
        gpu->execute(gpu->driver, &command);
    }
}
