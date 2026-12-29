#include "engine/world_builder/world_maker.h"

#include "engine/cache_provider.h"
#include "engine/world_builder/world_builder.h"
#include "mem/torirs_mem.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_hsl16.h"
#include "toridraw_scene.h"
#include "toridraw_wire.h"
#include "varp/varp_manager.h"
#include "world/world.h"

#include <assert.h>
#include <string.h>

/* The view whose pools it builds in: one no world view is, so nothing it does
 * is sent anywhere. */
#define MAKER_VIEW (TORIDRAW_SCENE_POOL_VIEW_MAX - 1)

#define MAKER_SCENERY_PAGE_SHIFT 10

struct WorldMaker
{
    struct CacheProvider* provider;
    struct ToriDraw_Scene* scene;
    struct World* world;
    struct WorldBuilder* builder;
    struct VarPManager varps;
    /* The map squares the window has, (x, z): one that is not of them is not there,
     * whatever the library has of it. */
    int squares[CACHE_LIBRARY_SQUARES_MAX * 2];
    int square_count;
    /* The library's answer, a copy; its textures as the build reads them. */
    struct TaskParcel* have;
    struct ToriRS_Texture* textures;
    /* WorldMaker_Ids, WorldMaker_Out. */
    int* ids;
    struct ToriDraw_WireOut out;
};

/* ---- its records ---------------------------------------------------------- */

static struct ToriRS_Location*
maker_location(
    void* ud,
    int id)
{
    return CacheProvider_LocationGet(((struct WorldMaker*)ud)->provider, id);
}

static bool
maker_has_square(
    struct WorldMaker const* self,
    int id)
{
    for( int i = 0; i < self->square_count; i++ )
        if( WorldAssets_MapId(self->squares[i * 2], self->squares[i * 2 + 1]) == id )
            return true;
    return false;
}

static struct ToriRS_MapTerrain*
maker_map_terrain(
    void* ud,
    int id)
{
    if( !maker_has_square(ud, id) )
        return NULL;
    return CacheProvider_MapTerrainGet(((struct WorldMaker*)ud)->provider, id);
}

static struct ToriRS_MapLocs*
maker_map_scenery(
    void* ud,
    int id)
{
    if( !maker_has_square(ud, id) )
        return NULL;
    return CacheProvider_MapSceneryGet(((struct WorldMaker*)ud)->provider, id);
}

static struct ToriRS_Flotype*
maker_flotype(
    void* ud,
    int id)
{
    return CacheProvider_FlotypeGet(((struct WorldMaker*)ud)->provider, id);
}

static struct ToriRS_Flotype*
maker_underlay(
    void* ud,
    int id)
{
    return CacheProvider_UnderlayGet(((struct WorldMaker*)ud)->provider, id);
}

static struct ToriRS_Model*
maker_model(
    void* ud,
    int id)
{
    return CacheProvider_ModelGet(((struct WorldMaker*)ud)->provider, id);
}

static struct ModelFacts**
maker_model_facts(void* ud)
{
    return CacheProvider_ModelFacts(((struct WorldMaker*)ud)->provider);
}

static struct RSCache const*
maker_profile(void* ud)
{
    return CacheProvider_Profile(((struct WorldMaker*)ud)->provider);
}

/* A texture is what the library said of it: whoever draws has it. */
static struct ToriRS_Texture*
maker_texture(
    void* ud,
    int id)
{
    struct WorldMaker const* const self = ud;
    struct CacheLibraryHave const* const have =
        TASK_PARCEL_READ_ROOT(self->have, struct CacheLibraryHave);
    struct CacheLibraryTexture const* const said =
        TASK_PARCEL_READ_AT(self->have, have->textures, struct CacheLibraryTexture);

    for( int i = 0; i < have->texture_count; i++ )
        if( said[i].id == id )
            return said[i].present ? &self->textures[i] : NULL;
    return NULL;
}

/* In order, by the way they were listed. */
static bool
maker_texture_is_sd(
    void* ud,
    int id)
{
    struct WorldMaker const* const self = ud;
    struct CacheLibraryHave const* const have =
        TASK_PARCEL_READ_ROOT(self->have, struct CacheLibraryHave);
    int32_t const* const hd = TASK_PARCEL_READ_AT(self->have, have->hd, int32_t);
    int lo = 0;
    int hi = have->hd_count;

    while( lo < hi )
    {
        int const mid = (lo + hi) / 2;

        if( hd[mid] < id )
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo == have->hd_count || hd[lo] != id;
}

static struct WorldAssetSourceOps const k_maker_assets = {
    .location = maker_location,
    .map_terrain = maker_map_terrain,
    .map_scenery = maker_map_scenery,
    .flotype = maker_flotype,
    .underlay = maker_underlay,
    .texture = maker_texture,
    .texture_is_sd = maker_texture_is_sd,
    .model = maker_model,
    .model_facts = maker_model_facts,
    .profile = maker_profile,
};

/* ---- what it is told ------------------------------------------------------ */

static void
take_textures(struct WorldMaker* self)
{
    struct CacheLibraryHave const* const have =
        TASK_PARCEL_READ_ROOT(self->have, struct CacheLibraryHave);
    struct CacheLibraryTexture const* const said =
        TASK_PARCEL_READ_AT(self->have, have->textures, struct CacheLibraryTexture);

    self->textures =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)have->texture_count + 1u, sizeof(*self->textures));
    assert(self->textures);
    for( int i = 0; i < have->texture_count; i++ )
        self->textures[i].average_hsl = said[i].average_hsl;
}

/* A sequence the reader can bind: what the build's bind tests, a frame count
 * and frames with a base, or a skeletal track. A build reads no frame. */
static struct ToriDraw_Animation*
sequence_stub(struct CacheLibrarySequence const* sequence)
{
    struct ToriDraw_Animation* const anim = TORIDRAW_CALLOC(1, sizeof(*anim));

    assert(anim);
    assert(sequence->frame_count > 0);
    anim->frame_count = sequence->frame_count;
    anim->is_skeletal = sequence->skeletal;
    if( sequence->skeletal )
    {
        anim->skeletal = TORIDRAW_CALLOC(1, sizeof(*anim->skeletal));
        assert(anim->skeletal);
        return anim;
    }
    anim->frames = TORIDRAW_CALLOC((size_t)sequence->frame_count, sizeof(*anim->frames));
    anim->base = TORIDRAW_CALLOC(1, sizeof(*anim->base));
    assert(anim->frames);
    assert(anim->base);
    return anim;
}

static void
take_sequences(struct WorldMaker* self)
{
    struct CacheLibraryHave const* const have =
        TASK_PARCEL_READ_ROOT(self->have, struct CacheLibraryHave);
    struct CacheLibrarySequence const* const said =
        TASK_PARCEL_READ_AT(self->have, have->sequences, struct CacheLibrarySequence);

    for( int i = 0; i < have->sequence_count; i++ )
        if( said[i].present )
            ToriDraw_SceneAnimationAdd(self->scene, said[i].id, sequence_stub(&said[i]));
}

static void
take_varps(
    struct WorldMaker* self,
    struct TaskParcel const* parcel)
{
    struct TaskWorldWindow const* const window =
        TASK_PARCEL_READ_ROOT(parcel, struct TaskWorldWindow);
    struct TaskWorldVarbit const* const varbits =
        TASK_PARCEL_READ_AT(parcel, window->varbits, struct TaskWorldVarbit);
    size_t const values = (size_t)window->varp_count * sizeof(int);
    size_t const high = (size_t)window->varp_high_count * sizeof(int32_t);

    self->varps.varp_count = window->varp_count;
    self->varps.varp_direct_count = window->varp_direct_count;
    self->varps.varp_high_count = window->varp_high_count;
    self->varps.varbit_count = window->varbit_count;
    self->varps.var = ToriMem_Alloc(ToriMem_Scene(), values + 1u);
    self->varps.varp_high_ids = ToriMem_Alloc(ToriMem_Scene(), high + 1u);
    self->varps.varbit_types = ToriMem_Calloc(
        ToriMem_Scene(), (size_t)window->varbit_count + 1u, sizeof(*self->varps.varbit_types));
    assert(self->varps.var);
    assert(self->varps.varp_high_ids);
    assert(self->varps.varbit_types);
    memcpy(self->varps.var, TASK_PARCEL_READ_AT(parcel, window->varps, void), values);
    memcpy(self->varps.varp_high_ids, TASK_PARCEL_READ_AT(parcel, window->varp_high, void), high);
    for( int i = 0; i < window->varbit_count; i++ )
    {
        self->varps.varbit_types[i].basevar = varbits[i].basevar;
        self->varps.varbit_types[i].startbit = varbits[i].startbit;
        self->varps.varbit_types[i].endbit = varbits[i].endbit;
    }
    _Static_assert(
        sizeof(self->varps.readbit) == sizeof(window->readbit), "the masks travel whole");
    memcpy(self->varps.readbit, window->readbit, sizeof(self->varps.readbit));
}

static void
begin(
    struct WorldBuilder* builder,
    struct TaskWorldWindow const* window)
{
    struct CacheLibraryNeed const* const need = &window->need;
    int squares[CACHE_LIBRARY_SQUARES_MAX * 2];

    for( int i = 0; i < need->square_count * 2; i++ )
        squares[i] = need->squares[i];
    if( window->kind == WORLD_BUILD_INSTANCE )
        WorldBuilder_BuildBeginInstance(
            builder, need->zone_x, need->zone_z, need->scene_size, need->templates);
    else if( window->kind == WORLD_BUILD_CENTERZONE )
        WorldBuilder_BuildBeginCenterzone(builder, need->zone_x, need->zone_z, need->scene_size);
    else
    {
        assert(window->kind == WORLD_BUILD_CHUNKLIST);
        WorldBuilder_BuildBeginChunklist(builder, squares, need->square_count);
    }
}

/* ---- the maker ------------------------------------------------------------ */

struct WorldMaker*
WorldMaker_New(
    struct TaskParcel const* window,
    struct TaskParcel const* have)
{
    struct TaskWorldWindow const* const head =
        TASK_PARCEL_READ_ROOT(window, struct TaskWorldWindow);
    struct WorldMaker* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));
    struct WorldAssetSource const assets = { .ops = &k_maker_assets, .ud = self };

    assert(self);
    assert(have);
    /* A worker that never made the drawing library's tables (ToriDraw_Init)
     * would make a black minimap and say nothing: a mid grey, which no table
     * answers with 0. */
    assert(ToriDraw_Hsl16ToRgb(64) != 0);
    self->have = TaskParcel_Copy(have);
    self->square_count = head->need.square_count;
    for( int i = 0; i < self->square_count * 2; i++ )
        self->squares[i] = head->need.squares[i];
    /* Nobody draws it. */
    self->scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_UNDRAWN | TORIDRAW_SCENE_LAZY_TEXTURES, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(self->scene);
    self->world = World_New();
    /* Its locs' records go once they are written: blocks of malloc's, and not pages, which
     * would be kept for the next who asks for one. */
    World_EntityPoolInitSmall(
        &self->world->entities.scenery,
        (int)sizeof(struct WorldEntity_Scenery),
        MAKER_SCENERY_PAGE_SHIFT);
    take_textures(self);
    take_sequences(self);
    take_varps(self, window);
    self->builder = WorldBuilder_NewWithSource(self->world, &assets, self->scene, &self->varps);
    WorldBuilder_SetSceneView(self->builder, MAKER_VIEW);
    /* Which textures are wanted is noted by who draws them. */
    self->builder->note_texture_wants = 0;
    self->builder->lowmem = head->lowmem;
    self->builder->lowmem_level = head->lowmem_level;
    self->builder->loc_occluders_off = head->loc_occluders_off;
    self->builder->ground_decor_blocks_inactive = head->ground_decor_blocks_inactive;
    /* Nobody draws it. */
    ToriDraw_SceneSetRendererResources(self->scene, false);
    begin(self->builder, head);
    return self;
}

void
WorldMaker_Free(void* maker)
{
    struct WorldMaker* const self = maker;

    if( !self )
        return;
    if( WorldBuilder_BuildActive(self->builder) )
        WorldBuilder_BuildEnd(self->builder);
    WorldBuilder_Free(self->builder);
    World_Free(self->world);
    ToriDraw_SceneFree(self->scene);
    ToriMem_Free(ToriMem_Scene(), self->varps.var);
    ToriMem_Free(ToriMem_Scene(), self->varps.varp_high_ids);
    ToriMem_Free(ToriMem_Scene(), self->varps.varbit_types);
    ToriMem_Free(ToriMem_Scene(), self->textures);
    ToriMem_Free(ToriMem_Scene(), self->ids);
    ToriDraw_WireOutFree(&self->out);
    TaskParcel_Free(self->have);
    ToriMem_Free(ToriMem_Scene(), self);
}

struct WorldBuilder*
WorldMaker_Builder(
    struct WorldMaker* maker,
    struct CacheProvider* provider)
{
    assert(maker);
    assert(provider);
    maker->provider = provider;
    return maker->builder;
}

struct WorldBuilder*
WorldMaker_BuilderOnly(struct WorldMaker* maker)
{
    assert(maker);
    maker->provider = NULL;
    return maker->builder;
}

int*
WorldMaker_Ids(struct WorldMaker* maker)
{
    assert(maker);
    if( !maker->ids )
        maker->ids = ToriMem_Alloc(ToriMem_Scene(), WORLD_MAKER_IDS * sizeof(*maker->ids));
    assert(maker->ids);
    return maker->ids;
}

struct ToriDraw_WireOut*
WorldMaker_Out(struct WorldMaker* maker)
{
    assert(maker);
    if( !maker->out.base )
        ToriDraw_WireOutGrow(&maker->out, WORLD_MAKER_OUT_BYTES);
    maker->out.at = 0;
    return &maker->out;
}

void
WorldMaker_OutDone(struct WorldMaker* maker)
{
    assert(maker);
    if( maker->out.cap > WORLD_MAKER_OUT_BYTES )
        ToriDraw_WireOutFree(&maker->out);
}

struct TaskParcel const*
WorldMaker_Have(struct WorldMaker const* maker)
{
    assert(maker);
    return maker->have;
}
