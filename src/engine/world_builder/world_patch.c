#include "engine/world_builder/world_patch.h"

#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "painters/scene_occluders.h"
#include "toridraw_element_id.h"
#include "toridraw_scene.h"
#include "world/world.h"

#include <assert.h>
#include <string.h>

enum
{
    ZONE = 8,
    SQUARE = 64,
    /* What reads a tile's ground: the blend five tiles off, and the corner beyond. */
    GROUND_REACH = 6,
    /* A loc this near a tile that changed is contoured over it, or shaded by it. */
    LOC_REACH = 2,
    /* Room for what a touched zone reads, in zones, and for a loc as wide as one. */
    MARGIN = 2,
    /* A loc whose config is not here yet is taken for one this wide. */
    UNKNOWN_SIZE = 10,
};

/* ---- the edits ------------------------------------------------------------- */

void
WorldEdits_Add(
    struct WorldEdits* edits,
    int x0,
    int z0,
    int x1,
    int z1)
{
    struct WorldEditRect* last;

    assert(edits);
    assert(x0 <= x1);
    assert(z0 <= z1);
    if( edits->count < WORLD_EDITS_MAX )
    {
        edits->rects[edits->count++] = (struct WorldEditRect){ x0, z0, x1, z1 };
        return;
    }
    last = &edits->rects[WORLD_EDITS_MAX - 1];
    last->x0 = x0 < last->x0 ? x0 : last->x0;
    last->z0 = z0 < last->z0 ? z0 : last->z0;
    last->x1 = x1 > last->x1 ? x1 : last->x1;
    last->z1 = z1 > last->z1 ? z1 : last->z1;
}

/* The tiles a loc stands on, a side, as it is turned. */
static void
footprint_size(
    struct ToriRS_Location const* config,
    int angle,
    int* size_x,
    int* size_z)
{
    int const x = !config ? UNKNOWN_SIZE : config->size_x > 0 ? config->size_x : 1;
    int const z = !config ? UNKNOWN_SIZE : config->size_z > 0 ? config->size_z : 1;

    *size_x = angle & 1 ? z : x;
    *size_z = angle & 1 ? x : z;
}

void
WorldEdits_AddLoc(
    struct WorldEdits* edits,
    struct ToriRS_Location const* config,
    int x,
    int z,
    int angle)
{
    int size_x;
    int size_z;

    footprint_size(config, angle, &size_x, &size_z);
    WorldEdits_Add(edits, x, z, x + size_x - 1, z + size_z - 1);
}

/* ---- what they touch ------------------------------------------------------- */

struct Planning
{
    struct WorldBuilder* live;
    struct WorldAsk const* ask;
    struct WorldEdits const* edits;
    struct WorldStreamWindow window;
    /* By place of the window in use. */
    uint8_t* touched;
    /* By tile of it: beside a loc whose light changes. */
    uint8_t* beside;
    int tiles;
    int widest;
};

/* A loc as it stands: tiles of the window, both ends in it. */
struct Footprint
{
    int x0;
    int z0;
    int x1;
    int z1;
    bool shares_light;
};

static void
touch_tiles(
    struct Planning* self,
    int x0,
    int z0,
    int x1,
    int z1)
{
    int const side = self->window.side;

    x0 = x0 < 0 ? 0 : x0;
    z0 = z0 < 0 ? 0 : z0;
    x1 = x1 >= self->tiles ? self->tiles - 1 : x1;
    z1 = z1 >= self->tiles ? self->tiles - 1 : z1;
    if( x1 < x0 || z1 < z0 )
        return;
    for( int z = z0 / ZONE; z <= z1 / ZONE; z++ )
        for( int x = x0 / ZONE; x <= x1 / ZONE; x++ )
            self->touched[x + z * side] = 1;
}

static struct Footprint
footprint(
    struct Planning* self,
    int map_x,
    int map_z,
    struct ToriRS_MapLoc const* loc)
{
    struct ToriRS_Location const* const config =
        WorldAssets_Location(&self->live->assets, loc->loc_id);
    int const x = map_x * SQUARE + loc->chunk_pos_x - self->window.base_x * ZONE;
    int const z = map_z * SQUARE + loc->chunk_pos_z - self->window.base_z * ZONE;
    int size_x;
    int size_z;

    footprint_size(config, loc->orientation, &size_x, &size_z);
    self->widest = size_x > self->widest ? size_x : self->widest;
    self->widest = size_z > self->widest ? size_z : self->widest;
    return (struct Footprint){
        .x0 = x,
        .z0 = z,
        .x1 = x + size_x - 1,
        .z1 = z + size_z - 1,
        /* What a multiloc stands for may share what it itself does not. */
        .shares_light = !config || config->sharelight || config->transform_count > 0,
    };
}

/* Does an edit reach it? */
static bool
edited(
    struct Planning const* self,
    struct Footprint const* at)
{
    int const base_x = self->window.base_x * ZONE;
    int const base_z = self->window.base_z * ZONE;

    for( int i = 0; i < self->edits->count; i++ )
    {
        struct WorldEditRect const* const rect = &self->edits->rects[i];

        if( at->x0 - LOC_REACH <= rect->x1 - base_x && at->x1 + LOC_REACH >= rect->x0 - base_x &&
            at->z0 - LOC_REACH <= rect->z1 - base_z && at->z1 + LOC_REACH >= rect->z0 - base_z )
            return true;
    }
    return false;
}

/* One look at every loc of the window's squares: the ones an edit reaches, and the
 * tiles beside those that share their light; or then, the ones that stand there. */
static void
touch_locs(
    struct Planning* self,
    bool beside)
{
    for( int s = 0; s < self->ask->square_count; s++ )
    {
        int const map_x = self->ask->squares[s * 2];
        int const map_z = self->ask->squares[s * 2 + 1];
        struct ToriRS_MapLocs const* const locs = WorldAssets_MapScenery(
            &self->live->assets, WorldAssets_MapId(map_x, map_z));

        for( int i = 0; locs && i < locs->locs_count; i++ )
        {
            struct Footprint const at = footprint(self, map_x, map_z, &locs->locs[i]);

            if( at.x0 < 0 || at.z0 < 0 || at.x0 >= self->tiles || at.z0 >= self->tiles )
                continue;
            if( !beside && edited(self, &at) )
            {
                touch_tiles(self, at.x0, at.z0, at.x1, at.z1);
                for( int z = at.z0 - 1; at.shares_light && z <= at.z1 + 1; z++ )
                    for( int x = at.x0 - 1; x <= at.x1 + 1; x++ )
                        if( x >= 0 && z >= 0 && x < self->tiles && z < self->tiles )
                            self->beside[x + z * self->tiles] = 1;
            }
            for( int z = at.z0; beside && at.shares_light && z <= at.z1; z++ )
                for( int x = at.x0; x <= at.x1; x++ )
                    if( x < self->tiles && z < self->tiles && self->beside[x + z * self->tiles] )
                    {
                        touch_tiles(self, at.x0, at.z0, at.x1, at.z1);
                        z = at.z1;
                        break;
                    }
        }
    }
}

/* The smallest square of zones that has all that is touched and `margin` more on each
 * side where the window has them. */
static bool
plan_window(
    struct Planning const* self,
    struct WorldPatchPlan* plan)
{
    int const side = self->window.side;
    int const margin = MARGIN + self->widest / ZONE;
    int x0 = side;
    int z0 = side;
    int x1 = -1;
    int z1 = -1;
    int most;

    for( int i = 0; i < side * side; i++ )
    {
        if( !self->touched[i] )
            continue;
        x0 = i % side < x0 ? i % side : x0;
        z0 = i / side < z0 ? i / side : z0;
        x1 = i % side > x1 ? i % side : x1;
        z1 = i / side > z1 ? i / side : z1;
    }
    if( x1 < 0 )
        return false;
    x0 = x0 - margin < 0 ? 0 : x0 - margin;
    z0 = z0 - margin < 0 ? 0 : z0 - margin;
    x1 = x1 + margin >= side ? side - 1 : x1 + margin;
    z1 = z1 + margin >= side ? side - 1 : z1 + margin;
    most = x1 - x0 > z1 - z0 ? x1 - x0 + 1 : z1 - z0 + 1;
    x0 = x0 + most > side ? side - most : x0;
    z0 = z0 + most > side ? side - most : z0;
    plan->at = (struct WorldStreamWindow){ self->window.base_x + x0,
                                           self->window.base_z + z0,
                                           most };
    for( int z = 0; z < most; z++ )
        for( int x = 0; x < most; x++ )
            plan->zones[x + z * most] = self->touched[x0 + x + (z0 + z) * side];
    return true;
}

bool
WorldPatch_Plan(
    struct WorldPatchPlan* plan,
    struct WorldBuilder* live,
    struct WorldAsk const* ask,
    struct WorldEdits const* edits)
{
    struct Planning self = { .live = live, .ask = ask, .edits = edits };
    bool any;

    assert(plan);
    assert(live);
    assert(ask);
    assert(edits);
    self.window = WorldAsk_Window(ask);
    self.tiles = self.window.side * ZONE;
    self.touched =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)self.window.side * (size_t)self.window.side, 1);
    self.beside = ToriMem_Calloc(ToriMem_Scene(), (size_t)self.tiles * (size_t)self.tiles, 1);
    assert(self.touched);
    assert(self.beside);
    for( int i = 0; i < edits->count; i++ )
        touch_tiles(
            &self,
            edits->rects[i].x0 - self.window.base_x * ZONE - GROUND_REACH,
            edits->rects[i].z0 - self.window.base_z * ZONE - GROUND_REACH,
            edits->rects[i].x1 - self.window.base_x * ZONE + GROUND_REACH,
            edits->rects[i].z1 - self.window.base_z * ZONE + GROUND_REACH);
    touch_locs(&self, false);
    touch_locs(&self, true);
    any = plan_window(&self, plan);
    ToriMem_Free(ToriMem_Scene(), self.touched);
    ToriMem_Free(ToriMem_Scene(), self.beside);
    return any;
}

void
WorldPatch_Ask(
    struct WorldPatchPlan const* plan,
    struct WorldAsk const* ask,
    struct WorldAsk* out)
{
    int squares[CACHE_LIBRARY_SQUARES_MAX * 2];
    int count = 0;
    int const zones = SQUARE / ZONE;

    assert(plan);
    assert(ask);
    assert(out);
    /* An instance's zones are copies: nobody edits one. */
    assert(ask->kind != WORLD_BUILD_INSTANCE);
    for( int i = 0; i < ask->square_count; i++ )
    {
        int const x = ask->squares[i * 2] * zones;
        int const z = ask->squares[i * 2 + 1] * zones;

        if( x + zones <= plan->at.base_x || x >= plan->at.base_x + plan->at.side ||
            z + zones <= plan->at.base_z || z >= plan->at.base_z + plan->at.side )
            continue;
        squares[count * 2] = ask->squares[i * 2];
        squares[count * 2 + 1] = ask->squares[i * 2 + 1];
        count++;
    }
    WorldAsk_Centre(
        out,
        plan->at.base_x + plan->at.side / 2,
        plan->at.base_z + plan->at.side / 2,
        plan->at.side * ZONE,
        squares,
        count,
        NULL);
    out->view = ask->view;
    out->lowmem = ask->lowmem;
    out->lowmem_level = ask->lowmem_level;
    out->loc_occluders_off = ask->loc_occluders_off;
    out->ground_decor_blocks_inactive = ask->ground_decor_blocks_inactive;
    WorldAsk_TakeVarps(out, &ask->varps);
}

/* ---- into the world in use --------------------------------------------------- */

/* The elements of the zones `ids` marked in `zones`, by index: 1. */
static uint8_t*
elements_of(
    struct ToriDraw_Scene const* scene,
    uint8_t const* zones,
    ToriDraw_ZoneId const* ids,
    int places,
    int* count)
{
    uint8_t* has;

    *count = 0;
    for( int pass = 0; pass < 2; pass++ )
    {
        if( pass == 1 )
        {
            has = ToriMem_Calloc(ToriMem_Scene(), (size_t)*count + 1u, 1);
            assert(has);
        }
        for( int i = 0; i < places; i++ )
        {
            if( !zones[i] || ids[i] == TORIDRAW_ZONE_ID_NONE )
                continue;
            for( int e = 0; e < ToriDraw_SceneZoneElementCount(scene, ids[i]); e++ )
            {
                int const index =
                    ToriDraw_ElementIndexOfRaw(ToriDraw_SceneZoneElementAt(scene, ids[i], e));

                if( pass == 1 )
                    has[index] = 1;
                else if( index >= *count )
                    *count = index + 1;
            }
        }
    }
    return has;
}

/* The placements a multiloc hides there. */
static void
apply_hidden(
    struct WorldBuilder* live,
    struct WorldBuilder const* made,
    uint8_t const* zones,
    int dx,
    int dz)
{
    int const size = made->world->_scene_size;
    int const side = size / ZONE;
    int kept = 0;

    for( int i = 0; i < live->hidden_loc_count; i++ )
    {
        struct WorldBuilderHiddenLoc const hidden = live->hidden_locs[i];
        int const x = hidden.scene_x - dx;
        int const z = hidden.scene_z - dz;

        if( x < 0 || z < 0 || x >= size || z >= size || !zones[x / ZONE + z / ZONE * side] )
            live->hidden_locs[kept++] = hidden;
    }
    live->hidden_loc_count = kept;
    for( int i = 0; i < made->hidden_loc_count; i++ )
    {
        struct WorldBuilderHiddenLoc hidden = made->hidden_locs[i];

        if( !zones[hidden.scene_x / ZONE + hidden.scene_z / ZONE * side] )
            continue;
        hidden.scene_x += dx;
        hidden.scene_z += dz;
        WorldBuilder_HiddenLocAdd(live, &hidden);
    }
}

void
WorldPatch_Apply(
    struct WorldBuilder* live,
    struct WorldBuilder* made,
    uint8_t const* zones,
    ToriDraw_ZoneId const* old,
    ToriDraw_ZoneId const* now)
{
    struct World* world;
    struct SceneOccluders* occluders;
    int dx;
    int dz;
    int side;
    int gone_count;
    int come_count;
    uint8_t* gone;
    uint8_t* come;

    assert(live);
    assert(made);
    assert(zones);
    assert(old);
    assert(now);
    assert(live->scene == made->scene);
    world = live->world;
    dx = made->world->_base_tile_x - world->_base_tile_x;
    dz = made->world->_base_tile_z - world->_base_tile_z;
    side = made->world->_scene_size / ZONE;
    gone = elements_of(live->scene, zones, old, side * side, &gone_count);
    come = elements_of(live->scene, zones, now, side * side, &come_count);
    painter_patch(
        live->paint->painter,
        made->paint->painter,
        dx,
        dz,
        zones,
        (struct PainterPatchSet){ gone, gone_count },
        (struct PainterPatchSet){ come, come_count });
    World_Patch(
        world,
        made->world,
        zones,
        (struct World_PatchSet){ gone, gone_count },
        (struct World_PatchSet){ come, come_count });
    apply_hidden(live, made, zones, dx, dz);
    /* What hides what is merged over the whole window: none of it is right for the
     * part that changed, and a picture without it is the same, only slower. */
    occluders = painter_get_occluders(live->paint->painter);
    if( occluders )
        scene_occluders_clear(occluders);
    ToriMem_Free(ToriMem_Scene(), gone);
    ToriMem_Free(ToriMem_Scene(), come);
}
