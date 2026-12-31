/* How a loc looks that is no thing of its zone's group: one that plays a sequence, or was changed
 * (world_changes.h). */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint.h"
#include "game/recipes.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "painter/drawn_map.h"
#include "painter/world_painter.h"
#include "scene/scene.h"
#include "world/map/heightmap.h"
#include "worldbuilder/region_build.h"
#include "worldbuilder/zone_build.h"

#include <assert.h>
#include <rscache.h>

/* A changed loc whose place in the grid is still that of the map's own, or of the one before it. */
struct LocToCome
{
    int view;
    int of_map; /* that one's place in the pool, as the map was made */
    struct WorldEntityFacet_GridPosition tile;
    int entity; /* of the new one */
    bool own;   /* it is the map's own one, that is to move */
};

void
GameCore_DropPendingLocs(
    struct GameCore* core,
    int view)
{
    int count = 0;

    for( int i = 0; i < core->locs_to_come_count; i++ )
        if( core->locs_to_come[i].view != view )
            core->locs_to_come[count++] = core->locs_to_come[i];
    core->locs_to_come_count = count;
}

/* A loc's type as it is shown as `shown`, with the size of the loc itself, and its sequence if that
 * has none. */
struct ToriRS_Location const*
GameCore_ShownLocType(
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
take_out(
    struct GameCore* core,
    int view,
    int of_map,
    struct WorldEntityFacet_GridPosition const* tile)
{
    struct World* const world = core->world->views.views[view].world;

    DrawnMap_RemoveLoc(
        core->drawn[view],
        of_map,
        tile->x,
        tile->z,
        World_LocPaintLevel(world, tile->x, tile->z, tile->level));
}

static void
add_pending_loc(
    struct GameCore* core,
    struct LocToCome const* loc)
{
    if( core->locs_to_come_count == core->locs_to_come_cap )
    {
        core->locs_to_come_cap = core->locs_to_come_cap ? core->locs_to_come_cap * 2 : 16;
        core->locs_to_come = ToriMem_Realloc(
            ToriMem_Scene(),
            core->locs_to_come,
            (size_t)core->locs_to_come_cap * sizeof(*core->locs_to_come));
        assert(core->locs_to_come);
    }
    core->locs_to_come[core->locs_to_come_count++] = *loc;
}

/* Those that stood there, and the ones that stand there now. */
void
GameCore_ReplaceLocModel(
    struct GameCore* core,
    int view,
    struct RS_LocChange const* c,
    struct PlacedLoc const* placed)
{
    struct World_EntityPool const* const locs =
        &core->world->views.views[view].world->entities.scenery;
    struct WorldEntityFacet_GridPosition const tile = { .x = c->x, .z = c->z, .level = c->level };
    struct Looks* const looks = &core->world->looks;

    for( int i = 0; i < placed->gone_count; i++ )
    {
        int const half = i < placed->count ? i : 0;
        int const entity =
            placed->count
                ? ((struct WorldEntity_Scenery*)World_EntityPoolGet(locs, placed->at[half]))
                      ->element_id
                : 0;

        if( placed->gone[i].of_map && entity && !Looks_Find(looks, placed->gone[i].entity) )
            add_pending_loc(
                core, &(struct LocToCome){ view, placed->gone[i].at, tile, entity, false });
        else if( placed->gone[i].of_map )
            take_out(core, view, placed->gone[i].at, &tile);
        if( entity && !Looks_Find(looks, entity) )
            Looks_Replace(looks, placed->gone[i].entity, entity);
        for( int k = 0; entity && k < core->locs_to_come_count; k++ )
            if( core->locs_to_come[k].entity == placed->gone[i].entity )
            {
                core->locs_to_come[k].entity = entity;
                core->locs_to_come[k].own = false;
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
    struct WorldLook* look;
    int yaw = 0;
    bool const drawn =
        Recipe_Loc(&recipe, type, loc->shape, loc->angle, half, type->seq_id >= 0, &yaw);

    GameCore_SetLook(core, loc->element_id, drawn ? Scene_LockBody(core->scene, &recipe) : 0);
    look = Looks_Find(&core->world->looks, loc->element_id);
    look->of = LOOK_OF_LOC;
    look->at = at;
    look->view = view;
    look->worn = -1;
    look->x = place->x;
    look->y = place->y;
    look->z = place->z;
    look->yaw = yaw;
    look->sequence = type->seq_id;
    look->since = core->world->cycle;
    look->told = false;
}

/* As v3 places a changed one: in the middle of its tiles. */
static struct ToriDraw_Position
place_of_loc(
    struct World const* world,
    struct WorldEntity_Scenery const* loc)
{
    struct WorldEntityFacet_GridPosition const* const at = &loc->grid_position;
    struct HeightmapHeights heights;

    heightmap_get_heights_sized(
        world->heightmap, at->x, at->z, at->level, loc->draw_size_x, loc->draw_size_z, &heights);
    return (struct ToriDraw_Position){
        .x = (world->_base_tile_x + at->x) * 128 + 64 * loc->draw_size_x,
        .y = heights.height_center,
        .z = (world->_base_tile_z + at->z) * 128 + 64 * loc->draw_size_z,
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
    struct World const* const world = core->world->views.views[view].world;
    struct WorldEntity_Scenery const* const loc = World_EntityPoolGet(&world->entities.scenery, at);
    struct ToriDraw_Position const place = place_of_loc(world, loc);

    request_loc_model(core, view, loc, at, type, half, &place);
    Looks_Find(&core->world->looks, loc->element_id)->replaced = replaced;
}

/* It is a body from now on. */
static void
play_sequence(
    struct GameCore* core,
    int view,
    int index,
    int sequence,
    uint64_t since)
{
    struct World* const world = core->world->views.views[view].world;
    struct WorldEntity_Scenery const* const loc =
        World_EntityPoolGet(&world->entities.scenery, index);
    struct WorldLook* look = Looks_Find(&core->world->looks, loc->element_id);
    struct ToriRS_Location type;

    if( !look && !loc->runtime_spawn )
        add_pending_loc(
            core, &(struct LocToCome){ view, index, loc->grid_position, loc->element_id, true });
    if( !look || look->sequence < 0 )
    {
        (void)GameCore_ShownLocType(core, loc->loc_id, loc->shown_loc_id, &type);
        type.seq_id = sequence;
        GameCore_UpdateLocModel(core, view, index, &type, 0, false);
        look = Looks_Find(&core->world->looks, loc->element_id);
    }
    look->sequence = sequence;
    look->since = since;
    look->told = true;
    core->seen_changed = true;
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
    struct World* const world = core->world->views.views[at.view].world;
    int const x = at.x - world->_base_tile_x;
    int const z = at.z - world->_base_tile_z;
    int const level = World_LocCacheLevel(world, x, z, at.level);
    int const index = World_SceneryFindAt(world, x, z, level, shape);
    struct WorldEntity_Scenery const* const loc =
        index >= 0 ? World_EntityPoolGet(&world->entities.scenery, index) : NULL;
    struct WorldLook const* const look =
        loc ? Looks_Find(&core->world->looks, loc->element_id) : NULL;
    bool const is_new = look && look->since == core->world->cycle && look->replaced;

    if( !loc || sequence < 0 ||
        (is_new && !Configs_Loc(core->configs, loc->loc_id)->defer_anim_change) )
        return;
    play_sequence(core, at.view, index, sequence, core->world->cycle - (uint64_t)age);
}

int
GameCore_TakePlayedLocs(
    struct GameCore* core,
    int view,
    struct PlayedLoc** out)
{
    struct World const* const world = core->world->views.views[view].world;
    struct Looks const* const looks = &core->world->looks;
    uint64_t const from = core->world->view[view]->wanted_since;
    int count = 0;

    *out = NULL;
    for( int i = 0; i < looks->row_count; i++ )
    {
        struct WorldLook const* const look = &looks->rows[i];
        struct WorldEntity_Scenery const* loc;

        if( !look->entity || look->of != LOOK_OF_LOC || look->view != view || !look->told ||
            look->since < from )
            continue;
        loc = World_EntityPoolGet(&world->entities.scenery, look->at);
        *out = ToriMem_Realloc(ToriMem_Scene(), *out, (size_t)(count + 1) * sizeof(**out));
        assert(*out);
        (*out)[count++] = (struct PlayedLoc){
            .at = { view,
                   world->_base_tile_x + loc->grid_position.x,
                   world->_base_tile_z + loc->grid_position.z,
                   loc->grid_position.level },
            .shape = loc->shape,
            .sequence = look->sequence,
            .since = look->since,
        };
    }
    return count;
}

void
GameCore_PlayLocsAgain(
    struct GameCore* core,
    struct PlayedLoc* played,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        struct PlayedLoc const* const it = &played[i];
        struct World* const world = core->world->views.views[it->at.view].world;
        int const x = it->at.x - world->_base_tile_x;
        int const z = it->at.z - world->_base_tile_z;
        int const index = x < 0 || z < 0 || x >= world->_scene_size || z >= world->_scene_size
                              ? -1
                              : World_SceneryFindAt(world, x, z, it->at.level, it->shape);

        if( index >= 0 )
            play_sequence(core, it->at.view, index, it->sequence, it->since);
    }
    ToriMem_Free(ToriMem_Scene(), played);
}

void
GameCore_ShowMovingLocs(
    struct GameCore* core,
    int view,
    struct RegionBuild const* made,
    int zone)
{
    struct DrawnMap* const drawn = core->drawn[view];
    struct World_EntityPool const* const locs =
        &core->world->views.views[view].world->entities.scenery;

    for( int i = 0; i < RegionBuild_LocCount(made, zone); i++ )
    {
        int const at = RegionBuild_LocOf(made, zone, i);
        struct WorldEntity_Scenery const* loc;
        struct ToriRS_Location type;
        struct MovingLoc moving;
        struct WorldLook* look;
        bool two;
        /* A packet that came before its zone has said what it plays. */
        struct WorldLook told = { 0 };

        if( !RegionBuild_IsLocAnimated(made, zone, i, &moving) || drawn->in_grid[at] < 0 )
            continue;
        loc = World_EntityPoolAt(locs, at);
        /* It was changed, and is in the grid until the new one's body is there. */
        if( !World_EntityPoolIsActive(locs, at) || loc->runtime_spawn )
            continue;
        two = loc->shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES ||
              loc->shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE;
        look = Looks_Find(&core->world->looks, loc->element_id);
        if( look )
            told = *look;
        request_loc_model(
            core,
            view,
            loc,
            at,
            GameCore_ShownLocType(core, loc->loc_id, loc->shown_loc_id, &type),
            two && moving.second,
            &moving.place);
        look = Looks_Find(&core->world->looks, loc->element_id);
        look->sequence = told.told ? told.sequence : look->sequence;
        look->since = told.told ? told.since : drawn->zones[zone].since;
        DrawnMap_Put(drawn, at, look->number | WORLD_PAINTER_ENTITY);
    }
}

void
GameCore_RemoveReplacedLocs(struct GameCore* core)
{
    int count = 0;

    for( int i = 0; i < core->locs_to_come_count; i++ )
    {
        struct LocToCome const loc = core->locs_to_come[i];
        struct WorldLook const* const look = Looks_Find(&core->world->looks, loc.entity);

        if( look && look->wanted && !Scene_Get(core->scene, look->wanted) )
            core->locs_to_come[count++] = loc;
        else if( look && loc.own )
            DrawnMap_Put(core->drawn[loc.view], loc.of_map, look->number | WORLD_PAINTER_ENTITY);
        else
            take_out(core, loc.view, loc.of_map, &loc.tile);
    }
    core->locs_to_come_count = count;
}

int
GameCore_SequenceFrameAt(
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
    struct WorldLook const* look,
    struct ScenePose* pose,
    struct ToriDraw_Position* place)
{
    struct World* const map = core->world->views.views[look->view].world;
    struct WorldEntity_Scenery const* const loc =
        World_EntityPoolGet(&map->entities.scenery, look->at);
    struct ToriRS_Location const* type = Configs_Loc(core->configs, loc->shown_loc_id);
    int16_t const* heights;
    int floor;

    assert(look->of == LOOK_OF_LOC);
    *place =
        (struct ToriDraw_Position){ .x = look->x, .y = look->y, .z = look->z, .yaw = look->yaw };
    *pose = (struct ScenePose){ .action = -1, .move = -1 };
    if( look->sequence >= 0 )
    {
        pose->move_frame = GameCore_SequenceFrameAt(
            &Configs_Seq(core->configs, look->sequence)->info,
            core->world->cycle - look->since,
            false);
        pose->move = pose->move_frame >= 0 ? look->sequence : -1;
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
