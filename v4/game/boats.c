/* The boats (boats_part.h). */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/boats_part.h"
#include "game/core.h"
#include "game/paint_part.h"
#include "game/rs_cs2_host.h"
#include "game/world_part.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "painter/drawn_map.h"
#include "painter/world_painter.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_animation.h"
#include "toridraw_math.h"

#include <assert.h>
#include <math.h>

/* ---- they come and go ---- */

static SceneId
sequence(
    struct GameCore* core,
    int id)
{
    return id > 0 ? Scene_Lock(core->scene, SCENE_ANIMATION, id) : 0;
}

/* Once; then it rocks again. -1: that it plays now ends. */
static void
play_once(
    struct GameCore* core,
    struct Wev* boat,
    int seq,
    int delay)
{
    SceneId* const once = &core->boats.once[boat->id];

    if( *once )
        Scene_Unlock(core->scene, *once);
    *once = sequence(core, seq);
    boat->seq_id = seq;
    boat->seq_delay = delay;
    boat->seq_start_cycle = core->world->boats.clock + delay;
}

void
GameCore_MarkDeckChanged(
    struct GameCore* core,
    int view)
{
    if( core->boats.patch[view] )
        Scene_Remove(core->scene, core->boats.patch[view]);
    core->boats.patch[view] = 0;
    core->boats.has_patch[view] = false;
}

static void
let_go(
    struct GameCore* core,
    int view)
{
    struct BoatsPart* const boats = &core->boats;

    if( boats->idle[view] )
        Scene_Unlock(core->scene, boats->idle[view]);
    if( boats->once[view] )
        Scene_Unlock(core->scene, boats->once[view]);
    boats->idle[view] = boats->once[view] = 0;
    GameCore_MarkDeckChanged(core, view);
}

void
GameCore_ForgetBoats(struct GameCore* core)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        let_go(core, view);
}

void
GameCore_RemoveBoat(
    struct GameCore* core,
    int view)
{
    while( Wevs_ViewListCount(&core->world->boats, view) > 0 )
        GameCore_RemoveBoat(core, Wevs_ViewListAt(&core->world->boats, view, 0)->id);
    GameCore_DropWorldWindow(core, view);
    GameCore_FreeZones(core, view);
    GameCore_DropPendingLocs(core, view);
    let_go(core, view);
    GameWorld_RemoveBoat(core->world, view);
    GameCore_DropWaitingPackets(core, view);
    RS_InteractionMode_ResetView(&core->interaction_modes, view);
}

/* The boats of the view, in the order in which they came; those past the count have gone. */
void
GameCore_ApplyBoats(
    struct GameCore* core,
    struct PktWorldEntityInfo const* info)
{
    struct GameWorld* const w = core->world;
    struct Wevs* const boats = &w->boats;
    int const view = WorldviewRegistry_Active(&w->views);
    int gone[WORLDVIEW_MAX];
    int gone_count = 0;
    int base_x;
    int base_z;

    if( info->count > Wevs_ViewListCount(boats, view) )
    {
        TORIRS_LOG(
            "world: %d boats moved, and there are %d\n",
            info->count,
            Wevs_ViewListCount(boats, view));
        return;
    }
    for( int i = 0; i < Wevs_ViewListCount(boats, view); i++ )
    {
        struct Wev* const boat = Wevs_ViewListAt(boats, view, i);
        struct PktWevUpdate const* const up = i < info->count ? &info->updates[i] : NULL;

        if( !up || up->op == PKT_WEV_OP_DESPAWN )
        {
            gone[gone_count++] = boat->id;
            continue;
        }
        if( up->op == PKT_WEV_OP_ENQUEUE || up->op == PKT_WEV_OP_SNAP )
            Wev_ApplyMove(
                boat, up->dx, up->dy, up->dz, up->dangle, up->op == PKT_WEV_OP_SNAP, boats->clock);
        if( up->has_op_mask )
            boat->op_mask = (unsigned)up->op_mask;
        if( up->has_seq )
            play_once(core, boat, up->seq_id, up->seq_delay);
    }
    for( int i = 0; i < gone_count; i++ )
        GameCore_RemoveBoat(core, gone[i]);
    for( int i = 0; i < info->spawn_count; i++ )
    {
        struct PktWevSpawn const* const boat = &info->spawns[i];
        struct WevConfigTable const* const types = Configs_Boats(core->configs);
        int const same = WorldviewRegistry_SlotForWire(&w->views, boat->id);
        int added;

        if( same > WORLDVIEW_ROOT )
            GameCore_RemoveBoat(core, same);
        if( !WevConfigTable_Has(types, boat->config_id) )
        {
            TORIRS_LOG("world: a boat of type %d, which the cache has not\n", boat->config_id);
            continue;
        }
        added = GameWorld_AddDeck(w, boat->id, boat->size_x_tiles, boat->size_z_tiles);
        if( added < 0 )
            continue;
        World_SetFeatures(w->views.views[added].world, &core->revision->features);
        /* Its place counts from the corner of the map that the server speaks of. */
        GameWorld_ServerBase(w, view, &base_x, &base_z);
        Wevs_Spawn(
            boats,
            added,
            view,
            WevConfigTable_Get(types, boat->config_id),
            boat->config_id,
            base_x * 128 + boat->x,
            base_z * 128 + boat->z,
            boat->angle,
            boat->priority_group,
            (unsigned)boat->op_mask)
            ->parent_level = w->views.views[added].parent_level;
        (void)RS_InteractionMode_TakeHeld(&core->interaction_modes, boat->id, added);
        core->boats.idle[added] = sequence(core, Wevs_Get(boats, added)->config->anim_id);
        if( boat->has_seq )
            play_once(core, Wevs_Get(boats, added), boat->seq_id, boat->seq_delay);
    }
    GameCore_HandleWorldEvents(core);
    core->seen_changed = true;
}

/* ---- the waves ---- */

/* Its bones, whose root goes up and down. NULL: they are not here yet. */
static struct ToriDraw_Animation const*
bones_of(
    struct GameCore const* core,
    SceneId sequence)
{
    union SceneData const* const data = sequence ? Scene_Get(core->scene, sequence) : NULL;
    struct ToriDraw_Animation const* const a = data ? data->animation : NULL;

    return a && a->is_skeletal && a->skeletal && a->frame_count > 0 &&
                   a->skeletal->frame_count > 0 && a->skeletal->bone_count > 0
               ? a
               : NULL;
}

static int
height_in(
    struct ToriDraw_Animation const* a,
    int frame)
{
    int const last = a->skeletal->frame_count - 1;

    return -(int)lroundf(
        ToriDraw_SkeletalTrackMatrix(&a->skeletal->palette, frame > last ? last : frame, 0)[13]);
}

static void
rock(
    struct GameCore* core,
    struct Wev* boat)
{
    double const now = core->world->boats.clock;
    struct ToriDraw_Animation const* a;

    boat->bob_y = 0;
    if( boat->seq_id >= 0 && now >= boat->seq_start_cycle )
    {
        int const frame = (int)(now - boat->seq_start_cycle);

        a = bones_of(core, core->boats.once[boat->id]);
        if( !a )
            return;
        if( frame < a->frame_count )
        {
            boat->bob_y = height_in(a, frame);
            return;
        }
        boat->seq_id = -1;
        boat->anim_start_cycle = now;
    }
    a = bones_of(core, core->boats.idle[boat->id]);
    if( a )
        boat->bob_y = height_in(a, (int)(now - boat->anim_start_cycle) % a->frame_count);
}

void
GameCore_StepBoats(struct GameCore* core)
{
    struct Wevs* const boats = &core->world->boats;

    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( Wevs_IsLive(boats, view) )
            rock(core, Wevs_Get(boats, view));
}

/* ---- which are drawn, and how ---- */

static bool
has_an_option(struct ToriRS_Npctype const* type)
{
    for( int i = 0; i < 5; i++ )
        if( type->actions[i][0] )
            return true;
    return false;
}

static struct WevActorFootprint
footprint(
    struct GameWorld const* w,
    struct WorldEntityFacet_ViewPlacement const* at,
    struct WorldEntityFacet_DrawPosition const* drawn,
    int size)
{
    int x = (int)drawn->x;
    int z = (int)drawn->z;

    GameWorld_DeckToMap(w, at->view_id, &x, &z);
    return (struct WevActorFootprint){ w->root->_base_tile_x * 128 + x,
                                       w->root->_base_tile_z * 128 + z,
                                       size > 0 ? size : 1 };
}

/* A small boat may not hide anybody whom the player may want: it lies flat then. */
static int
note_actors(
    struct GameCore* core,
    struct WevActorFootprint* out)
{
    struct GameWorld const* const w = core->world;
    struct World_EntityPool const* const players = &w->root->entities.player;
    struct World_EntityPool const* const npcs = &w->root->entities.npc;
    int count = 0;

    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
    {
        struct WorldEntity_Player const* const p = World_EntityPoolGet(players, i);

        out[count++] = footprint(w, &p->view_placement, &p->draw_position, 1);
    }
    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC const* const n = World_EntityPoolGet(npcs, i);

        if( !n->multinpc_hidden && has_an_option(Configs_Npc(core->configs, n->npc_id)) )
            out[count++] = footprint(w, &n->view_placement, &n->draw_position, n->size);
    }
    return count;
}

/* The locs that packets changed are not of the grid itself. */
static int
changed_locs(
    struct GameCore* core,
    int view,
    int* out)
{
    struct World_EntityPool const* const locs =
        &core->world->views.views[view].world->entities.scenery;
    int count = 0;

    for( int i = World_EntityPoolHead(locs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(locs, i) )
    {
        struct WorldEntity_Scenery const* const loc = World_EntityPoolGet(locs, i);
        struct WorldLook const* const look =
            loc->runtime_spawn ? Looks_Find(&core->world->looks, loc->element_id) : NULL;

        if( look && out )
            out[count] = look->number | WORLD_PAINTER_ENTITY;
        count += look != NULL;
    }
    return count;
}

/* A loc that plays a sequence, or was changed: its thing, as it is before the sequence begins, as
 * in v3. 0: there is none. `*waits`: not yet. */
static SceneId
standing(
    struct GameCore* core,
    struct WorldLook* look,
    bool* waits)
{
    struct ScenePose const still = { .action = -1, .move = -1 };
    struct ToriDraw_Position const place = {
        .x = look->x, .y = look->y, .z = look->z, .yaw = look->yaw
    };

    union SceneData const* const body = look->wanted ? Scene_Get(core->scene, look->wanted) : NULL;

    *waits |= look->wanted && !body && !Scene_IsMissing(core->scene, look->wanted);
    if( !body )
        return 0;
    if( look->wanted != look->shown )
        Looks_SetShown(&core->world->looks, look, body->body.height, body->body.reach);
    (void)Scene_ShowBody(core->scene, core->movers, &look->thing, look->shown, &still, &place);
    return look->thing;
}

static void
make_patch(
    struct GameCore* core,
    struct Wev const* boat)
{
    int const view = boat->id;
    struct World const* const deck = core->world->views.views[view].world;
    int const count = DrawnMap_ListIds(core->drawn[view], deck, NULL);
    int const changed = changed_locs(core, view, NULL);
    int* const things =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)(count + changed + 1) * sizeof(*things));
    int shown = 0;
    bool waits = false;

    assert(things);
    GameCore_MarkDeckChanged(core, view); /* one that waited for a loc */
    (void)DrawnMap_ListIds(core->drawn[view], deck, things);
    (void)changed_locs(core, view, things + count);
    for( int i = 0; i < count + changed; i++ )
    {
        struct WorldLook* const look =
            things[i] & WORLD_PAINTER_ENTITY
                ? Looks_ByNumber(&core->world->looks, things[i] & ~WORLD_PAINTER_ENTITY)
                : NULL;

        int const thing = look ? standing(core, look, &waits) : things[i];

        if( thing )
            things[shown++] = thing;
    }
    core->boats.patch[view] =
        Scene_AddGroundPatch(core->scene, core->movers, things, shown, boat->config->flat_hsl);
    core->boats.has_patch[view] = !waits;
    ToriMem_Free(ToriMem_Scene(), things);
}

void
GameCore_SelectVisibleBoats(struct GameCore* core)
{
    struct GameWorld* const w = core->world;
    int const aboard = Wevs_AboardView(&w->boats);
    struct WevActorFootprint* actors = NULL;
    int count = 0;

    if( Wevs_ViewListCount(&w->boats, WORLDVIEW_ROOT) == 0 )
        return;
    if( Wevs_ActorOverlapWanted(&w->boats, aboard) )
    {
        size_t const most =
            (size_t)(w->root->entities.player.count + w->root->entities.npc.count + 1);

        actors = ToriMem_Alloc(ToriMem_Scene(), most * sizeof(*actors));
        assert(actors);
        count = note_actors(core, actors);
    }
    Wevs_SelectRenderStates(&w->boats, aboard, core->cs2->world_entity_draw_limit, actors, count);
    ToriMem_Free(ToriMem_Scene(), actors);
    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( Wevs_IsLive(&w->boats, view) && w->boats.wevs[view].flattened &&
            !core->boats.has_patch[view] && GameWorld_HasMap(w, view) )
            make_patch(core, &w->boats.wevs[view]);
}

/* ---- where ---- */

/* Those that float on this map, and theirs. */
static void
place_decks(
    struct GameCore* core,
    int view,
    struct PictureDeck const* on)
{
    struct GameWorld* const w = core->world;

    for( int i = 0; i < Wevs_ViewListCount(&w->boats, view); i++ )
    {
        struct Wev const* const boat = Wevs_ViewListAt(&w->boats, view, i);
        struct World const* const map = w->views.views[boat->id].world;
        struct PictureDeck* const deck = &core->picture.decks[boat->id];
        float const height = boat->flattened ? 0.01f : 1.0f;
        int const down = boat->flattened ? -1200 : 0;
        struct WevDeckBox box;
        int x = 0;
        int z = 0;

        if( !GameWorld_HasMap(w, boat->id) )
            continue;
        GameWorld_DeckBox(w, boat->id, &box);
        Wev_ParentFromDeck(&box, 0, 0, &x, &z); /* its corner, on the map that it is on */
        *deck = (struct PictureDeck){
            .parent = view,
            .corner_x = map->_base_tile_x * 128,
            .corner_z = map->_base_tile_z * 128,
            .yaw = (on->yaw + box.angle) & 0x7ff,
            .height = on->height * height,
        };
        deck->x = on->x + ((x * ToriDraw_Cos(on->yaw) + z * ToriDraw_Sin(on->yaw)) >> 16);
        deck->z = on->z + ((z * ToriDraw_Cos(on->yaw) - x * ToriDraw_Sin(on->yaw)) >> 16);
        deck->y =
            on->y + (int)(on->height * ((float)(boat->y + boat->bob_y) + height * (float)down));
        place_decks(core, boat->id, deck);
    }
}

void
GameCore_PlaceDecks(struct GameCore* core)
{
    struct World const* const map = core->world->root;
    struct PictureDeck const root = { .x = map->_base_tile_x * 128,
                                      .z = map->_base_tile_z * 128,
                                      .height = 1.0f };

    place_decks(core, WORLDVIEW_ROOT, &root);
}

struct ToriDraw_Position
PictureDeck_Place(
    struct PictureDeck const* deck,
    struct ToriDraw_Position const* place)
{
    int const turn_cos = ToriDraw_Cos(deck->yaw);
    int const turn_sin = ToriDraw_Sin(deck->yaw);
    int const x = place->x - deck->corner_x;
    int const z = place->z - deck->corner_z;
    struct ToriDraw_Position out = *place;

    out.x = deck->x + ((x * turn_cos + z * turn_sin) >> 16);
    out.y = deck->y + (int)((float)place->y * deck->height);
    out.z = deck->z + ((z * turn_cos - x * turn_sin) >> 16);
    out.yaw = (place->yaw + deck->yaw) & 0x7ff;
    return out;
}
