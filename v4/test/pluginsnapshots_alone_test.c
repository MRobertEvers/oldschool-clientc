/*
 * What plugins read, without a game: `make -C v4 test-pluginsnapshots_alone`. Types of the cache,
 * the player's skills, containers and loot, a small world and what scripts highlight in it, in the
 * words of v3's contract; and lists that are longer than the plugin has room for. What is read of
 * the interface is in plugins_test.c, on a real one.
 */
#include "engine/torirs_types.h"
#include "game/rs_highlight.h"
#include "game/rs_loot_store.h"
#include "game/rs_player_stats.h"
#include "inv/inv_manager.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "pluginsnapshots/definition_snapshots.h"
#include "pluginsnapshots/highlight_snapshots.h"
#include "pluginsnapshots/player_snapshots.h"
#include "pluginsnapshots/widget_snapshots.h"
#include "pluginsnapshots/world_snapshots.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/items.h"
#include "world/world_seq_table.h"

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

static void
test_item(void)
{
    struct ToriRS_Param params[] = {
        { .key = 0,   .int_value = 7              },
        { .key = 3,   .int_value = -2             },
        { .key = 14,  .int_value = 4              },
        { .key = 12,  .int_value = 10             },
        { .key = 189, .int_value = 5              },
        { .key = 1,   .string_value = "no number" },
        { .key = 700, .int_value = 9              },
    };
    struct ToriRS_Objtype type = { .name = "Bow",
                                   .cost = 50,
                                   .stackable = 1,
                                   .cert_template = -1,
                                   .cert_link = 33,
                                   .wearpos = 3,
                                   .params = params,
                                   .param_count = 7 };
    struct ToriRS_ItemInfo out;

    PluginSnapshots_FillItem(841, &type, &out);
    CHECK(out.obj_id == 841);
    CHECK(strcmp(out.name, "Bow") == 0);
    CHECK(out.stackable);
    CHECK(out.cert_link == -1); /* only of one that is a certificate */
    CHECK(out.has_bonuses);
    CHECK(out.bonus[0] == 7);
    CHECK(out.bonus[1] == 0);
    CHECK(out.bonus[3] == -2);
    CHECK(out.attack_rate == 4);
    CHECK(out.ranged_strength == 15);

    type.param_count = 0;
    type.cert_template = 799;
    PluginSnapshots_FillItem(842, &type, &out);
    CHECK(!out.has_bonuses);
    CHECK(out.attack_rate == -1);
    CHECK(out.cert_link == 33);
}

static void
test_npc(void)
{
    int transforms[] = { 5, 6, 7 };
    int models[] = { 100, 101 };
    struct ToriRS_Npctype type = { .name = "Cook",
                                   .size = 2,
                                   .combat_level = 9,
                                   .transform_varbit = 44,
                                   .transform_varp = -1,
                                   .transforms = transforms,
                                   .transform_count = 3,
                                   .models = models,
                                   .models_count = 2 };
    int room[2] = { 0 };
    struct ToriRS_NpcDef out = {
        .transforms = { .values = room, .capacity = 2 }
    };

    PluginSnapshots_FillNpcDefinition(4626, &type, 6, &out);
    CHECK(out.id == 4626);
    CHECK(out.impostor == 6);
    CHECK(out.size == 2);
    CHECK(out.transform_varbit == 44);
    CHECK(out.transforms.count == 3); /* there are more than it has room for */
    CHECK(room[0] == 5);
    CHECK(room[1] == 6);
    CHECK(out.models.count == 2); /* no room at all */
    CHECK(out.recolor_from.count == 0);
}

static void
test_sequence(void)
{
    int delays[] = { 3, 4, 5 };
    struct World_SeqInfo info = { .frame_count = 3, .frame_step = 2, .frame_delays = delays };
    int room[2] = { 0 };
    struct ToriRS_SeqDef out = {
        .frame_lengths = { .values = room, .capacity = 2 }
    };

    PluginSnapshots_FillSequenceDefinition(808, &info, &out);
    CHECK(out.duration == 12);
    CHECK(!out.skeletal);
    CHECK(out.frame_step == 2);
    CHECK(out.frame_lengths.count == 3);
    CHECK(room[1] == 4);
    info.frame_delays = NULL; /* one with a skeleton has a frame for each cycle */
    info.frame_step = 0;
    PluginSnapshots_FillSequenceDefinition(809, &info, &out);
    CHECK(out.skeletal);
    CHECK(out.duration == 3);
    CHECK(out.frame_step == -1);
}

static void
test_skills(void)
{
    static struct RS_PlayerStats stats;
    int xp = -1;
    int from = -1;
    int to = -1;
    int level = -1;

    stats.level_xp[0] = 83;
    stats.level_xp[1] = 174;
    stats.base_level[3] = 2;
    stats.current_level[3] = 5;
    stats.xp[3] = 90;
    CHECK(PluginSnapshots_ReadSkillLevels(&stats, 3, &level, NULL));
    CHECK(level == 5);
    CHECK(!PluginSnapshots_ReadSkillLevels(&stats, -1, &level, NULL));
    CHECK(!PluginSnapshots_ReadSkillLevels(&stats, RS_PLAYER_STATS_SKILL_COUNT, &level, NULL));
    CHECK(!PluginSnapshots_ReadSkillXp(&stats, 3, &xp, &from, &to)); /* not said by the server */
    CHECK(xp == -1);
    stats.last_seen_level[3] = 2;
    CHECK(PluginSnapshots_ReadSkillXp(&stats, 3, &xp, &from, &to));
    CHECK(xp == 90);
    CHECK(from == 83);
    CHECK(to == 174);
    stats.base_level[3] = RS_PLAYER_STATS_LEVEL_MAX;
    CHECK(PluginSnapshots_ReadSkillXp(&stats, 3, NULL, NULL, &to));
    CHECK(to == 0);
}

static void
test_containers(void)
{
    static struct InvManager inventories;
    int const objs[] = { 995, 0, 4151 };
    int const counts[] = { 1000, 0, 1 };
    int const backpack = PluginSnapshots_GetContainerId(TORIRS_INVENTORY_BACKPACK);
    int obj = -1;
    int count = -1;

    InvManager_Init(&inventories);
    CHECK(PluginSnapshots_GetContainerId(-7) == INV_MANAGER_CONTAINER_NONE);
    CHECK(PluginSnapshots_CountContainerSlots(&inventories, -1) == 0);
    CHECK(PluginSnapshots_CountContainerSlots(&inventories, 9999) == 0);
    (void)InvManager_ServerContainer(&inventories, backpack, 3);
    InvManager_ApplyFull(&inventories, backpack, objs, counts, 3);
    CHECK(PluginSnapshots_CountContainerSlots(&inventories, backpack) >= 3);
    CHECK(PluginSnapshots_ReadContainerSlot(&inventories, backpack, 0, &obj, &count));
    CHECK(count == 1000);
    CHECK(obj == InvManager_GetObj(&inventories, backpack, 0));
    CHECK(!PluginSnapshots_ReadContainerSlot(&inventories, backpack, -1, &obj, &count));
    CHECK(!PluginSnapshots_ReadContainerSlot(&inventories, backpack, 1000, &obj, &count));
    InvManager_Free(&inventories);
}

static void
test_loot(void)
{
    struct LootRow rows[] = {
        { .obj_id = 526, .qty = 2, .value = 60 }
    };
    struct LootSource sources[] = {
        { .id = 8, .name = "Goblin", .kill_count = 3, .rows = rows, .row_count = 1 },
        { .id = 9 }
    };
    struct LootStore const loot = { .sources = sources, .source_count = 2 };
    struct ToriRS_LootSource source;
    struct ToriRS_LootRow row;

    CHECK(PluginSnapshots_ReadLootSource(&loot, 0, &source));
    CHECK(source.kill_count == 3);
    CHECK(strcmp(source.name, "Goblin") == 0);
    CHECK(PluginSnapshots_ReadLootSource(&loot, 1, &source));
    CHECK(source.name[0] == '\0');
    CHECK(!PluginSnapshots_ReadLootSource(&loot, 2, &source));
    CHECK(PluginSnapshots_ReadLootRow(&loot, 8, 0, &row));
    CHECK(row.quantity == 2);
    CHECK(!PluginSnapshots_ReadLootRow(&loot, 8, 1, &row));
    CHECK(!PluginSnapshots_ReadLootRow(&loot, 10, 0, &row));
    CHECK(PluginSnapshots_HasLootSource(&loot, 9));
    CHECK(!PluginSnapshots_HasLootSource(&loot, 10));
}

static void
test_references(void)
{
    struct ToriRS_WidgetRef const nothing = { 0 };
    struct ToriRS_WidgetRef const widget = {
        { 77, 12, 5 }
    };

    CHECK(PluginSnapshots_GetNodeRef(nothing).incarnation == 0);
    CHECK(PluginSnapshots_GetNodeRef(widget).tree_instance == 77);
    CHECK(PluginSnapshots_GetNodeRef(widget).index == 11);
    CHECK(PluginSnapshots_GetNodeRef(widget).incarnation == 5);
}

/* ---- in a small world: two items on the ground and a player ---- */

enum
{
    WORLD_SIZE = 104,
    BASE = 3200, /* the root map's corner */
    MARK_OF_GRACE = 11849,
    BONES = 526,
    PLAYER = 1
};

static struct GameWorld* g_world;

static void
add_ground_item(
    int obj,
    int x,
    int z)
{
    (void)GameWorld_AddItem(
        g_world,
        (struct GameWorldTile){ .x = BASE + x, .z = BASE + z },
        &(struct GroundItem){ .obj = obj, .count = 1, .name = obj == BONES ? "Bones" : "Mark" });
}

static void
make_world(void)
{
    struct WorldEntityFacet_IdleAnimations const none = { 0 };
    int index;

    g_world = GameWorld_New();
    g_world->root->_scene_size = WORLD_SIZE;
    g_world->root->_base_tile_x = g_world->root->_base_tile_z = BASE;
    g_world->root->load_complete = true;
    /* The root map is in use: of whatever sort, but one. */
    g_world->view[0] = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*g_world->view[0]));
    CHECK(g_world->view[0]);
    g_world->view[0]->current_map.kind = WORLD_BUILD_NONE + 1;
    g_world->sync.local_pid = PLAYER;
    index = World_PlayerSpawn(g_world->root, 1, 0, 10, 10, none);
    RS_EntitySync_RegisterPlayer(&g_world->sync, PLAYER, 1, index);
    add_ground_item(BONES, 20, 21);
    add_ground_item(MARK_OF_GRACE, 30, 31);
}

static void
test_player(void)
{
    struct WalkTarget const target = { BASE + 40, BASE + 41 };
    struct WorldEntity_Player* const player = GameWorld_LocalPlayer(g_world);
    struct ToriRS_PlayerSnapshot out;

    player->pathing.route_length = 0;
    PluginSnapshots_FillPlayer(g_world, player, NULL, &out);
    CHECK(out.true_x == BASE + player->grid_position.x);
    CHECK(out.dest_x == out.true_x);
    CHECK(out.flag_x == -1);
    player->pathing.route_length = 1; /* a step that is still to be walked */
    player->pathing.route_x[0] = 12;
    player->pathing.route_z[0] = 13;
    PluginSnapshots_FillPlayer(g_world, player, &target, &out);
    CHECK(out.true_x == BASE + 12);
    CHECK(out.true_z == BASE + 13);
    CHECK(out.dest_x == BASE + 40);
    CHECK(out.flag_z == BASE + 41);
}

static void
test_ground_item(void)
{
    int at = -1;
    struct WorldEntity_ObjStack const* const item =
        GameWorld_NextItem(GameWorld_GetRootMap(g_world), &at);
    struct ToriRS_GroundItemSnapshot out;

    CHECK(item);
    PluginSnapshots_FillGroundItem(g_world, item, 77, &out);
    CHECK(out.cost == 77);
    CHECK(out.tile_x == BASE + item->grid_position.x);
    CHECK(out.obj_id == item->obj_id);
}

static void
test_highlights(void)
{
    static struct RS_HighlightState highlights;
    struct HighlightSnapshots h;
    int const group = 2;

    HighlightSnapshots_Init(&h);
    HighlightSnapshots_Update(&h, &highlights, g_world);
    CHECK(h.all.count == 0);
    HighlightSnapshots_NoteScriptChange(&h, &highlights);
    CHECK(!HighlightSnapshots_NeedsPlugin(&h, &highlights, g_world));

    RS_HighlightSetup(&highlights, RS_HIGHLIGHT_OBJTYPE, group, 0x1ff8040, 1, 200, 1);
    CHECK(RS_HighlightOn(&highlights, RS_HIGHLIGHT_OBJTYPE, group, 4000, 0, 0));
    HighlightSnapshots_NoteScriptChange(&h, &highlights);
    CHECK(h.has_active_group);
    CHECK(!HighlightSnapshots_NeedsPlugin(&h, &highlights, g_world)); /* none lies there */
    CHECK(RS_HighlightOn(&highlights, RS_HIGHLIGHT_OBJTYPE, group, MARK_OF_GRACE, 0, 0));
    HighlightSnapshots_NoteScriptChange(&h, &highlights);
    CHECK(HighlightSnapshots_NeedsPlugin(&h, &highlights, g_world));

    RS_HighlightSetup(&highlights, RS_HIGHLIGHT_TILE, group, 0x123456, 1, 90, 1);
    CHECK(RS_HighlightOn(
        &highlights,
        RS_HIGHLIGHT_TILE,
        group,
        RS_HIGHLIGHT_COORD(0, BASE + 5, BASE + 6),
        RS_HIGHLIGHT_COORD(0, BASE + 5, BASE + 6),
        0));
    HighlightSnapshots_Update(&h, &highlights, g_world);
    CHECK(h.all.count == 2);
    CHECK(h.all.items[0].kind == TORIRS_HIGHLIGHT_TILE);
    CHECK(h.all.items[0].tile_x == BASE + 5);
    CHECK(h.all.items[0].rgb == 0x123456);
    CHECK(h.all.items[1].kind == TORIRS_HIGHLIGHT_OBJ);
    CHECK(h.all.items[1].tile_x == BASE + 30);
    CHECK(h.all.items[1].rgb == 0xff8040);
    CHECK(h.locs_revision == highlights.revision);
    HighlightSnapshots_NoteLocChange(&h);
    CHECK(h.locs_revision == -1);
    HighlightSnapshots_Clear(&h);
    CHECK(h.all.count == 0);
}

/* "Mark tile" in an instance: the mark is of the place that is copied, and shows in each copy of
 * it. */
static void
test_marked_tile_in_instance(void)
{
    enum
    {
        GROUP = RS_HIGHLIGHT_GROUP_TILE_MARKERS
    };
    static struct RS_HighlightState highlights;
    struct WorldAsk* const map = &g_world->view[0]->current_map;
    struct WorldAsk const before = *map;
    int32_t const square = (3212 / 8) << 14 | (3424 / 8) << 3; /* the zone, of Varrock's square */
    struct HighlightSnapshots h;

    HighlightSnapshots_Init(&h);
    RS_HighlightReset(&highlights);
    RS_HighlightSetup(&highlights, RS_HIGHLIGHT_TILE, GROUP, 0x00ff00, 2, 50, 90);
    CHECK(RS_HighlightOn(
        &highlights, RS_HIGHLIGHT_TILE, GROUP, -1, RS_HIGHLIGHT_COORD(0, 3212, 3424), 1));
    HighlightSnapshots_NoteScriptChange(&h, &highlights);
    CHECK(!HighlightSnapshots_NeedsPlugin(&h, &highlights, g_world)); /* it is elsewhere */

    map->kind = WORLD_BUILD_INSTANCE;
    map->scene_size = WORLD_SIZE;
    map->zone_x = BASE / 8 + 6;
    map->zone_z = BASE / 8 + 6;
    map->templates[(0 * 13 + 1) * 13 + 2] = square;
    map->templates[(0 * 13 + 4) * 13 + 5] = square | 1 << 1; /* turned by a quarter */
    HighlightSnapshots_NoteMapChange(&h);
    CHECK(HighlightSnapshots_NeedsPlugin(&h, &highlights, g_world));
    HighlightSnapshots_Update(&h, &highlights, g_world);
    CHECK(h.all.count == 2);
    CHECK(h.all.items[0].tile_x == BASE + 1 * 8 + 4 && h.all.items[0].tile_z == BASE + 2 * 8);
    CHECK(h.all.items[1].tile_x == BASE + 4 * 8 && h.all.items[1].tile_z == BASE + 5 * 8 + 3);

    *map = before;
    HighlightSnapshots_NoteMapChange(&h);
    HighlightSnapshots_Update(&h, &highlights, g_world);
    CHECK(h.all.count == 0);
    HighlightSnapshots_Clear(&h);
}

static void
test_instance_zone(void)
{
    struct ToriRS_InstanceZone out;

    CHECK(!PluginSnapshots_FillInstanceZone(0, &out));
    CHECK(PluginSnapshots_FillInstanceZone(2 << 24 | 400 << 14 | 401 << 3 | 3 << 1, &out));
    CHECK(out.template_tile_x == 3200);
    CHECK(out.template_tile_z == 3208);
    CHECK(out.template_level == 2);
    CHECK(out.rotation == 3);
}

int
main(void)
{
    ToriMem_Init();
    ToriMem_InstallAll();
    test_item();
    test_npc();
    test_sequence();
    test_skills();
    test_containers();
    test_loot();
    test_references();
    test_instance_zone();
    make_world();
    test_player();
    test_ground_item();
    test_highlights();
    test_marked_tile_in_instance();
    GameWorld_Free(g_world);
    printf("pluginsnapshots_alone: PASS\n");
    return 0;
}
