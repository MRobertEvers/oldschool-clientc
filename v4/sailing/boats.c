#include "sailing/boats.h"

#include "picture/deck_place.h"
#include "toridraw_animation.h"
#include "toridraw_math.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <math.h>
#include <stddef.h>

/* Of the model's height, and how far down: a boat that lies flat. */
#define FLAT_HEIGHT_SCALE 0.01f
#define FLAT_DEPTH (-1200)

/* ---- the waves ---- */

/* The bone at the root of the skeleton goes up and down. */
static bool
has_root_bone(struct ToriDraw_Animation const* a)
{
    return a && a->is_skeletal && a->skeletal && a->frame_count > 0 &&
           a->skeletal->frame_count > 0 && a->skeletal->bone_count > 0;
}

static int
get_root_height(
    struct ToriDraw_Animation const* a,
    int frame)
{
    int const last = a->skeletal->frame_count - 1;

    return -(int)lroundf(
        ToriDraw_SkeletalTrackMatrix(&a->skeletal->palette, frame > last ? last : frame, 0)[13]);
}

bool
SailingBoat_CalculateBob(
    struct Wev const* boat,
    double clock,
    struct ToriDraw_Animation const* single,
    struct ToriDraw_Animation const* idle,
    int* height)
{
    assert(boat);
    assert(height);
    *height = 0;
    if( boat->seq_id >= 0 && clock >= boat->seq_start_cycle )
    {
        int const frame = (int)(clock - boat->seq_start_cycle);

        if( !has_root_bone(single) )
            return true;
        if( frame >= single->frame_count )
            return false;
        *height = get_root_height(single, frame);
        return true;
    }
    if( has_root_bone(idle) )
        *height = get_root_height(idle, (int)(clock - boat->anim_start_cycle) % idle->frame_count);
    return true;
}

/* ---- where the decks are ---- */

/* Those on this view's map, and those on their decks. */
static void
calculate_positions_on(
    struct GameWorld const* world,
    int view,
    struct PictureDeck const* on,
    struct PictureDeck* decks)
{
    struct Wev const* boat;

    for( int i = 0; (boat = GameWorld_GetBoatInView(world, view, i)); i++ )
    {
        float const height = boat->flattened ? FLAT_HEIGHT_SCALE : 1.0f;
        int const down = boat->flattened ? FLAT_DEPTH : 0;
        struct PictureDeck* const deck = &decks[boat->id];
        struct World const* map;
        struct WevDeckBox box;
        int x = 0;
        int z = 0;

        if( !GameWorld_HasMap(world, boat->id) )
            continue;
        map = GameWorld_GetMap(world, boat->id);
        GameWorld_GetDeckBounds(world, boat->id, &box);
        Wev_ParentFromDeck(&box, 0, 0, &x, &z); /* its corner, on the map that it is on */
        *deck = (struct PictureDeck){
            .parent = view,
            .origin_x = map->_base_tile_x * 128,
            .origin_z = map->_base_tile_z * 128,
            .yaw = (on->yaw + box.angle) & 0x7ff,
            .height_scale = on->height_scale * height,
        };
        deck->x = on->x + ((x * ToriDraw_Cos(on->yaw) + z * ToriDraw_Sin(on->yaw)) >> 16);
        deck->z = on->z + ((z * ToriDraw_Cos(on->yaw) - x * ToriDraw_Sin(on->yaw)) >> 16);
        deck->y = on->y +
                  (int)(on->height_scale * ((float)(boat->y + boat->bob_y) + height * (float)down));
        calculate_positions_on(world, boat->id, deck, decks);
    }
}

void
SailingBoat_CalculateDeckPositions(
    struct GameWorld const* world,
    struct PictureDeck* decks)
{
    struct World const* const map = GameWorld_GetRootMap(world);
    struct PictureDeck const root = { .x = map->_base_tile_x * 128,
                                      .z = map->_base_tile_z * 128,
                                      .height_scale = 1.0f };

    assert(decks);
    calculate_positions_on(world, WORLDVIEW_ROOT, &root, decks);
}

/* ---- what is on them ---- */

int
SailingBoat_ListChangedLocs(
    struct GameWorld* world,
    int view,
    int* numbers)
{
    struct World const* const deck = GameWorld_GetMap(world, view);
    struct WorldEntity_Scenery const* loc;
    int count = 0;

    for( int at = -1; (loc = GameWorld_NextLoc(deck, &at)); )
    {
        struct EntityModel const* const model =
            loc->runtime_spawn ? EntityModels_FindModel(&world->entity_models, loc->element_id)
                               : NULL;

        if( model && numbers )
            numbers[count] = model->number;
        count += model != NULL;
    }
    return count;
}
