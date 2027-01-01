/*
 * What v3's OpenGL renderers do with Scene's commands and uploads (renderer_gpu.h). A still group
 * is one of its zones (3rd/trspk/core/trspk_host.h). What moves is only written down, and goes up
 * with each picture that shows it.
 */
#include "platform/renderer_gpu.h"

#include "core/trspk_bake.h"
#include "core/trspk_host.h"
#include "core/trspk_triangles.h"
#include "core/trspk_vbo.h"
#include "core/trspk_zone.h"
#include "engine/torirs_debug_font_baked.h"
#include "game/picture.h"
#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "render/trspk_toridraw.h"
#include "telemetry/telemetry.h"
#include "toridraw_font.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

enum
{
    BUFFERS_FREED_PER_FRAME = 4, /* a map has some 300: they are gone after two seconds */
    MAX_RELEASED_ZONES = 512     /* a few maps' edges: v3's FOUND_MAX */
};

/* A zone that was let go, and may be held. v3's store knows it by its place and tag, and whether it
 * is there still. */
struct ReleasedZone
{
    int zone_x;
    int zone_z;
    uint32_t tag; /* 0: none */
    uint64_t content;
};

/* An asset that the GPU has, or a part of it: a texture, a font or a sprite. By id. */
struct UploadedAsset
{
    bool is_set; /* there is one by this id */
    enum SceneKind kind;
    union SceneData data;
};

struct VertexCheck
{
    struct TRSPK_VBO* vertices;
    struct TRSPK_Triangles triangles;
    uint32_t records;
    uint32_t different;
};

static void
print_vertex_check(struct VertexCheck const* check)
{
    TORI_TELEM_LINE(
        PACER, "bake check: %u records, %u of them different\n", check->records, check->different);
}

void
RendererGpu_Free(struct RendererGpu* gpu)
{
    assert(gpu);
    RendererModels_Free(&gpu->models);
    if( gpu->vertex_check )
    {
        print_vertex_check(gpu->vertex_check);
        trspk_vbo_free(gpu->vertex_check->vertices);
        trspk_triangles_free(&gpu->vertex_check->triangles);
        ToriMem_Free(ToriMem_Renderer(), gpu->vertex_check);
    }
    ToriMem_Free(ToriMem_Renderer(), gpu->assets);
    ToriMem_Free(ToriMem_Renderer(), gpu->released_zones);
}

/* ---- zones ---- */

static void
execute_zone_command(
    struct RendererGpu* gpu,
    enum ToriRS_RenderCommandKind kind,
    struct RendererGroup const* group)
{
    struct ToriRS_RenderCommand const command = {
        .kind = kind,
        .u.zone = { .zone_x = group->zone_x, .zone_z = group->zone_z, .tag = group->tag },
    };

    gpu->execute(gpu->driver, &command);
}

/* A buffer for this part, as v3's trspk_bake_part_buffer takes one; but that does it with the
 * part's vertices in its scratch, and here it is known before how many they are. One that is free
 * costs no call. False: there is none and `makes` is false, or the GPU has refused. */
static bool
reserve_chunk_buffer(
    struct RendererGpu* gpu,
    SceneId id,
    int part,
    bool makes)
{
    struct RendererGroup const* const group = RendererModels_FindGroup(&gpu->models, id);
    struct TRSPK_Bake* const bake = trspk_bake_host_active();
    uint32_t const at = trspk_zone_named(bake->zones, group->zone_x, group->zone_z, group->tag);
    struct TRSPK_Zone* const zone = &bake->zones->zones[at];
    struct TRSPK_Part* const it = &bake->zones->parts[zone->parts[part]];
    uint32_t const wanted = trspk_zone_class_vertices(zone->part_sizes[part].vertices);

    assert(at < TRSPK_ZONE_CAP);
    if( it->buffer )
        return true;
    if( !makes && !trspk_zone_buffer_free(bake, wanted) )
        return false;
    it->buffer = trspk_zone_buffer_take(bake, wanted, &it->buffer_vertices);
    if( !it->buffer )
        return false;
    zone->buffer_vertices += it->buffer_vertices;
    return true;
}

/* The three that follow are v3's stream_note_found, stream_found and td_zone_emit_held. */
static void
remember_released_zone(
    struct RendererGpu* gpu,
    struct RendererGroup const* zone)
{
    if( !gpu->released_zones )
    {
        gpu->released_zones =
            ToriMem_Calloc(ToriMem_Renderer(), MAX_RELEASED_ZONES, sizeof(*gpu->released_zones));
        assert(gpu->released_zones);
    }
    gpu->released_zones[gpu->released_next++ % MAX_RELEASED_ZONES] =
        (struct ReleasedZone){ zone->zone_x, zone->zone_z, zone->tag, zone->content };
}

/* The tag of the zone that is held and is what this one is, and stays now; or 0. */
static uint32_t
reclaim_released_zone(
    struct RendererGpu* gpu,
    struct RendererGroup const* zone)
{
    for( int i = 0; gpu->released_zones && zone->content && i < MAX_RELEASED_ZONES; i++ )
    {
        struct ReleasedZone* const found = &gpu->released_zones[i];
        uint32_t const tag = found->tag;

        if( !tag || found->content != zone->content || found->zone_x != zone->zone_x ||
            found->zone_z != zone->zone_z )
            continue;
        found->tag = 0;
        if( trspk_host_zone_claim(zone->zone_x, zone->zone_z, tag) )
            return tag;
    }
    return 0;
}

/* Its records are drawn for these things from here on. They were sent for others, that were the
 * same in the same order. */
static void
reuse_zone(
    struct RendererGpu* gpu,
    struct SceneUpload const* upload,
    struct RendererGroup const* group)
{
    struct ToriRS_RenderCommand command = {
        .kind = TORIRSRC_ZONE_KEEP,
        .u.zone = { .zone_x = group->zone_x,
                   .zone_z = group->zone_z,
                   .tag = group->tag,
                   .keep_count = upload->instance_count },
    };
    struct ToriDraw_ZoneKeepEntry* const keep =
        ToriMem_Calloc(ToriMem_Renderer(), (size_t)upload->instance_count + 1, sizeof(*keep));

    assert(keep);
    for( int i = 0; i < upload->instance_count; i++ )
    {
        struct ModelInstance const* const thing = &upload->instances[i];

        /* Else it had no content. */
        assert(thing->id);
        keep[i] = (struct ToriDraw_ZoneKeepEntry){
            .element_id = thing->id,
            .face_count = trspk_toridraw_face_count(thing->model),
            .model = thing->model,
        };
        RendererModels_AddModel(&gpu->models, upload->id, thing->id, thing->model, &thing->place)
            ->drawn_loose = !trspk_zone_record_fits(keep[i].face_count);
    }
    command.u.zone.keep = keep;
    gpu->execute(gpu->driver, &command);
    ToriMem_Free(ToriMem_Renderer(), keep);
}

/* For v3 a zone is there from here on, and drawn when its last part is up. */
static void
prepare_zone(
    struct RendererGpu* gpu,
    struct SceneUpload* upload)
{
    struct RendererGroup* const group =
        RendererModels_AddGroup(&gpu->models, upload->id, SCENE_GROUP_STATIC, &upload->corner);
    uint32_t held;
    struct TRSPK_ZonePart const* parts;
    int count;

    group->content = upload->content_hash;
    held = reclaim_released_zone(gpu, group);
    group->tag = held ? held : group->tag;
    upload->chunk_count = 0;
    upload->was_cached = held != 0;
    if( held )
    {
        reuse_zone(gpu, upload, group);
        return;
    }
    execute_zone_command(gpu, TORIRSRC_ZONE_BEGIN, group);
    for( int i = 0; i < upload->instance_count; i++ )
    {
        struct ModelInstance const* const thing = &upload->instances[i];
        struct ToriRS_RenderCommand add = { .kind = TORIRSRC_BATCH3D_MODEL_ADD };
        struct RendererModel* model;

        if( !thing->id )
            continue;
        model = RendererModels_AddModel(
            &gpu->models, upload->id, thing->id, thing->model, &thing->place);
        /* One too large for v3's buffers, or without a face, is none of the zone's. */
        model->drawn_loose = !trspk_zone_record_fits(trspk_toridraw_face_count(thing->model));
        if( model->drawn_loose )
            continue;
        add.u.batch = (struct ToriRS_RenderCommand_Batch){
            .element_id = thing->id,
            .model = thing->model,
            .world_position = thing->place,
            .zone_x = group->zone_x,
            .zone_z = group->zone_z,
        };
        add.u.batch.world_position.x -= group->zone_x * TRSPK_ZONE_UNITS;
        add.u.batch.world_position.z -= group->zone_z * TRSPK_ZONE_UNITS;
        gpu->execute(gpu->driver, &add);
    }
    execute_zone_command(gpu, TORIRSRC_ZONE_END, group);
    count = trspk_host_zone_parts(group->zone_x, group->zone_z, group->tag, &parts);
    assert(count >= 0);
    assert(count <= upload->instance_count);
    upload->chunk_count = count;
    for( int i = 0; i < count; i++ )
        upload->chunks[i] = (struct SceneUploadChunk){
            .kb = (int)(parts[i].bytes / 1024),
            .has_buffer = reserve_chunk_buffer(gpu, upload->id, i, false),
        };
}

/* `whole`: it may be held. */
static void
remove_zone(
    struct RendererGpu* gpu,
    SceneId id,
    bool whole)
{
    struct RendererGroup const* const group = RendererModels_FindGroup(&gpu->models, id);

    execute_zone_command(gpu, whole ? TORIRSRC_ZONE_UNBIND : TORIRSRC_ZONE_DROP, group);
    if( whole )
        remember_released_zone(gpu, group);
    RendererModels_RemoveRecord(&gpu->models, id);
}

/* They are made by now. */
static void
store_instance_vertices(
    struct RendererGpu* gpu,
    struct SceneUpload const* upload)
{
    for( int i = 0; i < upload->instance_count; i++ )
    {
        struct ModelInstance const* const thing = &upload->instances[i];

        if( !thing->id )
            continue;
        RendererModels_GetUpload(&gpu->models, thing->id)->vertices = thing->vertices;
        assert(RendererModels_GetModel(&gpu->models, thing->id)->drawn_loose == !thing->vertices);
    }
}

/* Into v3's scratch, and into its buffer. */
static bool
send_zone_chunk(
    struct RendererGpu* gpu,
    SceneId id,
    int part)
{
    struct RendererGroup const* const group = RendererModels_FindGroup(&gpu->models, id);
    struct TRSPK_ZonePart const* parts;
    int const count = trspk_host_zone_parts(group->zone_x, group->zone_z, group->tag, &parts);

    assert(part < count);
    (void)count;
    trspk_host_zone_bake(group->zone_x, group->zone_z, group->tag, part, 0, parts[part].vertices);
    /* It has one: this only says so to v3. */
    return trspk_host_zone_buffer(group->zone_x, group->zone_z, group->tag, part) &&
           trspk_host_zone_send(group->zone_x, group->zone_z, group->tag, part);
}

static bool
upload_zone(
    struct RendererGpu* gpu,
    struct SceneUploadRequest const* part)
{
    SceneId const id = part->upload->id;

    if( part->step == UPLOAD_MAKE_BUFFER )
        return reserve_chunk_buffer(gpu, id, part->chunk, true);
    if( part->step == UPLOAD_SEND_CHUNK && part->chunk == 0 )
        store_instance_vertices(gpu, part->upload);
    if( part->step == UPLOAD_SEND_CHUNK )
        return send_zone_chunk(gpu, id, part->chunk);
    /* A Task that has ended may have left it half done. */
    if( RendererModels_IsKnown(&gpu->models, id) )
        remove_zone(gpu, id, false);
    prepare_zone(gpu, part->upload);
    return true;
}

void const*
RendererGpu_FindVertices(
    struct RendererGpu const* gpu,
    SceneId thing)
{
    void const* const vertices = RendererModels_GetUpload(&gpu->models, thing)->vertices;

    assert(vertices && "Scene has made them");
    return vertices;
}

/* ---- checked ---- */

void
RendererGpu_StartVertexCheck(struct RendererGpu* gpu)
{
    if( !ToriTelemetry_DebugEnv("TORIRS_BAKE_TRACE") )
        return;
    gpu->vertex_check = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*gpu->vertex_check));
    assert(gpu->vertex_check);
}

void
RendererGpu_CheckVertices(
    struct RendererGpu* gpu,
    int format,
    void (*bake)(
        void* driver,
        uint32_t part,
        int record,
        struct TRSPK_VBO* vertices,
        struct TRSPK_Triangles* triangles),
    uint32_t part,
    int record,
    void const* made,
    uint32_t count)
{
    struct VertexCheck* const check = gpu->vertex_check;

    assert(check);
    if( !check->vertices )
        check->vertices = trspk_vbo_create(0, (enum TRSPK_VertexFormat)format);
    trspk_vbo_reset(check->vertices);
    (void)trspk_vbo_place(check->vertices, 0, count);
    trspk_triangles_ensure(&check->triangles, count / 3u + 1u);
    bake(gpu->driver, part, record, check->vertices, &check->triangles);
    check->records++;
    check->different += memcmp(
                            trspk_vbo_span(check->vertices, 0, count),
                            made,
                            (size_t)count * check->vertices->stride) != 0;
    if( check->records % 5000 == 0 )
        print_vertex_check(check);
}

bool
RendererGpu_GetVertexCheck(
    struct RendererGpu const* gpu,
    uint32_t* records,
    uint32_t* different)
{
    if( !gpu->vertex_check )
        return false;
    *records = gpu->vertex_check->records;
    *different = gpu->vertex_check->different;
    return true;
}

/* ---- things ---- */

/* The GPU has nothing of it any more. */
static void
unload_instance(
    struct RendererGpu* gpu,
    SceneId thing)
{
    struct ToriRS_RenderCommand const command = { .kind = TORIRSRC_MODEL_UNLOAD,
                                                  .u.model_load.element_id = thing };

    gpu->execute(gpu->driver, &command);
}

/* ---- assets ---- */

static bool
is_asset_uploaded(
    struct RendererGpu const* gpu,
    SceneId id)
{
    return id < gpu->asset_count && gpu->assets[id].is_set;
}

static void
add_asset(
    struct RendererGpu* gpu,
    SceneId id,
    enum SceneKind kind,
    union SceneData const* data)
{
    int count = gpu->asset_count ? gpu->asset_count : 1024;

    assert(kind == SCENE_TEXTURE || kind == SCENE_FONT || kind == SCENE_SPRITE);
    while( count <= id )
        count *= 2;
    if( count > gpu->asset_count )
    {
        gpu->assets =
            ToriMem_Realloc(ToriMem_Renderer(), gpu->assets, (size_t)count * sizeof(*gpu->assets));
        assert(gpu->assets);
        for( int i = gpu->asset_count; i < count; i++ )
            gpu->assets[i] = (struct UploadedAsset){ 0 };
        gpu->asset_count = count;
    }
    gpu->assets[id] = (struct UploadedAsset){ .is_set = true, .kind = kind, .data = *data };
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
execute_asset_command(
    struct RendererGpu* gpu,
    SceneId id,
    bool load)
{
    struct UploadedAsset const* const asset = &gpu->assets[id];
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
RendererGpu_LoadLoadingFont(struct RendererGpu* gpu)
{
    struct ToriRS_RenderCommand command = { .kind = TORIRSRC_FONT_LOAD };

    command.u.font_load.font_id = RENDERER_BAR_FONT;
    command.u.font_load.font = ToriRSChromeFont_Menu();
    gpu->execute(gpu->driver, &command);
}

static void
remove_asset(
    struct RendererGpu* gpu,
    SceneId id)
{
    execute_asset_command(gpu, id, false);
    gpu->assets[id] = (struct UploadedAsset){ 0 };
}

static void
upload_asset(
    struct RendererGpu* gpu,
    struct SceneUploadRequest const* part)
{
    struct SceneUpload const* const asset = part->upload;

    if( part->chunk == 0 && is_asset_uploaded(gpu, asset->id) )
        remove_asset(gpu, asset->id);
    if( part->chunk == 0 )
        add_asset(gpu, asset->id, asset->kind, &asset->data);
    if( asset->kind == SCENE_SPRITE )
        send_sprite(gpu, asset->id, part->chunk);
    else
        execute_asset_command(gpu, asset->id, true);
}

/* Their pixels are others: each goes where it is already. And one whose vertices have the colours
 * of the old brightness is told: Direct3D's. The others read it for each picture
 * (ToriDraw_GetGpuBrightness). */
static void
apply_brightness(struct RendererGpu* gpu)
{
    struct ToriRS_RenderCommand const brightness = { .kind = TORIRSRC_BRIGHTNESS };

    gpu->execute(gpu->driver, &brightness);
    for( SceneId id = 1; id < gpu->asset_count; id++ )
        if( gpu->assets[id].is_set && gpu->assets[id].kind == SCENE_TEXTURE )
            execute_asset_command(gpu, id, true);
}

/* ---- Scene's ---- */

bool
RendererGpu_UploadData(
    void* user,
    struct SceneUploadRequest const* part)
{
    struct RendererGpu* const gpu = user;

    assert(part);
    if( gpu->has_no_window )
        return false;
    if( !part->upload->is_group )
        upload_asset(gpu, part);
    else if( !upload_zone(gpu, part) )
        return false;
    gpu->chunks_sent++;
    return true;
}

/* Nothing of the scene is known any more, and its zones and assets are gone from the GPU. */
static void
reset_renderer(
    struct RendererGpu* gpu,
    struct ToriDraw_Scene* scene)
{
    struct ToriRS_RenderCommand const zones = { .kind = TORIRSRC_WORLD_CLEAR,
                                                .u.world_clear.scene_reset = true };

    assert(scene);
    gpu->models.has_gpu = true;
    if( gpu->scene )
    {
        for( SceneId id = 1; id < gpu->asset_count; id++ )
            if( gpu->assets[id].is_set )
                remove_asset(gpu, id);
        gpu->execute(gpu->driver, &zones);
    }
    if( gpu->released_zones )
        memset(gpu->released_zones, 0, MAX_RELEASED_ZONES * sizeof(*gpu->released_zones));
    if( gpu->scene == scene )
        return;
    gpu->scene = scene;
    gpu->shared_element = ToriDraw_SceneElementAdd(scene); /* it goes with the scene */
}

void
RendererGpu_HandleCommand(
    void* user,
    struct SceneCommand const* command)
{
    struct RendererGpu* const gpu = user;
    SceneId const id = command->id;

    if( command->kind == SCENE_RESET )
        reset_renderer(gpu, command->u.reset.toridraw_scene);
    else if( command->kind == SCENE_ADD_SPRITE )
    {
        if( is_asset_uploaded(gpu, id) )
            remove_asset(gpu, id);
        add_asset(gpu, id, command->u.add.kind, &command->u.add.data);
    }
    else if( command->kind == SCENE_BRIGHTNESS )
        apply_brightness(gpu);
    else if( command->kind == SCENE_REMOVE && is_asset_uploaded(gpu, id) )
        remove_asset(gpu, id);
    else if( command->kind == SCENE_REMOVE && RendererModels_IsKnown(&gpu->models, id) )
        unload_instance(gpu, id);
    else if(
        (command->kind == SCENE_REMOVE_GROUP || command->kind == SCENE_RELEASE_GROUP) &&
        RendererModels_FindGroup(&gpu->models, id) &&
        RendererModels_FindGroup(&gpu->models, id)->kind == SCENE_GROUP_STATIC )
        remove_zone(gpu, id, command->kind == SCENE_RELEASE_GROUP);
    RendererModels_ApplyCommand(&gpu->models, command);
}

/* ---- draws ---- */

static uint64_t
return_zero_time(void* user)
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

    Ledger_Init(&ledger, return_zero_time, NULL);
    Ledger_SetCounted(&ledger, true);
    ledger.kind[LEDGER_BUFFER].counted_amount = BUFFERS_FREED_PER_FRAME;
    trspk_bake_host_step(&ledger, true);
}

void
RendererGpu_SetVisibleZones(
    struct RendererGpu* gpu,
    struct Picture const* picture)
{
    struct ToriRS_RenderCommand const present = {
        .kind = TORIRSRC_WORLD_PRESENT,
        .u.zone = { .zone_x = picture->zone_x,
                   .zone_z = picture->zone_z,
                   .size_zones = picture->zone_count_per_side },
    };

    trspk_host_player(picture->player_zone_x, picture->player_zone_z);
    if( gpu->zone_x == picture->zone_x && gpu->zone_z == picture->zone_z &&
        gpu->zones == picture->zone_count_per_side )
        return;
    gpu->zone_x = picture->zone_x;
    gpu->zone_z = picture->zone_z;
    gpu->zones = picture->zone_count_per_side;
    gpu->execute(gpu->driver, &present);
}

/* What moves is baked with each picture. But v3 keeps the last vertices (render/trspk_pose_pool.h),
 * and copies them when the same comes again at the same place: one who stands holds each frame of
 * his animation for some pictures. It knows a pose by an element of its scene. So there is one,
 * which has a thing's model while that is drawn, and whose revision is the number of the pose. */
static void
draw_dynamic_model(
    struct RendererGpu* gpu,
    struct ToriRS_RenderCommand* draw,
    uint32_t pose)
{
    struct ToriDraw_SceneElement* const element =
        ToriDraw_SceneElementGet(gpu->scene, gpu->shared_element);

    draw->u.model.element_id = gpu->shared_element;
    element->model = draw->u.model.model;
    element->model_revision = pose;
    element->posed_primary = 0;
    gpu->forget_instance(gpu->driver, gpu->shared_element); /* the faces of the one before */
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
            for( int i = 0; picture->world_order && i < picture->world_order->command_count; i++ )
                if( RendererModels_MakeDrawCommand(&gpu->models, picture, &deck, i, &model) )
                {
                    if( model.u.model.dynamic )
                        draw_dynamic_model(
                            gpu,
                            &model,
                            RendererModels_GetUpload(&gpu->models, model.u.model.element_id)->pose);
                    else
                        gpu->execute(gpu->driver, &model);
                }
        gpu->execute(gpu->driver, &command);
    }
}

void
RendererGpu_CopyDescription(
    struct GpuDescription* out,
    char const* name,
    char const* driver)
{
    assert(out);
    if( name && !out->name[0] )
        snprintf(out->name, sizeof(out->name), "%s", name);
    if( driver && !out->driver[0] )
        snprintf(out->driver, sizeof(out->driver), "%s", driver);
}
