#include "entity_pathing.h"
#include "entity_registry.h"
#include "test_harness.h"
#include "world/world_set.h"
#include "world_pickset.h"

#include "entity_objstack.h"
#include "entity_scenery.h"
#include "world/map/minimap.h"
#include "engine/world_builder/scenery_element.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void
test_lifecycle_coords(void)
{
    printf("TEST: lifecycle / coords\n");

    struct World* world = World_New();
    TEST_ASSERT(world != NULL, "World_New");
    TEST_ASSERT(!world->load_complete, "load_complete false");

    World_ResetScene(world, 40, 50, 104);
    TEST_ASSERT(world->_scene_size == 104, "scene_size");
    TEST_ASSERT(!world->load_complete, "load_complete after reset");
    TEST_ASSERT(world->_base_tile_x == (40 - 104 / 16) * 8, "base_tile_x");

    int idx = World_TerrainTileIdx(world, 1, 2, 3);
    TEST_ASSERT(idx == 1 + 2 * 104 + 3 * 104 * 104, "TerrainTileIdx");

    TEST_ASSERT(World_MapTileCoord(1, 2, 0) == 1 + 2 * WORLD_MAP_TERRAIN_X, "MapTileCoord");

    World_SetLoadComplete(world, false);
    int pi = World_PlayerSpawn(world, 1, 0, 10, 10, World_TestDefaultIdle());
    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 1);
    struct WorldEntity_Player* p = World_EntityPoolGet(&world->entities.player, pi);
    uint32_t x0 = p->draw_position.x;
    World_TestCycle(world, 10);
    TEST_ASSERT(p->draw_position.x == x0, "cycle no-op without load_complete");

    World_Free(world);
    World_Free(NULL);

    int chunks[] = { 10, 20, 12, 22, 11, 21 };
    world = World_New();
    World_ResetSceneChunkList(world, chunks, 3);
    TEST_ASSERT(world->_chunk_sw_x == 10 && world->_chunk_sw_z == 20, "chunklist sw");
    TEST_ASSERT(world->_chunk_ne_x == 12 && world->_chunk_ne_z == 22, "chunklist ne");
    TEST_ASSERT(world->_scene_size == 3 * WORLD_MAP_TERRAIN_X, "chunklist scene_size");
    int sx = World_ToSceneX(world, 10, 0);
    int sz = World_ToSceneZ(world, 20, 0);
    TEST_ASSERT(sx == 0 && sz == 0, "ToScene at sw origin");
    World_Free(world);
}

void
test_entity_pool(void)
{
    printf("TEST: entity pool\n");

    struct World_EntityPool pool;
    World_EntityPoolInit(&pool, (int)sizeof(int));
    TEST_ASSERT(World_EntityPoolHead(&pool) == WORLD_ENTITY_NIL, "empty head");
    TEST_ASSERT(World_EntityPoolGet(&pool, 0) == NULL, "get oob");

    int a = World_EntityPoolAlloc(&pool);
    int b = World_EntityPoolAlloc(&pool);
    TEST_ASSERT(a >= 0 && b >= 0 && a != b, "alloc distinct");
    TEST_ASSERT(pool.active_count == 2, "active_count 2");
    TEST_ASSERT(World_TestPoolIterateCount(&pool) == 2, "iterate 2");

    int* pa = World_EntityPoolGet(&pool, a);
    *pa = 42;
    World_EntityPoolRelease(&pool, a);
    TEST_ASSERT(pool.active_count == 1, "active after release");
    TEST_ASSERT(!World_EntityPoolIsActive(&pool, a), "a inactive");

    int c = World_EntityPoolAlloc(&pool);
    TEST_ASSERT(c == a, "freelist reuse");
    TEST_ASSERT(*(int*)World_EntityPoolGet(&pool, c) == 0, "memset on alloc");

    TEST_ASSERT(World_EntityPoolEnsureSlot(&pool, 50), "ensure slot 50");
    TEST_ASSERT(World_EntityPoolIsActive(&pool, 50), "slot 50 active");
    TEST_ASSERT(World_EntityPoolReserve(&pool, 100), "reserve 100");
    TEST_ASSERT(pool.count >= 100, "count after reserve");

    World_EntityPoolReset(&pool);
    TEST_ASSERT(pool.active_count == 0 && pool.count == 0, "reset");
    TEST_ASSERT(World_EntityPoolHead(&pool) == WORLD_ENTITY_NIL, "reset head");

    World_EntityPoolFree(&pool);
    World_EntityPoolFree(&pool);
}

void
test_pathing_helpers(void)
{
    printf("TEST: pathing helpers\n");

    struct WorldEntityFacet_Pathing pathing;
    memset(&pathing, 0, sizeof(pathing));
    pathing.route_x[0] = 50;
    pathing.route_z[0] = 50;

    World_EntityPathingPushXZ(&pathing, 51, 50, WORLD_PATHSTEP_WALK);
    TEST_ASSERT(pathing.route_length == 1, "push xz length");
    TEST_ASSERT(pathing.route_x[0] == 51 && pathing.route_x[1] == 50, "push xz shift");

    World_EntityPathingPushStep(&pathing, WORLD_PATHSTEP_RUN, 1); /* north */
    TEST_ASSERT(pathing.route_z[0] == 51, "push step north");
    TEST_ASSERT(pathing.route_step[0] == 1, "run flag");

    /* All 8 directions from a fixed base */
    for( int dir = 0; dir < 8; dir++ )
    {
        memset(&pathing, 0, sizeof(pathing));
        pathing.route_x[0] = 40;
        pathing.route_z[0] = 40;
        World_EntityPathingPushStep(&pathing, WORLD_PATHSTEP_WALK, dir);
        TEST_ASSERT(pathing.route_length == 1, "dir step length");
    }

    memset(&pathing, 0, sizeof(pathing));
    pathing.route_x[0] = 10;
    pathing.route_z[0] = 10;
    enum World_PathingJump j = World_EntityPathingJump(&pathing, false, 12, 12);
    TEST_ASSERT(j == WORLD_PATHING_JUMP_WALK, "jump walk near");
    j = World_EntityPathingJump(&pathing, false, 100, 100);
    TEST_ASSERT(j == WORLD_PATHING_JUMP_TELEPORT, "jump teleport far");
    TEST_ASSERT(pathing.route_length == 0 && pathing.route_x[0] == 100, "teleport pos");

    j = World_EntityPathingJump(&pathing, true, 5, 5);
    TEST_ASSERT(j == WORLD_PATHING_JUMP_TELEPORT && pathing.route_x[0] == 5, "force teleport");

    struct WorldEntityFacet_DrawPosition draw = { 0 };
    World_EntityDrawPositionSetToTile(&draw, 3, 4, 1, 1);
    TEST_ASSERT(draw.x == 3 * 128 + 64 && draw.z == 4 * 128 + 64, "draw to tile");

    int dvals[WORLD_ENTITY_DAMAGE_SLOTS] = { 0 };
    int16_t dtypes[WORLD_ENTITY_DAMAGE_SLOTS] = { 0 };
    int dstarts[WORLD_ENTITY_DAMAGE_SLOTS] = { 0 };
    int dcycles[WORLD_ENTITY_DAMAGE_SLOTS] = { 0 };
#define ADD_HITMARK(cyc, type, val, delay, lim)                                                    \
    World_EntityAddHitmark(dvals, dtypes, dstarts, dcycles, (cyc), (type), (val), (delay), (lim),  \
                           WORLD_HITMARK_DEFAULT_DURATION, WORLD_HITMARK_POLICY_DISCARD)

    ADD_HITMARK(10, 2, 15, 0, 4);
    TEST_ASSERT(dvals[0] == 15 && dtypes[0] == 2 && dcycles[0] == 80, "hitmark slot0");
    ADD_HITMARK(20, 1, 7, 0, 4);
    TEST_ASSERT(dvals[1] == 7 && dcycles[1] == 90, "hitmark slot1");
    /* Slot0 has expired by cycle 80, but slot1 is still live (cycle 90), so the
     * reference does NOT reuse slot0: its cursor sits one past the last live
     * splat, which is slot2 (a lowest-free-index rule would pick slot0). */
    ADD_HITMARK(80, 3, 99, 0, 4);
    TEST_ASSERT(dvals[2] == 99 && dtypes[2] == 3, "hitmark reuse follows the cursor, not index 0");
    ADD_HITMARK(85, 6, 300, 0, 4);
    TEST_ASSERT(dvals[3] == 300, "a splat past 255 keeps its number (Ezekiel's heal of 300 drew 44)");
    memset(dcycles, 0, sizeof(dcycles));
    ADD_HITMARK(100, 4, 21, 6, 3);
    TEST_ASSERT(dstarts[0] == 106 && dcycles[0] == 176,
                "hitmark preserves delayed start and lifetime");

    /* --- the reference's slot rules (deob class105.method3560) -------------- */

    /* Duration comes from the hitsplat type (opcode 9), not a fixed 70. */
    memset(dcycles, 0, sizeof(dcycles));
    World_EntityAddHitmark(dvals, dtypes, dstarts, dcycles, 100, 4, 21, 0, 4, 30,
                           WORLD_HITMARK_POLICY_DISCARD);
    TEST_ASSERT(dcycles[0] == 130, "hitmark honours the type's duration");

    /* The insert cursor starts one past the LAST live splat and wraps, rather
     * than taking the lowest free index: with 0 and 2 live and 1 expired, the
     * reference picks 3. Taking the lowest would answer 1. */
    memset(dcycles, 0, sizeof(dcycles));
    memset(dvals, 0, sizeof(dvals));
    dcycles[0] = 200;
    dcycles[2] = 200;
    ADD_HITMARK(100, 7, 55, 0, 4);
    TEST_ASSERT(dvals[3] == 55 && dvals[1] == 0, "hitmark cursor starts past the last live splat");

    /* Full + policy -1: the incoming splat is dropped and nothing is disturbed. */
    for( int i = 0; i < 4; i++ )
    {
        dcycles[i] = 200;
        dvals[i] = (uint8_t)(10 + i);
    }
    ADD_HITMARK(100, 7, 99, 0, 4);
    TEST_ASSERT(dvals[0] == 10 && dvals[1] == 11 && dvals[2] == 12 && dvals[3] == 13,
                "hitmark policy -1 discards when full");

    /* Full + policy 0: overwrite whichever splat expires soonest (slot 2 here). */
    for( int i = 0; i < 4; i++ )
    {
        dcycles[i] = 200 + i;
        dvals[i] = (uint8_t)(10 + i);
    }
    dcycles[2] = 150;
    World_EntityAddHitmark(dvals, dtypes, dstarts, dcycles, 100, 7, 99, 0, 4,
                           WORLD_HITMARK_DEFAULT_DURATION, WORLD_HITMARK_POLICY_EVICT_OLDEST);
    TEST_ASSERT(dvals[2] == 99 && dvals[0] == 10, "hitmark policy 0 evicts the soonest to expire");

    /* Full + policy 1: overwrite the smallest, but only if the new hit is bigger. */
    for( int i = 0; i < 4; i++ )
    {
        dcycles[i] = 200;
        dvals[i] = (uint8_t)(20 + i);
    }
    dvals[1] = 3;
    World_EntityAddHitmark(dvals, dtypes, dstarts, dcycles, 100, 7, 99, 0, 4,
                           WORLD_HITMARK_DEFAULT_DURATION, WORLD_HITMARK_POLICY_EVICT_SMALLEST);
    TEST_ASSERT(dvals[1] == 99, "hitmark policy 1 evicts the smallest");
    World_EntityAddHitmark(dvals, dtypes, dstarts, dcycles, 100, 7, 1, 0, 4,
                           WORLD_HITMARK_DEFAULT_DURATION, WORLD_HITMARK_POLICY_EVICT_SMALLEST);
    TEST_ASSERT(dvals[0] == 20 && dvals[1] == 99 && dvals[2] == 22 && dvals[3] == 23,
                "hitmark policy 1 refuses a hit that would not improve");

#undef ADD_HITMARK
}

void
test_registry(void)
{
    printf("TEST: entity registry\n");

    int id = WORLD_ENTITY_ID(WORLD_ENTITY_KIND_PLAYER, 42);
    TEST_ASSERT(WORLD_ENTITY_KIND_OF(id) == WORLD_ENTITY_KIND_PLAYER, "kind of");
    TEST_ASSERT(WORLD_ENTITY_INDEX_OF(id) == 42, "index of");

    struct World_EntityRegistry reg;
    World_EntityRegistryInit(&reg, 4);
    TEST_ASSERT(World_EntityRegistryFind(&reg, 1) == NULL, "find miss");

    TEST_ASSERT(World_EntityRegistryRegister(&reg, id, 100, 7), "register");
    struct World_EntityRecord* rec = World_EntityRegistryFind(&reg, id);
    TEST_ASSERT(rec && rec->element_id == 100 && rec->world_index == 7, "find hit");

    TEST_ASSERT(World_EntityRegistryRegister(&reg, id, 200, 8), "update");
    TEST_ASSERT(rec->element_id == 200 && rec->world_index == 8, "updated");

    /* Grow past initial cap */
    for( int i = 0; i < 40; i++ )
    {
        int eid = WORLD_ENTITY_ID(WORLD_ENTITY_KIND_NPC, i);
        TEST_ASSERT(World_EntityRegistryRegister(&reg, eid, i, i), "grow register");
    }
    TEST_ASSERT(reg.count >= 41, "grown count");
    TEST_ASSERT(
        World_EntityRegistryFindConst(&reg, WORLD_ENTITY_ID(WORLD_ENTITY_KIND_NPC, 39)) != NULL,
        "find const");

    /* A removal moves the last record into its hole: both still found, the
     * removed one not. */
    {
        int const first = WORLD_ENTITY_ID(WORLD_ENTITY_KIND_NPC, 0);
        int const last = WORLD_ENTITY_ID(WORLD_ENTITY_KIND_NPC, 39);
        int const count = reg.count;

        World_EntityRegistryRemove(&reg, first);
        TEST_ASSERT(reg.count == count - 1, "a removal drops one record");
        TEST_ASSERT(World_EntityRegistryFind(&reg, first) == NULL, "the removed id is gone");
        rec = World_EntityRegistryFind(&reg, last);
        TEST_ASSERT(rec && rec->element_id == 39 && rec->world_index == 39, "the moved record is found");
        World_EntityRegistryRemove(&reg, first);
        TEST_ASSERT(reg.count == count - 1, "removing a missing id is nothing");
        TEST_ASSERT(World_EntityRegistryFind(&reg, WORLD_ENTITY_ID(WORLD_ENTITY_KIND_NPC, 5000)) == NULL,
            "a slot past the table is a miss");
    }

    World_EntityRegistryFree(&reg);
    World_EntityRegistryFree(&reg);
}

void
test_mover_text(void)
{
    struct MoverText text = { 0 };
    uint16_t a;
    uint16_t b;
    uint16_t c;
    char long_text[200];

    printf("TEST: mover text\n");

    TEST_ASSERT(MoverText_Get(&text, MOVER_TEXT_NONE)[0] == '\0', "none reads as empty");
    TEST_ASSERT(MoverText_Put(&text, MOVER_TEXT_NONE, "", 31) == MOVER_TEXT_NONE, "empty is none");
    a = MoverText_Put(&text, MOVER_TEXT_NONE, "Zezima", 31);
    b = MoverText_Put(&text, MOVER_TEXT_NONE, "a line of chat that is longer than thirty-one bytes", 99);
    TEST_ASSERT(strcmp(MoverText_Get(&text, a), "Zezima") == 0, "a short string reads back");
    TEST_ASSERT(strcmp(MoverText_Get(&text, b), "a line of chat that is longer than thirty-one bytes") == 0,
        "a longer one in a bigger slot");
    TEST_ASSERT(MoverText_LiveCount(&text) == 2, "two live");
    memset(long_text, 'x', sizeof(long_text) - 1);
    long_text[sizeof(long_text) - 1] = '\0';
    c = MoverText_Put(&text, MOVER_TEXT_NONE, long_text, 31);
    TEST_ASSERT(strlen(MoverText_Get(&text, c)) == 31, "kept to its field's length");
    MoverText_Drop(&text, a);
    TEST_ASSERT(MoverText_LiveCount(&text) == 2, "a drop gives one back");
    a = MoverText_Put(&text, c, "Bob", 31);
    TEST_ASSERT(strcmp(MoverText_Get(&text, a), "Bob") == 0, "a replace reads the new string");
    TEST_ASSERT(MoverText_LiveCount(&text) == 2, "and gave the old one back");

    {
        struct WorldMoverLabels goblin = { .name = "Goblin" };
        struct WorldMoverLabels guard = { .name = "Guard" };
        uint16_t g1;
        uint16_t g2;
        uint16_t g3;

        snprintf(goblin.actions[1].name, sizeof(goblin.actions[1].name), "Attack");
        g1 = MoverText_InternLabels(&text, &goblin);
        g2 = MoverText_InternLabels(&text, &guard);
        g3 = MoverText_InternLabels(&text, &goblin);
        TEST_ASSERT(g1 != MOVER_TEXT_NONE && g1 == g3, "equal label sets share one entry");
        TEST_ASSERT(g1 != g2, "different ones do not");
        TEST_ASSERT(strcmp(MoverText_Labels(&text, g1)->actions[1].name, "Attack") == 0, "the options read back");
        TEST_ASSERT(MoverText_Labels(&text, MOVER_TEXT_NONE)->name[0] == '\0', "none is an empty set");
    }
    MoverText_Free(&text);
    TEST_ASSERT(MoverText_LiveCount(&text) == 0, "free empties it");
}

/*
 * A long session through the movers' stores: thousands of spawns, renames,
 * lines and despawns. What the store holds afterwards is what is live, and
 * its capacity is the live high-water, not the session's history:
 *
 *  - an npc the server renames every tick (a countdown in its name) holds
 *    one label set, and the store reuses the entry each rename gives back --
 *    it did not: every distinct name stayed for the World's life, and the
 *    65,535th aborted the client on the uint16 handle assert;
 *  - npcs met and gone hold no label set once their removals are drained;
 *  - player names, decorations and overhead lines go with their rows;
 *  - the override table and the pools stay at the live high-water.
 */
void
test_mover_text_churn(void)
{
    struct World* world = World_New();
    struct WorldEntityFacet_IdleAnimations idle;
    char const* const actions[5] = { "Talk-to", "", "Attack", "", "" };
    char const* const none[5] = { "", "", "", "", "" };
    int const models[3] = { 100, 101, 102 };
    struct WorldNpcOverrideIn custom = { .models_sent = true, .model_count = 3, .models = models };
    int ni;

    printf("TEST: mover text churn\n");
    memset(&idle, 0xff, sizeof(idle));

    ni = World_NpcSpawn(world, 1, 10, 0, 5, 5, 1, idle);
    World_NpcSetTypeLabels(world, World_EntityPoolAt(&world->entities.npc, ni), "Guide", actions);
    for( int i = 0; i < 5000; i++ )
    {
        char name[32];

        snprintf(name, sizeof(name), "Countdown %d", i);
        World_NpcSetName(world, World_EntityPoolAt(&world->entities.npc, ni), name);
    }
    TEST_ASSERT(strcmp(((struct WorldEntity_NPC*)World_EntityPoolAt(&world->entities.npc, ni))->labels->name,
                    "Countdown 4999") == 0,
        "the last rename is the name shown");
    TEST_ASSERT(MoverText_LabelsHeld(&world->mover_text) == 1,
        "an npc renamed 5,000 times holds one label set, not one per name it had");
    TEST_ASSERT(world->mover_text.labels.count <= 2, "and each rename reused the record the last gave back");
    World_NpcDespawn(world, ni);
    World_EventsClear(world);
    TEST_ASSERT(MoverText_LabelsHeld(&world->mover_text) == 0, "its removal drained, it holds none");

    for( int i = 0; i < 3000; i++ )
    {
        char type_name[32];
        int a;
        int b;
        int p;
        struct WorldEntity_Player* player;

        /* Two npcs of one of fifty types, one with a body override and a
         * line; a player with a name, a decoration and a line. */
        snprintf(type_name, sizeof(type_name), "Type %d", i % 50);
        a = World_NpcSpawn(world, 10, 20 + i % 50, 0, 5, 5, 1, idle);
        b = World_NpcSpawn(world, 12, 20 + i % 50, 0, 6, 6, 1, idle);
        /* An npc whose element went (a view that dropped it): no snapshot. */
        ((struct WorldEntity_NPC*)World_EntityPoolAt(&world->entities.npc, b))->element_id = -1;
        World_NpcSetServerSlot(world, a, i % 300);
        World_NpcSetTypeLabels(world, World_EntityPoolAt(&world->entities.npc, a), type_name, actions);
        World_NpcSetTypeLabels(world, World_EntityPoolAt(&world->entities.npc, b), type_name, none);
        World_NpcSetBodyCustom(world, a, &custom);
        World_NpcSetChat(world, a, "Get out of my way!", 0, 0);
        p = World_PlayerSpawn(world, 11, 0, 7, 7, idle);
        player = World_EntityPoolAt(&world->entities.player, p);
        World_PlayerSetServerPid(world, p, i % 2000);
        World_PlayerSetName(world, player, i & 1 ? "Zezima" : "Bob");
        World_PlayerSetNameExtra(world, player, 0, "a decoration of the name");
        World_PlayerSetChat(world, p, "a line of chat long enough for the 64-byte slot class", 0, 0);

        /* `a` leaves a removal snapshot (it has an element); `b` does not. */
        World_NpcDespawn(world, b);
        World_NpcDespawn(world, a);
        World_PlayerDespawn(world, p);
        World_EventsClear(world);
    }
    TEST_ASSERT(MoverText_LiveCount(&world->mover_text) == 0, "every name, decoration and line went with its row");
    TEST_ASSERT(MoverText_LabelsHeld(&world->mover_text) == 0, "and every label set with its last npc");
    TEST_ASSERT(world->mover_text.labels.count <= 4, "the label records stayed at the live high-water");
    for( int c = 0; c < MOVER_TEXT_CLASSES; c++ )
        TEST_ASSERT(world->mover_text.classes[c].page_count <= 1, "each string class kept one page");
    TEST_ASSERT(world->npc_override_cap <= 8, "the override table stayed at its first block");
    TEST_ASSERT(world->entities.npc.capacity <= 16 && world->entities.player.capacity <= 8,
        "the npc and player pools stayed at their first pages");
    TEST_ASSERT(world->npc_by_slot_cap <= 512 && world->player_by_pid_cap <= 2048,
        "the slot tables are sized by the slots named, not by the spawns");
    World_Free(world);
}

/* World_NpcGetByServerSlot is a table: a renamed or removed npc stops
 * answering for its slot, and another live npc on the same slot takes it. */
void
test_world_slot_tables(void)
{
    struct World* world = World_New();
    struct WorldEntityFacet_IdleAnimations idle;
    int n0;
    int n1;
    int p0;

    printf("TEST: world slot tables\n");
    memset(&idle, 0xff, sizeof(idle));
    n0 = World_NpcSpawn(world, 1, 10, 0, 5, 5, 1, idle);
    n1 = World_NpcSpawn(world, 2, 11, 0, 6, 6, 1, idle);
    p0 = World_PlayerSpawn(world, 3, 0, 7, 7, idle);
    TEST_ASSERT(World_NpcGetByServerSlot(world, 40) == NULL, "nothing named yet");
    World_NpcSetServerSlot(world, n0, 40);
    World_PlayerSetServerPid(world, p0, 9);
    TEST_ASSERT(World_NpcGetByServerSlot(world, 40) == World_EntityPoolAt(&world->entities.npc, n0), "found");
    TEST_ASSERT(World_PlayerGetByServerPid(world, 9) == World_EntityPoolAt(&world->entities.player, p0),
        "a player by pid");
    World_NpcSetServerSlot(world, n1, 40);
    TEST_ASSERT(World_NpcGetByServerSlot(world, 40) == World_EntityPoolAt(&world->entities.npc, n1),
        "the newest holder answers");
    World_NpcDespawn(world, n1);
    TEST_ASSERT(World_NpcGetByServerSlot(world, 40) == World_EntityPoolAt(&world->entities.npc, n0),
        "a despawn hands the slot to the other holder");
    World_NpcSetServerSlot(world, n0, 41);
    TEST_ASSERT(World_NpcGetByServerSlot(world, 40) == NULL, "a renamed npc leaves its old slot");
    TEST_ASSERT(World_NpcGetByServerSlot(world, 41) != NULL, "and answers for its new one");
    World_PlayerDespawn(world, p0);
    TEST_ASSERT(World_PlayerGetByServerPid(world, 9) == NULL, "a despawned player is gone");
    World_Free(world);
}

void
test_pickset(void)
{
    printf("TEST: pickset\n");

    struct World_PickSet set;
    memset(&set, 0, sizeof(set));
    World_PickSetReset(&set);
    TEST_ASSERT(set.count == 0, "reset");

    World_PickSetAdd(&set, 1, WORLD_PICK_TERRAIN, 0, 0, 0, 0);
    World_PickSetAdd(&set, 2, WORLD_PICK_SCENERY, 1, 2, 1, 0);
    World_PickSetAdd(&set, 3, WORLD_PICK_PROJECTILE, 3, 4, 2, 0);
    World_PickSetAdd(&set, 4, WORLD_PICK_NPC, 5, 6, 3, 0);
    TEST_ASSERT(set.count == 4, "pick count");
    TEST_ASSERT(set.items[1].type == WORLD_PICK_SCENERY && set.items[1].tile_x == 1, "scenery pick");

    World_PickSetReset(&set);
    TEST_ASSERT(set.count == 0, "reset again");
}

/*
 * The minimap is rebuilt with its scene (a bulk lifetime: freed whole by
 * World_ResetSceneAlloc), so its palette needs no free list -- only that
 * nothing between two rebuilds grows it. A long session of doors (a wall
 * line added and removed, the tile's colours restated) keeps the palette at
 * the scene's colours and the dirty list at its fixed size.
 */
void
test_minimap_door_churn(void)
{
    struct Minimap* mm = minimap_new(64, 64);
    int colours;

    printf("TEST: minimap door churn\n");
    for( int x = 0; x < 64; x++ )
        for( int z = 0; z < 64; z++ )
            minimap_set_tile_color(mm, x, z, 0, 0x102030u + (uint32_t)((x * 64 + z) % 40), MINIMAP_BACKGROUND);
    minimap_dirty_clear(mm);
    colours = mm->colour_count;
    TEST_ASSERT(colours == 41, "the scene's forty colours and none");
    for( int n = 0; n < 20000; n++ )
    {
        int const x = n % 50;
        int const z = (n / 50) % 50;

        if( n & 1 )
            minimap_del_tile_wall(mm, x, z, 0, MINIMAP_WALL_NORTH);
        else
            minimap_add_tile_wall(mm, x, z, 0, MINIMAP_WALL_NORTH);
        minimap_set_tile_color(mm, x, z, 0, 0x102030u + (uint32_t)((x * 64 + z) % 40), MINIMAP_BACKGROUND);
        if( n % 16 == 15 )
            minimap_dirty_clear(mm);
    }
    TEST_ASSERT(mm->colour_count == colours, "20,000 door changes added no colour");
    TEST_ASSERT(minimap_dirty_count(mm) >= 0 && minimap_dirty_count(mm) <= MINIMAP_DIRTY_MAX,
        "and the dirty list stayed within its fixed size");
    minimap_free(mm);
}

void
test_terrain(void)
{
    printf("TEST: terrain\n");

    struct World* world = World_TestMakeReady(64);
    World_TerrainSet(world, 500, 3, 4, 1);
    TEST_ASSERT(World_TerrainElementAt(world, 3, 4, 1) == 500, "element at");
    TEST_ASSERT(World_TerrainElementAt(world, -1, 0, 0) == -1, "oob neg");
    TEST_ASSERT(World_TerrainElementAt(world, 100, 0, 0) == -1, "oob large");
    TEST_ASSERT(World_TerrainElementAt(world, 0, 0, 0) == -1, "unset");

    World_TerrainReset(world);
    TEST_ASSERT(World_TerrainElementAt(world, 3, 4, 1) == -1, "after reset");
    World_Free(world);
}

void
test_player_npc(void)
{
    printf("TEST: player / npc\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    int pi = World_PlayerSpawn(world, 10, 0, 20, 30, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    TEST_ASSERT(player->element_id == 10, "player element");
    TEST_ASSERT(player->grid_position.x == 20 && player->grid_position.z == 30, "player grid");
    TEST_ASSERT(player->draw_position.x == 20 * 128 + 64, "player draw");
    TEST_ASSERT(player->pathing.route_x[0] == 20 && player->pathing.route_z[0] == 30, "player route0");

    TEST_ASSERT(player->facing.entity_id == WORLD_FACING_ENTITY_NONE &&
                    player->facing.turn_speed == 32,
                "facing defaults");
    World_PlayerFaceEntity(world, pi, 99);
    TEST_ASSERT(player->facing.entity_id == 99, "face entity");
    /* Face coords stay in raw wire half-tiles; 0,0 is the "none" sentinel. */
    World_PlayerFaceCoord(world, pi, 7, 8);
    TEST_ASSERT(player->facing.square_x == 7 && player->facing.square_z == 8, "face coord");

    World_PlayerSetAnimation(world, pi, 55, WORLD_ANIMATION_TYPE_PRIMARY);
    TEST_ASSERT(player->animation.primary.anim_id == 55, "primary anim");
    World_PlayerSetAnimation(world, pi, 66, WORLD_ANIMATION_TYPE_SECONDARY);
    TEST_ASSERT(player->animation.secondary.anim_id == 66, "secondary anim");
    World_PlayerSetAnimation(world, pi, -1, WORLD_ANIMATION_TYPE_SECONDARY);
    TEST_ASSERT(player->animation.secondary.anim_id == (int32_t)-1, "clear secondary");

    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4); /* east */
    TEST_ASSERT(player->pathing.route_length == 1 && player->pathing.route_x[0] == 21, "path step");

    World_PlayerPathJump(world, pi, true, 40, 41);
    TEST_ASSERT(player->pathing.route_x[0] == 40 && player->draw_position.x == 40 * 128 + 64,
                "path jump teleport");

    World_PlayerDespawn(world, pi);
    TEST_ASSERT(World_EventsCount(world) == 1, "despawn event");
    const struct World_Event* ev = World_EventsPeek(world, 0);
    TEST_ASSERT(ev && ev->kind == WorldEventKind_EntityRemoved && ev->element_id == 10, "event fields");
    World_EventsClear(world);
    TEST_ASSERT(World_EventsCount(world) == 0, "events clear");

    int ni = World_NpcSpawn(world, 20, 1234, 1, 5, 6, 2, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    TEST_ASSERT(npc->npc_id == 1234 && npc->size == 2, "npc fields");
    TEST_ASSERT(npc->draw_position.x == 5 * 128 + 2 * 64, "npc draw size");

    World_NpcFaceEntity(world, ni, 1);
    World_NpcFaceCoord(world, ni, 2, 3);
    World_NpcSetAnimation(world, ni, 9, WORLD_ANIMATION_TYPE_PRIMARY);
    World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_RUN, 6);
    World_NpcPathJump(world, ni, false, 8, 8);
    World_NpcSetServerSlot(world, ni, 77);
    npc->combat_level = 42;
    npc->combat.healthbar_type = 3;
    npc->combat.healthbar_end_fill = 0;
    World_NpcSetName(world, npc, "Goblin");
    World_NpcDespawn(world, ni);
    TEST_ASSERT(World_EventsCount(world) == 1, "npc despawn event");
    ev = World_EventsPeek(world, 0);
    TEST_ASSERT(!World_EntityPoolIsActive(&world->entities.npc, ni),
                "npc pool slot is released before the event drain");
    TEST_ASSERT(ev && ev->removed_npc,
                "npc despawn event retains a pre-release snapshot");
    {
        int const replacement = World_NpcSpawn(world, 21, 999, 1, 9, 10, 1, idle);
        struct WorldEntity_NPC* live =
            World_EntityPoolGet(&world->entities.npc, replacement);

        TEST_ASSERT(replacement == ni,
                    "the released npc slot can be reused before the event drain");
        TEST_ASSERT(live && live->npc_id == 999,
                    "the reused pool slot now belongs to the replacement npc");
    }
    TEST_ASSERT(ev && ev->removed_npc && ev->removed_npc->npc_id == 1234 &&
                    ev->removed_npc->server_slot == 77 &&
                    ev->removed_npc->combat_level == 42 &&
                    ev->removed_npc->combat.healthbar_type == 3 &&
                    ev->removed_npc->combat.healthbar_end_fill == 0 &&
                    strcmp(ev->removed_npc->labels->name, "Goblin") == 0,
                "the queued snapshot carries the plugin-visible death facts");
    World_EventsClear(world);

    World_Free(world);
}


/* A ground stack added before its model is resident (its model is a task of
 * app/app_tasks_ground.c): it exists with no scene element, is found by tile,
 * is never handed back for a picked element, takes its element and menu once
 * when they land, and its removal queues nothing for the drain to free. Every
 * row has its own serial, so a row that reuses a freed slot is not the row a
 * task was waiting for. */
void
test_obj_stack_placeholder(void)
{
    printf("TEST: obj stack placeholder\n");
    struct World* world = World_TestMakeReady(104);
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    char actions[5][32] = { "Take", "", "", "", "Examine" };
    int idx = World_ObjStackAdd(world, -1, 10, 12, 0, 995 /* coins */, 1440, "", none);
    struct WorldEntity_ObjStack* stack;
    TEST_ASSERT(idx >= 0, "placeholder stack added");
    stack = World_EntityPoolGet(&world->entities.obj_stack, idx);
    TEST_ASSERT(stack && stack->element_id < 0, "no element until the model lands");
    TEST_ASSERT(World_ObjStackFind(world, 10, 12, 0, 995) == idx, "found by tile and obj");
    TEST_ASSERT(World_ObjStackGetByElementId(world, 7) == NULL, "a picked element never matches it");
    World_ObjStackSetCount(world, idx, 2000);
    TEST_ASSERT(stack->count == 2000, "a count change lands on the placeholder too");
    World_ObjStackSetElement(world, idx, 7);
    World_ObjStackSetMenu(world, idx, "Coins", actions);
    TEST_ASSERT(stack->element_id == 7, "element set once");
    TEST_ASSERT(World_ObjStackGetByElementId(world, 7) == stack, "picked by its element after landing");
    TEST_ASSERT(strcmp(stack->name, "Coins") == 0, "name from the landed objtype");
    TEST_ASSERT(strcmp(stack->actions[0].name, "Take") == 0, "menu from the landed objtype");
    World_EventsClear(world);
    idx = World_ObjStackAdd(world, -1, 11, 12, 0, 526 /* bones */, 1, "", none);
    {
        struct WorldEntity_ObjStack const* row = World_EntityPoolGet(&world->entities.obj_stack, idx);
        uint32_t const serial = row->serial;
        int again;
        TEST_ASSERT(serial != 0 && serial != stack->serial, "every row has its own serial");
        World_ObjStackDel(world, idx);
        TEST_ASSERT(World_EventsCount(world) == 0, "a removed placeholder has no element for the drain to free");
        again = World_ObjStackAdd(world, -1, 11, 12, 0, 526, 1, "", none);
        TEST_ASSERT(again == idx, "the freed slot is reused");
        row = World_EntityPoolGet(&world->entities.obj_stack, again);
        TEST_ASSERT(row->serial != serial, "by a row with another serial");
    }
    World_EventsClear(world);
    World_Free(world);
}

void
test_projectile(void)
{
    printf("TEST: projectile\n");

    struct World* world = World_TestMakeReady(104);

    int idx = World_ProjectileSpawn(
        world, 30, 0, 0, 1000, 1000, 2000, 2000, 200, 0, 50, 2, 20, 10, 64, WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    struct WorldEntity_Projectile* p = World_EntityPoolGet(&world->entities.projectile, idx);
    TEST_ASSERT(p->element_id == 30 && !p->launched, "proj spawn");
    TEST_ASSERT(p->t1 == 2 && p->t2 == 20, "proj times");

    World_ProjectileSetTarget(world, p, p->t1);
    World_ProjectileMove(p, 1);
    TEST_ASSERT(p->launched, "launched after move");
    TEST_ASSERT(isfinite(p->x) && isfinite(p->y) && isfinite(p->z), "finite pos");

    World_TestFlatTerrain(world, 500);
    World_SetProjectileTerrainHeights(world, true);
    World_ProjectileSetTarget(world, p, p->cycle > 0 ? p->cycle : p->t1);
    TEST_ASSERT(isfinite(p->ay), "ay with height fn");

    World_ProjectileDespawn(world, idx);
    TEST_ASSERT(World_EventsCount(world) == 1, "proj despawn event");
    World_EventsClear(world);

    /* Auto-despawn past t2 via cycle */
    idx = World_ProjectileSpawn(
        world, 31, 0, 0, 128, 128, 256, 256, 100, 0, 0, 0, 3, 0, 0, WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    for( int t = 0; t < 10; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(world->entities.projectile.active_count == 0, "auto despawn t2");
    TEST_ASSERT(World_EventsCount(world) >= 1, "auto despawn event");

    World_Free(world);
}

/* rev-239 class50.method940: a projectile that names a SOURCE actor
 * (MAP_PROJANIM sourceIndex, the server's npc_projanim_*) reads its start off
 * that actor on the first cycle it is live, so a caster that moved during the
 * start delay launches from where it stands, not from the packet's tile. The
 * same wire id space as the target: npc slot + 1. */
void
test_projectile_source(void)
{
    printf("TEST: projectile source tracking\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    int ni = World_NpcSpawn(world, 2, 1, 0, 50, 50, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    World_NpcSetServerSlot(world, ni, 5);

    /* Launched from the npc's tile, starting 2 cycles on, at a fixed tile. */
    int idx = World_ProjectileSpawn(
        world, 41, 0, 0, 50 * 128 + 64, 50 * 128 + 64, 20 * 128 + 64, 20 * 128 + 64, 100, 0, 40, 2, 40, 10, 0,
        WORLD_PROJECTILE_TARGET_NONE, /*source=*/5 + 1);
    struct WorldEntity_Projectile* proj =
        World_EntityPoolGet(&world->entities.projectile, idx);
    TEST_ASSERT(proj->src_x == 50 * 128 + 64, "spawned at the packet's source tile");

    /* The npc is somewhere else by the time the shot leaves. */
    World_NpcPathJump(world, ni, true, 60, 50);
    for( int t = 0; t < 4 && !proj->launched; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(proj->launched, "the shot launched");
    TEST_ASSERT(proj->src_x == (int)npc->draw_position.x, "start read off the source npc");
    TEST_ASSERT(proj->src_z == (int)npc->draw_position.z, "start_z read off the source npc");

    /* A shot with no source keeps its packet tile. */
    int plain = World_ProjectileSpawn(
        world, 42, 0, 0, 50 * 128 + 64, 50 * 128 + 64, 20 * 128 + 64, 20 * 128 + 64, 100, 0, 40, 2, 40, 10, 0,
        WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    struct WorldEntity_Projectile* still =
        World_EntityPoolGet(&world->entities.projectile, plain);
    for( int t = 0; t < 4 && !still->launched; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(still->src_x == 50 * 128 + 64, "a sourceless shot leaves from its tile");

    World_Free(world);
}

/* The three curve clientscripts Ocellus's strike names, transcribed from the
 * 239 cache's CS2 (OSRS-Content scripts/int_sin_fixed.cs2 and friends) so the
 * world's flight can be checked without a VM. */
static int
test_int_sin_fixed(int v)
{
    int sign = 1;
    int a;
    int b;

    v &= 65535;
    if( v >= 32768 )
    {
        v -= 32768;
        sign = -1;
    }
    if( v > 16384 )
        v = 32768 - v;
    a = v * (32768 - v) / 4096;
    b = a * (65536 - a);
    b = 29 * (b / 65535);
    b /= 128;
    a -= b;
    if( a > 65535 )
        a = 65535;
    if( a < 0 )
        a = 0;
    return sign * a;
}

static int
test_curve_fn(
    void* userdata,
    int script_id,
    int progress)
{
    (void)userdata;
    if( script_id == 10024 ) /* int_sin3_half */
        return test_int_sin_fixed(progress * 3) / 2;
    if( script_id == 10018 ) /* int_zero_stub */
        return 0;
    assert(script_id == 10017); /* int_identity_stub */
    return progress;
}

/* World_Cycle as the client runs it: the curves of every projectile it will step
 * first (app_effects_curves_give). */
static void
test_curves_cycle(
    struct World* world,
    int cycles)
{
    struct World_ProjectileCurves curves;

    for( int i = World_ProjectileCurvesNext(world, cycles, WORLD_ENTITY_NIL, &curves); i != WORLD_ENTITY_NIL;
         i = World_ProjectileCurvesNext(world, cycles, i, &curves) )
    {
        for( int c = 0; c < 3; c++ )
            curves.value[c] = test_curve_fn(NULL, curves.script[c], curves.progress);
        World_ProjectileCurvesGive(world, i, &curves);
    }
    World_Cycle(world, cycles);
}

/* Deob class56.method1439: a scripted projectile is the start plus the curves'
 * answers along the axes of start -> target -- here a flight east, 10 tiles,
 * from 500 up to 124 up over flat ground at 500, weaving by int_sin3_half.
 * A quarter of one weave (progress 1/12) is half a tile to the SOUTH: the
 * side axis is UP x dir with UP (0, 1, 0) in this negative-up frame. */
void
test_projectile_scripted(void)
{
    printf("TEST: scripted projectile\n");

    struct World* world = World_TestMakeReady(104);
    World_TestFlatTerrain(world, 500);
    World_SetProjectileTerrainHeights(world, true);

    int idx = World_ProjectileSpawn(
        world, 44, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 20 * 128 + 64, 10 * 128 + 64, 500 - 500, 500, 124,
        0, 36, 0, 0, WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    World_ProjectileMakeScripted(world, idx, 10024, 10018, 10017, 0, 0, 0, 0, 7);
    TEST_ASSERT(World_ProjectileFindScriptedSlot(world, 7) == idx, "the slot finds it");
    TEST_ASSERT(World_ProjectileFindScriptedSlot(world, 8) == -1, "no other slot does");
    struct WorldEntity_Projectile* proj = World_EntityPoolGet(&world->entities.projectile, idx);

    for( int t = 0; t < 3; t++ )
        test_curves_cycle(world, 1);
    TEST_ASSERT(proj->launched, "launched");
    TEST_ASSERT(proj->origin_x == 10 * 128 + 64 && proj->origin_y == 0.0f &&
                    proj->origin_z == 10 * 128 + 64,
                "origin is the source at its height");
    TEST_ASSERT(fabs(proj->z - (10 * 128 + 64 - 64)) < 1.0, "a quarter weave is half a tile south");
    {
        /* T is the identity: 1/12 of the way along the 3D line. */
        double len = sqrt(1280.0 * 1280.0 + 376.0 * 376.0);
        double along = (5461.0 / 65536.0) * len;
        TEST_ASSERT(fabs(proj->x - (10 * 128 + 64 + along * 1280.0 / len)) < 1.0, "x along the line");
        TEST_ASSERT(fabs(proj->y - along * 376.0 / len) < 1.0, "y along the line");
    }
    TEST_ASSERT(proj->orientation.yaw != 0, "yaw follows the step");

    while( proj->cycle < proj->t2 )
        test_curves_cycle(world, 1);
    TEST_ASSERT(fabs(proj->x - (20 * 128 + 64)) < 1.0 && fabs(proj->z - (10 * 128 + 64)) < 1.0,
                "lands on the target tile");
    TEST_ASSERT(fabs(proj->y - (500 - 124)) < 1.0, "at the target height");
    World_TestCycle(world, 1);
    TEST_ASSERT(world->entities.projectile.active_count == 0, "gone after t2");

    World_Free(world);
}

/* The hand-over (World_ProjectileCurvesNext): who is asked about, and at which
 * progress, for one cycle and for several, over a freeze and after a retarget.
 * The step asserts that it was given the answers for its own progress, so a
 * cycle that ends at all was asked the right question. */
void
test_projectile_curves_hand_over(void)
{
    struct World* world = World_TestMakeReady(104);
    struct World_ProjectileCurves curves;
    struct WorldEntity_Projectile* late;
    struct WorldEntity_Projectile* proj;
    int idx;
    int unseen;

    printf("TEST: scripted projectile curves hand-over\n");
    World_TestFlatTerrain(world, 500);
    World_SetProjectileTerrainHeights(world, true);
    idx = World_ProjectileSpawn(
        world, 44, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 20 * 128 + 64, 10 * 128 + 64, 0, 500, 124,
        4, 24, 0, 0, WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    World_ProjectileMakeScripted(world, idx, 10024, 10018, 10017, 0, 0, 0, 0, 7);
    unseen = World_ProjectileSpawn(
        world, -1, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 20 * 128 + 64, 10 * 128 + 64, 0, 500, 124,
        4, 24, 0, 0, WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    World_ProjectileMakeScripted(world, unseen, 10024, 10018, 10017, 0, 0, 0, 0, 8);
    proj = World_EntityPoolGet(&world->entities.projectile, idx);
    late = World_EntityPoolGet(&world->entities.projectile, unseen);

    TEST_ASSERT(World_ProjectileCurvesNext(world, 3, WORLD_ENTITY_NIL, &curves) == WORLD_ENTITY_NIL,
        "none before the launch");
    TEST_ASSERT(World_ProjectileCurvesNext(world, 0, WORLD_ENTITY_NIL, &curves) == WORLD_ENTITY_NIL,
        "none for a frame without a cycle");
    TEST_ASSERT(World_ProjectileCurvesNext(world, 9, WORLD_ENTITY_NIL, &curves) == idx, "the one with a body");
    TEST_ASSERT(curves.progress == 65536 / 4, "at where the whole of the cycles take it");
    TEST_ASSERT(curves.script[0] == 10024 && curves.script[1] == 10018 && curves.script[2] == 10017, "its scripts");
    TEST_ASSERT(World_ProjectileCurvesNext(world, 9, idx, &curves) == WORLD_ENTITY_NIL, "and no other");
    TEST_ASSERT(World_ProjectileCurvesNext(world, 25, WORLD_ENTITY_NIL, &curves) == WORLD_ENTITY_NIL,
        "none past its end");
    test_curves_cycle(world, 9);
    TEST_ASSERT(proj->launched && proj->x > 10 * 128 + 64, "several cycles in one frame are one step");
    TEST_ASSERT(late->launched && (int)late->x == 10 * 128 + 64, "the one without a body waits at its start");

    late->element_id = 45;
    test_curves_cycle(world, 1);
    TEST_ASSERT(late->x == proj->x && late->z == proj->z, "and is with the other the cycle its body is there");

    proj->freeze_until = proj->cycle + 3;
    TEST_ASSERT(World_ProjectileCurvesNext(world, 1, WORLD_ENTITY_NIL, &curves) == unseen, "a frozen one is not asked");
    test_curves_cycle(world, 1);
    test_curves_cycle(world, 2);
    World_ProjectileScriptedRetarget(world, idx, 15 * 128 + 64, 18 * 128 + 64, 0, 0, 0, 124, WORLD_PROJECTILE_TARGET_NONE);
    test_curves_cycle(world, 1);
    TEST_ASSERT(proj->rebased, "retargeted at the end of the step");
    TEST_ASSERT(World_ProjectileCurvesNext(world, 1, WORLD_ENTITY_NIL, &curves) == idx &&
                    curves.progress < 65536 / 8,
        "its curves begin again over what is left");
    while( proj->cycle < proj->t2 )
        test_curves_cycle(world, 1);
    TEST_ASSERT(fabs(proj->x - (15 * 128 + 64)) < 1.0 && fabs(proj->z - (18 * 128 + 64)) < 1.0,
        "and it lands on the new target");
    World_Free(world);
}

/* Reference addProjectiles (Client.ts:4593): a projectile with a target entity
 * re-reads that entity's live position every cycle and re-aims, so the arc
 * bends to follow a target that moved after the cast. Wire ids: npc slot + 1,
 * player slot as -(slot) - 1, 0 = aim at the fixed destination tile. */
void
test_projectile_target(void)
{
    printf("TEST: projectile target tracking\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    int ni = World_NpcSpawn(world, 2, 1, 0, 50, 50, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    World_NpcSetServerSlot(world, ni, 3);

    int pi = World_PlayerSpawn(world, 1, 0, 20, 20, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    World_PlayerSetServerPid(world, pi, 7);

    /* Cast at the npc's tile — the wire destination is its position right now. */
    int idx = World_ProjectileSpawn(
        world, 40, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 50 * 128 + 64, 50 * 128 + 64, 100, 0, 40, 0, 40, 10, 0, /*target=*/3 + 1, WORLD_PROJECTILE_TARGET_NONE);
    struct WorldEntity_Projectile* proj =
        World_EntityPoolGet(&world->entities.projectile, idx);
    TEST_ASSERT(proj->dst_x == 50 * 128 + 64, "initial aim is the cast-time tile");

    /* The npc walks off 20 tiles east while the projectile is in flight. */
    World_NpcPathJump(world, ni, true, 70, 50);
    World_TestCycle(world, 1);
    TEST_ASSERT(proj->dst_x == (int)npc->draw_position.x, "dst re-aimed at the npc");
    TEST_ASSERT(proj->dst_z == (int)npc->draw_position.z, "dst_z re-aimed at the npc");
    TEST_ASSERT(proj->vx > 0.0, "velocity points east after the re-aim");

    /* Keep walking after the cast. Re-aiming must happen every cycle, not
     * merely once when the projectile first becomes active. */
    {
        int const previous_dst_x = proj->dst_x;
        bool tracked_moving_npc = false;

        World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_WALK, 4); /* east */
        for( int t = 0; t < 20 && World_EntityPoolIsActive(&world->entities.projectile, idx); t++ )
        {
            World_TestCycle(world, 1);
            if( proj->dst_x != previous_dst_x )
            {
                tracked_moving_npc = true;
                TEST_ASSERT(proj->dst_x == (int)npc->draw_position.x,
                            "dst follows the walking npc");
                TEST_ASSERT(proj->dst_z == (int)npc->draw_position.z,
                            "dst_z follows the walking npc");
                break;
            }
        }
        TEST_ASSERT(tracked_moving_npc, "walking npc re-aimed the projectile");
    }

    /* Flying it out lands on the npc, not on the cast-time tile. Check at t2:
     * the following cycle despawns the projectile and invalidates `proj`. */
    while( World_EntityPoolIsActive(&world->entities.projectile, idx) && proj->cycle < proj->t2 )
        World_TestCycle(world, 1);
    TEST_ASSERT(proj->cycle == proj->t2, "projectile reached its landing cycle");
    TEST_ASSERT(fabs(proj->x - (double)npc->draw_position.x) < 1.0, "landed on the moved npc");

    /* Player targets use the negative encoding, resolved by server pid — which
     * is how the local player resolves too (its pid is world->local_pid). */
    World_EventsClear(world);
    idx = World_ProjectileSpawn(
        world, 41, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 10 * 128 + 64, 10 * 128 + 64, 100, 0, 40, 0, 40, 10, 0, /*target=*/-7 - 1, WORLD_PROJECTILE_TARGET_NONE);
    proj = World_EntityPoolGet(&world->entities.projectile, idx);
    World_TestCycle(world, 1);
    TEST_ASSERT(proj->dst_x == (int)player->draw_position.x, "dst re-aimed at the player");
    TEST_ASSERT(proj->dst_z == (int)player->draw_position.z, "dst_z re-aimed at the player");
    World_ProjectileDespawn(world, idx);

    /* An unknown slot leaves the aim point alone rather than snapping to 0,0. */
    World_EventsClear(world);
    idx = World_ProjectileSpawn(
        world, 42, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 30 * 128 + 64, 30 * 128 + 64, 100, 0, 40, 0, 40, 10, 0, /*target=*/999 + 1, WORLD_PROJECTILE_TARGET_NONE);
    proj = World_EntityPoolGet(&world->entities.projectile, idx);
    World_TestCycle(world, 1);
    TEST_ASSERT(proj->dst_x == 30 * 128 + 64 && proj->dst_z == 30 * 128 + 64,
                "unsynced target keeps the cast destination");
    World_ProjectileDespawn(world, idx);

    /* No target at all: the destination never moves. */
    World_EventsClear(world);
    idx = World_ProjectileSpawn(
        world, 43, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 50 * 128 + 64, 50 * 128 + 64, 100, 0, 40, 0, 40, 10, 0, WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    proj = World_EntityPoolGet(&world->entities.projectile, idx);
    World_NpcPathJump(world, ni, true, 40, 40);
    for( int t = 0; t < 5; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(proj->dst_x == 50 * 128 + 64 && proj->dst_z == 50 * 128 + 64,
                "untargeted destination is pinned");

    World_Free(world);
}

void
test_spotanim(void)
{
    printf("TEST: spotanim\n");

    struct World* world = World_TestMakeReady(104);
    int idx = World_SpotanimSpawn(world, 40, 0, 10 * 128, 10 * 128, 0, 0, 3, 5);
    struct WorldEntity_Spotanim* s = World_EntityPoolGet(&world->entities.spotanim, idx);
    TEST_ASSERT(!s->active && s->idle_cycles == 3, "spot idle");

    /* Nothing announced while it is still counting down its delay: the app
     * holds the element's sequence at frame 0 until the start event, so an
     * event emitted early would run the animation out of sight. */
    World_TestCycle(world, 1);
    TEST_ASSERT(World_EventsCount(world) == 0, "no start event while delayed");

    World_TestCycle(world, 2);
    s = World_EntityPoolGet(&world->entities.spotanim, idx);
    TEST_ASSERT(s && s->active, "spot active");

    /* Exactly one start event, on the cycle it first draws — this is what tells
     * the app to begin the sequence. */
    {
        int starts = 0;
        int count = World_EventsCount(world);
        for( int i = 0; i < count; i++ )
        {
            const struct World_Event* ev = World_EventsPeek(world, i);
            if( ev->kind == WorldEventKind_SpotanimStarted && ev->element_id == 40 )
                starts++;
        }
        TEST_ASSERT(starts == 1, "spot start event on activation cycle");
    }

    /* And not re-announced every cycle it stays active. */
    World_EventsClear(world);
    World_TestCycle(world, 1);
    TEST_ASSERT(World_EventsCount(world) == 0, "start event is not repeated");

    World_TestCycle(world, 5);
    TEST_ASSERT(world->entities.spotanim.active_count == 0, "spot expired");
    TEST_ASSERT(World_EventsCount(world) >= 1, "spot despawn event");

    World_Free(world);
}

/*
 * Regression for the Inferno JalTok-Jad ranged-attack timing bug: a map
 * spotanim spawned with idle_delay<=0 (spotanim_map's ordinary case, e.g.
 * tzhaar_rock_smash) used to sit inactive for one whole world cycle before
 * World_CycleUpdateSpotanims got around to flipping it — even though the app
 * layer (app_world_spawn_spotanim_now) never waited on that flag for a
 * zero-delay graphic and started drawing frame 0 immediately at spawn. World's
 * own idea of "when did this start" therefore disagreed with what was already
 * on screen by exactly one cycle, the same class of skew the bug report
 * described between jaltokjad_attack_ranged (an ordinary WorldEntity_NPC
 * primary animation, scored from the cycle it is *set*) and tzhaar_rock_smash
 * (a WorldEntity_Spotanim, which used to be scored from the cycle *after*).
 */
void
test_spotanim_immediate_activation(void)
{
    printf("TEST: spotanim immediate activation (idle_delay<=0)\n");

    struct World* world = World_TestMakeReady(104);

    /* spawn_spotanim_now passes 0 for both an unspecified height and a
     * script's explicit `spotanim_map(id, coord, 0, 0)` delay — either way,
     * idle_delay<=0 must be active from the instant World_SpotanimSpawn
     * returns, before any World_Cycle call has run this tick. */
    int idx = World_SpotanimSpawn(world, 90, 0, 20 * 128, 20 * 128, 0, 0, 0, 10);
    struct WorldEntity_Spotanim* s = World_EntityPoolGet(&world->entities.spotanim, idx);
    TEST_ASSERT(s && s->active, "delay<=0 spot active at spawn, before any cycle");
    TEST_ASSERT(s->active_cycle == 0, "delay<=0 spot starts its own lifetime clock at 0");

    {
        int starts = 0;
        int count = World_EventsCount(world);
        for( int i = 0; i < count; i++ )
        {
            const struct World_Event* ev = World_EventsPeek(world, i);
            if( ev->kind == WorldEventKind_SpotanimStarted && ev->element_id == 90 )
                starts++;
        }
        TEST_ASSERT(starts == 1, "delay<=0 spot start event fires at spawn, not next cycle");
    }
    World_EventsClear(world);

    /* Lifetime timing must be exactly what it always was for delay==0: an
     * entity that becomes active AT SPAWN and one that becomes active on the
     * FIRST subsequent World_Cycle call age identically once real cycles
     * elapse — this only moves when `active` flips, not how fast it ages. */
    World_TestCycle(world, 10);
    TEST_ASSERT(world->entities.spotanim.active_count == 0, "delay<=0 spot expires on schedule");

    World_Free(world);
}

/*
 * Companion: a multi-cycle step (several world cycles settled in one
 * App_RunOnce after a slow frame) that crosses the delay boundary credits the
 * WHOLE step to the graphic's lifetime clock, as the client advances a
 * started graphic by every cycle the frame covered (deob Statics ~44000,
 * class444.method10283(obj, client.field1179)). The element's sequence is
 * stepped by the whole frame too (app_world_tick_animations), so this clock
 * must count the same cycles: counting only those past the boundary left the
 * element finished -- in its bind pose -- for a frame before the graphic was
 * despawned (the Ocellus floor cracks' green bars).
 */
void
test_spotanim_catchup_activation(void)
{
    printf("TEST: spotanim catch-up activation (multi-cycle step across the delay boundary)\n");

    /* idle_delay=3, caught up in ONE 7-cycle step (app_world_frame's
     * World_Cycle(world, cycles) after a slow frame; World_TestCycle would
     * step them one at a time): active, aged all 7. */
    struct World* lumped = World_TestMakeReady(104);
    int lumped_idx = World_SpotanimSpawn(lumped, 91, 0, 20 * 128, 20 * 128, 0, 0, 3, 100);
    World_MoversAdvance(lumped, 7.0f);
    World_Cycle(lumped, 7);
    struct WorldEntity_Spotanim* lumped_s = World_EntityPoolGet(&lumped->entities.spotanim, lumped_idx);
    TEST_ASSERT(lumped_s && lumped_s->active, "lumped catch-up activated");
    TEST_ASSERT(
        lumped_s && lumped_s->active_cycle == 7,
        "the activating step is credited whole, as the client's advance(field1179) is");

    /* Lifetime 5 (a sequence the element finishes on its 5th step): a step
     * that activates it and runs 5 cycles ends it in that same step, the
     * frame the element's sequence finishes -- never a frame later. */
    struct World* ends = World_TestMakeReady(104);
    World_SpotanimSpawn(ends, 92, 0, 20 * 128, 20 * 128, 0, 0, 2, 5);
    World_MoversAdvance(ends, 5.0f);
    World_Cycle(ends, 5);
    TEST_ASSERT(
        ends->entities.spotanim.active_count == 0,
        "a step that runs the graphic past its lifetime despawns it in that step");

    World_Free(lumped);
    World_Free(ends);
}

void
test_scenery(void)
{
    printf("TEST: scenery\n");

    struct World* world = World_TestMakeReady(64);
    char actions[5][32] = { "Examine", "Open", "", "", "" };
    int idx = World_SceneryRegister(world, SceneryElement_Slot(70), 70, 900, 4, 5, 0, 1, 1, 0, 0, 0, "Door", actions, 1);
    TEST_ASSERT(idx >= 0, "scenery register");

    struct WorldEntity_Scenery* sc = SceneryElement_Get(world, 70);
    TEST_ASSERT(sc && sc->loc_id == 900, "get by element");
    TEST_ASSERT(strcmp(sc->info->name, "Door") == 0, "name");
    TEST_ASSERT(strcmp(sc->info->actions[0].name, "Examine") == 0, "action0");
    TEST_ASSERT(SceneryElement_Get(world, 999) == NULL, "miss");

    World_RegisterSceneryPick(world, 70, 900);
    TEST_ASSERT(world->scenery_pick_count == 1, "pick count");
    TEST_ASSERT(world->scenery_picks[0].scenery_index == idx, "pick index");
    World_ClearSceneryPicks(world);
    TEST_ASSERT(world->scenery_pick_count == 0, "clear picks");

    World_Free(world);
}

/* What World_SceneryFindAt answered before it had an index: the first live
 * entity of the tile (and the shape's layer) in pool order. */
static int
scenery_find_walk(
    struct World* world,
    int x,
    int z,
    int level,
    int shape,
    int after)
{
    struct World_EntityPool* pool = &world->entities.scenery;
    int const layer = World_LocShapeToLayer(shape);
    int passed = after < 0;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery* s = World_EntityPoolGet(pool, i);
        if( !passed )
        {
            passed = i == after;
            continue;
        }
        if( s->grid_position.x != x || s->grid_position.z != z || s->grid_position.level != level )
            continue;
        if( layer >= 0 && World_LocShapeToLayer(s->shape) != layer )
            continue;
        return i;
    }
    return -1;
}

/* Every tile, level and layer of `world` (and every second answer of a
 * tile, FindAtAfter's walk), the index against the walk. */
static int
scenery_tiles_agree(
    struct World* world,
    int size)
{
    int const shapes[] = { -1, 0, 4, 10, 22 };
    for( int level = 0; level < 2; level++ )
        for( int z = 0; z < size; z++ )
            for( int x = 0; x < size; x++ )
                for( int s = 0; s < 5; s++ )
                {
                    int const want = scenery_find_walk(world, x, z, level, shapes[s], -1);
                    if( World_SceneryFindAt(world, x, z, level, shapes[s]) != want )
                        return 0;
                    if( want >= 0 &&
                        World_SceneryFindAtAfter(world, x, z, level, shapes[s], want) !=
                            scenery_find_walk(world, x, z, level, shapes[s], want) )
                        return 0;
                }
    return 1;
}

/*
 * THE SCENERY BY TILE (world.h): World_SceneryFindAt's index answers what the
 * pool walk answered -- the first match in POOL ORDER -- through registers,
 * re-registers (same tile and moved), removals, slot reuse, a pool reset it
 * did not see, and a swap that carries a prepared index over. A loc-change
 * burst asked the walk a few times a tile: 8 ms a frame on a desktop.
 */
void
test_scenery_tile_index(void)
{
    enum
    {
        SIZE = 12,
        SLOTS = 400
    };
    struct World* world;
    struct World* staged;
    unsigned seed = 12345u;
    int live[SLOTS];
    int element = 100;
    int agree = 1;

    printf("TEST: the scenery by tile: World_SceneryFindAt's index against the pool walk\n");
    world = World_TestMakeReady(64);
    memset(live, 0, sizeof(live));
    /* Many to a tile (small window, two levels, five layers' shapes), so the
     * chains are long and the pool order inside them matters. */
    for( int step = 0; step < 3000; step++ )
    {
        int const op = (int)((seed = seed * 1103515245u + 12345u) >> 16) % 10;
        int const s = (int)((seed = seed * 1103515245u + 12345u) >> 16) % SLOTS;
        int const x = (int)((seed = seed * 1103515245u + 12345u) >> 16) % SIZE;
        int const z = (int)((seed = seed * 1103515245u + 12345u) >> 16) % SIZE;
        int const level = (int)((seed = seed * 1103515245u + 12345u) >> 16) % 2;
        int const shape = (int)((seed = seed * 1103515245u + 12345u) >> 16) % 23;
        if( op < 6 || !live[s] )
        {
            /* A placement: a new slot, or a live one re-registered (a morph:
             * the same tile; a region reload writing over it: another). */
            int const same_tile = live[s] && op == 6;
            struct WorldEntity_Scenery const* was =
                live[s] ? World_EntityPoolAt(&world->entities.scenery, s) : NULL;
            World_SceneryRegister(world,
                s,
                element++,
                900 + shape,
                same_tile ? was->grid_position.x : x,
                same_tile ? was->grid_position.z : z,
                same_tile ? was->grid_position.level : level,
                1,
                1,
                shape,
                0,
                0,
                "Loc",
                NULL,
                1);
            live[s] = 1;
        }
        else
        {
            World_SceneryRemove(world, s);
            live[s] = 0;
        }
        (void)World_TestDrainRemovedEvents(world);
        if( step % 250 == 0 )
            agree = agree && scenery_tiles_agree(world, SIZE);
        /* An answer between changes keeps the index exact (no rebuild). */
        (void)World_SceneryFindAt(world, x, z, level, shape);
    }
    TEST_ASSERT(agree, "every tile, level and layer: the index's answer is the walk's, through 3,000 changes");
    TEST_ASSERT(world->scenery_tiles.valid && world->scenery_tiles.epoch == world->entities.scenery.epoch,
        "kept exact by the registers and removals themselves");
    {
        struct World_EntityPool* pool = &world->entities.scenery;
        int found = 0;
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_Scenery* s = World_EntityPoolAt(pool, i);
            found += World_SceneryFindByLocId(world, s->grid_position.x, s->grid_position.z, s->grid_position.level,
                         s->loc_id) != NULL;
        }
        TEST_ASSERT(found == pool->active_count, "FindByLocId finds every live loc on its tile");
    }

    /* A change the index did not see (a reset of the pool): the next lookup
     * makes it again. */
    World_EntityPoolReset(&world->entities.scenery);
    memset(live, 0, sizeof(live));
    TEST_ASSERT(World_SceneryFindAt(world, 1, 1, 0, -1) == -1, "a reset pool answers nothing");
    World_SceneryRegister(world, 7, element++, 901, 3, 4, 0, 1, 1, 10, 0, 0, "Loc", NULL, 1);
    World_SceneryRegister(world, 3, element++, 902, 3, 4, 0, 1, 1, 0, 0, 0, "Loc", NULL, 1);
    World_SceneryRegister(world, 5, element++, 903, 3, 4, 0, 1, 1, 1, 0, 0, "Loc", NULL, 1);
    TEST_ASSERT(World_SceneryFindAt(world, 3, 4, 0, -1) == 7, "the first on the tile in pool order, not slot order");
    TEST_ASSERT(World_SceneryFindAt(world, 3, 4, 0, 2) == 3, "a wall: the first of the WALL layer");
    TEST_ASSERT(World_SceneryFindAtAfter(world, 3, 4, 0, 2, 3) == 5, "and the second half of an L wall after it");
    TEST_ASSERT(World_SceneryFindAtAfter(world, 3, 4, 0, 2, 5) == -1, "and no third");

    /* The swap: a staged world's index made before it, carried over exact. */
    staged = World_TestMakeReady(64);
    for( int i = 0; i < 50; i++ )
        World_SceneryRegister(staged, i, 5000 + i, 950, i % 7, i / 7, 0, 1, 1, 10, 0, 0, "Loc", NULL, 1);
    World_SceneryTilesPrepare(staged);
    (void)World_TestDrainRemovedEvents(world);
    World_SwapScene(world, staged);
    TEST_ASSERT(world->scenery_tiles.valid && world->scenery_tiles.epoch == world->entities.scenery.epoch,
        "a prepared staged index is exact for the pool it swaps in with");
    TEST_ASSERT(World_SceneryFindAt(world, 3, 2, 0, -1) == 17, "and answers for it");
    TEST_ASSERT(World_SceneryFindAt(world, 3, 4, 0, -1) == 31, "a tile both scenes hold: the new scene's");
    TEST_ASSERT(World_SceneryFindAt(staged, 3, 4, 0, -1) == 7, "which the staged side's index still answers");
    TEST_ASSERT(scenery_tiles_agree(world, 8), "the swapped-in index against the walk");

    World_Free(staged);
    World_Free(world);
}

/*
 * Bridge columns: three level spaces, and both directions between them.
 *
 * Every assertion here is about a *direction*, and a direction is the one thing
 * a reader cannot check by eye — swap the +1 for a -1 in either helper and the
 * flat world below still agrees, because a column without LINK_BELOW collapses
 * all three spaces onto one number. So the bridged column is the whole test and
 * the flat one is only there to say the helpers are inert off a bridge.
 */
/*
 * World_HeightAt: the terrain sample every mover, projectile and overlay
 * anchor is placed against (the reference's getAvH).
 *
 * Three things about it are invisible until something floats or sinks. It
 * interpolates between tile corners rather than stepping per tile; a position
 * outside the scene answers flat 0 instead of reading off the end of the
 * array; and a column carrying LINK_BELOW is sampled one level UP, because
 * the scene push-down moved the deck's geometry down a plane while the
 * heightmap kept raw cache levels. Without that last clause a player on a
 * bridge deck stands at the underpass floor.
 */
void
test_height_at(void)
{
    printf("TEST: World_HeightAt\n");

    struct World* world = World_TestMakeReady(64);
    int const tile_x = 20;
    int const tile_z = 30;

    /* A world that has not loaded terrain yet answers flat, not garbage. */
    {
        struct World* bare = World_New();
        TEST_ASSERT(World_HeightAt(bare, 10 * 128, 10 * 128, 0) == 0, "no heightmap reads 0");
        World_Free(bare);
    }

    /* heightmap_set takes tile corners; the four corners of one tile at level 0
     * are flat at -500 and the tile beyond it rises, so the seam interpolates. */
    for( int x = tile_x; x <= tile_x + 2; x++ )
        for( int z = tile_z; z <= tile_z + 2; z++ )
            heightmap_set(world->heightmap, x, z, 0, -500);
    heightmap_set(world->heightmap, tile_x + 1, tile_z, 0, -1000);
    heightmap_set(world->heightmap, tile_x + 1, tile_z + 1, 0, -1000);

    TEST_ASSERT(
        World_HeightAt(world, tile_x * 128, tile_z * 128, 0) == -500,
        "flat corner samples its own height");
    TEST_ASSERT(
        World_HeightAt(world, tile_x * 128 + 64, tile_z * 128, 0) == -750,
        "halfway across a sloped tile is halfway between its corners");

    /* Outside [0, scene_size): flat 0, and no read off the end of the array.
     * A border NPC at tile 65 of a 64-wide scene is the case that found this.
     *
     * Tile 64 is the interesting one, and it is why these corners are given a
     * height first. The heightmap is (scene_size + 1) square, so column 64
     * EXISTS and holds the far edge of the last tile -- an unguarded sample
     * there reads a real, in-bounds value rather than crashing. Assert against
     * zeroed memory instead and the guard can be deleted without the test
     * noticing, which is exactly what it must not allow. */
    heightmap_set(world->heightmap, 64, 10, 0, -2000);
    heightmap_set(world->heightmap, 64, 11, 0, -2000);
    heightmap_set(world->heightmap, 10, 64, 0, -3000);
    heightmap_set(world->heightmap, 11, 64, 0, -3000);
    TEST_ASSERT(
        World_HeightAt(world, 64 * 128, 10 * 128, 0) == 0,
        "the column past the east edge is not sampled even though it exists");
    TEST_ASSERT(
        World_HeightAt(world, 10 * 128, 64 * 128, 0) == 0,
        "the column past the north edge is not sampled even though it exists");
    TEST_ASSERT(World_HeightAt(world, 65 * 128, 10 * 128, 0) == 0, "well past the east edge reads 0");
    TEST_ASSERT(World_HeightAt(world, -1 * 128, 10 * 128, 0) == 0, "west of the scene reads 0");

    /* The bridge clause. LINK_BELOW is read at cache level 1 and speaks for the
     * whole column, so a sample asking for level 0 gets level 1's height. */
    {
        int const bridge_x = 40;
        int const bridge_z = 41;

        for( int x = bridge_x; x <= bridge_x + 1; x++ )
            for( int z = bridge_z; z <= bridge_z + 1; z++ )
            {
                heightmap_set(world->heightmap, x, z, 0, -100); /* underpass floor */
                heightmap_set(world->heightmap, x, z, 1, -900); /* the deck */
            }

        TEST_ASSERT(
            World_HeightAt(world, bridge_x * 128, bridge_z * 128, 0) == -100,
            "an ordinary column samples the level it was asked for");

        world->tile_flags[bridge_x + bridge_z * 64 + 1 * 64 * 64] = 0x02; /* LINK_BELOW */

        TEST_ASSERT(
            World_HeightAt(world, bridge_x * 128, bridge_z * 128, 0) == -900,
            "a bridge column sampled at level 0 stands on the deck, not the floor");

        /* The top level has nowhere to climb to, so the clause must not run
         * there and read a level that does not exist. */
        TEST_ASSERT(
            World_HeightAt(world, bridge_x * 128, bridge_z * 128, WORLD_MAP_TERRAIN_LEVELS - 1) == 0,
            "the top level does not climb past the heightmap");
    }

    World_Free(world);
}

/*
 * World_CoordToSceneTile: the packed CS2 coord every clientscript and every
 * server op speaks, turned into the scene tile the scene is indexed by.
 *
 * Three fields in one int -- level in bits 28..29, absolute x in 14..27,
 * absolute z in 0..13 -- and the scene is indexed by NEITHER of those
 * absolutes, because the world slides under the player as it rebuilds. Get
 * the shift or the mask wrong and a script's overlay lands on a plausible
 * wrong tile rather than failing.
 */
void
test_coord_to_scene_tile(void)
{
    printf("TEST: World_CoordToSceneTile\n");

    /* A 64-tile scene. The base tile is DERIVED -- World_ResetScene takes zone
     * centres and the base is the south-west zone times 8 -- so the test reads
     * it rather than assuming it, which is also the point: nothing may assume
     * the scene starts at the coord it was centred on. */
    struct World* world = World_TestMakeReady(64);
    int base_x = world->_base_tile_x;
    int base_z = world->_base_tile_z;
    int tile_x = -1;
    int tile_z = -1;
    int level = -1;

    TEST_ASSERT(base_x > 0 && base_z > 0, "the fixture has a base tile");

    /* The scene's own origin. */
    TEST_ASSERT(
        World_CoordToSceneTile(world, (base_x << 14) | base_z, &tile_x, &tile_z, &level),
        "the base tile is in the scene");
    TEST_ASSERT(tile_x == 0 && tile_z == 0 && level == 0, "the base tile is scene 0,0 level 0");

    /* An interior tile, and the level field, which lives above the x field and
     * is the one a wrong shift silently folds into it. */
    TEST_ASSERT(
        World_CoordToSceneTile(
            world, (2 << 28) | ((base_x + 10) << 14) | (base_z + 20), &tile_x, &tile_z, &level),
        "an interior coord is in the scene");
    TEST_ASSERT(tile_x == 10, "interior x");
    TEST_ASSERT(tile_z == 20, "interior z");
    TEST_ASSERT(level == 2, "the level field is read from bits 28..29");

    /* Only two bits of level: 4 wraps to 0 rather than bleeding into x. */
    TEST_ASSERT(
        World_CoordToSceneTile(
            world, (4 << 28) | ((base_x + 1) << 14) | base_z, &tile_x, &tile_z, &level),
        "a level-4 coord still converts");
    TEST_ASSERT(level == 0, "level is masked to two bits");
    TEST_ASSERT(tile_x == 1, "a level above 3 did not disturb x");

    /* The far corner is inside; one past it is not. Half-open, because the
     * scene is scene_size tiles wide and the last index is size - 1. */
    TEST_ASSERT(
        World_CoordToSceneTile(
            world, ((base_x + 63) << 14) | (base_z + 63), &tile_x, &tile_z, &level),
        "the far corner is in the scene");
    TEST_ASSERT(tile_x == 63 && tile_z == 63, "the far corner is scene 63,63");
    TEST_ASSERT(
        !World_CoordToSceneTile(world, ((base_x + 64) << 14) | base_z, &tile_x, &tile_z, &level),
        "one tile past the east edge is outside");
    TEST_ASSERT(
        !World_CoordToSceneTile(world, (base_x << 14) | (base_z + 64), &tile_x, &tile_z, &level),
        "one tile past the north edge is outside");

    /* West and south of the base: negative scene tiles, which the scene has no
     * index for. This is ordinary -- a coord scrolls off as the player walks
     * -- so it is false, not an error. */
    TEST_ASSERT(
        !World_CoordToSceneTile(world, ((base_x - 1) << 14) | base_z, &tile_x, &tile_z, &level),
        "west of the base tile is outside");
    TEST_ASSERT(
        !World_CoordToSceneTile(world, (base_x << 14) | (base_z - 1), &tile_x, &tile_z, &level),
        "south of the base tile is outside");

    /* A negative coord is the caller's "no coord" sentinel. */
    TEST_ASSERT(
        !World_CoordToSceneTile(world, -1, &tile_x, &tile_z, &level), "a negative coord converted");

    World_Free(world);
}

/*
 * World_RoofLevelAlongLine: which roofs come off so the player can be seen.
 *
 * The reference removes roofs SELECTIVELY -- only along the sightline from the
 * camera to the player -- and the alternative it offers is removing all of
 * them. There is no third option, and the difference between the two is
 * exactly this walk. Replace the line with its bounding box and every building
 * either side of the sightline loses its lid too, which looks like the "hide
 * all roofs" setting turning itself on.
 */
void
test_roof_level_along_line(void)
{
    printf("TEST: World_RoofLevelAlongLine\n");

    struct World* world = World_TestMakeReady(64);
    int const level = 0;
    int const roof = 0x04;
    int const stride = 64;

    /* Nothing roofed anywhere: every roof stays on. */
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 10) == WORLD_ROOF_LEVEL_SHOW_ALL,
        "an unroofed line removes nothing");

    /* A roof at the FROM end -- the camera is under one. */
    world->tile_flags[10 + 10 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 10) == level,
        "a roof on the camera's own tile was missed");
    world->tile_flags[10 + 10 * stride] = 0;

    /* A roof at the TO end -- the player is under one. */
    world->tile_flags[20 + 10 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 10) == level,
        "a roof on the player's own tile was missed");
    world->tile_flags[20 + 10 * stride] = 0;

    /* A roof in the MIDDLE of a horizontal run. */
    world->tile_flags[15 + 10 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 10) == level,
        "a roof crossed on the way was missed");
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 20, 10, 10, 10) == level,
        "the same roof was missed walking the other way");
    world->tile_flags[15 + 10 * stride] = 0;

    /* The same, on the z axis, which is the other branch of the walk. */
    world->tile_flags[10 + 15 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 10, 20) == level,
        "a roof on a vertical run was missed");
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 20, 10, 10) == level,
        "the same vertical roof was missed walking south");
    world->tile_flags[10 + 15 * stride] = 0;

    /* A diagonal, where the minor axis steps when the accumulator wraps. */
    world->tile_flags[15 + 15 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 20) == level,
        "a roof on the diagonal was missed");
    world->tile_flags[15 + 15 * stride] = 0;

    /*
     * WHICH tiles a shallow diagonal crosses, which is where the walk's two
     * biases live and where an "obvious" rewrite silently moves the line by
     * one tile for its whole length.
     *
     * The line (10,10) -> (18,14) crosses (11,11) and NOT (12,10). Both of
     * these change if the accumulator starts at 0 instead of half a step, and
     * both change again if the wrap tests `>` instead of `>=`. The half step
     * is what centres the line on the tiles rather than hugging one side of
     * them, and a line one tile off for its whole length takes the roof off
     * the building next to the one you are walking past.
     */
    world->tile_flags[11 + 11 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 18, 14) == level,
        "the shallow diagonal missed (11,11); the walk's half-step bias is gone");
    world->tile_flags[11 + 11 * stride] = 0;

    world->tile_flags[12 + 10 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 18, 14) == WORLD_ROOF_LEVEL_SHOW_ALL,
        "the shallow diagonal crossed (12,10), which is one tile off its line");
    world->tile_flags[12 + 10 * stride] = 0;

    /*
     * An EXACT diagonal takes the z-major branch, because the major-axis test
     * is a strict `>`. The two branches visit mirror-image sets -- x-major
     * would cross (11,10), z-major crosses (10,11) -- so which one runs is
     * observable, and pinning it keeps the tie-break where the reference has
     * it.
     */
    world->tile_flags[10 + 11 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 20) == level,
        "the exact diagonal missed (10,11); it is no longer taking the z-major branch");
    world->tile_flags[10 + 11 * stride] = 0;

    world->tile_flags[11 + 10 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 20) == WORLD_ROOF_LEVEL_SHOW_ALL,
        "the exact diagonal crossed (11,10); the major-axis tie-break flipped");
    world->tile_flags[11 + 10 * stride] = 0;

    /*
     * The selectivity itself, and the reason this is a line.
     *
     * A roof well off the sightline but inside its bounding box must NOT come
     * off. Walk (10,10) -> (20,10), a straight horizontal run, and put a roof
     * at (15,18) -- eight tiles north of it. A bounding-box test would take the
     * lid off that building; the line does not.
     */
    world->tile_flags[15 + 18 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 10, 10, 20, 10) == WORLD_ROOF_LEVEL_SHOW_ALL,
        "a roof off the sightline was removed; this is a line, not a box");
    world->tile_flags[15 + 18 * stride] = 0;

    /* Camera and player on the same tile: still checks that tile. */
    world->tile_flags[12 + 12 * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 12, 12, 12, 12) == level,
        "a zero-length line missed the tile it stands on");
    world->tile_flags[12 + 12 * stride] = 0;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, 12, 12, 12, 12) == WORLD_ROOF_LEVEL_SHOW_ALL,
        "a zero-length line on an unroofed tile removed roofs");

    /* Another level's roof is not this level's business. */
    world->tile_flags[15 + 10 * stride + 1 * stride * stride] = (uint8_t)roof;
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, 0, 10, 10, 20, 10) == WORLD_ROOF_LEVEL_SHOW_ALL,
        "a roof on level 1 was removed while walking level 0");
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, 1, 10, 10, 20, 10) == 1,
        "the level-1 roof was missed while walking level 1");
    world->tile_flags[15 + 10 * stride + 1 * stride * stride] = 0;

    /* Off-scene endpoints read as unflagged rather than off the array. */
    TEST_ASSERT(
        World_RoofLevelAlongLine(world, level, -5, -5, 3, 3) == WORLD_ROOF_LEVEL_SHOW_ALL,
        "an off-scene line did not read as unroofed");

    World_Free(world);
}

void
test_bridge_levels(void)
{
    printf("TEST: bridge level mapping\n");

    struct World* world = World_TestMakeReady(64);
    int const bx = 20;
    int const bz = 30;
    int const flat_x = 21;
    int const flat_z = 30;

    /* LINK_BELOW is read at cache level 1 and speaks for the whole column. */
    world->tile_flags[bx + bz * 64 + 1 * 64 * 64] = 0x02;

    /* Paint: the build's push-down parked cache 1 on paint 0 and pushed the
     * underside, cache 0, out to paint 3 (world_builder_end_passes). */
    TEST_ASSERT(World_LocPaintLevel(world, bx, bz, 1) == 0, "bridge deck paints at level 0");
    TEST_ASSERT(World_LocPaintLevel(world, bx, bz, 2) == 1, "bridge cache 2 paints at 1");
    TEST_ASSERT(World_LocPaintLevel(world, bx, bz, 3) == 2, "bridge cache 3 paints at 2");
    TEST_ASSERT(World_LocPaintLevel(world, bx, bz, 0) == 3, "bridge underside paints at 3");

    /* Wire: the server names the level the deck is walked from, one below the
     * level the map authored it on. */
    TEST_ASSERT(World_LocCacheLevel(world, bx, bz, 0) == 1, "walked level 0 is cache level 1");
    TEST_ASSERT(World_LocCacheLevel(world, bx, bz, 2) == 3, "walked level 2 is cache level 3");
    TEST_ASSERT(World_LocCacheLevel(world, bx, bz, 3) == 3, "the top level has nowhere to climb");

    /* And a zone loc packet for the deck must round-trip to the tile the
     * painter drew it on — that round trip is the whole point of the pair. */
    TEST_ASSERT(World_LocPaintLevel(world, bx, bz, World_LocCacheLevel(world, bx, bz, 0)) == 0,
                "a walked-level-0 loc paints back on level 0");

    /* Pick: a terrain hit carries the mesh level, and coming back down is what
     * lets it be handed to anything that speaks the wire. The deck's mesh is
     * cache 1 and the player standing on it is level 0 — get this backwards and
     * World_HeightAt adds the bridge's +1 to an already-shifted level and
     * samples cache 2, a whole storey of air above the deck. */
    TEST_ASSERT(World_TerrainWalkLevel(world, bx, bz, 1) == 0, "the deck mesh is walked from 0");
    TEST_ASSERT(World_TerrainWalkLevel(world, bx, bz, 3) == 2, "bridge mesh 3 is walked from 2");
    TEST_ASSERT(World_TerrainWalkLevel(world, bx, bz, World_LocCacheLevel(world, bx, bz, 0)) == 0,
                "walk level -> cache level -> walk level is the identity");

    /* VIS_BELOW draws a mesh from level 0 and walks it from its own plane, so
     * the walk conversion must not borrow the draw level's answer. */
    world->tile_flags[flat_x + flat_z * 64 + 2 * 64 * 64] = 0x08;
    TEST_ASSERT(World_TerrainDrawLevel(world, flat_x, flat_z, 2) == 0, "vis-below draws at 0");
    TEST_ASSERT(World_TerrainWalkLevel(world, flat_x, flat_z, 2) == 2, "vis-below is walked at 2");
    world->tile_flags[flat_x + flat_z * 64 + 2 * 64 * 64] = 0;

    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
    {
        TEST_ASSERT(World_LocPaintLevel(world, flat_x, flat_z, level) == level,
                    "no bridge, no paint shift");
        TEST_ASSERT(World_LocCacheLevel(world, flat_x, flat_z, level) == level,
                    "no bridge, no wire shift");
        TEST_ASSERT(World_TerrainWalkLevel(world, flat_x, flat_z, level) == level,
                    "no bridge, no walk shift");
    }

    World_Free(world);
}

/* Reference entity-facing update. Yaw units are 2048/turn with 0 =
 * north(+z) and the sign convention of `atan2(e.x - target.x, e.z - target.z)`
 * — i.e. the yaw an entity holds while looking AT the target. */
void
test_entity_face(void)
{
    printf("TEST: entity facing\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    int pi = World_PlayerSpawn(world, 1, 0, 50, 50, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    World_PlayerSetServerPid(world, pi, 7);

    /* Face-coord: the wire value is absolute half-tiles in the server's
     * (tile << 1) + 1 form, which lands exactly on the tile centre once
     * entityFace converts it (`(square - 2*base) * 64`). Target: 10 tiles due
     * east of the player. */
    int square_x = ((world->_base_tile_x + 60) << 1) + 1;
    int square_z = ((world->_base_tile_z + 50) << 1) + 1;
    World_PlayerFaceCoord(world, pi, square_x, square_z);
    for( int t = 0; t < 64; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(player->facing.square_x == 0 && player->facing.square_z == 0,
                "face square consumed");
    /* The rev-239 gamepack's full conversion constant lands on the same exact
     * cardinal yaw as route movement. */
    TEST_ASSERT(player->orientation.dst_yaw == 1536, "face east dst_yaw");
    TEST_ASSERT(player->orientation.yaw == 1536, "yaw reached dst (turn_speed 32)");

    /* Revision-239 Face's low header bits select whether a loc face may take
     * effect while a route is active. Mode 0 waits for idle; mode 1 consumes
     * the request immediately while moving (class303 in the gamepack). */
    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4);
    World_PlayerBeginModernFacing(world, pi, 0);
    World_PlayerFaceCoord(world, pi, square_x, square_z);
    World_TestCycle(world, 1);
    TEST_ASSERT(player->facing.square_x == square_x,
                "face movement mode 0 waits for route idle");
    World_PlayerBeginModernFacing(world, pi, 1);
    World_PlayerFaceCoord(world, pi, square_x, square_z);
    World_TestCycle(world, 1);
    TEST_ASSERT(player->facing.square_x == 0,
                "face movement mode 1 applies during route");
    World_PlayerBeginModernFacing(world, pi, 0);
    World_PlayerFaceAngle(world, pi, 512, true);
    World_TestCycle(world, 1);
    TEST_ASSERT(player->facing.direct_angle == 512,
                "direct angle mode 0 waits for route idle");
    World_PlayerBeginModernFacing(world, pi, 1);
    World_PlayerFaceAngle(world, pi, 512, true);
    World_TestCycle(world, 1);
    TEST_ASSERT(player->facing.direct_angle == -1 && player->orientation.yaw == 512,
                "direct angle mode 1 applies during route");
    World_PlayerPathJump(world, pi, true, 50, 50);

    /* Face-entity: an npc due north of the player; the lock survives cycles
     * (unlike the one-shot square) and re-aims as the target moves. */
    int ni = World_NpcSpawn(world, 2, 1, 0, 50, 60, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    World_NpcSetServerSlot(world, ni, 3);
    World_PlayerFaceEntity(world, pi, 3);
    for( int t = 0; t < 64; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(player->orientation.yaw == 1024, "player faces north at the npc");

    /* Statics.method6710 applies only the highest-priority eligible facing
     * source. A direct angle must not be overwritten by a still-latched
     * entity, and a location must likewise win over an entity. */
    World_PlayerFaceAngle(world, pi, 512, true);
    World_TestCycle(world, 1);
    TEST_ASSERT(player->orientation.yaw == 512,
                "direct angle wins over an entity target");
    World_PlayerFaceCoord(world, pi, square_x, square_z);
    World_TestCycle(world, 1);
    TEST_ASSERT(player->orientation.dst_yaw == 1536,
                "face location wins over an entity target");

    /* And the npc back at the player (player slots are offset by 32768). */
    World_NpcFaceEntity(world, ni, WORLD_FACING_PLAYER_BASE + 7);
    for( int t = 0; t < 64; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(npc->orientation.yaw == 0, "npc faces south back at the player");

    World_PlayerPathJump(world, pi, true, 60, 60);
    for( int t = 0; t < 64; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(npc->orientation.yaw == 1536,
                "npc tracks a player due east at the exact cardinal yaw");

    /* turn_speed 0 never turns. rev-239 method6710 has no early return: it
     * still consumes the location (dst_yaw moves, the turn steps by zero),
     * where Client-TS entityFace returns before choosing and leaves it
     * pending -- pinned under the LostCity table below. */
    npc->facing.turn_speed = 0;
    npc->orientation.yaw = 500;
    World_NpcFaceCoord(world, ni, square_x, square_z);
    for( int t = 0; t < 8; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(npc->orientation.yaw == 500, "turn_speed 0 never turns");
    TEST_ASSERT(npc->facing.square_x == 0, "rev-239: turn_speed 0 still consumes the square");
    World_Free(world);

    world = World_TestMakeReadyEra(104, ToriRS_Features_LostCity());
    ni = World_NpcSpawn(world, 2, 1, 0, 50, 60, 1, idle);
    npc = World_EntityPoolGet(&world->entities.npc, ni);
    npc->facing.turn_speed = 0;
    npc->orientation.yaw = 500;
    World_NpcFaceCoord(world, ni, square_x, square_z);
    for( int t = 0; t < 8; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(npc->orientation.yaw == 500, "Client-TS: turn_speed 0 never turns");
    TEST_ASSERT(npc->facing.square_x == square_x, "Client-TS: the square stays pending");

    World_Free(world);
}

void
test_cycle_movers(void)
{
    printf("TEST: cycle movers\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    int pi = World_PlayerSpawn(world, 1, 0, 50, 50, idle);
    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4); /* east -> 51,50 */
    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_RUN, 4);  /* east -> 52,50 */

    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    int saw_run_animation = 0;
    for( int t = 0; t < 500 && player->pathing.route_length > 0; t++ )
    {
        World_TestCycle(world, 1);
        if( player->animation.secondary.anim_id == (int32_t)idle.runanim )
            saw_run_animation = 1;
    }

    TEST_ASSERT(player->pathing.route_length == 0, "route cleared");
    TEST_ASSERT(saw_run_animation, "run traversal selects the run animation");
    TEST_ASSERT(player->pathing.route_x[0] == 52, "auth tile 52");
    int dx = (int)player->draw_position.x - (52 * 128 + 64);
    int dz = (int)player->draw_position.z - (50 * 128 + 64);
    if( dx < 0 )
        dx = -dx;
    if( dz < 0 )
        dz = -dz;
    TEST_ASSERT(dx <= 128 && dz <= 128, "draw near dest");
    TEST_ASSERT(player->orientation.yaw == player->orientation.dst_yaw ||
                    player->pathing.route_length == 0,
                "yaw settled or idle");

    int ni = World_NpcSpawn(world, 2, 1, 0, 10, 10, 1, idle);
    World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_WALK, 1);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    for( int t = 0; t < 300 && npc->pathing.route_length > 0; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(npc->pathing.route_length == 0, "npc route cleared");

    World_Free(world);
}

/* PreanimMove.DELAYMOVE (0): routeMove holds the entity still while a primary
 * action with preanim_route_length > 0 plays, then catches up at speed 8. */
static int
test_delaymove_preanim(void* userdata, int seq_id)
{
    (void)userdata;
    return seq_id == 900 ? 0 : 2; /* DELAYMOVE for seq 900, MERGE otherwise */
}

static int
test_delaymove_postanim(void* userdata, int seq_id)
{
    (void)userdata;
    (void)seq_id;
    return 2; /* MERGE */
}

void
test_delaymove_gate(void)
{
    printf("TEST: delaymove gate\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    struct World_TestSeqFns seq = {
        .userdata = NULL,
        .preanim_move = test_delaymove_preanim,
        .postanim_move = test_delaymove_postanim,
    };
    World_TestSeqFill(world, &seq);

    int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

    /* Build a multi-tile walk route east, then start a DELAYMOVE primary with
     * the route still pending (preanim_route_length > 0). */
    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4); /* -> 41,40 */
    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4); /* -> 42,40 */
    World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4); /* -> 43,40 */
    World_PlayerSetPrimaryAnimation(world, pi, 900, 0);
    TEST_ASSERT(player->animation.preanim_route_length > 0, "preanim route recorded");

    int start_x = (int)player->draw_position.x;
    World_TestCycle(world, 1);
    TEST_ASSERT((int)player->draw_position.x == start_x, "held still on delaymove");
    TEST_ASSERT(player->animation.anim_delay_move == 1, "anim_delay_move incremented");
    TEST_ASSERT(player->animation.secondary.anim_id == (int32_t)idle.readyanim,
                "secondary stays ready while held");

    /* Clear the primary so the hold lifts; catch-up should force speed 8. */
    World_PlayerSetPrimaryAnimation(world, pi, -1, 0);
    World_TestCycle(world, 1);
    TEST_ASSERT((int)player->draw_position.x == start_x + 8, "catch-up speed 8");
    TEST_ASSERT(player->animation.anim_delay_move == 0, "anim_delay_move decremented");

    World_Free(world);
}

/*
 * A walk that never pauses must not fall behind the tiles the server hands out.
 *
 * The arithmetic that makes this a real test: a server tick is 30 client
 * cycles and a walk step covers 4 draw units a cycle, so a tile's 128 units
 * take 32 cycles -- two more than the tick that queued it. Left alone, an
 * entity walking without a break loses 8 units a tick, forever, and the
 * queue behind it grows without bound until the position is far enough from
 * the next tile to be snapped there. On screen that is the player drifting
 * back off a target it is chasing and then jumping forward.
 *
 * rev-239 method3520/method3611 pay the debt back through the queue depth:
 * three tiles pending moves at 6 a cycle, four at 8. This asserts the debt
 * stays bounded -- the queue never runs deeper than the rung that clears it,
 * and the entity is never more than a tile behind the tile it was last told
 * to stand on.
 *
 * The negative control is a one-line edit: cap the speed at 4 for a non-run
 * step in World_MoverStepSpeed (the clamp this port carried until 2026-08-18)
 * and the queue climbs past 4 within a dozen ticks.
 */
static void
walk_keeps_up_for(struct ToriRS_FeatureTable const* features)
{
    struct World* world = World_TestMakeReadyEra(104, features);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int pi = World_PlayerSpawn(world, 1, 0, 10, 40, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    int deepest_queue = 0;
    int worst_lag = 0;

    /* 60 server ticks of walking east, one tile each, 30 client cycles apart --
     * a player following an NPC that walks and never stops. */
    for( int tick = 0; tick < 60; tick++ )
    {
        int told_x;

        World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4);
        told_x = player->pathing.route_x[0];
        World_TestCycle(world, 30);

        if( player->pathing.route_length > deepest_queue )
            deepest_queue = player->pathing.route_length;
        {
            int lag = told_x * 128 + 64 - (int)player->draw_position.x;
            if( lag > worst_lag )
                worst_lag = lag;
        }
    }

    /* Measured either side of the fix: the reference settles at queue 2 and
     * 152 units (1.19 tiles) behind, because the speed-6 rung fires as soon as
     * a third tile is outstanding and pays the 8-a-tick debt straight back.
     * With the clamp restored the same run reaches queue 4 and 510 units --
     * four tiles adrift and still growing. The bounds sit between the two. */
    TEST_ASSERT(deepest_queue <= 2, "the step queue stays shallow over a long walk");
    TEST_ASSERT(worst_lag < 192, "the model stays within a tile and a half of where it was sent");
    TEST_ASSERT(player->pathing.route_x[0] == 70, "the walk ends where the steps ended");

    World_Free(world);
}

void
test_walk_keeps_up(void)
{
    printf("TEST: an unbroken walk does not fall behind\n");
    /* Both movers, because the debt and the rungs that repay it are the same
     * arithmetic on either clock -- the clamp broke the 2004 model exactly as
     * badly as the rev-239 one, and neither reference has it. */
    walk_keeps_up_for(ToriRS_Features_LostCity());
    walk_keeps_up_for(ToriRS_Features_OSRS());
}

/*
 * The era flag actually selects a mover.
 *
 * Under LostCity the distance is spent inside World_Cycle and
 * World_MoversAdvance is inert; under OSRS it is the other way round. Asserting
 * each mover is *dead* on the other era is the half that matters: a flag that
 * left both live would move every actor at double speed, and a walk at double
 * speed still looks like a walk until you measure it.
 */
/*
 * What a stopped walker does next -- the "boss is going down but still moving"
 * shape.
 *
 * When the server parks an actor (ToB's Bloat issues `npc_walk(npc_coord)` and
 * a sleep animation on the same tick) the client does not stop with it: the
 * animation is applied the tick it arrives, while the route queue still holds
 * whatever the model had not walked off yet. It glides through the first ticks
 * of the down.
 *
 * That residue is not a defect on its own -- it is the reference's own
 * equilibrium, and the arithmetic is fixed: 30 cycles at speed 4 covers 120 of
 * a tile's 128 units, so a walker that never pauses settles a little over a
 * tile behind and needs that tile back after it stops. What this pins is the
 * SIZE of it, because the clamp this port used to carry let the debt grow
 * without bound and turned a one-tile glide into a four-tile one.
 *
 * Identical under both movers by construction: the rungs that set the
 * equilibrium are the same on either clock.
 */
void
test_stop_settles_promptly(void)
{
    printf("TEST: a stopped walker settles within a tick or two\n");
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_LostCity(),
                                                 ToriRS_Features_OSRS() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        int pi = World_PlayerSpawn(world, 1, 0, 10, 40, idle);
        struct WorldEntity_Player* p = World_EntityPoolGet(&world->entities.player, pi);
        int settle = 0;
        int told;
        int lag;

        for( int t = 0; t < 40; t++ )
        {
            World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4);
            World_TestCycle(world, 30);
        }
        told = p->pathing.route_x[0];
        lag = told * 128 + 64 - (int)p->draw_position.x;

        /* Server has stopped issuing steps; count the ticks the model keeps
         * moving anyway. */
        for( int t = 0; t < 20; t++ )
        {
            int before = (int)p->draw_position.x;
            World_TestCycle(world, 30);
            if( (int)p->draw_position.x == before )
                break;
            settle++;
        }

        TEST_ASSERT(lag < 192, "a long walk leaves at most a tile and a half of debt");
        TEST_ASSERT(settle <= 2, "and it is paid off within two ticks of stopping");
        World_Free(world);
    }
}

void
test_mover_model_flag(void)
{
    printf("TEST: the era flag picks the mover\n");
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int classic_step = 0;

    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_LostCity());
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
        int start_x = (int)player->draw_position.x;

        World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4);
        World_MoversAdvance(world, 1.0f);
        TEST_ASSERT((int)player->draw_position.x == start_x,
                    "classic: the frame mover moves nothing");
        World_Cycle(world, 1);
        classic_step = (int)player->draw_position.x - start_x;
        TEST_ASSERT(classic_step > 0, "classic: the cycle mover is what walks");
        World_Free(world);
    }

    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
        int start_x = (int)player->draw_position.x;

        World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4);
        World_Cycle(world, 1);
        TEST_ASSERT((int)player->draw_position.x == start_x,
                    "modern: the cycle mover moves nothing");
        World_MoversAdvance(world, 1.0f);
        TEST_ASSERT((int)player->draw_position.x - start_x == classic_step,
                    "modern: a whole cycle of frame time covers exactly what a cycle did");
        /* And a fraction of one covers a fraction of it, which is the whole
         * point of the era: a frame is not a cycle. */
        World_MoversAdvance(world, 0.5f);
        TEST_ASSERT((int)player->draw_position.x - start_x == classic_step + classic_step / 2,
                    "modern: half a cycle of frame time is half a step");
        World_Free(world);
    }
}

/*
 * A spawned entity's first placement is a teleport even when the wire says
 * jump=0 and the destination is within 8 tiles (entity_facets.h `unplaced`).
 *
 * The LostCity servers add every npc and player with jump=0, and the port
 * spawns the new entity on the local player's tile; without the flag the
 * classic ≤8-tile rule in World_EntityPathingJump queued a WALK from the
 * spawn tile, so everything added within 8 tiles of the player appeared at
 * their feet and walked out. Negative control: clearing `.unplaced = 1` from
 * World_NpcSpawn makes the first assertion below read route_length == 1.
 */
void
test_spawned_entity_first_placement_snaps(void)
{
    printf("TEST: spawned entity's first placement snaps\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    /* npc: spawned on the local player's tile, placed 3,2 away with jump=0. */
    int ni = World_NpcSpawn(world, 2, 5, 0, 50, 50, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    TEST_ASSERT(npc->pathing.unplaced == 1, "spawn leaves the npc unplaced");
    World_NpcPathJump(world, ni, false, 53, 52);
    TEST_ASSERT(npc->pathing.route_length == 0, "first placement queued no walk");
    TEST_ASSERT(npc->pathing.route_x[0] == 53 && npc->pathing.route_z[0] == 52,
                "first placement set the route head");
    TEST_ASSERT(npc->grid_position.x == 53 && npc->grid_position.z == 52,
                "first placement moved the grid position");
    TEST_ASSERT(npc->draw_position.x == (uint32_t)(53 * 128 + 64) &&
                    npc->draw_position.z == (uint32_t)(52 * 128 + 64),
                "first placement moved the draw position");
    TEST_ASSERT(npc->pathing.unplaced == 0, "placement clears unplaced");

    /* The same op on a placed entity is the classic walk. */
    World_NpcPathJump(world, ni, false, 55, 52);
    TEST_ASSERT(npc->pathing.route_length == 1 && npc->pathing.route_x[0] == 55,
                "second non-jump placement within 8 tiles walks");

    /* A relative step is a placement too: it clears the flag and walks. */
    int stepped = World_NpcSpawn(world, 3, 5, 0, 50, 50, 1, idle);
    struct WorldEntity_NPC* stepped_npc = World_EntityPoolGet(&world->entities.npc, stepped);
    World_NpcPathPushStep(world, stepped, WORLD_PATHSTEP_WALK, 4);
    TEST_ASSERT(stepped_npc->pathing.unplaced == 0 && stepped_npc->pathing.route_length == 1,
                "a step places the entity and walks");

    /* player, through the collision-aware jump: the run-route smoothing must
     * not queue tiles ahead of a first placement. */
    int pi = World_PlayerSpawn(world, 1, 0, 50, 50, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    World_PlayerPathJumpCollisionAware(
        world, pi, world->collision_maps[0], false, 52, 51, WORLD_PATHSTEP_RUN);
    TEST_ASSERT(player->pathing.route_length == 0 && player->pathing.route_x[0] == 52 &&
                    player->pathing.route_z[0] == 51,
                "collision-aware first placement snaps");
    TEST_ASSERT(player->draw_position.x == (uint32_t)(52 * 128 + 64) &&
                    player->draw_position.fx == (float)(52 * 128 + 64),
                "collision-aware first placement moved both draw halves");

    World_Free(world);
}

/* A rebuild's window parks a mover whose tile is off the old
 * scene with its absolute tile kept; the swap places it from that tile, after
 * the shift -- which would otherwise have "unparked" a 255 to 255 - d. */
void
test_window_park_and_place(void)
{
    printf("TEST: window park, placed at the swap from the absolute tile\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int pi = World_PlayerSpawn(world, 1, 0, 60, 70, idle);
    int ni = World_NpcSpawn(world, 2, 5, 0, 20, 30, 1, idle);
    int gone = World_NpcSpawn(world, 3, 6, 0, 10, 10, 1, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    struct WorldEntity_NPC* far = World_EntityPoolGet(&world->entities.npc, gone);

    /* Old scene at 3152,3184; the window's new scene 8 tiles east and 192
     * north. The player teleports to 3213,3424, the npc stands at 3220,3430:
     * both off the old scene. A third npc is off both scenes. */
    player->view_placement.abs_x = 3213;
    player->view_placement.abs_z = 3424;
    player->view_placement.has_abs = 1;
    World_PlayerPark(world, pi);
    npc->view_placement.abs_x = 3220;
    npc->view_placement.abs_z = 3430;
    npc->view_placement.has_abs = 1;
    World_NpcPark(world, ni);
    far->view_placement.abs_x = 9000;
    far->view_placement.abs_z = 9000;
    far->view_placement.has_abs = 1;
    World_NpcPark(world, gone);
    TEST_ASSERT(player->view_placement.parked && player->pathing.route_x[0] == 255 &&
                    player->pathing.route_length == 0 && player->grid_position.x == 255,
                "the player is parked off the scene");
    TEST_ASSERT(player->draw_position.x == 255u * 128u + 64u, "its draw position is pinned there");

    /* The swap: the scene moves, then the parked are placed. */
    World_ShiftEntities(world, 8, 192);
    TEST_ASSERT(World_PlaceParked(world, 3160, 3376) == 2, "two placed, one still off the scene");
    TEST_ASSERT(!player->view_placement.parked && player->pathing.route_x[0] == 3213 - 3160 &&
                    player->pathing.route_z[0] == 3424 - 3376,
                "the player stands on its absolute tile in the new scene");
    TEST_ASSERT(player->draw_position.x == (uint32_t)((3213 - 3160) * 128 + 64), "and is drawn there");
    TEST_ASSERT(!npc->view_placement.parked && npc->pathing.route_x[0] == 3220 - 3160 &&
                    npc->pathing.route_z[0] == 3430 - 3376,
                "so does the npc");
    TEST_ASSERT(far->view_placement.parked && far->pathing.route_x[0] == 255 && far->pathing.route_z[0] == 255,
                "one off the new scene too stays parked, not unparked by the shift");
    World_Free(world);
}

/* An npc the server keeps tracking walks off the drawn scene with no rebuild
 * window open -- a current duck swimming ahead of the boat that follows it --
 * and the next rebuild puts it back on its absolute tile. */
void
test_place_walked_off_scene(void)
{
    printf("TEST: a mover that walked off the scene is placed by the rebuild\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 2, 5, 0, 20, 3, 1, idle);
    int on = World_NpcSpawn(world, 3, 6, 0, 40, 50, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    struct WorldEntity_NPC* kept = World_EntityPoolGet(&world->entities.npc, on);

    /* The scene at 2776,3344. The npc on 2796,3347 swims eight tiles south to
     * 2796,3339, five off the scene's south edge. */
    npc->view_placement.abs_x = 2796;
    npc->view_placement.abs_z = 3339;
    npc->view_placement.has_abs = 1;
    World_NpcPathJump(world, ni, true, 20, (uint8_t)(3 - 8));
    kept->view_placement.abs_x = 2816;
    kept->view_placement.abs_z = 3394;
    kept->view_placement.has_abs = 1;
    TEST_ASSERT(npc->pathing.route_z[0] == 251, "off the south edge its uint8 tile wraps");

    /* The boat's rebuild: the scene 40 tiles south, at 2776,3304. */
    World_ShiftEntities(world, 0, -40);
    TEST_ASSERT(World_PlaceParked(world, 2776, 3304) == 1, "the lost npc is placed, the other was not lost");
    TEST_ASSERT(npc->pathing.route_x[0] == 20 && npc->pathing.route_z[0] == 35,
                "it stands on its absolute tile in the new scene");
    TEST_ASSERT(npc->draw_position.z == (uint32_t)(35 * 128 + 64), "and is drawn there");
    TEST_ASSERT(kept->pathing.route_x[0] == 40 && kept->pathing.route_z[0] == 90, "the shift alone moved the other");
    World_Free(world);
}

/* REBUILD_NORMAL relocation (Client-TS rebuild handler): the scene base moved
 * by (dx, dz) tiles; kept entities shift by the negation, out-of-scene ones
 * park on tile 255, and projectiles/spotanims clear at scene build. */
void
test_rebuild_shift(void)
{
    printf("TEST: rebuild shift\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    int pi = World_PlayerSpawn(world, 1, 0, 60, 70, idle);
    int ni = World_NpcSpawn(world, 2, 5, 0, 20, 30, 1, idle);
    int near_ni = World_NpcSpawn(world, 3, 6, 0, 3, 90, 1, idle);
    char actions[5][32] = { "Take", "", "", "", "" };
    int oi = World_ObjStackAdd(world, 4, 50, 50, 0, 995, 1, "Coins", actions);
    int far_oi = World_ObjStackAdd(world, 5, 2, 2, 0, 995, 1, "Coins", actions);
    int pri = World_ProjectileSpawn(
        world, 6, 0, 0, 40, 40, 44, 44, 100, 0, 40, 0, 60, 45, 128, WORLD_PROJECTILE_TARGET_NONE, WORLD_PROJECTILE_TARGET_NONE);
    int si = World_SpotanimSpawn(world, 7, 0, 41 * 128, 41 * 128, 0, 0, 0, 100);
    TEST_ASSERT(pi >= 0 && ni >= 0 && near_ni >= 0 && oi >= 0 && far_oi >= 0 && pri >= 0 && si >= 0,
                "spawns");

    /* NPC exact-move (Actor fields shifted like players on rebuild). */
    World_NpcSetExactMove(world, ni, 22, 32, 24, 34, 0, 10, 2);
    World_LocChangePush(world, 0, 0, 50, 50, 100, 0, 0, 101, 1, 0, 0, -1);
    World_LocChangePush(world, 0, 0, 2, 2, 200, 0, 0, -1, 0, 0, 0, -1);
    TEST_ASSERT(world->loc_change_count == 2, "loc changes pushed");
    World_EventsClear(world);

    /* Base moved 8 tiles east, 16 north (a walk-driven recenter). */
    World_ShiftEntities(world, 8, 16);

    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
    TEST_ASSERT(player->pathing.route_x[0] == 52 && player->pathing.route_z[0] == 54,
                "player route shifted");
    TEST_ASSERT(player->grid_position.x == 52 && player->grid_position.z == 54,
                "player grid shifted");
    TEST_ASSERT(player->draw_position.x == (uint32_t)(52 * 128 + 64) &&
                    player->draw_position.z == (uint32_t)(54 * 128 + 64),
                "player draw shifted");
    /* The float half the frame mover integrates from moves with the integer
     * half (entity_facets.h invariant). Left at the old base, the entity's
     * first step after the rebuild measured as a whole-zone jump and snapped. */
    TEST_ASSERT(player->draw_position.fx == (float)player->draw_position.x &&
                    player->draw_position.fz == (float)player->draw_position.z,
                "player float draw position shifted with the integer one");

    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    TEST_ASSERT(npc->pathing.route_x[0] == 12 && npc->pathing.route_z[0] == 14, "npc shifted");
    TEST_ASSERT(npc->exact_move.start_x == 14 && npc->exact_move.start_z == 16,
                "npc exact-move start shifted");
    TEST_ASSERT(npc->exact_move.end_x == 16 && npc->exact_move.end_z == 18,
                "npc exact-move end shifted");

    /* 3 - 8 < 0: parked out-of-scene, still tracked, route dropped. */
    struct WorldEntity_NPC* parked = World_EntityPoolGet(&world->entities.npc, near_ni);
    TEST_ASSERT(World_EntityPoolIsActive(&world->entities.npc, near_ni), "parked npc kept");
    TEST_ASSERT(parked->draw_position.fx == (float)parked->draw_position.x &&
                    parked->draw_position.fz == (float)parked->draw_position.z,
                "parked float draw position pinned with the integer one");
    TEST_ASSERT(parked->pathing.route_x[0] == 255 && parked->pathing.route_length == 0,
                "parked npc out of scene");

    struct WorldEntity_ObjStack* stack = World_EntityPoolGet(&world->entities.obj_stack, oi);
    TEST_ASSERT(stack->grid_position.x == 42 && stack->grid_position.z == 34, "stack shifted");
    struct WorldEntity_ObjStack* far_stack = World_EntityPoolGet(&world->entities.obj_stack, far_oi);
    TEST_ASSERT(far_stack->grid_position.x == 255, "far stack parked for deletion");

    /* Loc-change list: in-scene entry shifts; out-of-scene entry unlinks. */
    TEST_ASSERT(world->loc_change_count == 1, "out-of-scene loc change unlinked");
    TEST_ASSERT(world->loc_changes[0].x == 42 && world->loc_changes[0].z == 34,
                "loc change shifted");
    TEST_ASSERT(world->loc_changes[0].new_type == 101, "loc change payload kept");

    /* mapBuild parity: projectiles + spotanims die with the old scene. */
    World_ClearProjectilesAndSpotanims(world);
    TEST_ASSERT(World_TestPoolIterateCount(&world->entities.projectile) == 0, "projectiles gone");
    TEST_ASSERT(World_TestPoolIterateCount(&world->entities.spotanim) == 0, "spotanims gone");
    TEST_ASSERT(World_TestDrainRemovedEvents(world) == 2, "transient removal events");

    /* Movers survive the scene reset itself; scenery records do not (their
     * static elements are freed + reallocated by the builder). Loc-change
     * records also survive (Client-TS locChanges). */
    int sceneryidx =
        World_SceneryRegister(world, SceneryElement_Slot(70), 70, 900, 4, 5, 0, 1, 1, 0, 0, 0, "Door", actions, 1);
    TEST_ASSERT(sceneryidx >= 0, "scenery register");
    int loc_kept = world->loc_change_count;
    World_ResetScene(world, 51, 52, 104);
    TEST_ASSERT(World_TestPoolIterateCount(&world->entities.scenery) == 0, "scenery pool reset");
    TEST_ASSERT(World_TestPoolIterateCount(&world->entities.player) == 1, "players kept");
    TEST_ASSERT(World_TestPoolIterateCount(&world->entities.npc) == 2, "npcs kept");
    TEST_ASSERT(World_TestPoolIterateCount(&world->entities.obj_stack) == 2, "stacks kept");
    TEST_ASSERT(world->loc_change_count == loc_kept, "loc changes survive reset");
    TEST_ASSERT(world->_base_tile_x == (51 - 6) * 8 && world->_base_tile_z == (52 - 6) * 8,
                "zone-centred base");

    World_Free(world);
}

void
test_loc_changes_take_standing(void)
{
    printf("TEST: loc changes taken for a rebuild\n");

    struct World* world = World_TestMakeReady(104);
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    char ops[5][32] = { "", "Pick", "", "", "" };
    struct World_LocChange out[WORLD_LOC_CHANGE_MAX];

    /* A herb patch growing: three changes on one key, each remembering what
     * it replaced. The map's loc is the first record's old. */
    World_LocChangePushOps(world, 3, 2, 46, 53, 100, 3, 10, 101, 3, 10, 0, -1, 0x1f, none);
    World_LocChangePushOps(world, 3, 2, 46, 53, 101, 3, 10, 102, 3, 10, 0, -1, 0x1f, none);
    World_LocChangePushOps(world, 3, 2, 46, 53, 102, 3, 10, 103, 3, 10, 0, -1, 0x02, ops);
    /* Opened and shut again: back to the map's loc, nothing to re-place. */
    World_LocChangePush(world, 0, 0, 10, 10, 200, 1, 0, 201, 2, 0, 0, -1);
    World_LocChangePush(world, 0, 0, 10, 10, 201, 2, 0, 200, 1, 0, 0, -1);
    /* Deleted: the rebuild put it back, so the delete is re-placed. */
    World_LocChangePush(world, 0, 2, 20, 20, 300, 0, 10, -1, 0, 10, 0, -1);
    /* A countdown (LOC_MERGE): the deob unlinks it on a rebuild. */
    World_LocChangePush(world, 0, 2, 30, 30, 400, 0, 10, -1, 0, 10, 0, 5);

    int count = World_LocChangesTakeStanding(world, out, WORLD_LOC_CHANGE_MAX);
    TEST_ASSERT(count == 2, "one entry per changed key, reverted and countdown keys dropped");
    TEST_ASSERT(world->loc_change_count == 0, "list emptied for the re-placed records");
    TEST_ASSERT(out[0].x == 46 && out[0].z == 53 && out[0].new_type == 103,
                "latest growth stage stands");
    TEST_ASSERT(out[0].old_type == 100, "old is the map's loc, from the oldest record");
    TEST_ASSERT(out[0].op_flags == 0x02 && strcmp(out[0].ops[1], "Pick") == 0,
                "the latest placement's menu rides along");
    TEST_ASSERT(out[1].x == 20 && out[1].new_type == -1 && out[1].old_type == 300,
                "a delete is re-placed");

    /* A zone the server re-sends every tick (an instance's corner locs): one
     * record for the key however often it changes, old the map's, new the
     * last -- and room for the next key. A record per change filled the list
     * in 64 ticks, and every change after that reached the scene and not the
     * list, so a rebuild re-placed a stale loc. */
    {
        int const changes = 4 * WORLD_LOC_CHANGE_MAX + 1;

        for( int i = 0; i < changes; i++ )
            World_LocChangePush(
                world, 1, 2, 60, 70, i == 0 ? 500 : 600 + (i - 1) % 4, 0, 10, 600 + i % 4, 0, 10,
                0, -1);
        World_LocChangePush(world, 1, 2, 61, 70, 501, 0, 10, 700, 0, 10, 0, -1);
        TEST_ASSERT(world->loc_change_count == 2, "a re-sent key keeps one record");
        count = World_LocChangesTakeStanding(world, out, WORLD_LOC_CHANGE_MAX);
        TEST_ASSERT(count == 2, "both keys stand");
        TEST_ASSERT(out[0].x == 60 && out[0].old_type == 500 &&
                        out[0].new_type == 600 + (changes - 1) % 4,
                    "the re-sent key's last change stands over the map's loc");
        TEST_ASSERT(count == 2 && out[1].x == 61 && out[1].new_type == 700,
                    "a change after a thousand others is still recorded");
    }

    World_Free(world);
}

void
test_obj_raise(void)
{
    printf("TEST: obj raise map\n");

    struct World* world = World_TestMakeReady(104);

    TEST_ASSERT(World_ObjRaiseGet(world, 10, 20, 0) == 0, "fresh tile is flat");
    World_ObjRaiseSetMax(world, 10, 20, 0, 128);
    TEST_ASSERT(World_ObjRaiseGet(world, 10, 20, 0) == 128, "set raise");
    World_ObjRaiseSetMax(world, 10, 20, 0, 64);
    TEST_ASSERT(World_ObjRaiseGet(world, 10, 20, 0) == 128, "set_max keeps larger");
    World_ObjRaiseSetMax(world, 10, 20, 0, 200);
    TEST_ASSERT(World_ObjRaiseGet(world, 10, 20, 0) == 200, "set_max takes larger");
    World_ObjRaiseSetMax(world, 10, 20, 1, 50);
    TEST_ASSERT(World_ObjRaiseGet(world, 10, 20, 0) == 200, "level 0 unchanged");
    TEST_ASSERT(World_ObjRaiseGet(world, 10, 20, 1) == 50, "level 1 independent");
    TEST_ASSERT(World_ObjRaiseGet(world, -1, 0, 0) == 0, "OOB is flat");

    World_Free(world);
}

/* An exact move still in flight across a far teleport (seam27
 * client_exactmove_guard). The rebuild shift sends the move's tiles to the
 * 255 out-of-scene sentinel; the teleport puts route[0] at the destination;
 * the next cycle's exact mover then sets the draw position between two 255
 * tiles, ~32704 fine, off the map (gray viewport, empty minimap). rev-239
 * class106.method3620 (called after the move by method3586) drops the exact
 * move and snaps to route[0] for ANY actor outside 128..(scene-1)<<7, and for
 * the LOCAL player outside 1536..11776 (the same pair is LostCity Client.ts
 * moveEntity). */
void
test_exact_move_across_far_teleport(void)
{
    printf("TEST: exact move in flight across a far teleport\n");

    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    const int dest = 50 * 128 + 64;

    /* The local player: dropped at the destination, no glide. */
    {
        struct World* world = World_TestMakeReady(104);
        world->local_pid = 7;
        int pi = World_PlayerSpawn(world, 1, 0, 60, 70, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
        World_PlayerSetServerPid(world, pi, 7);
        int ni = World_NpcSpawn(world, 2, 5, 0, 61, 70, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

        /* A rope swing: in its start -> end window for the next 40 cycles. */
        World_PlayerSetExactMove(world, pi, 60, 70, 62, 70, 40, 2, 1);
        World_NpcSetExactMove(world, ni, 61, 70, 63, 70, 40, 2, 1);
        for( int c = 0; c < 5; c++ )
            World_Cycle(world, 1);
        TEST_ASSERT(player->exact_move.move_start != 0, "the swing is in flight before the teleport");
        TEST_ASSERT(player->draw_position.x > (uint32_t)(60 * 128 + 64),
                    "the swing moved the player before the teleport");

        /* The far teleport: the rebuild parks the move's tiles, then the jump. */
        World_ShiftEntities(world, 64, 0);
        TEST_ASSERT(player->exact_move.start_x == 255 && player->exact_move.end_x == 255,
                    "the rebuild parked the swing's tiles on the out-of-scene sentinel");
        World_PlayerPathJump(world, pi, true, 50, 50);
        World_NpcPathJump(world, ni, true, 50, 52);

        for( int c = 0; c < 45; c++ )
        {
            World_Cycle(world, 1);
            if( player->draw_position.x != (uint32_t)dest ||
                player->draw_position.z != (uint32_t)dest )
                break;
        }
        TEST_ASSERT(player->draw_position.x == (uint32_t)dest &&
                        player->draw_position.z == (uint32_t)dest,
                    "the local player stays on the destination tile (no glide off the map)");
        TEST_ASSERT(player->draw_position.fx == (float)dest && player->draw_position.fz == (float)dest,
                    "both halves of the draw position were snapped");
        TEST_ASSERT(player->exact_move.move_start == 0, "the local player's exact move was dropped (start)");
        TEST_ASSERT(player->exact_move.move_end == 0, "the local player's exact move was dropped (end)");
        TEST_ASSERT(npc->exact_move.move_start == 0 && npc->exact_move.move_end == 0,
                    "an npc driven off the scene has its exact move dropped too");
        TEST_ASSERT(npc->draw_position.x == (uint32_t)dest &&
                        npc->draw_position.z == (uint32_t)(52 * 128 + 64),
                    "an npc driven off the scene snaps to its route[0]");
        World_Free(world);
    }

    /* The 1536..11776 band is the local player's alone: a remote player whose
     * exact move ends 5 tiles from the scene edge still glides there. The
     * local player's glide is cut the cycle it crosses into the band, and it
     * snaps to route[0] -- which the exact move itself set to its END tile
     * (class95.method3132 -> Statics.method1301), so the reference drops it
     * on the end tile at once instead of gliding through the band. That tile
     * is inside the band; the band only forbids the glide, it does not keep
     * the player out (keeping the player away from the edge is the server's
     * rebuild, and there is no server here). */
    {
        struct World* world = World_TestMakeReady(104);
        world->local_pid = 7;
        int lp = World_PlayerSpawn(world, 1, 0, 14, 40, idle);
        struct WorldEntity_Player* local = World_EntityPoolGet(&world->entities.player, lp);
        World_PlayerSetServerPid(world, lp, 7);
        int rp = World_PlayerSpawn(world, 2, 0, 14, 60, idle);
        struct WorldEntity_Player* remote = World_EntityPoolGet(&world->entities.player, rp);
        World_PlayerSetServerPid(world, rp, 8);

        World_PlayerSetExactMove(world, lp, 14, 40, 5, 40, 20, 0, 3);
        World_PlayerSetExactMove(world, rp, 14, 60, 5, 60, 20, 0, 3);
        /* One cycle per call: World_Cycle advances the clock by the whole
         * count before it steps, so a 25-cycle call would skip the window. */
        uint32_t const end_fine = (uint32_t)(5 * 128 + 64);
        int cut_cycle = -1;
        for( int c = 0; c < 25; c++ )
        {
            World_Cycle(world, 1);
            if( local->draw_position.x < 1536u && cut_cycle < 0 )
            {
                cut_cycle = c;
                TEST_ASSERT(remote->draw_position.x > end_fine,
                            "the local glide is cut while the remote one is still in flight");
            }
            TEST_ASSERT(local->draw_position.x >= 1536u || local->draw_position.x == end_fine,
                        "inside the 12-tile edge band the local player stands only on route[0], "
                        "the move's end tile, never mid-glide");
        }
        TEST_ASSERT(cut_cycle >= 0 && cut_cycle < 19,
                    "the local player's glide was cut at the band, before its window closed");
        TEST_ASSERT(remote->draw_position.x == end_fine,
                    "a remote player's exact move reaches the edge band");
        TEST_ASSERT(local->exact_move.move_start == 0,
                    "the local player's exact move was dropped at the edge band");
        World_Free(world);
    }
}

/*
 * A cold seq is judged by its OWN priority, not the default.
 *
 * Verzik's throne exit (tob_verzik.rs2 ~tob_verzik_transit_tick): 8111, the
 * dismount on her P1 rig 1796 at forcedpriority 11, is still playing when the
 * same packet retypes her to 8371 (rig 1808) and sends 8112 (also priority 11).
 * 8112 had never played, so its record was not resident and the seq source
 * answered the default priority 5: 5 < 11, the seq was refused, and 8111 went on
 * posing the new model on the wrong rig -- held on its last frame
 * (framestep=1) for the whole flight. The request now waits for its record.
 */
static int g_parked_seq_resident;

static int
test_parked_priority(void* userdata, int seq_id)
{
    (void)userdata;
    if( seq_id == 8112 && !g_parked_seq_resident )
        return -1; /* not loaded yet: the source has no priority to give */
    return seq_id == 8114 ? 6 : 11;
}

static int
test_parked_frame_count(void* userdata, int seq_id)
{
    (void)userdata;
    (void)seq_id;
    return 26;
}

void
test_cold_seq_is_parked_not_refused(void)
{
    printf("TEST: a cold seq waits for its own priority instead of losing on the default\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    struct World_TestSeqFns seq = {
        .userdata = NULL,
        .frame_count = test_parked_frame_count,
        .priority = test_parked_priority,
    };
    /* Attached: a seq with no row is one still loading. 8112 and 8113 have
     * none until they "land". */
    World_SeqTableAttach(world);
    g_parked_seq_resident = 0;
    for( size_t i = 0; i < sizeof(World_TestSeqIds) / sizeof(World_TestSeqIds[0]); i++ )
    {
        if( World_TestSeqIds[i] != 8112 && World_TestSeqIds[i] != 8113 )
            World_TestSeqFillOne(world, &seq, World_TestSeqIds[i]);
    }

    int ni = World_NpcSpawn(world, 7, 8370, 0, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    World_NpcSetPrimaryAnimation(world, ni, 8111, 0);
    TEST_ASSERT(npc->animation.primary.anim_id == 8111, "the dismount plays");
    World_Cycle(world, 1);

    World_NpcSetPrimaryAnimation(world, ni, 8112, 0);
    TEST_ASSERT(npc->animation.primary.anim_id == 8111,
                "a seq whose record is not in yet is not judged on arrival");
    TEST_ASSERT(npc->animation.pending_set && npc->animation.pending_anim_id == 8112,
                "it is parked rather than refused");
    World_Cycle(world, 1);
    TEST_ASSERT(npc->animation.primary.anim_id == 8111 && npc->animation.pending_set,
                "and stays parked while its record is still loading");

    g_parked_seq_resident = 1;
    World_TestSeqFillOne(world, &seq, 8112);
    World_Cycle(world, 1);
    TEST_ASSERT(npc->animation.primary.anim_id == 8112,
                "the cycle its record lands, its priority 11 >= 8111's 11 takes the track");
    TEST_ASSERT(!npc->animation.pending_set, "and nothing stays parked");

    /* A cancel clears a parked request as well as the playing one (8113,
     * another seq not in yet: 8112's row, once in, stays). */
    World_NpcSetPrimaryAnimation(world, ni, 8111, 0);
    World_NpcSetPrimaryAnimation(world, ni, 8113, 0);
    World_NpcSetPrimaryAnimation(world, ni, -1, 0);
    TEST_ASSERT(npc->animation.primary.anim_id == (int32_t)-1 && !npc->animation.pending_set,
                "npc_anim(null) cancels the parked seq too");
    World_TestSeqFillOne(world, &seq, 8113);
    World_Cycle(world, 1);
    TEST_ASSERT(npc->animation.primary.anim_id == (int32_t)-1,
                "and the cancelled seq does not come back when its record lands");

    World_Free(world);
}

/*
 * A seq re-sent while it is already playing obeys its replyMode, and only it.
 *
 * The deob's SEQUENCE block (Statics.method7179) on a matching id: mode 1
 * restarts, mode 2 resets the loop count, and every mode returns there. Ours
 * handled 1 and 2 and let mode 0 fall through to the new-seq path, which
 * restarted it. Ocellus' phase-1 charge (14809: replyMode 0, frameStep 60 over
 * 120 frames) is re-sent every 2 ticks for 14 ticks, and replayed its opening
 * on each instead of looping its second half.
 */
static int
test_reply_mode(void* userdata, int seq_id)
{
    (void)userdata;
    return seq_id - 9000; /* 9000: mode 0, 9001: mode 1, 9002: mode 2 */
}

static int
test_reply_priority(void* userdata, int seq_id)
{
    (void)userdata;
    (void)seq_id;
    return 5;
}

static int
test_reply_frame_count(void* userdata, int seq_id)
{
    (void)userdata;
    (void)seq_id;
    return 120;
}

static int
test_reply_frame_step(void* userdata, int seq_id)
{
    (void)userdata;
    (void)seq_id;
    return 60;
}

void
test_resent_seq_obeys_its_reply_mode(void)
{
    printf("TEST: a seq re-sent while playing follows its replyMode (0 plays on)\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    struct World_TestSeqFns seq = {
        .userdata = NULL,
        .frame_count = test_reply_frame_count,
        .frame_step = test_reply_frame_step,
        .priority = test_reply_priority,
        .duplicate_behavior = test_reply_mode,
    };
    World_TestSeqFill(world, &seq);

    int ni = World_NpcSpawn(world, 7, 8370, 0, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    World_NpcSetPrimaryAnimation(world, ni, 9000, 0);
    World_Cycle(world, 150);
    int frame = npc->animation.primary.frame;
    int loop = npc->animation.primary.loop;
    TEST_ASSERT(frame >= 60 && loop == 1, "mode 0 looped back onto frame 60 once");
    World_NpcSetPrimaryAnimation(world, ni, 9000, 0);
    TEST_ASSERT(npc->animation.primary.anim_id == 9000, "still the same seq");
    TEST_ASSERT(npc->animation.primary.frame == frame, "mode 0: the re-send leaves the frame");
    TEST_ASSERT(npc->animation.primary.loop == loop, "mode 0: and the loop count");

    World_NpcSetPrimaryAnimation(world, ni, 9002, 0);
    World_Cycle(world, 150);
    frame = npc->animation.primary.frame;
    World_NpcSetPrimaryAnimation(world, ni, 9002, 0);
    TEST_ASSERT(npc->animation.primary.frame == frame && npc->animation.primary.loop == 0,
                "mode 2: the frame kept, the loop count reset");

    World_NpcSetPrimaryAnimation(world, ni, 9001, 0);
    World_Cycle(world, 150);
    World_NpcSetPrimaryAnimation(world, ni, 9001, 0);
    TEST_ASSERT(npc->animation.primary.frame == 0 && npc->animation.primary.loop == 0,
                "mode 1: restarted");

    World_Free(world);
}

/*
 * An action animation puts the readyanim back on its loop point.
 *
 * The readyanim free-runs underneath an action animation -- it has to, its
 * frame sounds keep playing -- and it is not drawn while the action covers it.
 * Which frame it resumes on is therefore free, and the animation data says what
 * it should be: an attack clip is authored as a departure from the ready loop
 * and back, so its first frame IS the ready loop's first frame. Xarpus proves
 * it in the rev-239 cache -- seq 8059 frame 0 poses model 35383 identically to
 * seq 8058 frame 0, and 8058 runs 120 cycles, exactly his four-tick attack
 * cadence -- and before this rule his spit cut in at ready frame 39 of 52 on
 * every spit of the fight.
 *
 * The walk case is the one that must NOT reset: a walk animation is blended
 * with the action rather than hidden by it, so restarting it would stutter the
 * gait mid-stride.
 */
void
test_action_anim_restarts_the_readyanim(void)
{
    printf("TEST: an action animation restarts the readyanim under it\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 7, 1234, 1, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    /* The ready loop, mid-cycle -- where free-running leaves it. */
    npc->animation.secondary.anim_id = (int32_t)idle.readyanim;
    npc->animation.secondary.frame = 39;
    npc->animation.secondary.cycle = 2;
    npc->animation.secondary.loop = 1;

    World_NpcSetPrimaryAnimation(world, ni, 8059, 0);
    TEST_ASSERT(npc->animation.primary.anim_id == 8059, "the action animation lands");
    TEST_ASSERT(npc->animation.secondary.anim_id == (int32_t)idle.readyanim,
                "and does not disturb which sequence the ready track holds");
    TEST_ASSERT(npc->animation.secondary.frame == 0 && npc->animation.secondary.cycle == 0 &&
                    npc->animation.secondary.loop == 0,
                "but puts it back on its loop point, which is where 8059 starts from");

    /* A walk animation is drawn WITH the action (the walkmerge blend), so the
     * same call must leave it exactly where it was. */
    npc->animation.secondary.anim_id = (int32_t)idle.walkanim;
    npc->animation.secondary.frame = 7;
    npc->animation.secondary.cycle = 1;
    World_NpcSetPrimaryAnimation(world, ni, 8060, 0);
    TEST_ASSERT(npc->animation.secondary.frame == 7 && npc->animation.secondary.cycle == 1,
                "a walk animation keeps its stride under an action animation");

    /* A DELAYED action leaves the readyanim on screen until the delay expires,
     * so resetting it now would be a visible jump rather than a hidden one. */
    npc->animation.secondary.anim_id = (int32_t)idle.readyanim;
    npc->animation.secondary.frame = 39;
    npc->animation.secondary.cycle = 2;
    World_NpcSetPrimaryAnimation(world, ni, 8061, 4);
    TEST_ASSERT(npc->animation.secondary.frame == 39 && npc->animation.secondary.cycle == 2,
                "a delayed action leaves the visible readyanim alone");

    World_Free(world);
}

/*
 * ...and the far end of the same seam: the action animation hands BACK to the
 * readyanim's loop point when it finishes.
 *
 * The two halves have to agree. An attack clip is authored to leave the ready
 * loop at frame 0 and return to it, so if only the entry is locked the creature
 * enters the swing seamlessly and jump-cuts out of it. Xarpus is the
 * measurement: seq 8059 descends out of the spit at ~73 authored units per
 * frame (its last three frames top out at -1045, -972, -900), seq 8058 frame 0
 * tops out at -825 and continues that descent, and the free-running readyanim
 * was instead revealed at frame 26 (-1095) -- 195 units of upward snap, against
 * the direction he was moving.
 *
 * This is the reference's own restart (deob Statics ~40139) minus its NpcType
 * opcode-130 gate; see the comment on the branch in world_cycle.c for why the
 * flag is the wrong instrument for the question.
 */
static int
seq_test_frame_count(void* userdata, int seq_id)
{
    (void)userdata;
    /* The action is three frames; the readyanim is long enough that a
     * free-running track would still be mid-loop when the action ends. */
    return seq_id == 8059 ? 3 : 52;
}

static int
seq_test_frame_duration(void* userdata, int seq_id, int frame)
{
    (void)userdata;
    (void)seq_id;
    (void)frame;
    return 1;
}

static int
seq_test_max_loops(void* userdata, int seq_id)
{
    (void)userdata;
    /* One pass, so the action FINISHES rather than looping. */
    return seq_id == 8059 ? 1 : 99;
}

void
test_action_anim_hands_back_to_the_readyanim_loop_point(void)
{
    printf("TEST: a finished action animation hands back to the readyanim loop point\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 7, 1234, 1, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    {
        struct World_TestSeqFns fns = { .frame_count = seq_test_frame_count, .frame_duration = seq_test_frame_duration, .max_loops = seq_test_max_loops };
        World_TestSeqFill(world, &fns);
    }

    npc->animation.secondary.anim_id = (int32_t)idle.readyanim;
    World_NpcSetPrimaryAnimation(world, ni, 8059, 0);
    TEST_ASSERT(npc->animation.secondary.frame == 0,
                "the entry half put the ready track on its loop point");

    /* Step until the action runs out. The ready track free-runs underneath it
     * the whole way -- that is what leaves it somewhere arbitrary. */
    for( int i = 0; i < 8 && npc->animation.primary.anim_id != (int32_t)-1; i++ )
        World_Cycle(world, 1);

    TEST_ASSERT(npc->animation.primary.anim_id == (int32_t)-1,
                "the action animation finished");
    TEST_ASSERT(npc->animation.secondary.anim_id == (int32_t)idle.readyanim,
                "the ready track is still the one holding the readyanim");
    TEST_ASSERT(npc->animation.secondary.frame == 0 && npc->animation.secondary.cycle == 0 &&
                    npc->animation.secondary.loop == 0,
                "and it is revealed at the loop point, not where free-running left it");

    World_Free(world);
}

/*
 * An entity graphic whose assets arrive late plays from its first frame.
 *
 * The spot's clock used to tick through the load, and the first cycle the seq
 * resolved spent the whole stall in one go: a graphic that took longer to load
 * than its seq lasts expired on the cycle it became drawable and was never
 * seen. That is the Ice Barrage "fizzle" on a cold model. The fix holds the
 * clock while the seq source says not-yet (-1), so frame 0 is the first frame
 * the app is ever asked to combine.
 */
static int g_spot_test_resident;

static int
spot_test_spotanim_seq(void* userdata, int spotanim_id)
{
    (void)userdata;
    /* 85 stands for a graphic with no seq: resolved, nothing to play. */
    if( spotanim_id == 85 )
        return g_spot_test_resident ? WORLD_SPOTANIM_SEQ_NONE : -1;
    return g_spot_test_resident ? 900 : -1;
}

static int
spot_test_frame_count(void* userdata, int seq_id)
{
    (void)userdata;
    return seq_id == 900 ? 4 : 0;
}

static int
spot_test_frame_duration(void* userdata, int seq_id, int frame)
{
    (void)userdata;
    (void)seq_id;
    (void)frame;
    return 2;
}

/* What the App's sync does before a cycle: answer every spotanim the world
 * is waiting on, once the test says the graphic is drawable. */
static void
spot_test_land(struct World* world)
{
    int const* ids;
    int n = World_SeqTableSpotanimPending(world, &ids);

    if( !g_spot_test_resident )
        return;
    for( int i = n - 1; i >= 0; i-- )
    {
        int id = ids[i];
        World_SeqTableSetSpotanim(world, id, spot_test_spotanim_seq(NULL, id));
        n = World_SeqTableSpotanimPending(world, &ids);
    }
}

static void
spot_test_cycle(struct World* world, int cycles)
{
    for( int i = 0; i < cycles; i++ )
    {
        spot_test_land(world);
        World_Cycle(world, 1);
    }
}

void
test_entity_spotanim_holds_until_resident(void)
{
    printf("TEST: an entity graphic that loads late still plays from frame 0\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 7, 1234, 1, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    World_SeqTableAttach(world);
    {
        struct World_TestSeqFns fns = { .frame_count = spot_test_frame_count, .frame_duration = spot_test_frame_duration };
        World_TestSeqFill(world, &fns);
    }

    g_spot_test_resident = 0;
    World_NpcSetSpotanim(world, ni, 0, 369, 0, 5, false);
    /* Far longer than the seq's 8 cycles, delay included. */
    for( int i = 0; i < 40; i++ )
        spot_test_cycle(world, 1);
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 0)->id == 369, "a graphic still loading is not expired");
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 0)->frame == 0, "and it waits on frame 0");

    g_spot_test_resident = 1;
    spot_test_cycle(world, 1);
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 0)->id == 369, "the cycle it lands it is still playing");
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 0)->frame == 0, "from its first frame, not the stall's");

    for( int i = 0; i < 8 && World_EntitySpotanimInSlot(&npc->spotanims, 0)->id != -1; i++ )
        spot_test_cycle(world, 1);
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 0)->id == -1, "and it ends after playing its frames once");

    World_Free(world);
}

/*
 * A rev-241 looping graphic (the spotanim block's loop byte) replays until its
 * slot is sent again. Moia's binders hold their empower glow this way for a
 * chant's whole countdown (RSProx 4314/4315 `loop=true`), sent once.
 */
void
test_entity_spotanim_loop_replays_until_replaced(void)
{
    printf("TEST: a looping entity graphic replays until its slot is replaced\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 7, 1234, 1, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    World_SeqTableAttach(world);
    {
        struct World_TestSeqFns fns = { .frame_count = spot_test_frame_count, .frame_duration = spot_test_frame_duration };
        World_TestSeqFill(world, &fns);
    }
    g_spot_test_resident = 1;

    World_NpcSetSpotanim(world, ni, 5, 4223, 0, 0, true);
    /* Five times the seq's 8 cycles. */
    int restarts = 0;
    int last = 0;
    for( int i = 0; i < 40; i++ )
    {
        spot_test_cycle(world, 1);
        if( World_EntitySpotanimInSlot(&npc->spotanims, 5)->frame < last )
            restarts++;
        last = World_EntitySpotanimInSlot(&npc->spotanims, 5)->frame;
    }
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 5)->id == 4223,
                "a looping graphic is still up after five of its lengths");
    TEST_ASSERT(restarts >= 4, "and it went back to frame 0 each time its seq ended");

    World_NpcSetSpotanim(world, ni, 5, -1, 0, 0, true);
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 5)->id == -1,
                "the slot sent again with no graphic ends it");

    World_Free(world);
}

/*
 * A player's graphic replaces only its own slot.
 *
 * Jagex sends the ToA Kephri dung marker in slot 0 and the raider's arrow
 * launch in slot 1 (RSProx 1852, one block). With one graphic per player the
 * launch replaced the marker, and the raider never saw the flies.
 */
void
test_player_spotanim_slots(void)
{
    printf("TEST: a player graphic in slot 1 leaves slot 0's playing\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int pi = World_PlayerSpawn(world, 1, 0, 20, 20, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

    World_SeqTableAttach(world);
    {
        struct World_TestSeqFns fns = { .frame_count = spot_test_frame_count, .frame_duration = spot_test_frame_duration };
        World_TestSeqFill(world, &fns);
    }
    g_spot_test_resident = 1;

    World_PlayerSetSpotanim(world, pi, 0, 2146, 0, 0, false);
    spot_test_cycle(world, 1);
    World_PlayerSetSpotanim(world, pi, 1, 24, 96, 0, false);
    spot_test_cycle(world, 1);
    TEST_ASSERT(World_EntitySpotanimInSlot(&player->spotanims, 0)->id == 2146, "the slot-0 marker is still up");
    TEST_ASSERT(World_EntitySpotanimInSlot(&player->spotanims, 1)->id == 24, "the slot-1 launch plays beside it");

    World_PlayerSetSpotanim(world, pi, 0, 245, 124, 0, false);
    TEST_ASSERT(World_EntitySpotanimInSlot(&player->spotanims, 0)->id == 245, "a second slot-0 graphic replaces the first");
    TEST_ASSERT(World_EntitySpotanimInSlot(&player->spotanims, 1)->id == 24, "and leaves slot 1 alone");

    World_Free(world);
}

/*
 * A graphic that resolves to nothing to play retires the cycle it comes due.
 *
 * The reference unlinks a spot whose seq is not valid on its first due cycle.
 * Ours waited for frames that would never come, so the entity carried a dead
 * graphic -- and the app a combine entry -- until it despawned. Loading is
 * still a wait: only the resolved answer retires it.
 */
void
test_entity_spotanim_without_a_seq_retires(void)
{
    printf("TEST: an entity graphic with nothing to play retires when due\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 7, 1234, 1, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    World_SeqTableAttach(world);
    {
        struct World_TestSeqFns fns = { .frame_count = spot_test_frame_count, .frame_duration = spot_test_frame_duration };
        World_TestSeqFill(world, &fns);
    }

    g_spot_test_resident = 0;
    World_NpcSetSpotanim(world, ni, 0, 85, 0, 2, false);
    for( int i = 0; i < 10; i++ )
        spot_test_cycle(world, 1);
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 0)->id == 85, "still loading: it waits");

    g_spot_test_resident = 1;
    spot_test_cycle(world, 1);
    TEST_ASSERT(World_EntitySpotanimInSlot(&npc->spotanims, 0)->id == -1, "resolved to nothing: retired on that cycle");

    World_Free(world);
}

/*
 * A transmog keeps whatever one-shot is already playing.
 *
 * `Client.ts`'s CHANGETYPE branch writes type, size, turnspeed, the four walk
 * anims and readyanim and never touches `primaryAnim`; this pins that. The
 * clear that used to live in `World_NpcSetType` was silently fatal to any
 * animation issued on the same tick as a retype — which the wire makes the
 * ordinary case, since it writes the SEQUENCE block before the TRANSFORMATION
 * block of one packet. The Queen Black Dragon's return-to-sleep was the
 * visible casualty: content played her only death animation and retyped her to
 * her sleeping form together, and she snapped straight to the sleeping idle.
 */
/* SAILING: facing across the gunwale computes in the ROOT frame and applies
 * in the facer's own. A set with one hull stands in for the app's: view 7 is
 * a live, root-floating deck of no size and no pivot, so a rider at its deck
 * origin stands exactly at the hull's position -- put due EAST of tile
 * (20,30)'s centre by 10 tiles -- and the frame yaw is the hull's 512. */
static void
test_one_hull_set(
    struct World* world,
    struct WorldSet* set,
    struct WorldviewRegistry* views,
    struct Wevs* wevs,
    struct WevConfig* config)
{
    memset(views, 0, sizeof(*views));
    memset(wevs, 0, sizeof(*wevs));
    memset(config, 0, sizeof(*config));
    views->views[7].live = true;
    wevs->wevs[7].live = true;
    wevs->wevs[7].parent_view_id = WORLDVIEW_ROOT;
    wevs->wevs[7].config = config;
    wevs->wevs[7].x = ((20 + 10) * 128 + 64) + (world->_base_tile_x << 7);
    wevs->wevs[7].z = (30 * 128 + 64) + (world->_base_tile_z << 7);
    wevs->wevs[7].angle = 512;
    set->root = world;
    set->views = views;
    set->wevs = wevs;
    World_SetWorldSet(world, set);
}

void
test_entity_face_across_frames(void)
{
    printf("TEST: facing across the hull frame (rider vs shore target)\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    int ni = World_NpcSpawn(world, 2, 900, 0, 20, 30, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    int pi = World_PlayerSpawn(world, 1, 0, 4, 4, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

    World_NpcSetServerSlot(world, ni, 900);
    World_PlayerSetServerPid(world, pi, 7);
    struct WorldSet set;
    struct WorldviewRegistry views;
    struct Wevs wevs;
    struct WevConfig config;
    test_one_hull_set(world, &set, &views, &wevs, &config);

    /* The rider: deck-local coordinates, homed to view 7 — the hook projects
     * them due EAST of the npc, so the ROOT facing is due west (dst = self −
     * target = +east ⇒ yaw 1536, the same constant test_entity_face pins for
     * east-west), and the DECK-frame yaw the element must carry is that
     * minus the hull's 512. */
    player->view_placement.view_id = 7;
    player->view_placement.home_view = 7;
    player->view_placement.x = 0;
    player->view_placement.z = 0;
    World_PlayerFaceEntity(world, pi, 900);
    for( int t = 0; t < 64; t++ )
        World_TestCycle(world, 1);
    /* Self is EAST of the target, so the ROOT facing is due west — yaw 512
     * in the atan2(self−target) convention (the east-facing pin above is the
     * mirror, 1536) — and the DECK-frame yaw is that minus the hull's 512. */
    TEST_ASSERT(player->orientation.dst_yaw == ((512 - 512) & 0x7ff),
                "rider's element yaw is the root facing minus the hull yaw");

    /* A root facer in a set with a hull in it is untouched: identity frame. */
    player->view_placement.view_id = 0;
    player->view_placement.home_view = 0;
    World_PlayerPathJump(world, pi, true, 30, 30);
    World_PlayerFaceEntity(world, pi, 900);
    for( int t = 0; t < 64; t++ )
        World_TestCycle(world, 1);
    TEST_ASSERT(player->orientation.dst_yaw == 512,
                "a root facer keeps the plain root yaw");

    World_Free(world);
}

void
test_npc_retype_keeps_animation(void)
{
    printf("TEST: a transmog keeps a running animation\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    struct WorldEntityFacet_IdleAnimations sleeping = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 7, 1234, 1, 20, 20, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    sleeping.readyanim = 777;
    TEST_ASSERT(npc->base_npc_id == 1234, "spawn retains the server/base NPC type");

    World_NpcSetPrimaryAnimation(world, ni, 16742, 0);
    TEST_ASSERT(npc->animation.primary.anim_id == 16742, "the one-shot is armed");

    /* Two frames in, so a survivor is distinguishable from a restart. */
    npc->animation.primary.frame = 2;

    World_NpcSetType(world, ni, 4321, 5, &sleeping);
    TEST_ASSERT(npc->npc_id == 4321 && npc->size == 5, "the retype still lands");
    TEST_ASSERT(
        npc->base_npc_id == 1234,
        "a client-side child retype does not discard the server multiNpc wrapper");
    TEST_ASSERT(npc->idle_animations.readyanim == 777, "and swaps the idle set");
    TEST_ASSERT(npc->animation.primary.anim_id == 16742,
                "the running one-shot survives the retype");
    TEST_ASSERT(npc->animation.primary.frame == 2,
                "and keeps its place rather than restarting");

    World_Free(world);
}

/*
 * The placement menu a LOC_ADD_CHANGE_V2 dresses a spawned loc with.
 *
 * This is what makes one cache record behave like several. A door's loctype
 * ships "Open"; the zone change that swings it open spawns the open-door loc
 * and hands it a menu saying slot 0 is now "Close". Get it wrong and the door
 * offers both, or offers neither, or offers the right word on the wrong row --
 * and the row is what the click reports, so the last one sends the server an
 * op the player did not pick.
 *
 * Three rules, and each is only visible in a case the other two do not cover:
 * a slot the mask CLEARS is gone whatever either side calls it, a replacement
 * beats the loctype INCLUDING on a slot the loctype left empty, and `code` is
 * never touched because renaming a row must not move it.
 */

static void
set_action(struct WorldEntity_SceneryInfo* info, int slot, uint16_t code, char const* name)
{
    info->actions[slot].code = code;
    memset(info->actions[slot].name, 0, sizeof(info->actions[slot].name));
    snprintf(info->actions[slot].name, sizeof(info->actions[slot].name), "%s", name);
}

void
test_scenery_placement_ops(void)
{
    struct WorldEntity_SceneryInfo info;
    char const* replacements[5] = { "", "", "", "", "" };
    bool has_action = false;
    uint8_t overrides;

    printf("TEST: placement op menu\n");

    /* A loctype with two options of its own. */
    memset(&info, 0, sizeof(info));
    set_action(&info, 0, 11, "Open");
    set_action(&info, 1, 12, "Study");

    /* A menu that keeps both slots and renames neither: nothing moves, and
     * nothing is claimed as an override. */
    replacements[0] = "";
    replacements[1] = "";
    overrides = WorldEntity_SceneryApplyPlacementOps(&info, 0x03, replacements, &has_action);
    TEST_ASSERT(strcmp(info.actions[0].name, "Open") == 0, "a kept slot lost the loctype's label");
    TEST_ASSERT(strcmp(info.actions[1].name, "Study") == 0, "the second kept slot changed");
    TEST_ASSERT(
        overrides == 0x1c,
        "a menu that renames nothing should still claim the four slots it drops");
    TEST_ASSERT(has_action, "a loc with two options reported nothing to click");

    /* The mask says what the placement SPEAKS FOR, which is not the same as
     * what it changed: the three slots this menu drops are claimed too, because
     * the placement is the reason they are empty. Only a slot that is kept and
     * unnamed inherits, and those are the two that stay out of the mask. */

    /* A replacement wins over the loctype's own label, on its own slot only. */
    replacements[0] = "Close";
    overrides = WorldEntity_SceneryApplyPlacementOps(&info, 0x03, replacements, &has_action);
    TEST_ASSERT(strcmp(info.actions[0].name, "Close") == 0, "the replacement label did not win");
    TEST_ASSERT(strcmp(info.actions[1].name, "Study") == 0, "the replacement reached another slot");
    TEST_ASSERT(overrides == 0x1d, "the replaced slot is not marked overridden");

    /*
     * A slot the mask CLEARS is gone, and gone BEFORE its label is read. This
     * is the swung door: the change keeps slot 0 and drops slot 1, and a
     * reader that looks at the label first leaves "Study" beside "Close".
     * The dropped slot counts as an override -- the placement is speaking for
     * it, by saying it has nothing.
     */
    memset(&info, 0, sizeof(info));
    set_action(&info, 0, 11, "Open");
    set_action(&info, 1, 12, "Study");
    replacements[0] = "Close";
    replacements[1] = "Peer";
    overrides = WorldEntity_SceneryApplyPlacementOps(&info, 0x01, replacements, &has_action);
    TEST_ASSERT(strcmp(info.actions[0].name, "Close") == 0, "the kept slot lost its replacement");
    TEST_ASSERT(info.actions[1].name[0] == '\0', "a cleared slot kept a label");
    TEST_ASSERT(overrides == 0x1f, "a cleared slot is not marked as overridden");

    /*
     * A replacement on a slot the loctype left EMPTY. This is the whole
     * mechanism -- it is how a record grows an option it never declared -- and
     * it is the case a reader that only ever REPLACES existing labels gets
     * wrong while every renamed door still works.
     */
    memset(&info, 0, sizeof(info));
    set_action(&info, 3, 44, "");
    replacements[0] = "";
    replacements[1] = "";
    replacements[3] = "Board";
    overrides = WorldEntity_SceneryApplyPlacementOps(&info, 0x08, replacements, &has_action);
    TEST_ASSERT(strcmp(info.actions[3].name, "Board") == 0, "an empty slot did not grow its option");
    TEST_ASSERT(overrides == 0x1f, "the grown slot is not marked as overridden");
    TEST_ASSERT(has_action, "a loc whose only option came from the placement reported nothing");

    /*
     * A menu with nothing in it at all. The masts ship with no name and no
     * cache ops, and a placement that adds none has nothing to click -- which
     * is what the caller reads to decide whether to override the loctype's own
     * `active` flag.
     */
    memset(&info, 0, sizeof(info));
    replacements[3] = "";
    overrides = WorldEntity_SceneryApplyPlacementOps(&info, 0x00, replacements, &has_action);
    TEST_ASSERT(!has_action, "an empty menu reported something to click");
    TEST_ASSERT(overrides == 0x1f, "an all-clearing mask did not claim every slot");

    /*
     * `code` is the op slot a click reports, and a rename must not move it.
     * Every slot keeps the code it had, including the one whose label was
     * cleared -- the row is gone from the menu, not renumbered.
     */
    memset(&info, 0, sizeof(info));
    set_action(&info, 0, 11, "Open");
    set_action(&info, 1, 12, "Study");
    set_action(&info, 2, 13, "Search");
    replacements[0] = "Close";
    replacements[1] = "";
    overrides = WorldEntity_SceneryApplyPlacementOps(&info, 0x05, replacements, &has_action);
    TEST_ASSERT(info.actions[0].code == 11, "the renamed slot's op code moved");
    TEST_ASSERT(info.actions[1].code == 12, "the cleared slot's op code moved");
    TEST_ASSERT(info.actions[2].code == 13, "an untouched slot's op code moved");
    TEST_ASSERT(strcmp(info.actions[2].name, "Search") == 0, "slot 2 was kept and lost its label");

    /*
     * A shortened label leaves no tail behind. Interned blocks are compared
     * byte for byte, so a name written over a longer one with only a NUL
     * between them interns as a second, identical-looking entry -- and every
     * placement that "shares" it then gets its own copy.
     */
    memset(&info, 0, sizeof(info));
    set_action(&info, 0, 11, "Investigate");
    replacements[0] = "Use";
    replacements[1] = "";
    WorldEntity_SceneryApplyPlacementOps(&info, 0x01, replacements, &has_action);
    TEST_ASSERT(strcmp(info.actions[0].name, "Use") == 0, "the short label did not take");
    {
        struct WorldEntity_SceneryInfo fresh;
        memset(&fresh, 0, sizeof(fresh));
        set_action(&fresh, 0, 11, "Use");
        TEST_ASSERT(
            memcmp(&fresh, &info, sizeof(fresh)) == 0,
            "the overwritten label left a tail past its terminator");
    }

    /* All five slots, so nothing is a four-slot loop in disguise. */
    memset(&info, 0, sizeof(info));
    replacements[0] = "a";
    replacements[1] = "b";
    replacements[2] = "c";
    replacements[3] = "d";
    replacements[4] = "e";
    overrides = WorldEntity_SceneryApplyPlacementOps(&info, 0x1f, replacements, &has_action);
    TEST_ASSERT(overrides == 0x1f, "not every slot was reached");
    TEST_ASSERT(strcmp(info.actions[4].name, "e") == 0, "the fifth slot was not written");
}

/*
 * The pile on a tile: how many stacks are on it, and which one is the nth.
 *
 * The CS2 ground-item opcodes ask both questions with the same call, which is
 * what makes this worth pinning: the return value is the tile's TOTAL, not
 * "how far the walk got". A walk that stops when it finds the index answers
 * the count question with the index plus one, and the cache's own scripts read
 * that count to decide how many rows to draw -- so a three-item pile shows one
 * row, and the two underneath it are unreachable.
 *
 * The other half is that a tile holds one stack per obj id, and the order is
 * the order they arrived. An opcode indexing into it is indexing into that.
 */
void
test_obj_stack_count_at(void)
{
    struct World* world = World_TestMakeReady(104);
    char actions[5][32] = { "Take", "", "", "", "" };
    struct WorldEntity_ObjStack const* stack;
    int count;

    printf("TEST: obj stacks on a tile\n");

    /* Three different objs on one tile, one on a tile beside it, and one on
     * the same tile a level up. */
    TEST_ASSERT(
        World_ObjStackAdd(world, 10, 50, 50, 0, 995, 1, "Coins", actions) >= 0, "add coins");
    TEST_ASSERT(
        World_ObjStackAdd(world, 11, 50, 50, 0, 1215, 1, "Dragon dagger", actions) >= 0,
        "add dagger");
    TEST_ASSERT(
        World_ObjStackAdd(world, 12, 50, 50, 0, 526, 2, "Bones", actions) >= 0, "add bones");
    TEST_ASSERT(
        World_ObjStackAdd(world, 13, 51, 50, 0, 995, 1, "Coins", actions) >= 0, "add next door");
    TEST_ASSERT(
        World_ObjStackAdd(world, 14, 50, 50, 1, 995, 1, "Coins", actions) >= 0, "add upstairs");

    /* The count is the whole pile, whatever index was asked for -- including
     * an index nobody is standing on. */
    stack = NULL;
    count = World_ObjStackCountAt(world, 50, 50, 0, 0, &stack);
    TEST_ASSERT(count == 3, "the tile's pile is not three deep");
    TEST_ASSERT(stack && stack->obj_id == 995, "index 0 is not the first thing added");

    stack = NULL;
    count = World_ObjStackCountAt(world, 50, 50, 0, 2, &stack);
    TEST_ASSERT(count == 3, "asking for the last entry changed the count");
    TEST_ASSERT(stack && stack->obj_id == 526, "index 2 is not the last thing added");

    stack = NULL;
    count = World_ObjStackCountAt(world, 50, 50, 0, 1, &stack);
    TEST_ASSERT(count == 3, "asking for a middle entry changed the count");
    TEST_ASSERT(stack && stack->obj_id == 1215, "index 1 is not the second thing added");
    TEST_ASSERT(stack && stack->count == 1, "the stack's own count did not come back");

    /* Past the end: the count still answers, and the out pointer is left
     * alone rather than being cleared or filled with the last entry. */
    stack = NULL;
    count = World_ObjStackCountAt(world, 50, 50, 0, 3, &stack);
    TEST_ASSERT(count == 3, "an out-of-range index changed the count");
    TEST_ASSERT(!stack, "an out-of-range index still wrote a stack");
    count = World_ObjStackCountAt(world, 50, 50, 0, -1, &stack);
    TEST_ASSERT(count == 3, "a negative index changed the count");
    TEST_ASSERT(!stack, "a negative index wrote a stack");

    /* Each of the three coordinates is read on its own. The tile next door and
     * the same tile upstairs each hold exactly one, and neither leaks in. */
    stack = NULL;
    count = World_ObjStackCountAt(world, 51, 50, 0, 0, &stack);
    TEST_ASSERT(count == 1, "the tile east holds the wrong number");
    stack = NULL;
    count = World_ObjStackCountAt(world, 50, 50, 1, 0, &stack);
    TEST_ASSERT(count == 1, "the tile upstairs holds the wrong number");
    TEST_ASSERT(stack && stack->grid_position.level == 1, "the upstairs stack is not upstairs");
    stack = NULL;
    count = World_ObjStackCountAt(world, 50, 51, 0, 0, &stack);
    TEST_ASSERT(count == 0 && !stack, "an empty tile north holds something");
    stack = NULL;
    count = World_ObjStackCountAt(world, 49, 50, 0, 0, &stack);
    TEST_ASSERT(count == 0 && !stack, "an empty tile west holds something");

    /* A tile with nothing on it answers zero and writes nothing. */
    stack = NULL;
    count = World_ObjStackCountAt(world, 3, 3, 0, 0, &stack);
    TEST_ASSERT(count == 0, "a bare tile holds something");
    TEST_ASSERT(!stack, "a bare tile wrote a stack");

    /*
     * Adding the same obj again DEEPENS the pile. "One stack per (tile, obj)"
     * is the caller's rule -- App_WorldObjStackAdd looks first and refreshes
     * the count on a hit, because it has a scene element and a model to keep.
     * World itself just allocates, and the count opcodes report what is there.
     */
    TEST_ASSERT(
        World_ObjStackAdd(world, 15, 50, 50, 0, 995, 7, "Coins", actions) >= 0, "re-add coins");
    stack = NULL;
    count = World_ObjStackCountAt(world, 50, 50, 0, 3, &stack);
    TEST_ASSERT(count == 4, "a second add of the same obj did not deepen the pile");
    TEST_ASSERT(stack && stack->obj_id == 995 && stack->count == 7, "the second add is not last");

    World_Free(world);
}

/*
 * A headbar that starts later keeps the fill already on screen until it does.
 *
 * A hit riding a projectile arrives with the rest of the flight as its start
 * delay. The bar must not drop while the arrow is still in the air, and a bar
 * that was not up yet must not appear before its splat.
 */
void
test_delayed_headbar_holds_the_shown_fill(void)
{
    printf("TEST: a delayed headbar holds the fill on screen until it starts\n");

    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 7, 1234, 1, 20, 20, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    struct WorldEntity_Headbar bar = { .type = 0, .duration = 0 };

    bar.start_cycle = world->cycle + 21;
    bar.start_fill = bar.end_fill = 20;
    bar.end_cycle = bar.start_cycle + 300;
    World_NpcSetHealthbar(world, ni, bar);
    TEST_ASSERT(npc->combat.healthbar_held_fill == -1, "no bar up yet: nothing to hold");

    bar.start_cycle = world->cycle;
    bar.start_fill = bar.end_fill = 30;
    bar.end_cycle = bar.start_cycle + 300;
    World_NpcSetHealthbar(world, ni, bar);

    bar.start_cycle = world->cycle + 21;
    bar.start_fill = bar.end_fill = 17;
    bar.end_cycle = bar.start_cycle + 300;
    World_NpcSetHealthbar(world, ni, bar);
    TEST_ASSERT(npc->combat.healthbar_held_fill == 30, "the full bar stays up while the hit flies");
    TEST_ASSERT(npc->combat.healthbar_end_fill == 17, "and the landing fill is kept for later");

    bar.start_cycle = world->cycle + 40;
    bar.start_fill = bar.end_fill = 5;
    bar.end_cycle = bar.start_cycle + 300;
    World_NpcSetHealthbar(world, ni, bar);
    TEST_ASSERT(npc->combat.healthbar_held_fill == 30,
                "a second hit in flight still shows what is on screen, not the first one's landing");

    bar.type = 1;
    World_NpcSetHealthbar(world, ni, bar);
    TEST_ASSERT(npc->combat.healthbar_held_fill == -1, "another type's fill is not carried over");

    World_Free(world);
}

/*
 * rev-239 against Client-TS on the cycle clock: every case below runs both
 * eras, because each is a place where the two references disagree and the
 * LostCity lane must keep the 2004 answer.
 */
static int
test_secondary_seq(struct WorldEntityFacet_Animation const* animation)
{
    return animation->secondary.anim_id == (int32_t)-1 ? -1 : (int)animation->secondary.anim_id;
}

/* class105.method3606 runs method6710 (facing) BEFORE method3520 (move), so the
 * walk sequence is picked against the face target; Client-TS steers by the
 * route first and picks against that. Walking away from the npc it faces, a
 * rev-239 actor plays its forward walk and a 2004 one its backward walk. */
void
test_rev239_faces_before_it_moves(void)
{
    printf("TEST: rev-239 faces before it moves\n");
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        int ni = World_NpcSpawn(world, 2, 1, 0, 40, 35, 1, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

        World_NpcSetServerSlot(world, ni, 3);
        World_PlayerFaceEntity(world, pi, 3);
        World_TestCycle(world, 64);
        TEST_ASSERT(player->orientation.yaw == 0, "faces the npc to the south");

        World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 1); /* north: away */
        World_Cycle(world, 1);
        if( e == 0 )
            TEST_ASSERT(test_secondary_seq(&player->animation) == idle.walkanim,
                        "rev-239: walking away from the face target plays the forward walk");
        else
            TEST_ASSERT(test_secondary_seq(&player->animation) == idle.walkanim_b,
                        "Client-TS: walking away from the face target plays the back walk");
        World_Free(world);
    }
}

/* method3534 answers -1 for the tile the actor already stands on, and the
 * facing pass keeps what it had; routeMove's last `else` writes 0 (south). */
void
test_rev239_same_tile_keeps_its_yaw(void)
{
    printf("TEST: rev-239 a step onto the actor's own tile keeps its yaw\n");
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

        player->orientation.yaw = 512;
        player->orientation.dst_yaw = 512;
        player->pathing.route_length = 1;
        player->pathing.route_x[0] = 40;
        player->pathing.route_z[0] = 40;
        World_Cycle(world, 1);
        if( e == 0 )
            TEST_ASSERT(player->orientation.dst_yaw == 512, "rev-239: dst_yaw unchanged");
        else
            TEST_ASSERT(player->orientation.dst_yaw == 0, "Client-TS: dst_yaw goes south");
        World_Free(world);
    }
}

/* A snap hands the movement track the readyanim in both references; rev-239
 * also retires the tile in the same pass. */
void
test_rev239_snap_keeps_the_readyanim(void)
{
    printf("TEST: a far snap keeps the readyanim\n");
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

        /* Already facing the step, so the turn has nothing to say. */
        player->orientation.yaw = 1536;
        player->orientation.dst_yaw = 1536;
        player->pathing.route_length = 2;
        player->pathing.route_x[1] = 45;
        player->pathing.route_z[1] = 40;
        player->pathing.route_x[0] = 46;
        player->pathing.route_z[0] = 40;
        World_Cycle(world, 1);
        TEST_ASSERT(player->draw_position.x == (uint32_t)(45 * 128 + 64), "snapped onto the tile");
        TEST_ASSERT(test_secondary_seq(&player->animation) == idle.readyanim,
                    "a snap leaves the readyanim on, not nothing");
        if( e == 0 )
            TEST_ASSERT(player->pathing.route_length == 1, "rev-239: the snap retires the tile");
        else
            TEST_ASSERT(player->pathing.route_length == 2, "Client-TS: the next pass retires it");
        World_Free(world);
    }
}

/* Movement mode 1 (method3536): rev-239 never steers by the route, so an actor
 * told to face a direction walks the whole route facing it. */
void
test_rev239_mode1_keeps_its_facing_on_a_walk(void)
{
    printf("TEST: rev-239 movement mode 1 walks without turning\n");
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

        player->facing.face_during_movement = true;
        World_PlayerFaceAngle(world, pi, 512, true);
        for( int i = 0; i < 3; i++ )
            World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 1);
        World_TestCycle(world, 4);
        if( e == 0 )
            TEST_ASSERT(player->orientation.dst_yaw == 512 && player->orientation.yaw == 512,
                        "rev-239: still facing the angle mid-walk");
        else
            TEST_ASSERT(player->orientation.dst_yaw == 1024,
                        "Client-TS: the route takes the facing back");
        World_Free(world);
    }
}

/* Statics.method1: the turn-on-the-spot seq follows the turn's direction, and
 * a turn that lasted more than 25 cycles keeps it on the cycle it lands. */
void
test_rev239_turn_seq_follows_the_direction(void)
{
    printf("TEST: rev-239 turn seq follows the turn direction\n");
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        idle.turnanim = 300;
        idle.turnanim_r = 301;
        int ni = World_NpcSpawn(world, 2, 1, 0, 40, 40, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

        World_Cycle(world, 1); /* readyanim on */
        World_NpcFaceAngle(world, ni, 512, false);
        World_Cycle(world, 1);
        TEST_ASSERT(test_secondary_seq(&npc->animation) == (e == 0 ? 301 : 300),
                    "turning toward a higher yaw");

        npc->orientation.yaw = 512;
        npc->orientation.dst_yaw = 512;
        World_Cycle(world, 1);
        World_NpcFaceAngle(world, ni, 0, false);
        World_Cycle(world, 1);
        TEST_ASSERT(test_secondary_seq(&npc->animation) == 300, "turning toward a lower yaw");
        World_Free(world);
    }

    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        idle.turnanim = 300;
        idle.turnanim_r = 301;
        int ni = World_NpcSpawn(world, 2, 1, 0, 40, 40, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

        npc->facing.turn_speed = 4;
        World_Cycle(world, 1);
        /* 122 at 4 a cycle: 30 steps, and the 31st lands by the snap. */
        World_NpcFaceAngle(world, ni, 122, false);
        World_Cycle(world, 31);
        TEST_ASSERT(npc->orientation.yaw == 122, "long turn landed");
        TEST_ASSERT(test_secondary_seq(&npc->animation) == 301,
                    "a turn over 25 cycles keeps its seq on the landing cycle");

        World_Cycle(world, 1);
        World_NpcFaceAngle(world, ni, 128, false); /* 6 away: two cycles */
        World_Cycle(world, 2);
        TEST_ASSERT(npc->orientation.yaw == 128, "short turn landed");
        TEST_ASSERT(test_secondary_seq(&npc->animation) == idle.readyanim,
                    "a short turn drops its seq on the landing cycle");
        World_Free(world);
    }
}

/* method3520's remap: run twins at speed >= 8 for every direction, crawl twins
 * at speed <= 2. Client-TS only ever swaps the forward walk for the run. */
void
test_rev239_run_and_crawl_directions(void)
{
    printf("TEST: rev-239 run and crawl directional seqs\n");
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        idle.runanim_b = 401;
        idle.crawlanim_l = 503;

        /* Backing east at speed 8: turn_speed 0 keeps it facing west. */
        int ri = World_NpcSpawn(world, 2, 1, 0, 40, 40, 1, idle);
        struct WorldEntity_NPC* runner = World_EntityPoolGet(&world->entities.npc, ri);
        runner->facing.turn_speed = 0;
        runner->orientation.yaw = 512;
        runner->orientation.dst_yaw = 512;
        for( int i = 0; i < 4; i++ )
            World_NpcPathPushStep(world, ri, WORLD_PATHSTEP_WALK, 4);

        /* Side-stepping east at speed 2 while turning from south. */
        int ci = World_NpcSpawn(world, 3, 1, 0, 60, 60, 1, idle);
        struct WorldEntity_NPC* crawler = World_EntityPoolGet(&world->entities.npc, ci);
        World_NpcPathPushStep(world, ci, WORLD_PATHSTEP_WALK, 4);

        World_Cycle(world, 1);
        TEST_ASSERT(test_secondary_seq(&runner->animation) == (e == 0 ? 401 : idle.walkanim_b),
                    "backing at speed 8");
        TEST_ASSERT(test_secondary_seq(&crawler->animation) == (e == 0 ? 503 : idle.walkanim_l),
                    "side-stepping at speed 2");
        World_Free(world);
    }
}

static int test_resume_frames(void* u, int seq) { (void)u; return (seq == 100 || seq == 200) ? 16 : 0; }
static int test_resume_duration(void* u, int seq, int frame) { (void)u; (void)seq; (void)frame; return 4; }
static int test_resume_step(void* u, int seq) { (void)u; (void)seq; return 16; }
static int test_resume_loops(void* u, int seq) { (void)u; (void)seq; return 99; }

/*
 * rev-239 Statics.method10289: a movement seq change keeps the frame. A
 * no-rotation npc running two steps a tick empties its route a few cycles
 * before the next tick's steps arrive, cuts to its readyanim, and walks on --
 * mid-stride, not from the walk's first frame every tick.
 */
void
test_movement_seq_change_keeps_frame(void)
{
    printf("TEST: a movement seq change keeps its frame\n");
    struct World_TestSeqFns seq = {
        .userdata = NULL,
        .frame_count = test_resume_frames,
        .frame_duration = test_resume_duration,
        .frame_step = test_resume_step,
        .max_loops = test_resume_loops,
    };
    struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
    World_TestSeqFill(world, &seq);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    idle.turnanim = idle.turnanim_r = idle.runanim = -1;
    idle.walkanim_b = idle.walkanim_r = idle.walkanim_l = -1;
    int ni = World_NpcSpawn(world, 2, 1, 0, 30, 30, 5, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
    npc->facing.no_rotation_flag = 1;
    World_NpcPathJump(world, ni, true, 30, 30);

    int last_seq = -2, resumes = 0, at_start = 0;
    for( int t = 0; t < 20; t++ )
    {
        World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_RUN, 4);
        World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_RUN, 4);
        for( int c = 0; c < 30; c++ )
        {
            World_TestCycle(world, 1);
            int now = (int)npc->animation.secondary.anim_id;
            if( t >= 2 && now == idle.walkanim && last_seq == idle.readyanim )
            {
                resumes++;
                if( npc->animation.secondary.frame <= 1 )
                    at_start++;
            }
            last_seq = now;
        }
    }
    TEST_ASSERT(resumes >= 10, "a no-rotation run cuts to the readyanim between ticks");
    TEST_ASSERT(at_start * 4 < resumes, "and the walk resumes mid-stride, not from its first frame");
    World_Free(world);
}

static int
test_abortanim_postanim(void* userdata, int seq_id)
{
    (void)userdata;
    if( seq_id == 903 )
        return -1; /* still loading */
    return seq_id == 901 ? 1 : 2; /* ABORTANIM for seq 901, MERGE otherwise */
}

/*
 * What a step does on arrival, before any mover runs -- rev-239
 * Statics.method1338 (player), class86.method2896 / method2949 (npc) and
 * class105.method3529 (placement). Each block names the deob line it pins.
 */
void
test_rev239_step_arrival_rules(void)
{
    printf("TEST: rev-239 step arrival rules\n");
    struct World_TestSeqFns seq = {
        .userdata = NULL,
        .preanim_move = test_abortanim_postanim,
        .postanim_move = test_abortanim_postanim,
    };
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    /* method1338 / method2896: an ABORTANIM primary ends when a step is
     * queued; a MERGE one keeps playing. */
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        World_TestSeqFill(world, &seq);
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
        int ni = World_NpcSpawn(world, 2, 1, 0, 50, 50, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

        World_PlayerPathJump(world, pi, true, 40, 40);
        World_NpcPathJump(world, ni, true, 50, 50);
        World_PlayerSetPrimaryAnimation(world, pi, 901, 0);
        World_PlayerPathJumpCollisionAware(world, pi, NULL, false, 41, 40, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(player->animation.primary.anim_id == (int32_t)-1,
                    "player step aborts an ABORTANIM seq");

        World_NpcSetPrimaryAnimation(world, ni, 901, 0);
        World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_WALK, 4);
        TEST_ASSERT(npc->animation.primary.anim_id == (int32_t)-1,
                    "npc step aborts an ABORTANIM seq");

        World_NpcSetPrimaryAnimation(world, ni, 902, 0);
        World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_WALK, 4);
        TEST_ASSERT(npc->animation.primary.anim_id == 902, "a MERGE seq survives a step");

        /* class95.method3189: an explicit player teleport goes straight to
         * method3529 and keeps the seq. */
        World_PlayerSetPrimaryAnimation(world, pi, 901, 0);
        World_PlayerPathJumpCollisionAware(world, pi, NULL, true, 60, 60, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(player->animation.primary.anim_id == 901,
                    "an explicit player teleport keeps its seq");
        World_Free(world);
    }

    /* method3529: a placement zeroes the catch-up and preanim counters. */
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

        World_PlayerPathJump(world, pi, true, 40, 40);
        player->animation.anim_delay_move = 5;
        player->animation.preanim_route_length = 3;
        World_PlayerPathJumpCollisionAware(world, pi, NULL, true, 70, 70, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(player->animation.anim_delay_move == 0, "teleport clears anim_delay_move");
        TEST_ASSERT(player->animation.preanim_route_length == 0,
                    "teleport clears preanim_route_length");
        World_Free(world);
    }

    /* method1338 -> method3511: in facing mode 0 a step drops a held angle;
     * in mode 1 it stays. */
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

        World_PlayerPathJump(world, pi, true, 40, 40);
        player->facing.face_during_movement = false;
        player->facing.direct_angle = 1024;
        player->facing.instant = true;
        World_PlayerPathJumpCollisionAware(world, pi, NULL, false, 41, 40, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(player->facing.direct_angle == -1 && !player->facing.instant,
                    "mode 0 step drops the held face angle");

        player->facing.face_during_movement = true;
        player->facing.direct_angle = 1024;
        World_PlayerPathJumpCollisionAware(world, pi, NULL, false, 42, 40, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(player->facing.direct_angle == 1024, "mode 1 step keeps the face angle");
        World_Free(world);
    }

    /* method1338 has no 8-tile window: a far in-scene step is queued, an
     * out-of-scene one is a placement. */
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

        World_PlayerPathJump(world, pi, true, 40, 40);
        World_PlayerPathJumpCollisionAware(world, pi, NULL, false, 52, 40, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(player->pathing.route_length == 1 && player->pathing.route_x[0] == 52,
                    "a 12-tile player step is queued, not placed");
        World_PlayerPathJumpCollisionAware(world, pi, NULL, false, 104, 40, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(player->pathing.route_length == 0, "an out-of-scene step is a placement");
        World_Free(world);
    }

    /* method3520 reads the hold off a SeqType it always has. A seq still
     * loading here (rule -1) must not freeze the walk or bank catch-up. */
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        World_TestSeqFill(world, &seq);

        /* pre: the seq lands with the route already queued (preanim rule);
         * post: it lands first and the steps follow (postanim rule). */
        for( int post = 0; post < 2; post++ )
        {
            int pi = World_PlayerSpawn(world, 1 + post, 0, 40, 40 + post * 10, idle);
            struct WorldEntity_Player* player =
                World_EntityPoolGet(&world->entities.player, pi);
            int start_x;

            World_PlayerPathJump(world, pi, true, 40, 40 + post * 10);
            if( post )
                World_PlayerSetPrimaryAnimation(world, pi, 903, 0);
            World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4);
            World_PlayerPathPushStep(world, pi, WORLD_PATHSTEP_WALK, 4);
            if( !post )
                World_PlayerSetPrimaryAnimation(world, pi, 903, 0);
            TEST_ASSERT((player->animation.preanim_route_length > 0) == !post,
                        "the case reaches the rule it names");
            start_x = (int)player->draw_position.x;
            World_TestCycle(world, 1);
            TEST_ASSERT((int)player->draw_position.x > start_x, "an unloaded seq does not hold");
            TEST_ASSERT(player->animation.anim_delay_move == 0,
                        "an unloaded seq banks no catch-up");
        }
        World_Free(world);
    }

    /* class95.method3189: the camera's player (the local one) within 12 tiles
     * of the scene edge is placed, not walked; anyone else walks. */
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int li = World_PlayerSpawn(world, 1, 0, 10, 40, idle);
        int oi = World_PlayerSpawn(world, 2, 0, 10, 50, idle);
        struct WorldEntity_Player* local = World_EntityPoolGet(&world->entities.player, li);
        struct WorldEntity_Player* other = World_EntityPoolGet(&world->entities.player, oi);

        World_PlayerSetServerPid(world, li, 5);
        World_PlayerSetServerPid(world, oi, 6);
        world->local_pid = 5;
        World_PlayerPathJump(world, li, true, 10, 40);
        World_PlayerPathJump(world, oi, true, 10, 50);
        World_PlayerPathJumpCollisionAware(world, li, NULL, false, 11, 40, WORLD_PATHSTEP_WALK);
        World_PlayerPathJumpCollisionAware(world, oi, NULL, false, 11, 50, WORLD_PATHSTEP_WALK);
        TEST_ASSERT(local->pathing.route_length == 0 &&
                        local->draw_position.x == (uint32_t)(11 * 128 + 64),
                    "local player near the scene edge is placed");
        TEST_ASSERT(other->pathing.route_length == 1, "another player near the edge walks");
        World_Free(world);
    }

    /* method3611: a crawl step moves at half a walk. */
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int ni = World_NpcSpawn(world, 2, 1, 0, 50, 50, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
        int start_x;

        World_NpcPathJump(world, ni, true, 50, 50);
        npc->orientation.yaw = 1536;
        npc->orientation.dst_yaw = 1536;
        start_x = (int)npc->draw_position.x;
        World_NpcPathPushStep(world, ni, WORLD_PATHSTEP_CRAWL, 4);
        World_TestCycle(world, 1);
        TEST_ASSERT((int)npc->draw_position.x == start_x + 2, "crawl moves 2 a cycle");
        World_Free(world);
    }
}

/* NpcType opcode 109 (class405.field5146 cleared): catch-up one tile earlier. */
void
test_rev239_opcode_109_catchup(void)
{
    printf("TEST: npc opcode 109 catch-up rungs\n");
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int ai = World_NpcSpawn(world, 2, 1, 0, 40, 40, 1, idle);
        int bi = World_NpcSpawn(world, 3, 1, 0, 40, 60, 1, idle);
        struct WorldEntity_NPC* a = World_EntityPoolGet(&world->entities.npc, ai);
        struct WorldEntity_NPC* b = World_EntityPoolGet(&world->entities.npc, bi);
        int ax = (int)a->draw_position.x;
        int bx = (int)b->draw_position.x;

        b->facing.no_rotation_flag = true;
        a->orientation.yaw = a->orientation.dst_yaw = 1536;
        b->orientation.yaw = b->orientation.dst_yaw = 1536;
        for( int i = 0; i < 2; i++ )
        {
            World_NpcPathPushStep(world, ai, WORLD_PATHSTEP_WALK, 4);
            World_NpcPathPushStep(world, bi, WORLD_PATHSTEP_WALK, 4);
        }
        World_MoversAdvance(world, 1.0f);
        TEST_ASSERT((int)a->draw_position.x - ax == 4, "two queued: an ordinary npc walks");
        TEST_ASSERT((int)b->draw_position.x - bx == 6, "two queued: an opcode-109 npc catches up");
        World_Free(world);
    }
    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_LostCity());
        int bi = World_NpcSpawn(world, 3, 1, 0, 40, 60, 1, idle);
        struct WorldEntity_NPC* b = World_EntityPoolGet(&world->entities.npc, bi);
        int bx = (int)b->draw_position.x;

        b->facing.no_rotation_flag = true;
        b->orientation.yaw = b->orientation.dst_yaw = 1536;
        World_NpcPathPushStep(world, bi, WORLD_PATHSTEP_WALK, 4);
        World_NpcPathPushStep(world, bi, WORLD_PATHSTEP_WALK, 4);
        World_Cycle(world, 1);
        TEST_ASSERT((int)b->draw_position.x - bx == 4, "Client-TS has no opcode 109");
        World_Free(world);
    }
}

/* method3611 measures the z overshoot with the wrong sign, so only an x
 * overshoot carries into the next tile. Ported as found. */
void
test_rev239_frame_mover_drops_the_z_carry(void)
{
    printf("TEST: rev-239 frame mover drops a north/south carry\n");
    struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
    int ei = World_PlayerSpawn(world, 2, 0, 40, 60, idle);
    struct WorldEntity_Player* north = World_EntityPoolGet(&world->entities.player, ni);
    struct WorldEntity_Player* east = World_EntityPoolGet(&world->entities.player, ei);

    World_PlayerPathPushStep(world, ni, WORLD_PATHSTEP_WALK, 1);
    World_PlayerPathPushStep(world, ni, WORLD_PATHSTEP_WALK, 1);
    World_PlayerPathPushStep(world, ei, WORLD_PATHSTEP_WALK, 4);
    World_PlayerPathPushStep(world, ei, WORLD_PATHSTEP_WALK, 4);
    /* 33 cycles at speed 4 is 132 units: one tile and 4 over. */
    World_MoversAdvance(world, 33.0f);
    TEST_ASSERT(north->draw_position.fz == (float)(41 * 128 + 64), "north: the 4 over is dropped");
    TEST_ASSERT(north->pathing.route_length == 1, "north: the first tile retired");
    TEST_ASSERT(east->draw_position.fx == (float)(41 * 128 + 64 + 4), "east: the 4 over carries");
    TEST_ASSERT(east->pathing.route_length == 1, "east: the first tile retired");
    World_Free(world);
}

/* method3520 glides while `end >= cycle`; Client-TS while `end > cycle`. On the
 * boundary cycle rev-239 is still turning, Client-TS has snapped the yaw. And a
 * forced move's facing is written after rev-239's facing pass, so it beats a
 * face target there; under Client-TS the face target overwrites it. */
void
test_rev239_exact_move_order(void)
{
    printf("TEST: rev-239 exact move boundary and facing\n");
    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

        World_PlayerSetExactMoveDetailed(world, pi, 41, 40, 45, 40, 10, 2, 1024, true);
        World_Cycle(world, 2);
        TEST_ASSERT(player->draw_position.x == (uint32_t)(41 * 128 + 64), "on the start tile");
        if( e == 0 )
            TEST_ASSERT(player->orientation.yaw == 64, "rev-239: still gliding, still turning");
        else
            TEST_ASSERT(player->orientation.yaw == 1024, "Client-TS: phase 2 snapped the yaw");
        World_Free(world);
    }

    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
        int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
        int ni = World_NpcSpawn(world, 2, 1, 0, 40, 35, 1, idle);
        struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

        World_NpcSetServerSlot(world, ni, 3);
        World_PlayerFaceEntity(world, pi, 3);
        World_TestCycle(world, 64);
        World_PlayerSetExactMoveDetailed(world, pi, 41, 40, 45, 40, 10, 5, 512, true);
        World_Cycle(world, 1);
        if( e == 0 )
            TEST_ASSERT(player->orientation.dst_yaw == 512, "rev-239: the forced move's facing wins");
        else
            TEST_ASSERT(player->orientation.dst_yaw != 512, "Client-TS: the face target wins");
        World_Free(world);
    }
}

/* Misthalin Mystery's broken wall: the player stands on 40,40 and is moved
 * over the wall to 41,40 by an exact move alone (no step to retire). The
 * player's tile is the end tile from the update on, as rev-239's pathX[0] is,
 * and stays there once the glide is done; it used to stay on 40,40 for good. */
void
test_rev239_exact_move_moves_the_tile(void)
{
    printf("TEST: rev-239 exact move puts the player's tile on the end tile\n");
    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int pi = World_PlayerSpawn(world, 1, 0, 40, 40, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, pi);

    World_PlayerSetExactMoveDetailed(world, pi, 40, 40, 41, 40, 100, 30, 1536, true);
    TEST_ASSERT(player->grid_position.x == 41 && player->grid_position.z == 40,
        "the tile is the end tile from the update");
    /* One cycle per call: a 120-cycle call would jump past the window. */
    for( int c = 0; c < 120; c++ )
        World_Cycle(world, 1);
    TEST_ASSERT(player->draw_position.x == (uint32_t)(41 * 128 + 64), "the glide ended on the end tile");
    TEST_ASSERT(player->grid_position.x == 41 && player->pathing.route_x[0] == 41,
        "the tile is still the end tile after the glide");
    World_Free(world);
}

/* Ba-Ba's boulders: each tick a teleport one tile west and an exact move from
 * the tile behind (delay1 0, delay2 30). Rev-239 reads the packet after the
 * cycle bump, so the first update after it is phase 1 and puts the boulder back
 * on the start tile; it used to stand on the new tile until a frame boundary
 * and then snap back. */
void
test_rev239_exact_move_with_teleport(void)
{
    printf("TEST: rev-239 exact move sent with a teleport starts on the start tile\n");
    struct World* world = World_TestMakeReady(104);
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int ni = World_NpcSpawn(world, 2, 1, 0, 60, 50, 1, idle);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);

    World_TestCycle(world, 4);
    World_NpcPathJump(world, ni, true, 59, 50);
    World_NpcSetExactMoveDetailed(world, ni, 60, 50, 59, 50, 30, 0, 512, true);
    World_TestCycle(world, 1);
    TEST_ASSERT(npc->draw_position.x == (uint32_t)(60 * 128 + 64),
                "the first update after the packet draws the start tile, not the teleport's");
    World_TestCycle(world, 29);
    TEST_ASSERT(npc->draw_position.x < (uint32_t)(60 * 128 + 64), "then it glides west");
    World_Free(world);
}

/* Ezekiel's finale (RSProx 4301 [204] -> [206]): a two-tile telejump with an
 * exact move over 60 cycles at angle 0, then a rev-241 coord face at the cage
 * two ticks on, which first aims on the move's last cycle -- and the move
 * writes its own yaw after the facing pass. Held (rev-239 method6710 keeps the
 * coord, class105.method3531 clears only the instant flag) it aims again the
 * next cycle and he turns to the cage; consumed, it is lost and he stands on
 * the jump's angle for the rest of the fight. */
void
test_rev241_held_face_coord_outlives_exact_move(void)
{
    printf("TEST: rev-241 coord face held past an exact move's last cycle\n");
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    for( int held = 1; held >= 0; held-- )
    {
        struct World* world = World_TestMakeReady(104);
        int ni = World_NpcSpawn(world, 2, 1, 0, 60, 52, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
        int square_x = ((world->_base_tile_x + 60) << 1) + 1;
        int square_z = ((world->_base_tile_z + 55) << 1) + 1;

        npc->facing.turn_speed = 32;
        World_TestCycle(world, 4);
        World_NpcPathJump(world, ni, true, 60, 50);
        World_NpcSetExactMoveDetailed(world, ni, 60, 52, 60, 50, 60, 0, 0, true);
        World_NpcBeginModernFacing(world, ni, 0);
        World_NpcFaceAngle(world, ni, 0, false);
        World_TestCycle(world, 60);
        World_NpcBeginModernFacing(world, ni, 0);
        World_NpcFaceCoord(world, ni, square_x, square_z);
        npc->facing.hold_square = held;
        for( int t = 0; t < 64; t++ )
            World_TestCycle(world, 1);
        if( held )
            TEST_ASSERT(npc->orientation.yaw == 1024, "held: he turns north to the cage after the move");
        else
            TEST_ASSERT(npc->orientation.yaw == 0, "consumed on the move's last cycle: the face is lost");
        World_Free(world);
    }
}

/* class50.method940 / Statics.method8271: the source actor is read on the first
 * live cycle, a vanished target sends the arc back to the packet destination,
 * and the yaw truncates before the quarter turn. */
void
test_rev239_projectile_ends(void)
{
    printf("TEST: rev-239 projectile source, vanished target, yaw rounding\n");
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();

    {
        struct World* world = World_TestMakeReadyEra(104, ToriRS_Features_OSRS());
        int ni = World_NpcSpawn(world, 2, 1, 0, 20, 20, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
        World_NpcSetServerSlot(world, ni, 3);
        World_TestFlatTerrain(world, 500);
        World_SetProjectileTerrainHeights(world, true);

        int idx = World_ProjectileSpawn(
            world, 40, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 30 * 128 + 64, 30 * 128 + 64, 100, 40,
            40, 3, 40, 10, 0, WORLD_PROJECTILE_TARGET_NONE, /*source=*/3 + 1);
        struct WorldEntity_Projectile* proj = World_EntityPoolGet(&world->entities.projectile, idx);
        World_NpcPathJump(world, ni, true, 25, 20);
        World_TestCycle(world, 4);
        TEST_ASSERT(proj->launched, "launched");
        TEST_ASSERT(proj->src_x == (int)npc->draw_position.x &&
                        proj->src_z == (int)npc->draw_position.z,
                    "launches from where the caster stands at launch");
        TEST_ASSERT(proj->h1 == 500 - 40, "start height re-read off the caster's ground");
        World_Free(world);
    }

    struct ToriRS_FeatureTable const* eras[2] = { ToriRS_Features_OSRS(),
                                                  ToriRS_Features_LostCity() };
    for( int e = 0; e < 2; e++ )
    {
        struct World* world = World_TestMakeReadyEra(104, eras[e]);
        int ni = World_NpcSpawn(world, 2, 1, 0, 50, 50, 1, idle);
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, ni);
        World_NpcSetServerSlot(world, ni, 3);

        int idx = World_ProjectileSpawn(
            world, 41, 0, 0, 10 * 128 + 64, 10 * 128 + 64, 50 * 128 + 64, 50 * 128 + 64, 100, 0,
            40, 0, 40, 10, 0, /*target=*/3 + 1, WORLD_PROJECTILE_TARGET_NONE);
        struct WorldEntity_Projectile* proj = World_EntityPoolGet(&world->entities.projectile, idx);
        World_NpcPathJump(world, ni, true, 70, 50);
        World_TestCycle(world, 1);
        TEST_ASSERT(proj->dst_x == 70 * 128 + 64, "tracks the npc");
        World_NpcDespawn(world, ni);
        World_TestCycle(world, 1);
        if( e == 0 )
            TEST_ASSERT(proj->dst_x == 50 * 128 + 64, "rev-239: back to the packet destination");
        else
            TEST_ASSERT(proj->dst_x == 70 * 128 + 64, "Client-TS: the last aim point stands");
        World_Free(world);
    }

    {
        struct WorldEntity_Projectile p = { 0 };
        p.vx = -1.0;
        p.vz = 30.0;
        p.velocity = sqrt(901.0);
        World_ProjectileMove(&p, 1);
        /* atan2(-1, 30) * 325.949 = -10.86: truncated -10, plus 1024. */
        TEST_ASSERT(p.orientation.yaw == 1014, "truncate before the quarter turn");
    }
}
