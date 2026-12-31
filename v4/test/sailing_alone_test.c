/*
 * The helm without a game: `make -C v4 test-sailing_alone`. Who may say where a boat goes, which
 * way a point of the picture is from it, and the arrows round it.
 */
#include "mem/torirs_mem.h"
#include "sailing/helm.h"
#include "toridraw.h"
#include "varp/varp_manager.h"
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

int
main(void)
{
    ToriMem_Init();
    ToriDraw_Init();
    set_up();
    test_who();
    test_heading();
    test_arrows();
    VarPManager_Free(&g_varps);
    printf("sailing_alone: PASS\n");
    return 0;
}
