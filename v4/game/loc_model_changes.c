/* How a loc looks that is no thing of its zone's group: one that plays a sequence, or was changed
 * (world_changes.h). */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "recipes/recipes.h"
#include "scene/scene.h"
#include "world/entities.h"
#include "world/ground.h"
#include "world/map/heightmap.h"
#include "worldbuilder/region_build.h"
#include "worldbuilder/zone_build.h"

#include <assert.h>
#include <rscache.h>

/* A changed loc whose place in the grid is still that of the map's own, or of the one before it. */
struct PendingLoc
{
    int view;
    int replaced_pool_index; /* that one's place in the pool, as the map was made */
    struct WorldEntityFacet_GridPosition tile;
    int entity;       /* of the new one */
    bool is_same_loc; /* it is the map's own one, that is to move */
};

void
GameCore_ClearPendingLocs(
    struct GameCore* core,
    int view)
{
    int count = 0;

    for( int i = 0; i < core->pending_loc_count; i++ )
        if( core->pending_locs[i].view != view )
            core->pending_locs[count++] = core->pending_locs[i];
    core->pending_loc_count = count;
}

/* The type of loc `shown`, which varps have chosen, with size and default animation of loc
 * `loc`. */
struct ToriRS_Location const*
GameCore_GetShownLocType(
    struct GameCore* core,
    int loc,
    int shown,
    struct ToriRS_Location* storage)
{
    struct ToriRS_Location const* const self = Configs_Loc(core->configs, loc);

    *storage = *Configs_Loc(core->configs, shown);
    storage->size_x = self->size_x;
    storage->size_z = self->size_z;
    storage->seq_id = storage->seq_id >= 0 ? storage->seq_id : self->seq_id;
    return storage;
}

static void
remove_from_painter_map(
    struct GameCore* core,
    int view,
    int of_map,
    struct WorldEntityFacet_GridPosition const* tile)
{
    PainterMap_RemoveLoc(
        core->painter_maps[view],
        of_map,
        tile->x,
        tile->z,
        Ground_GetLocPaintLevel(
            GameWorld_GetMap(core->world, view), tile->x, tile->z, tile->level));
}

static void
add_pending_loc(
    struct GameCore* core,
    struct PendingLoc const* loc)
{
    if( core->pending_loc_count == core->pending_loc_capacity )
    {
        core->pending_loc_capacity =
            core->pending_loc_capacity ? core->pending_loc_capacity * 2 : 16;
        core->pending_locs = ToriMem_Realloc(
            ToriMem_Scene(),
            core->pending_locs,
            (size_t)core->pending_loc_capacity * sizeof(*core->pending_locs));
        assert(core->pending_locs);
    }
    core->pending_locs[core->pending_loc_count++] = *loc;
}

/* Those that stood there, and the ones that stand there now. */
void
GameCore_ReplaceLocModel(
    struct GameCore* core,
    int view,
    struct RS_LocChange const* c,
    struct PlacedLoc const* placed)
{
    struct World const* const map = GameWorld_GetMap(core->world, view);
    struct WorldEntityFacet_GridPosition const tile = { .x = c->x, .z = c->z, .level = c->level };
    struct EntityModels* const looks = &core->world->entity_models;

    for( int i = 0; i < placed->removed_count; i++ )
    {
        int const half = i < placed->count ? i : 0;
        int const entity =
            placed->count ? GameWorld_GetLoc(map, placed->pool_index[half])->element_id : 0;

        if( placed->removed[i].is_original && entity &&
            !EntityModels_FindModel(looks, placed->removed[i].entity) )
            add_pending_loc(
                core,
                &(struct PendingLoc){ view, placed->removed[i].pool_index, tile, entity, false });
        else if( placed->removed[i].is_original )
            remove_from_painter_map(core, view, placed->removed[i].pool_index, &tile);
        if( entity && !EntityModels_FindModel(looks, entity) )
            EntityModels_MoveToEntity(looks, placed->removed[i].entity, entity);
        for( int k = 0; entity && k < core->pending_loc_count; k++ )
            if( core->pending_locs[k].entity == placed->removed[i].entity )
            {
                core->pending_locs[k].entity = entity;
                core->pending_locs[k].is_same_loc = false;
            }
    }
}

/* `type`: as it is shown. */
static void
request_loc_model(
    struct GameCore* core,
    int view,
    struct WorldEntity_Scenery const* loc,
    int at,
    struct ToriRS_Location const* type,
    int half,
    struct ToriDraw_Position const* place)
{
    struct SceneRecipe recipe;
    struct EntityModel* look;
    int yaw = 0;
    bool const drawn =
        Recipe_Loc(&recipe, type, loc->shape, loc->angle, half, type->seq_id >= 0, &yaw);

    GameCore_SetEntityModel(
        core, loc->element_id, drawn ? Scene_LockRecipe(core->scene, &recipe) : 0);
    look = EntityModels_FindModel(&core->world->entity_models, loc->element_id);
    look->kind = ENTITY_MODEL_LOC;
    look->pool_index = at;
    look->view = view;
    look->half = half;
    look->x = place->x;
    look->y = place->y;
    look->z = place->z;
    look->yaw = yaw;
    look->sequence = type->seq_id;
    look->sequence_start = core->world->cycle;
    look->sequence_from_packet = false;
}

/* As v3 places a changed one: in the middle of its tiles. */
static struct ToriDraw_Position
get_loc_position(
    struct World const* world,
    struct WorldEntity_Scenery const* loc)
{
    struct GroundPosition const at = Ground_GetLocPosition(world, loc);

    return (struct ToriDraw_Position){
        .x = world->_base_tile_x * 128 + at.x,
        .y = at.y,
        .z = world->_base_tile_z * 128 + at.z,
    };
}

void
GameCore_UpdateLocModel(
    struct GameCore* core,
    int view,
    int at,
    struct ToriRS_Location const* type,
    int half,
    bool replaced)
{
    struct World const* const world = GameWorld_GetMap(core->world, view);
    struct WorldEntity_Scenery const* const loc = GameWorld_GetLoc(world, at);
    struct ToriDraw_Position const place = get_loc_position(world, loc);

    request_loc_model(core, view, loc, at, type, half, &place);
    EntityModels_FindModel(&core->world->entity_models, loc->element_id)->replaced = replaced;
}

/* It is a body from now on. */
static void
start_loc_sequence(
    struct GameCore* core,
    int view,
    int index,
    int sequence,
    uint64_t since)
{
    struct World const* const world = GameWorld_GetMap(core->world, view);
    struct WorldEntity_Scenery const* const loc = GameWorld_GetLoc(world, index);
    struct EntityModel* look = EntityModels_FindModel(&core->world->entity_models, loc->element_id);
    struct ToriRS_Location type;

    if( !look && !loc->runtime_spawn )
        add_pending_loc(
            core, &(struct PendingLoc){ view, index, loc->grid_position, loc->element_id, true });
    if( !look || look->sequence < 0 )
    {
        (void)GameCore_GetShownLocType(core, loc->loc_id, loc->shown_loc_id, &type);
        type.seq_id = sequence;
        GameCore_UpdateLocModel(core, view, index, &type, 0, false);
        look = EntityModels_FindModel(&core->world->entity_models, loc->element_id);
    }
    look->sequence = sequence;
    look->sequence_start = since;
    look->sequence_from_packet = true;
    core->picture_dirty = true;
}

/* The loc that stands there in the layer of `shape` plays it, from `age` cycles ago on. One that
 * gave way to another in this very cycle has it, for what replaces it comes when all packets of the
 * cycle are read: so the new one does not play it, unless its type says that it waits for that.
 * (The real client's order; v3: app_world_apply.c.) */
void
GameCore_AnimateLoc(
    struct GameCore* core,
    struct GameWorldTile at,
    int shape,
    int sequence,
    int age)
{
    struct World const* const world = GameWorld_GetMap(core->world, at.view);
    int const x = at.x - world->_base_tile_x;
    int const z = at.z - world->_base_tile_z;
    int const level = Ground_GetLocCacheLevel(world, x, z, at.level);
    int const index = GameWorld_FindLocIndex(world, x, z, level, shape);
    struct WorldEntity_Scenery const* const loc =
        index >= 0 ? GameWorld_GetLoc(world, index) : NULL;
    struct EntityModel const* const look =
        loc ? EntityModels_FindModel(&core->world->entity_models, loc->element_id) : NULL;
    bool const is_new = look && look->sequence_start == core->world->cycle && look->replaced;

    if( !loc || sequence < 0 ||
        (is_new && !Configs_Loc(core->configs, loc->loc_id)->defer_anim_change) )
        return;
    start_loc_sequence(core, at.view, index, sequence, core->world->cycle - (uint64_t)age);
}

int
GameCore_ListPlayingLocs(
    struct GameCore* core,
    int view,
    struct PlayingLoc** out)
{
    struct World const* const world = GameWorld_GetMap(core->world, view);
    struct EntityModels const* const looks = &core->world->entity_models;
    uint64_t const from = GameWorld_GetMapRequestCycle(core->world, view);
    int count = 0;

    *out = NULL;
    for( int i = 0; i < looks->row_count; i++ )
    {
        struct EntityModel const* const look = &looks->rows[i];
        struct WorldEntity_Scenery const* loc;

        if( !look->entity || look->kind != ENTITY_MODEL_LOC || look->view != view ||
            !look->sequence_from_packet || look->sequence_start < from )
            continue;
        loc = GameWorld_GetLoc(world, look->pool_index);
        *out = ToriMem_Realloc(ToriMem_Scene(), *out, (size_t)(count + 1) * sizeof(**out));
        assert(*out);
        (*out)[count++] = (struct PlayingLoc){
            .at = { view,
                   world->_base_tile_x + loc->grid_position.x,
                   world->_base_tile_z + loc->grid_position.z,
                   loc->grid_position.level },
            .shape = loc->shape,
            .sequence = look->sequence,
            .sequence_start = look->sequence_start,
        };
    }
    return count;
}

void
GameCore_RestorePlayingLocs(
    struct GameCore* core,
    struct PlayingLoc* played,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        struct PlayingLoc const* const it = &played[i];
        struct World const* const world = GameWorld_GetMap(core->world, it->at.view);
        int const x = it->at.x - world->_base_tile_x;
        int const z = it->at.z - world->_base_tile_z;
        int const index = x < 0 || z < 0 || x >= world->_scene_size || z >= world->_scene_size
                              ? -1
                              : GameWorld_FindLocIndex(world, x, z, it->at.level, it->shape);

        if( index >= 0 )
            start_loc_sequence(core, it->at.view, index, it->sequence, it->sequence_start);
    }
    ToriMem_Free(ToriMem_Scene(), played);
}

void
GameCore_ShowAnimatedLocs(
    struct GameCore* core,
    int view,
    struct RegionBuild const* made,
    int zone)
{
    struct PainterMap* const drawn = core->painter_maps[view];
    struct World const* const map = GameWorld_GetMap(core->world, view);

    for( int i = 0; i < RegionBuild_CountLocs(made, zone); i++ )
    {
        int const at = RegionBuild_GetLocPoolIndex(made, zone, i);
        struct WorldEntity_Scenery const* loc;
        struct ToriRS_Location type;
        struct AnimatedLoc moving;
        struct EntityModel* look;
        bool two;
        /* A packet that came before its zone has said what it plays. */
        struct EntityModel told = { 0 };

        if( !RegionBuild_GetAnimatedLoc(made, zone, i, &moving) || drawn->loc_elements[at] < 0 )
            continue;
        loc = GameWorld_GetLoc(map, at);
        /* It was changed, and is in the grid until the new one's body is there. */
        if( !loc || loc->runtime_spawn )
            continue;
        two = loc->shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES ||
              loc->shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE;
        look = EntityModels_FindModel(&core->world->entity_models, loc->element_id);
        if( look )
            told = *look;
        request_loc_model(
            core,
            view,
            loc,
            at,
            GameCore_GetShownLocType(core, loc->loc_id, loc->shown_loc_id, &type),
            two && moving.second,
            &moving.place);
        look = EntityModels_FindModel(&core->world->entity_models, loc->element_id);
        look->sequence = told.sequence_from_packet ? told.sequence : look->sequence;
        look->sequence_start =
            told.sequence_from_packet ? told.sequence_start : drawn->zones[zone].shown_cycle;
        PainterMap_SetLocId(drawn, at, look->number | WORLD_PAINTER_ENTITY);
    }
}

void
GameCore_RemoveReplacedLocs(struct GameCore* core)
{
    int count = 0;

    for( int i = 0; i < core->pending_loc_count; i++ )
    {
        struct PendingLoc const loc = core->pending_locs[i];
        struct EntityModel const* const look =
            EntityModels_FindModel(&core->world->entity_models, loc.entity);

        if( look && look->requested_asset && !Scene_GetAsset(core->scene, look->requested_asset) )
            core->pending_locs[count++] = loc;
        else if( look && loc.is_same_loc )
            PainterMap_SetLocId(
                core->painter_maps[loc.view],
                loc.replaced_pool_index,
                look->number | WORLD_PAINTER_ENTITY);
        else
            remove_from_painter_map(core, loc.view, loc.replaced_pool_index, &loc.tile);
    }
    core->pending_loc_count = count;
}

int
GameCore_CalculateSequenceFrame(
    struct World_SeqInfo const* seq,
    uint64_t cycles,
    bool over)
{
    int const again = over ? 0
                      : seq->frame_step > 0 && seq->frame_step <= seq->frame_count
                          ? seq->frame_count - seq->frame_step
                          : -1; /* from where on it goes round */
    int length = 0;
    int round = 0;
    int left;
    int frame = 0;

    if( !seq->frame_delays )
    {
        if( cycles < (uint64_t)seq->frame_count )
            return (int)cycles;
        if( again < 0 )
            return -1;
        return again +
               (int)((cycles - (uint64_t)seq->frame_count) % (uint64_t)(seq->frame_count - again));
    }
    for( int i = 0; i < seq->frame_count; i++ )
    {
        length += seq->frame_delays[i];
        round += i >= again ? seq->frame_delays[i] : 0;
    }
    /* A frame ends when more than its time is over. */
    if( cycles > (uint64_t)length )
    {
        if( again < 0 )
            return -1;
        frame = again;
        left = (int)((cycles - (uint64_t)length - 1) % (uint64_t)round) + 1;
    }
    else
        left = (int)cycles;
    for( ; left > seq->frame_delays[frame]; frame++ )
        left -= seq->frame_delays[frame];
    return frame;
}

void
GameCore_PoseLoc(
    struct GameCore* core,
    struct EntityModel const* look,
    struct ScenePose* pose,
    struct ToriDraw_Position* place)
{
    struct World const* const map = GameWorld_GetMap(core->world, look->view);
    struct WorldEntity_Scenery const* const loc = GameWorld_GetLoc(map, look->pool_index);
    struct ToriRS_Location const* type = Configs_Loc(core->configs, loc->shown_loc_id);
    int16_t const* heights;
    int floor;

    assert(look->kind == ENTITY_MODEL_LOC);
    *place =
        (struct ToriDraw_Position){ .x = look->x, .y = look->y, .z = look->z, .yaw = look->yaw };
    *pose = (struct ScenePose){ .action_sequence = -1, .base_sequence = -1 };
    if( look->sequence >= 0 )
    {
        pose->base_frame = GameCore_CalculateSequenceFrame(
            &Configs_Seq(core->configs, look->sequence)->info,
            core->world->cycle - look->sequence_start,
            false);
        pose->base_sequence = pose->base_frame >= 0 ? look->sequence : -1;
    }
    /* Whether it follows the ground its own type says, and how that of the loc itself (v3). */
    if( type->contour_ground_type == 0 )
        return;
    type = Configs_Loc(core->configs, loc->loc_id);
    floor = map->heightmap->size_x * map->heightmap->size_z;
    heights = map->heightmap->heights + loc->grid_position.level * floor;
    core->loc_ground = (struct SceneGround){
        .heights = heights,
        .above = loc->grid_position.level + 1 < map->heightmap->levels ? heights + floor : NULL,
        .size_x = map->heightmap->size_x,
        .size_z = map->heightmap->size_z,
        .type = type->contour_ground_type,
        .param = type->contour_ground_param,
        .x = loc->grid_position.x * 128 + 64 * loc->draw_size_x,
        .y = look->y,
        .z = loc->grid_position.z * 128 + 64 * loc->draw_size_z,
    };
    if( type->contour_ground_type != 0 )
        pose->ground = &core->loc_ground;
}
