/*
 * Boats without a game: `make -C v4 test-sailing_alone`. Who may say where one goes, which way a
 * point of the picture is from it, the arrows round it, how the waves lift it, and where its deck
 * is drawn.
 */
#include "mem/torirs_mem.h"
#include "picture/deck_place.h"
#include "sailing/boats.h"
#include "sailing/helm.h"
#include "toridraw.h"
#include "toridraw_animation.h"
#include "varp/varp_manager.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/wev.h"
#include "world/worldview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

/* The varbits of the test, each a varp of its own. */
enum
{
    HOLDS,
    ROLE,
    DUTY, /* and so many as there are slots */
    ROSTER = DUTY + RS_SAILING_HUD_CREW_SLOTS,
    VARBITS = ROSTER + RS_SAILING_HUD_CREW_SLOTS
};
enum
{
    BOAT = 3,
    CARRIED = 4,
    BOAT_X = 64 * 128,
    BOAT_Z = 32 * 128
};

static struct SailingHelm g_helm;
static struct VarPManager g_varps;
static struct Wevs g_boats;

/* NULL: the player is on none. */
static struct Wev const*
find_boarded_boat(void)
{
    int const view = Wevs_AboardView(&g_boats);

    return view != WORLDVIEW_ROOT ? Wevs_Get(&g_boats, view) : NULL;
}

static void
set_up(void)
{
    struct VarPType const varps[VARBITS] = { 0 };
    struct VarBitType varbits[VARBITS];
    struct WevConfig const config = { 0 };

    for( int i = 0; i < VARBITS; i++ )
        varbits[i] = (struct VarBitType){ .basevar = i, .startbit = 0, .endbit = 7 };
    VarPManager_Init(&g_varps);
    CHECK(VarPManager_SetVarpTypes(&g_varps, varps, VARBITS));
    CHECK(VarPManager_SetVarbitTypes(&g_varps, varbits, VARBITS));
    g_helm = (struct SailingHelm){ .hovered_heading = -1, .hud = { .selected_heading = -1 } };
    g_helm.hud.ids = (struct RS_SailingHudIds){
        .at_helm_varbit = HOLDS, .captain_role_varbit = ROLE, .arrow_model = { 100, 200 }
    };
    for( int i = 0; i < RS_SAILING_HUD_CREW_SLOTS; i++ )
    {
        g_helm.hud.ids.crew_duty_varbit[i] = DUTY + i;
        g_helm.hud.ids.crew_roster_varbit[i] = ROSTER + i;
    }
    Wevs_Init(&g_boats);
    (void)Wevs_Spawn(&g_boats, BOAT, WORLDVIEW_ROOT, &config, 0, BOAT_X, BOAT_Z, 0, 0, 0);
    (void)Wevs_Spawn(&g_boats, CARRIED, BOAT, &config, 0, 0, 0, 0, 0, 0);
}

static void
set(
    int varbit,
    int value)
{
    (void)VarPManager_ApplyLarge(&g_varps, varbit, value);
}

static bool
can_steer(void)
{
    return SailingHelm_CanSteer(&g_helm, &g_varps, find_boarded_boat());
}

static void
test_who(void)
{
    set(HOLDS, 1);
    CHECK(!can_steer()); /* ashore */
    Wevs_SetAboardView(&g_boats, BOAT);
    CHECK(can_steer());
    Wevs_SetAboardView(&g_boats, CARRIED);
    CHECK(!can_steer());
    Wevs_SetAboardView(&g_boats, BOAT);
    set(HOLDS, 0);
    CHECK(!SailingHelm_IsPlayerAtHelm(&g_helm, &g_varps));
    CHECK(!can_steer());

    set(DUTY + 2, 3);
    set(ROSTER + 2, 1);
    CHECK(!can_steer()); /* who is no captain */
    set(ROLE, 10);
    CHECK(can_steer());
    set(ROSTER + 2, 0); /* nobody is in that place */
    CHECK(!can_steer());
    set(ROSTER + 2, 1);
    set(DUTY + 2, 2); /* and does something else */
    CHECK(!can_steer());
    set(DUTY + 2, 4);
    CHECK(can_steer());
    g_helm.hud.ids.captain_role_varbit = -1; /* an older cache */
    CHECK(!can_steer());
    g_helm.hud.ids.captain_role_varbit = ROLE;
}

/* From straight above, north is up. */
static void
test_heading(void)
{
    static struct
    {
        int x;
        int y;
        int heading;
    } const points[] = {
        { 400, 500, 0  },
        { 100, 300, 4  },
        { 400, 100, 8  },
        { 700, 300, 12 },
        { 200, 100, 6  },
        { 600, 500, 14 }
    };
    struct ToriDraw_Camera const camera = { .projection_scale = 512, .pitch = 512 };
    struct ToriDraw_Position const eye = { .x = BOAT_X - 1280, .y = -3000, .z = BOAT_Z - 2560 };
    struct SailingHelmView const view = { .camera = &camera,
                                          .eye = &eye,
                                          .width = 800,
                                          .height = 600,
                                          .corner_x = 1280,
                                          .corner_z = 2560 };
    int heading = -1;

    for( size_t i = 0; i < sizeof(points) / sizeof(points[0]); i++ )
    {
        CHECK(SailingHelm_FindHeading(
            find_boarded_boat(), &view, points[i].x, points[i].y, &heading));
        if( heading != points[i].heading )
            printf("%d,%d: %d\n", points[i].x, points[i].y, heading);
        CHECK(heading == points[i].heading);
    }
    CHECK(!SailingHelm_FindHeading(
        find_boarded_boat(), &view, 400, 300, &heading)); /* the boat itself */
}

static void
test_arrows(void)
{
    struct ToriDraw_Camera const camera = { .projection_scale = 512 };
    struct SailingArrow arrows[RS_SAILING_HUD_ARROWS];
    uint64_t const now = 1000;

    CHECK(
        SailingHelm_ListArrows(&g_helm, &g_varps, find_boarded_boat(), &camera, 334, now, arrows) ==
        0);
    CHECK(SailingHelm_SetHoveredHeading(&g_helm, 4));
    CHECK(!SailingHelm_SetHoveredHeading(&g_helm, 4));
    CHECK(
        SailingHelm_ListArrows(&g_helm, &g_varps, find_boarded_boat(), &camera, 334, now, arrows) ==
        1);
    CHECK(arrows[0].which == RS_SAILING_HUD_ARROW_HOVER);
    CHECK(arrows[0].model == 100);
    CHECK(
        arrows[0].x ==
        BOAT_X - 511); /* west, as near as they come: four tiles, but for v3's sine */
    CHECK(arrows[0].z == BOAT_Z);
    CHECK(arrows[0].yaw == 512);
    SailingHelm_SetSelectedHeading(&g_helm, 4, now);
    CHECK(
        SailingHelm_ListArrows(&g_helm, &g_varps, find_boarded_boat(), &camera, 334, now, arrows) ==
        1);
    CHECK(arrows[0].which == RS_SAILING_HUD_ARROW_SELECTED);
    (void)SailingHelm_SetHoveredHeading(&g_helm, 8);
    CHECK(
        SailingHelm_ListArrows(
            &g_helm, &g_varps, find_boarded_boat(), &camera, 334, now + 29, arrows) == 2);
    CHECK(arrows[0].which == RS_SAILING_HUD_ARROW_HOVER);
    CHECK(arrows[1].model == 200);
    CHECK(
        SailingHelm_ListArrows(
            &g_helm, &g_varps, find_boarded_boat(), &camera, 334, now + 30, arrows) == 1);
    set(HOLDS, 0);
    set(ROLE, 0);
    CHECK(
        SailingHelm_ListArrows(&g_helm, &g_varps, find_boarded_boat(), &camera, 334, now, arrows) ==
        0);
}

/* ---- how a boat looks on the water ---- */

enum
{
    FRAMES = 3
};
/* A skeleton of one bone, which is 0, 10 and 20 high in its three frames. */
static float g_matrices[FRAMES * 16];
static uint32_t g_first_matrix;
static uint16_t g_matrix_of_frame[FRAMES] = { 0, 1, 2 };
static struct ToriDraw_SkeletalAnim g_skeletal = {
    .bone_count = 1,
    .frame_count = FRAMES,
    .palette = { .frame_count = FRAMES,
                .bone_count = 1,
                .pool_count = FRAMES,
                .bone_base = &g_first_matrix,
                .index = g_matrix_of_frame,
                .pool = g_matrices },
};
static struct ToriDraw_Animation const g_waves = { .is_skeletal = true,
                                                   .frame_count = FRAMES,
                                                   .skeletal = &g_skeletal };

static void
test_waves(void)
{
    struct Wev boat = { .seq_id = -1, .anim_start_cycle = 100 };
    int height = -1;

    for( int i = 0; i < FRAMES; i++ )
        g_matrices[i * 16 + 13] = -10.0f * (float)i;
    CHECK(SailingBoat_CalculateBob(&boat, 101, NULL, NULL, &height) && height == 0);
    CHECK(SailingBoat_CalculateBob(&boat, 101, NULL, &g_waves, &height) && height == 10);
    CHECK(SailingBoat_CalculateBob(&boat, 105, NULL, &g_waves, &height) && height == 20);
    /* The server's sequence, from cycle 110 on: until then the boat's own. */
    boat.seq_id = 7;
    boat.seq_start_cycle = 110;
    CHECK(SailingBoat_CalculateBob(&boat, 104, &g_waves, &g_waves, &height) && height == 10);
    CHECK(SailingBoat_CalculateBob(&boat, 112, &g_waves, NULL, &height) && height == 20);
    CHECK(SailingBoat_CalculateBob(&boat, 112, NULL, &g_waves, &height) && height == 0);
    CHECK(!SailingBoat_CalculateBob(&boat, 113, &g_waves, &g_waves, &height)); /* its end */
    printf("ok   the waves lift it\n");
}

/* Catherby's bay. */
enum
{
    BASE_X = 2752,
    BASE_Z = 3392,
    DECK = 8 /* tiles, in both directions */
};

static void
test_deck_positions(void)
{
    static struct WevConfig const type = { .anim_id = -1 };
    struct GameWorld* const world = GameWorld_New();
    struct PictureDeck decks[WORLDVIEW_MAX] = { 0 };
    int view;

    world->view[0] = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*world->view[0]));
    CHECK(world->view[0]);
    world->view[0]->current_map.kind = WORLD_BUILD_NONE + 1;
    world->root->_scene_size = 104;
    world->root->_base_tile_x = BASE_X;
    world->root->_base_tile_z = BASE_Z;
    view = GameWorld_AddBoat(
        world,
        &(struct NewBoat){
            .id = 1, .size_x = DECK, .size_z = DECK, .type = &type, .x = 6400, .z = 3200 });
    CHECK(view > WORLDVIEW_ROOT);

    SailingBoat_CalculateDeckPositions(world, decks);
    CHECK(decks[view].height_scale == 0.0f); /* its deck has no map yet */

    if( !world->view[view] )
        world->view[view] = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*world->view[view]));
    CHECK(world->view[view]);
    world->view[view]->current_map.kind = WORLD_BUILD_NONE + 1;
    SailingBoat_CalculateDeckPositions(world, decks);
    CHECK(decks[view].parent == WORLDVIEW_ROOT && decks[view].height_scale == 1.0f);
    CHECK(decks[view].y == 0 && decks[view].yaw == 0);
    CHECK(decks[view].x == GameWorld_GetBoat(world, view)->x - DECK * 64);
    CHECK(decks[view].z == GameWorld_GetBoat(world, view)->z - DECK * 64);
    CHECK(SailingBoat_ListChangedLocs(world, view, NULL) == 0);

    GameWorld_SetBoatBob(world, view, 30);
    SailingBoat_CalculateDeckPositions(world, decks);
    CHECK(decks[view].y == 30);
    GameWorld_Free(world);
    printf("ok   where its deck is drawn\n");
}

int
main(void)
{
    ToriMem_Init();
    ToriDraw_Init();
    set_up();
    test_who();
    test_heading();
    test_arrows();
    test_waves();
    test_deck_positions();
    VarPManager_Free(&g_varps);
    printf("sailing_alone: PASS\n");
    return 0;
}
