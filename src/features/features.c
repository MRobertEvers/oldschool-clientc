#include "features/features.h"
#include <assert.h>

#include "engine/torirs_types.h" /* TORIRS_TARGET_MASK_HELD_* */
#include "rscache_profile.h"     /* enum RSCache_Epoch */

#include <stddef.h>
#include <string.h>

/*
 * The era tables. Read features.h first: a zero slot means "classic", so the
 * LostCity table is deliberately almost empty and each later era states only
 * what it changed. Keep it that way — a new field must default to the
 * 2004 behaviour so adding one cannot move an existing era.
 */

/* 2004-era / LostCity: everything classic, every slot at its zero default.
 * Written out with explicit designated initializers anyway, because "this era
 * is the zero table" is the fact worth stating. */
static struct ToriRS_FeatureTable const k_features_lostcity = {
    .era = TORIRS_FEATURE_ERA_LOSTCITY,
    .name = "lostcity",
    .pathing_mode = TORIRS_PATHING_CLIENT_BFS,
    /* The era's own client moves actors once per 20ms cycle and nowhere else;
     * a frame-paced mover would be smoother than the thing being reproduced. */
    .mover_model = TORIRS_MOVER_CYCLE_INTEGER,
    .world_rebuild_model = TORIRS_WORLD_REBUILD_BACKGROUND,
    .projectile_model = TORIRS_PROJECTILE_MODEL_CLASSIC,
    .approach_model = TORIRS_APPROACH_LEGACY_SHAPE,
    .npc_approach_uses_size = 0,
    .under_target_routes_out = 0,
    .op_click_nearest_range = 0,
    .nearest_ranks_by_rect_distance = 0,
    .ground_click_nearest_model = TORIRS_NEAREST_RING3_STEPS,
    /* Both permissive extensions off: reference behaviour, per boot only. */
    .ground_click_nearest_unbounded = 0,
    .ground_click_offmap_nearest = 0,
    /* Client-TS records the hit tile verbatim; no ceiling exists to port. */
    .ground_click_clamp_tiles = 0,
    .los_symmetric_pvp = 0,
    .route_window_tiles = 0,
    /* No Controls panel, so no Attack dropdowns: every Attack row is emitted
     * and only the attack pass reads the combat-level difference. */
    .attack_option_model = TORIRS_ATTACK_OPTION_MODEL_CLASSIC,
    .target_mask_held = TORIRS_TARGET_MASK_HELD_CLASSIC,
    .painter_draw_distance = 0,
    /* Client-TS: 4500 cycles (see features.h). */
    .idle_logout_cycles = 0,
    .loc_occluders_off = 0,
    .ground_decor_blocks_inactive = 0,
    .npc_light_uses_type_ambient_contrast = 0,
    .player_head_light_ambient = 0,
    .effects_monophonic = 1,
    /* Agility feeds the restore only; drain is weight alone. */
    .run_energy_model = TORIRS_RUN_ENERGY_CLASSIC,
};

/*
 * OldSchool rev 230-ish. Since end-2013 the server owns routefinding (Ash);
 * MOVE_GAMECLICK is a fixed 5-byte destination body and the client never
 * emits waypoints. Reach uses rsmod's shape-keyed exitStrategy under RECT.
 *
 *   - pathing_mode SERVER_AUTHORITATIVE: no client BFS; server SET_MAP_FLAG.
 *   - approach_model RECT: collision_approach_from_shape on placed shape.
 *   - npc_approach_uses_size: a size-3 NPC is a 3x3 exclusive-rect target.
 *   - under_target_routes_out: standing inside a large npc is not a special
 *     case — the exclusive rectangle already refuses every overlapping tile, so
 *     the ordinary BFS walks out by the nearest face. rsmod's random step-off
 *     lives in NpcInteractionProcessor only; the player half has no such branch.
 *   - op_click_nearest_range 10: rsmod's alternative-route search (server).
 *   - ground_click_nearest_model BOX10_RECT: the same search for a bare ground
 *     or minimap click. The client sends the clicked tile and nothing else, so
 *     "walk as close as you can" is entirely the server's answer; the rev-239
 *     client's own copy of the routine (Statics.method5592) is what the
 *     constants were read from.
 *   - ground_click_clamp_tiles 70: class112.method4269 pulls a ground pick
 *     further than 70 tiles from the player back onto that radius before it is
 *     ever recorded.
 *   - los_symmetric_pvp: the 2019 LMS update — PvP LoS is symmetric; PvM is
 *     not.
 *   - route_window_tiles 128: rsmod's PathFinder floods a fixed 128x128 box
 *     around the mover rather than whatever map is resident.
 */
static struct ToriRS_FeatureTable const k_features_osrs = {
    .era = TORIRS_FEATURE_ERA_OSRS,
    .name = "osrs",
    .pathing_mode = TORIRS_PATHING_SERVER_AUTHORITATIVE,
    /* class105.method3611 per rendered frame; method3520 keeps only the
     * per-cycle facing/sequence half. See the enum. */
    .mover_model = TORIRS_MOVER_FRAME_DELTA,
    .world_rebuild_model = TORIRS_WORLD_REBUILD_BACKGROUND,
    .projectile_model = TORIRS_PROJECTILE_MODEL_REV239,
    .approach_model = TORIRS_APPROACH_RECT,
    .npc_approach_uses_size = 1,
    .under_target_routes_out = 1,
    .op_click_nearest_range = 10,
    .nearest_ranks_by_rect_distance = 1,
    .ground_click_nearest_model = TORIRS_NEAREST_BOX10_RECT,
    .ground_click_nearest_unbounded = 0,
    .ground_click_offmap_nearest = 0,
    .ground_click_clamp_tiles = 70,
    .los_symmetric_pvp = 1,
    .route_window_tiles = 128,
    /* Two dropdowns on `settings_side`, read from varp clientcode 18/22. */
    .attack_option_model = TORIRS_ATTACK_OPTION_MODEL_SETTINGS,
    /* IF3 moved the held-item target flag one bit up. */
    .target_mask_held = TORIRS_TARGET_MASK_HELD_OSRS,
    /* Project default for OSRS; the official preference's valid range is
     * 25..90 and a manifest may select any value in it. */
    .painter_draw_distance = 32,
    /* Deob client.java:9616 `field983`: 15000 cycles, five minutes. */
    .idle_logout_cycles = TORIRS_IDLE_LOGOUT_CYCLES_OSRS,
    /* Only the terrain's flat floors build occluders (see features.h). */
    .loc_occluders_off = 1,
    /* Old School: interact type 1 alone blocks (deob class85.method6698). */
    .ground_decor_blocks_inactive = 1,
    /* Rev 239 lights an npc's model with its type's own values: class405
     * (NPCComposition) calls method4670(ambient + 64, contrast + 850, -30, -50,
     * -30), ambient being opcode 100's field5124 (read through -1976973599)
     * and contrast opcode 101's field5165 (x5 at decode). Off, the Scabaras
     * obelisk's lit type (ambient 100, contrast 250) drew exactly like the
     * unlit one, so a hit on it showed nothing. */
    .npc_light_uses_type_ambient_contrast = 1,
    .player_head_light_ambient = 0,
    /* The modern client mixes effects; only the 2004 one is monophonic. */
    .effects_monophonic = 0,
    /*
     * The 8 Jan 2025 rework, which post-dates rev 230 itself.
     *
     * Stated deliberately, and it is the one slot in this table that is a
     * statement about the *content* rather than the gamepack: every Agility
     * number this tree is built against comes from the current wiki (see
     * docs/archive/2026-08/AGILITY_COMPLETION_PLAN.md), and the graceful / stamina / ring of
     * endurance multipliers all modify this pair. A rev-230-exact boot that
     * wants the pre-rework arithmetic asks for it with
     * TORIRSSERVER_RUN_ENERGY=classic rather than by editing this line.
     */
    .run_energy_model = TORIRS_RUN_ENERGY_OSRS_2025,
};

/*
 * Named alias for manifests that already state server_routed. Same pathing
 * mode and approach model as osrs; keeps the xrsps lighting flags.
 *
 * The approach fields still matter: nothing routes on the client, but the
 * same predicates answer "is the player already adjacent?" for the UI.
 */
static struct ToriRS_FeatureTable const k_features_server_routed = {
    .era = TORIRS_FEATURE_ERA_SERVER_ROUTED,
    .name = "server_routed",
    .pathing_mode = TORIRS_PATHING_SERVER_AUTHORITATIVE,
    /* Any post-2004 client this tree speaks draws on the frame clock. */
    .mover_model = TORIRS_MOVER_FRAME_DELTA,
    .world_rebuild_model = TORIRS_WORLD_REBUILD_BACKGROUND,
    .projectile_model = TORIRS_PROJECTILE_MODEL_REV239,
    .approach_model = TORIRS_APPROACH_RECT,
    .npc_approach_uses_size = 1,
    /* Same router and same exclusive rectangle as osrs, so the same answer. */
    .under_target_routes_out = 1,
    .op_click_nearest_range = 0,
    .nearest_ranks_by_rect_distance = 1,
    /* xrsps runs the same 21x21 alternative-route search for every request. */
    .ground_click_nearest_model = TORIRS_NEAREST_BOX10_RECT,
    .ground_click_nearest_unbounded = 0,
    .ground_click_offmap_nearest = 0,
    /* Deliberately unset: the 70-tile ceiling is read out of the rev-239
     * gamepack, and xrsps is a different client — an unverified port of one
     * client's constant onto another is a guess, not parity. */
    .ground_click_clamp_tiles = 0,
    .los_symmetric_pvp = 1,
    .route_window_tiles = 128,
    /* Same modern client generation as osrs, so the same two dropdowns. */
    .attack_option_model = TORIRS_ATTACK_OPTION_MODEL_SETTINGS,
    .target_mask_held = TORIRS_TARGET_MASK_HELD_OSRS,
    .painter_draw_distance = 0,
    /* Same modern client generation as osrs. */
    .idle_logout_cycles = TORIRS_IDLE_LOGOUT_CYCLES_OSRS,
    /* xrsps is another client; what its occluder pass reads is unverified,
     * so it keeps the classic rule rather than inherit rev 242's. */
    .loc_occluders_off = 0,
    /* xrsps: unverified, so the classic rule, as with the occluders. */
    .ground_decor_blocks_inactive = 0,
    /* xrsps: NpcModelLoader applies type ambient/contrast; player chatheads
     * light with absolute ambient 128 + actor dir (PlayerChatheadFactory). */
    .npc_light_uses_type_ambient_contrast = 1,
    .player_head_light_ambient = 128,
    .effects_monophonic = 0,
    /* Same modern server generation as osrs. */
    .run_energy_model = TORIRS_RUN_ENERGY_OSRS_2025,
};

/*
 * OldSchool revision 1, the 16 February 2013 launch build -- a 2007-era engine
 * on the JS5 cache. Every slot below is read off that client (Lost City's
 * refactor of it, jagex3/client/Client.java and friends), not off the 239
 * deob the `osrs` table describes:
 *
 *   - pathing_mode CLIENT_BFS: Client.tryMove floods the 104x104 collision map
 *     and writes MOVE_GAMECLICK / MOVE_MINIMAPCLICK / MOVE_OPCLICK with up to
 *     25 waypoints. The server-owned route is the end-2013 change.
 *   - mover_model CYCLE_INTEGER: the per-cycle mover, with the 2004 snap test
 *     (`var4 - var2 > 256 || ...`, Client.java 3738).
 *   - projectile_model CLASSIC: addProjectiles re-aims only while the target
 *     is still there (Client.java 4295..4321); nothing sends it home.
 *   - approach_model LEGACY_SHAPE, npc_approach_uses_size 0: tryMove's
 *     testWall / testWDecor / testLoc, and an npc is approached as a 1x1 at
 *     its routeX[0]/routeZ[0] (`tryMove(..., npc.routeX[0], npc.routeZ[0],
 *     false, 0, 0, 1, 1, 0, 2)`).
 *   - ground_click_nearest_model BOX10_RECT, nearest_ranks_by_rect_distance 1:
 *     a ground or minimap click passes tryNearest=true, and the fallback is
 *     the 21x21 box ranked by squared distance to the target rectangle, ties
 *     on the shorter flood (Client.java 5662..5700) -- not the 2004 ring.
 *   - op_click_nearest_range 0: npc, player and obj ops pass tryNearest=false.
 *     A LOC op passes true (Client.java 5529/5531), which one field shared by
 *     every op cannot say; locs therefore lose the fallback here.
 *   - route_window_tiles 0: the flood is the resident scene.
 *   - attack_option_model CLASSIC: the launch build has no Attack dropdowns.
 *   - target_mask_held CLASSIC: an IF1 inventory slot tests
 *     `(targetMask & 0x10) == 16` (Client.java 9910); 0x20 there is the IF3
 *     component's own use-target bit.
 *   - painter_draw_distance 0: no draw-distance preference; the 25-tile scene.
 *   - idle_logout_cycles 15000: `mouseIdle > 15000 && keyIdle > 15000`, then
 *     back to 14500 (Client.java 2669).
 *   - loc_occluders_off 0: ClientBuild.addLoc ORs 0x249/0x492 into mapo for
 *     an occluding wall, and the occluder build reads mapo (ClientBuild 990).
 *   - npc_light_uses_type_ambient_contrast 1: NpcType lights its model with
 *     `ambient + 64, contrast + 850` (NpcType.java 317).
 *   - effects_monophonic 0: effects go through the PcmPlayer Mixer.
 *   - run_energy_model CLASSIC: server-only; the 2025 rework is long after.
 */
static struct ToriRS_FeatureTable const k_features_osrs1 = {
    .era = TORIRS_FEATURE_ERA_OSRS1,
    .name = "osrs1",
    .pathing_mode = TORIRS_PATHING_CLIENT_BFS,
    .mover_model = TORIRS_MOVER_CYCLE_INTEGER,
    .world_rebuild_model = TORIRS_WORLD_REBUILD_BACKGROUND,
    .projectile_model = TORIRS_PROJECTILE_MODEL_CLASSIC,
    .approach_model = TORIRS_APPROACH_LEGACY_SHAPE,
    .npc_approach_uses_size = 0,
    .under_target_routes_out = 0,
    .op_click_nearest_range = 0,
    .nearest_ranks_by_rect_distance = 1,
    .ground_click_nearest_model = TORIRS_NEAREST_BOX10_RECT,
    .ground_click_nearest_unbounded = 0,
    .ground_click_offmap_nearest = 0,
    .ground_click_clamp_tiles = 0,
    .los_symmetric_pvp = 0,
    .route_window_tiles = 0,
    .attack_option_model = TORIRS_ATTACK_OPTION_MODEL_CLASSIC,
    .target_mask_held = TORIRS_TARGET_MASK_HELD_CLASSIC,
    .painter_draw_distance = 0,
    .idle_logout_cycles = TORIRS_IDLE_LOGOUT_CYCLES_OSRS,
    .loc_occluders_off = 0,
    .ground_decor_blocks_inactive = 0,
    .npc_light_uses_type_ambient_contrast = 1,
    .player_head_light_ambient = 0,
    .effects_monophonic = 0,
    .run_energy_model = TORIRS_RUN_ENERGY_CLASSIC,
};

struct ToriRS_FeatureTable const*
ToriRS_Features_LostCity(void)
{
    return &k_features_lostcity;
}

struct ToriRS_FeatureTable const*
ToriRS_Features_OSRS(void)
{
    return &k_features_osrs;
}

struct ToriRS_FeatureTable const*
ToriRS_Features_ServerRouted(void)
{
    return &k_features_server_routed;
}

struct ToriRS_FeatureTable const*
ToriRS_Features_OSRS1(void)
{
    return &k_features_osrs1;
}

struct ToriRS_FeatureTable const*
ToriRS_Features_ByName(char const* name)
{
    assert(name);
    if( !name[0] )
        return NULL;
    if( strcmp(name, "lostcity") == 0 )
        return ToriRS_Features_LostCity();
    if( strcmp(name, "osrs") == 0 )
        return ToriRS_Features_OSRS();
    if( strcmp(name, "server_routed") == 0 )
        return ToriRS_Features_ServerRouted();
    if( strcmp(name, "osrs1") == 0 )
        return ToriRS_Features_OSRS1();
    return NULL;
}

/* Same rule as the nearest models below: a mover model cannot be added without
 * a name to state it by, because the manifest key and TORIRS_MOVER_MODEL are
 * how a lane with no era table of its own asks for one. */
static struct
{
    char const* name;
    int model;
} const k_mover_models[] = {
    { "cycle", TORIRS_MOVER_CYCLE_INTEGER },
    { "frame", TORIRS_MOVER_FRAME_DELTA },
};

int
ToriRS_Features_MoverModelByName(char const* name)
{
    assert(name);
    if( !name[0] )
        return -1;
    for( size_t i = 0; i < sizeof(k_mover_models) / sizeof(k_mover_models[0]); i++ )
        if( strcmp(name, k_mover_models[i].name) == 0 )
            return k_mover_models[i].model;
    return -1;
}

char const*
ToriRS_Features_MoverModelName(int model)
{
    for( size_t i = 0; i < sizeof(k_mover_models) / sizeof(k_mover_models[0]); i++ )
        if( k_mover_models[i].model == model )
            return k_mover_models[i].name;
    return "?";
}

static struct
{
    char const* name;
    int model;
} const k_world_rebuild_models[] = {
    { "blocking", TORIRS_WORLD_REBUILD_BLOCKING },
    { "background", TORIRS_WORLD_REBUILD_BACKGROUND },
};

int
ToriRS_Features_WorldRebuildModelByName(char const* name)
{
    assert(name);
    if( !name[0] )
        return -1;
    for( size_t i = 0; i < sizeof(k_world_rebuild_models) / sizeof(k_world_rebuild_models[0]); i++ )
        if( strcmp(name, k_world_rebuild_models[i].name) == 0 )
            return k_world_rebuild_models[i].model;
    return -1;
}

char const*
ToriRS_Features_WorldRebuildModelName(int model)
{
    for( size_t i = 0; i < sizeof(k_world_rebuild_models) / sizeof(k_world_rebuild_models[0]); i++ )
        if( k_world_rebuild_models[i].model == model )
            return k_world_rebuild_models[i].name;
    return "?";
}

/* Kept next to the enum's only other definition so a new model cannot be added
 * without a name to state it by. */
static struct
{
    char const* name;
    int model;
} const k_nearest_models[] = {
    { "ring3", TORIRS_NEAREST_RING3_STEPS },
    { "box10_rect", TORIRS_NEAREST_BOX10_RECT },
    { "none", TORIRS_NEAREST_NONE },
};

int
ToriRS_Features_NearestModelByName(char const* name)
{
    assert(name);
    if( !name[0] )
        return -1;
    for( size_t i = 0; i < sizeof(k_nearest_models) / sizeof(k_nearest_models[0]); i++ )
    {
        if( strcmp(name, k_nearest_models[i].name) == 0 )
            return k_nearest_models[i].model;
    }
    return -1;
}

/* Same rule as the nearest models: the enum's names live beside it, so a new
 * model cannot be added without a way to state it. */
static struct
{
    char const* name;
    int model;
} const k_run_energy_models[] = {
    { "classic", TORIRS_RUN_ENERGY_CLASSIC },
    { "osrs2025", TORIRS_RUN_ENERGY_OSRS_2025 },
};

int
ToriRS_Features_RunEnergyModelByName(char const* name)
{
    assert(name);
    if( !name[0] )
        return -1;
    for( size_t i = 0; i < sizeof(k_run_energy_models) / sizeof(k_run_energy_models[0]); i++ )
    {
        if( strcmp(name, k_run_energy_models[i].name) == 0 )
            return k_run_energy_models[i].model;
    }
    return -1;
}

char const*
ToriRS_Features_RunEnergyModelName(int model)
{
    for( size_t i = 0; i < sizeof(k_run_energy_models) / sizeof(k_run_energy_models[0]); i++ )
    {
        if( k_run_energy_models[i].model == model )
            return k_run_energy_models[i].name;
    }
    return "?";
}

int
ToriRS_Features_PainterDrawDistanceOf(int stored)
{
    if( stored == 0 )
        return TORIRS_PAINTER_DRAW_DISTANCE_MIN;
    if( stored < TORIRS_PAINTER_DRAW_DISTANCE_MIN )
        return TORIRS_PAINTER_DRAW_DISTANCE_MIN;
    if( stored > TORIRS_PAINTER_DRAW_DISTANCE_MAX )
        return TORIRS_PAINTER_DRAW_DISTANCE_MAX;
    return stored;
}

int
ToriRS_Features_PainterDrawDistance(struct ToriRS_FeatureTable const* features)
{
    assert(features);
    return ToriRS_Features_PainterDrawDistanceOf(features->painter_draw_distance);
}

int
ToriRS_Features_IdleLogoutCycles(struct ToriRS_FeatureTable const* features)
{
    assert(features);
    if( features->idle_logout_cycles <= 0 )
        return TORIRS_IDLE_LOGOUT_CYCLES_CLASSIC;
    return features->idle_logout_cycles;
}

int
ToriRS_Features_Resolved(struct ToriRS_FeatureTable const* features)
{
    assert(features);
    return features->name != NULL;
}

char const*
ToriRS_Features_NearestModelName(int model)
{
    for( size_t i = 0; i < sizeof(k_nearest_models) / sizeof(k_nearest_models[0]); i++ )
    {
        if( k_nearest_models[i].model == model )
            return k_nearest_models[i].name;
    }
    return "?";
}

struct ToriRS_FeatureTable const*
ToriRS_Features_ForCache(int cache_game, int cache_epoch, int cache_revision)
{
    /* Lineage decides, except for the launch build; see the header. */
    if( cache_epoch == RSCACHE_EPOCH_DAT2 && cache_game == RSCACHE_GAME_OLDSCHOOL )
        return cache_revision == 1 ? ToriRS_Features_OSRS1() : ToriRS_Features_OSRS();
    return ToriRS_Features_LostCity();
}
