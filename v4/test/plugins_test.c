/*
 * What plugins are told, held against what is there: this test is a plugin
 * itself, keeps a book of the npcs, the items, the varps and the inventories it
 * is told of, and looks after every tick of a real recording whether the book
 * is right. Then what it draws, puts into the world and onto the interface, and
 * that all of it is gone with it. All of v3's plugins run beside it.
 */
#include "game/background_tasks.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/interface_changes.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_minimenu_build.h"
#include "game/world_changes.h"
#include "interface/interface.h"
#include "interface/interface_internal.h"
#include "mem/torirs_mem_libs.h"
#include "perf/frame_history.h"
#include "platform/platform_x_io.h"
#include "platform/plugin_window.h"
#include "playerdata/variables.h"
#include "plugin/torirs_plugin_api.h"
#include "plugins/plugins.h"
#include "pluginsnapshots/widget_snapshots.h"
#include "pluginwindow/plugin_page.h"
#include "render/torirs_renderer_kind.h"
#include "scripts/scripts.h"
#include "task/workers/task_workers.h"
#include "telemetry/telemetry.h"
#include "test/recorded_server.h"
#include "test/run_frame.h"
#include "ui/torirs_chrome_exec.h"
#include "ui/torirs_chrome_shell.h"
#include "world/game_world.h"
#include <sys/stat.h>

#include <rscache.h>
#include <stddef.h>
#include <unistd.h>

#define TOP 161
#define TICKS 500
#define FRAMES 5 /* a tick: more than enough for what is sent in it */
#define KEEPS "tile-indicator-c"
#define SETTINGS "v4/build/plugins_test/settings.ini"
#define FIELD_HAS "40" /* how much of the true tile is filled, by KEEPS' own settings */
#define NEST 5075
#define MY_ROW "Write into the book"
#define WORD_ROW "Press the word"
#define MARK_OF_GRACE 11849
#define VARPS 16384
#define BOOK 4096
#define NPCS 65536 /* a slot is of 16 bits */

static struct PlatformX_IO* g_px;
static struct GameCore* g_core;
static struct Server g_server;
static int g_frame;
static struct PluginWindow* g_window; /* NULL: the platform has none */

/* ---- the plugin ---- */

static struct ToriRS_Api* g_api; /* NULL: it does not run */
static struct
{
    int npcs[NPCS]; /* by slot: its type; -1 none */
    struct ToriRS_GroundItemSnapshot items[BOOK];
    int item_count;
    int varp_value[VARPS];
    bool varp_told[VARPS];
    int npcs_came;
    int npcs_went;
    int npcs_other;
    int items_came;
    int items_went;
    int items_other;
    int varps;
    int invs;
    int locs;
    int ticks;
    int maps;
    int opened;
    int commands;
    int keys;
    int events;
    bool has_row;
    int rows_chosen;
    int steps;
    int frames;
    bool draws;
} g_book;
static void (*g_wish)(void); /* done in its next frame: v3's host takes some
                                calls only from a callback */
static struct ToriRS_WidgetRef g_word;
static struct ToriRS_SceneInstanceRef g_thing;

static void
on_start(
    struct ToriRS_Api* api,
    void* state)
{
    g_api = api;
}

static void
on_stop(
    struct ToriRS_Api* api,
    void* state)
{
    g_api = NULL;
}

static void
on_npc_spawn(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_NpcSnapshot const* npc)
{
    CHECK(npc->server_slot >= 0 && npc->server_slot < NPCS);
    CHECK(g_book.npcs[npc->server_slot] == -1);
    g_book.npcs[npc->server_slot] = npc->npc_id;
    g_book.npcs_came++;
}

static void
on_npc_retype(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_NpcSnapshot const* npc)
{
    CHECK(g_book.npcs[npc->server_slot] != -1);
    g_book.npcs[npc->server_slot] = npc->npc_id;
    g_book.npcs_other++;
}

static void
on_npc_despawn(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_NpcSnapshot const* npc)
{
    CHECK(g_book.npcs[npc->server_slot] != -1);
    g_book.npcs[npc->server_slot] = -1;
    g_book.npcs_went++;
}

static int
item_at(int entity)
{
    for( int i = 0; i < g_book.item_count; i++ )
        if( g_book.items[i].element_id == entity )
            return i;
    return -1;
}

static void
on_item_spawn(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_GroundItemSnapshot const* item)
{
    CHECK(item_at(item->element_id) == -1);
    CHECK(g_book.item_count < BOOK);
    g_book.items[g_book.item_count++] = *item;
    g_book.items_came++;
}

static void
on_item_changed(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_GroundItemSnapshot const* item)
{
    int const at = item_at(item->element_id);

    CHECK(at >= 0);
    g_book.items[at] = *item;
    g_book.items_other++;
}

static void
on_item_despawn(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_GroundItemSnapshot const* item)
{
    int const at = item_at(item->element_id);

    CHECK(at >= 0);
    g_book.items[at] = g_book.items[--g_book.item_count];
    g_book.items_went++;
}

static void
on_var_changed(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_VarChangedEvent const* event)
{
    CHECK(event->varp >= 0 && event->varp < VARPS);
    CHECK(event->value != event->old);
    CHECK(!g_book.varp_told[event->varp] || g_book.varp_value[event->varp] == event->old);
    g_book.varp_told[event->varp] = true;
    g_book.varp_value[event->varp] = event->value;
    g_book.varps++;
}

static void
on_inventory_changed(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_InventoryChangedEvent const* event)
{
    g_book.invs++;
}

static void
on_loc_changed(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_LocChangedEvent const* event)
{
    struct World const* const world = g_core->world->root;
    struct WorldEntity_Scenery const* const now = GameWorld_FindLoc(
        g_core->world,
        WORLDVIEW_ROOT,
        event->tile_x - world->_base_tile_x,
        event->tile_z - world->_base_tile_z,
        event->level,
        event->shape);

    if( event->loc_id == -1 )
        CHECK(!now);
    else
    {
        CHECK(now);
        CHECK(now->loc_id == event->loc_id);
    }
    g_book.locs++;
}

static void
on_world_loaded(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_WorldLoadedEvent const* event)
{
    g_book.maps++;
}

static void
on_interface(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_InterfaceEvent const* event)
{
    g_book.opened += event->open ? 1 : -1;
}

static enum ToriRS_CallbackResult
on_command(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_CommandEvent const* event)
{
    if( strcmp(event->name, "book") != 0 )
        return TORIRS_CALLBACK_CONTINUE;
    CHECK(strcmp(event->args, "of names") == 0);
    g_book.commands++;
    return TORIRS_CALLBACK_CONSUME;
}

static enum ToriRS_CallbackResult
on_key(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_KeyEvent const* event)
{
    if( event->key != TORIRSK_F5 )
        return TORIRS_CALLBACK_CONTINUE;
    g_book.keys += event->down ? 1 : 100;
    return TORIRS_CALLBACK_CONSUME;
}

static void
on_game_event(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_GameEvent const* event)
{
    g_book.events++;
}

static enum ToriRS_CallbackResult
on_menu_build(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_MenuBuildEvent* event)
{
    if( g_book.has_row )
        CHECK(api->menu.add(api, event, MY_ROW, 41));
    return TORIRS_CALLBACK_CONTINUE;
}

static enum ToriRS_CallbackResult
on_menu_select(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_MenuSelectEvent const* event)
{
    if( !event->owned )
        return TORIRS_CALLBACK_CONTINUE;
    CHECK(event->plugin_tag == 41);
    g_book.rows_chosen++;
    return TORIRS_CALLBACK_CONSUME;
}

static void
on_logic_tick(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_TickEvent const* event)
{
    g_book.steps++;
}

static void
on_frame_start(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_FrameEvent const* event)
{
    g_book.frames++;
    if( g_wish )
        g_wish();
    g_wish = NULL;
}

static void
on_server_tick(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_TickEvent const* event)
{
    g_book.ticks++;
}

static void
on_draw_world(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_Graphics* draw)
{
    struct ToriRS_PlayerSnapshot me;

    if( !g_book.draws )
        return;
    CHECK(api->world.local_player(api, &me));
    CHECK(
        draw->world_tile(
            draw,
            me.true_x,
            me.true_z,
            me.level,
            0x123456,
            0x654321,
            2,
            100,
            TORIRS_TILE_IN_SCENE) == TORIRS_RESULT_OK);
}

static void
on_draw_canvas(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_Graphics* draw)
{
    if( g_book.draws )
        draw->rect(draw, (struct ToriRS_Rect){ 20, 30, 40, 50 }, 0x123456, 200);
}

static struct ToriRS_PluginDef const g_plugin = {
    .struct_size = sizeof(struct ToriRS_PluginDef),
    .id = "book",
    .title = "Book",
    .version = "1",
    .state_size = 1,
    .callbacks =
        {
            .struct_size = sizeof(struct ToriRS_PluginCallbacks),
            .on_start = on_start,
            .on_stop = on_stop,
            .on_frame_start = on_frame_start,
            .on_logic_tick = on_logic_tick,
            .on_server_tick = on_server_tick,
            .on_world_loaded = on_world_loaded,
            .on_npc_spawn = on_npc_spawn,
            .on_npc_retype = on_npc_retype,
            .on_npc_despawn = on_npc_despawn,
            .on_item_spawn = on_item_spawn,
            .on_item_changed = on_item_changed,
            .on_item_despawn = on_item_despawn,
            .on_draw_world = on_draw_world,
            .on_draw_canvas = on_draw_canvas,
            .on_var_changed = on_var_changed,
            .on_interface = on_interface,
            .on_inventory_changed = on_inventory_changed,
            .on_loc_changed = on_loc_changed,
            .on_command = on_command,
        .on_key = on_key,
        .on_menu_build = on_menu_build,
        .on_menu_select = on_menu_select,
        .on_game_event = on_game_event,
        },
};

/* ---- the client ---- */

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

static uint64_t
no_clock(void* user)
{
    CHECK(!"a frame-locked run reads no clock");
    return 0;
}

static struct GameHost g_host = { .now_us = no_clock };

static struct Revision* g_revision; /* of all the games here */

/* The platform's half of the page "Status": what it would have measured, and how often it was
 * asked. */
static int g_measurements;

static void
answer_status_request(void)
{
    struct ToriRS_ClientMonitor const measured = {
        .struct_size = sizeof(measured),
        .sample_serial = (uint64_t)g_measurements + 1,
        .fps = 42,
        .frames = 3,
        .work_mean_us = 4100,
        .work_p99_us = 9200,
        .work_max_us = 31300,
        .renderer = TORIRS_RENDERER_KIND_OPENGL3_DEPTH,
        .context = TORIRS_MONITOR_CONTEXT_LIVE,
        .gpu_state = TORIRS_MONITOR_KNOWN,
        .gpu = "A GPU",
        .gpu_version = "Its driver",
        .gpu_bytes_state = TORIRS_MONITOR_KNOWN,
        .gpu_bytes = 77ull << 20,
        .busy_state = TORIRS_MONITOR_KNOWN,
        .busy_permille = 250,
        .cpu_state = TORIRS_MONITOR_NOT_ON_PLATFORM,
        .heap_in_use_bytes = 120ull << 20,
        .heap_size_state = TORIRS_MONITOR_KNOWN,
        .heap_size_bytes = 240ull << 20,
        .group_count = 2,
        .groups = { { "assets", 80ull << 20 }, { "scene", 40ull << 20 } },
        .process_state = TORIRS_MONITOR_KNOWN,
        .process_bytes = 333ull << 20,
        .net_state = TORIRS_MONITOR_KNOWN,
        .net_in_bytes_per_s = 700,
        .net_out_bytes_per_s = 2048,
        .audio_state = TORIRS_MONITOR_KNOWN,
        .audio_voices = 6,
        .audio_dropped_frames = 7,
        .audio_stolen_voices = 8,
        .worker_state = TORIRS_MONITOR_WORKER_LOST, /* before it said a word of itself */
        .worker_jobs_state = TORIRS_MONITOR_NOT_YET,
        .worker_busy_state = TORIRS_MONITOR_NOT_YET,
        .worker_cpu_state = TORIRS_MONITOR_NOT_YET,
        .worker_heap_state = TORIRS_MONITOR_NOT_YET,
        .worker_store_state = TORIRS_MONITOR_NOT_YET,
    };
    struct FrameHistory frames_done = { 0 };

    if( GameCore_GetStatusRequest(g_core) != STATUS_DUE )
        return;
    for( int i = 0; i < 4; i++ )
        FrameHistory_Push(&frames_done, 4100, (uint64_t)i * 20000);
    GameCore_SetClientStatus(g_core, &measured, &frames_done);
    g_measurements++;
}

static void
frames(int count)
{
    for( ; count > 0; count-- )
    {
        uint64_t const at = 1 + (uint64_t)g_frame++ * 20000;

        serve(&g_server);
        server_give(&g_server, server_waiting(&g_server));
        if( g_window )
            PluginWindow_CollectInput(g_window, GameCore_CommandBus(g_core));
        run_step(g_core, at, at + 20000);
        if( g_window )
            PluginWindow_DrawContent(
                g_window, GameCore_CommandBus(g_core), GameCore_GetPluginWindowContent(g_core));
        end_frame(g_core, at + 20000);
        answer_status_request();
    }
}

static void
start(
    enum GamePlugins plugins,
    bool on,
    char const* settings)
{
    struct GameConfig const config = {
        .revision = g_revision,
        .user = "replay",
        .password = "replay",
        .canvas_width = 1066,
        .canvas_height = 523,
        .frame_locked = true,
        .plugins = plugins,
        .plugin_settings = settings,
        .plugin_settings_text = on ? "[plugin:any]\nenabled=1\n" : "[plugin:any]\nenabled=0\n",
    };
    int waited = 0;

    memset(&g_book, 0, sizeof(g_book));
    memset(g_book.npcs, -1, sizeof(g_book.npcs));
    g_core = GameCore_New(&config, &g_host);
    server_start(&g_server, g_core);
    for( ; on && !g_core->plugins; waited++ )
    {
        CHECK(waited < 400);
        frames(1);
    }
    if( !on )
        return;
    frames(100); /* the scripts among them are there too */
    CHECK(PluginHost_Started(g_core->plugins->host));
    CHECK(PluginHost_Register(g_core->plugins->host, &g_plugin) >= 0);
    PluginHost_Start(g_core->plugins->host);
    CHECK(g_api);
}

static void
end(void)
{
    free_game(g_core);
    server_stop(&g_server);
    CHECK(!g_api);
}

static void
log_in(void)
{
    for( int i = 0; i < 400 && !Session_IsInGame(g_core->session); i++ )
        frames(1);
    CHECK(Session_IsInGame(g_core->session));
}

/* ---- held against what is there ---- */

static void
check_book(void)
{
    struct ToriRS_NpcSnapshot npc;
    struct ToriRS_GroundItemSnapshot item;
    int npcs = 0;
    int items = 0;

    for( int at = g_api->world.npc_next(g_api, -1, &npc); at >= 0;
         at = g_api->world.npc_next(g_api, at, &npc) )
    {
        if( g_book.npcs[npc.server_slot] != npc.npc_id )
            printf(
                "     tick %d slot %d: told %d, is %d, base %d\n",
                g_book.ticks,
                npc.server_slot,
                g_book.npcs[npc.server_slot],
                npc.npc_id,
                npc.base_npc_id);
        CHECK(g_book.npcs[npc.server_slot] == npc.npc_id);
        npcs++;
    }
    CHECK(npcs == g_book.npcs_came - g_book.npcs_went);
    for( int at = g_api->world.item_next(g_api, -1, &item); at >= 0;
         at = g_api->world.item_next(g_api, at, &item) )
    {
        int const mine = item_at(item.element_id);

        CHECK(mine >= 0);
        CHECK(g_book.items[mine].obj_id == item.obj_id);
        CHECK(g_book.items[mine].count == item.count);
        CHECK(g_book.items[mine].tile_x == item.tile_x);
        CHECK(g_book.items[mine].tile_z == item.tile_z);
        items++;
    }
    CHECK(items == g_book.item_count);
    for( int i = 0; i < VARPS; i++ )
        if( g_book.varp_told[i] )
            CHECK(PlayerData_GetVarp(g_core->player_data, i) == g_book.varp_value[i]);
}

static void
turn_all_on(void)
{
    struct ToriRS_PluginHost* const host = g_core->plugins->host;
    int on = 0;

    for( int i = 0; i < PluginHost_Count(host); i++ )
        PluginHost_SetEnabled(host, i, true);
    frames(3);
    for( int i = 0; i < PluginHost_Count(host); i++ )
        if( PluginHost_IsRunning(host, i) )
            on++;
        else
        {
            char const* const why = PluginHost_Error(host, i);

            printf("     %s: %s\n", PluginHost_Name(host, i), why ? why : "does not run");
        }
    CHECK(on == PluginHost_Count(host));
    OK("%d plugins run", on);
}

/* Each on the way that it has in the client. */
static void
test_asked(void)
{
    struct RS_CS2Host* const host = g_core->cs2;
    struct RS_CS2SocialSend line = { .kind = RS_CS2_SOCIAL_SEND_CHEAT };
    struct RevPacket text = { .packet_type = PKT_NAME_IF_SETTEXT };
    int const sent = g_server.sent_in_game;
    int const events = g_book.events;

    snprintf(line.text, sizeof(line.text), "book of names");
    RS_CS2_OutPush(&host->outbox, RS_CS2_OUT_SEND, &line);
    GameCore_HandleScriptOutbox(g_core);
    CHECK(g_book.commands == 1);
    CHECK(g_server.sent_in_game == sent);
    OK("a command goes to the plugin that has it, and not to the server");

    CHECK(g_book.keys == 0);
    (void)CmdBus_PushKey(GameCore_CommandBus(g_core), TORIRS_CMD_INPUT_KEY_DOWN, TORIRSK_F5);
    frames(1);
    CHECK(g_book.keys == 1);
    (void)CmdBus_PushKey(GameCore_CommandBus(g_core), TORIRS_CMD_INPUT_KEY_UP, TORIRSK_F5);
    frames(1);
    CHECK(g_book.keys == 101);
    OK("a key");

    text._if_settext.component_id = 153 << 16 | 4;
    text._if_settext.text = "You have completed a quest!";
    CHECK(GameCore_HandleInterfacePacket(g_core, &text));
    CHECK(g_book.events == events + 1);
    OK("what the server writes on a component");
}

static void
test_told(void)
{
    int ticks = g_rec.frames[g_rec.frame_count - 1].tick;

    ticks = ticks < TICKS ? ticks : TICKS;
    for( int tick = 0; tick < ticks; tick++ )
    {
        send_tick(&g_server, tick);
        frames(FRAMES);
        check_book();
    }
    CHECK(g_book.npcs_came > 0);
    CHECK(g_book.varps > 0);
    CHECK(g_book.invs > 0);
    CHECK(g_book.maps > 0);
    CHECK(g_book.opened > 0);
    CHECK(g_book.ticks > 0);
    CHECK(g_book.ticks <= ticks);
    CHECK(g_book.steps >= ticks * FRAMES);
    OK("%d ticks, npcs %d came %d went %d other, items %d %d %d, %d varps, %d "
       "inventories, %d locs",
       g_book.ticks,
       g_book.npcs_came,
       g_book.npcs_went,
       g_book.npcs_other,
       g_book.items_came,
       g_book.items_went,
       g_book.items_other,
       g_book.varps,
       g_book.invs,
       g_book.locs);
    test_asked();
}

static void
press(
    int button,
    int x,
    int y)
{
    (void)CmdBus_PushMouseMove(GameCore_CommandBus(g_core), x, y);
    frames(1);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(g_core), TORIRS_CMD_INPUT_MOUSE_DOWN, (uint8_t)button, x, y);
    frames(1);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(g_core), TORIRS_CMD_INPUT_MOUSE_UP, (uint8_t)button, x, y);
    frames(1);
}

static void
ask_keyboard(void)
{
    g_api->input.text_input(g_api, true);
}

static void
test_menu(void)
{
    struct UIMinimenu const* const menu = &g_core->pointer.interaction.minimenu;
    struct UITreeEmitDesc const view = g_core->picture.world_entry;
    int const x = view.x + view.w / 3;
    int const y = view.y + view.h / 2;
    int row = -1;
    int sent;

    g_book.has_row = true;
    press(TORIRSM_RIGHT, x, y);
    CHECK(menu->visible);
    for( int i = 0; i < menu->option_count; i++ )
        if( strcmp(menu->options[i].text, MY_ROW) == 0 )
            row = i;
    CHECK(row >= 0);
    CHECK(g_book.rows_chosen == 0);
    sent = g_server.sent_in_game;
    press(TORIRSM_LEFT, menu->x + menu->width / 2, UIMinimenu_OptionY(menu, row));
    CHECK(!menu->visible);
    CHECK(g_book.rows_chosen == 1);
    CHECK(
        g_server.sent_in_game - sent <= 6); /* no more than a keepalive and where the pointer is */
    g_book.has_row = false;
    OK("a row in the menu, and who chooses it chooses the plugin's");

    CHECK(!g_core->phone.keyboard.plugin_on);
    g_wish = ask_keyboard;
    frames(2);
    CHECK(g_core->phone.keyboard.plugin_on);
    OK("the keyboard of the screen");
}

/* ---- what it does ---- */

static int
drawn_over_all(void)
{
    struct PluginDrawing const* const d = &g_core->plugins->drawn_over_all;

    for( int i = 0; i < d->count; i++ )
        if( d->items[i].color == 0xff123456u && d->items[i].x == 20 && d->items[i].y == 30 &&
            d->items[i].w == 40 && d->items[i].h == 50 )
            return 1;
    return 0;
}

static int
marks_of_mine(void)
{
    int n = 0;

    for( int i = 0; i < g_core->plugins->ground_mark_count; i++ )
        n += (g_core->plugins->ground_marks[i].fill_colour & 0xffffffu) == 0x123456;
    return n;
}

static bool
word_is_there(void)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    for( int i = 0; i < (int)tree->component_count; i++ )
        if( UITree_CompType(tree, i) == UIELEM_RS_TEXT && UITree_CompRsText(tree, i)->text &&
            strcmp(UITree_CompRsText(tree, i)->text, "a word of mine") == 0 )
            return true;
    return false;
}

static int g_word_presses;
static struct ToriRS_WidgetBounds g_word_at;

static void
on_word_pressed(
    struct ToriRS_Api* api,
    void* user,
    struct ToriRS_WidgetEvent const* event)
{
    CHECK(event->operation == 1);
    g_word_presses++;
}

static void
measure_word(void)
{
    CHECK(g_api->widgets.bounds(g_api->widgets.context, g_word, &g_word_at) == TORIRS_CONTRACT_OK);
}

static void
put_things(void)
{
    struct ToriRS_WidgetApi const* const w = &g_api->widgets;
    struct ToriRS_WidgetRef viewport;
    struct ToriRS_PlayerSnapshot player;
    struct ToriRS_MeshRef mesh;

    CHECK(w->find(w->context, "viewport", &viewport) == TORIRS_CONTRACT_OK);
    CHECK(w->create_text(w->context, viewport, "word", &g_word) == TORIRS_CONTRACT_OK);
    CHECK(w->set_text(w->context, g_word, "a word of mine") == TORIRS_CONTRACT_OK);
    CHECK(w->set_position(w->context, g_word, 100, 60) == TORIRS_CONTRACT_OK);
    CHECK(w->set_size(w->context, g_word, 90, 20) == TORIRS_CONTRACT_OK);
    CHECK(
        w->set_on_op(w->context, g_word, 1, WORD_ROW, on_word_pressed, NULL) == TORIRS_CONTRACT_OK);

    CHECK(g_api->world.local_player(g_api, &player));
    CHECK(g_api->scene.mesh_create(g_api, &mesh) == TORIRS_RESULT_OK);
    CHECK(g_api->scene.mesh_vertex(g_api, mesh, -64, 0, -64) == TORIRS_RESULT_OK);
    CHECK(g_api->scene.mesh_vertex(g_api, mesh, 64, 0, -64) == TORIRS_RESULT_OK);
    CHECK(g_api->scene.mesh_vertex(g_api, mesh, 0, -200, 64) == TORIRS_RESULT_OK);
    CHECK(g_api->scene.mesh_face(g_api, mesh, 0, 1, 2, 1000, 0) == TORIRS_RESULT_OK);
    CHECK(g_api->scene.instance_create(g_api, &g_thing) == TORIRS_RESULT_OK);
    CHECK(g_api->scene.instance_mesh(g_api, g_thing, mesh) == TORIRS_RESULT_OK);
    CHECK(
        g_api->scene.instance_position(
            g_api, g_thing, player.true_x, player.true_z, player.level, 0, 0) == TORIRS_RESULT_OK);
    g_api->scene.instance_active(g_api, g_thing, true);
}

/* The varp that the client reads as one of its settings. */
static void
set_varp_with_code(
    int code,
    int value)
{
    int varp = 0;

    while( PlayerData_GetVarpClientCode(g_core->player_data, varp) != code )
        CHECK(++varp < 10000);
    GameCore_SetVarp(g_core, varp, value);
}

/* It has no component id, as nothing has that a plugin made. */
static void
test_word_pressed(void)
{
    struct UIMinimenu const* const menu = &g_core->pointer.interaction.minimenu;
    int const before = g_word_presses;
    int x;
    int y;

    g_wish = measure_word;
    frames(2);
    x = g_word_at.x + g_word_at.width / 2;
    y = g_word_at.y + g_word_at.height / 2;
    set_varp_with_code(5, 0); /* the test's server has set it */
    press(TORIRSM_LEFT, x, y);
    CHECK(g_word_presses == before + 1);
    press(TORIRSM_RIGHT, x, y);
    CHECK(menu->visible);
    CHECK(strcmp(menu->options[menu->option_count - 1].text, WORD_ROW) == 0);
    press(
        TORIRSM_LEFT, menu->x + menu->width / 2, UIMinimenu_OptionY(menu, menu->option_count - 1));
    CHECK(!menu->visible);
    CHECK(g_word_presses == before + 2);
    OK("what a plugin has put into the interface is pressed, and has its menu");
}

static void
test_does(void)
{
    struct ToriRS_PluginHost* const host = g_core->plugins->host;
    int const me = PluginHost_IndexOf(host, "book");

    CHECK(marks_of_mine() == 0);
    CHECK(!drawn_over_all());
    g_book.draws = true;
    frames(2);
    CHECK(marks_of_mine() == 1);
    CHECK(drawn_over_all());

    g_wish = put_things;
    frames(10);
    CHECK(word_is_there());
    CHECK(g_api->scene.instance_ready(g_api, g_thing));
    CHECK(g_api->scene.instance_element(g_api, g_thing) > 0);
    test_word_pressed();
    OK("a mark, a rectangle, a word in the interface, a thing in the world");

    PluginHost_ConfigSet(host, PluginHost_IndexOf(host, KEEPS), "true_color", "#102030");
    PluginHost_SetEnabled(host, me, false);
    CHECK(!g_api);
    frames(3);
    CHECK(!word_is_there());
    CHECK(marks_of_mine() == 0);
    CHECK(!drawn_over_all());
    OK("it is switched off: nothing of it is left");
    PluginHost_SetEnabled(host, me, true);
    frames(2);
    CHECK(g_api);
}

/* ---- an item that a plugin puts over the game's ---- */

static struct ToriRS_WidgetRef g_cell;
static int g_cover; /* -1: it takes its own away again */

static void
cover_cell(void)
{
    struct ToriRS_WidgetApi const* const w = &g_api->widgets;

    CHECK(
        (g_cover < 0 ? w->reset(w->context, g_cell)
                     : w->set_item(w->context, g_cell, g_cover, 1, -1)) == TORIRS_CONTRACT_OK);
}

static void
cover_with(int obj)
{
    g_cover = obj;
    g_wish = cover_cell;
    frames(1);
}

/* The picture has what is on this node. */
static bool
is_listed(int32_t node)
{
    struct UITreeEmitBuffer const* const list = g_core->picture.interface_list;

    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_SPRITE && list->cmds[i].node_index == node &&
            list->cmds[i].scene_id ==
                UITree_CompItemSceneId(Interface_GetTree(g_core->interface), node) )
            return true;
    return false;
}

/* A picture of the game's own becomes a cell with an item in it: one of a file, for scripts make
 * theirs anew. */
static int32_t
make_cell(int obj)
{
    struct UITreeEmitBuffer const* const list = g_core->picture.interface_list;
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    CHECK(list);
    for( int i = 0; i < list->count; i++ )
    {
        int32_t const node = list->cmds[i].node_index;

        if( list->cmds[i].kind != UITREE_EMIT_SPRITE || node < 0 ||
            UITree_CompType(tree, node) != UIELEM_RS_GRAPHIC || UITree_CompDynamic(tree, node) ||
            UITree_CompPluginOwner(tree, node) )
            continue;
        GameCore_SetComponentObj(g_core, node, obj, 1, 0);
        frames(20);
        CHECK(is_listed(node));
        return node;
    }
    CHECK(!"no such component");
    return -1;
}

static bool
is_held(int icon)
{
    for( int asset = 0; (asset = Interface_NextAsset(g_core->interface, asset)); )
        if( asset == icon )
            return true;
    return false;
}

/* As if something had been closed: what no node shows is let go. */
static void
look(void)
{
    g_core->interface->assets.scan_is_due = true;
    frames(2);
}

/* What the revision says of the client's behaviour, a player has otherwise: in the game's own copy,
 * and he can go back. */
static void
test_rules(void)
{
    struct ToriRS_ClientApi const* const client = g_api->client;
    int const said = g_revision->features.painter_draw_distance;
    int const nearest = g_revision->profile.camera.zoom_closest;
    int const other = said == 40 ? 50 : 40;
    int value = 0;

    client->feature_set(g_api, "draw_distance", other);
    client->feature_set(g_api, "camera_zoom_band", 3);
    CHECK(client->feature_get(g_api, "draw_distance", &value) && value == other);
    CHECK(g_core->rules.features.painter_draw_distance == other);
    CHECK(g_core->rules.camera.zoom_closest < nearest);
    CHECK(g_revision->features.painter_draw_distance == said);
    CHECK(g_revision->profile.camera.zoom_closest == nearest);
    client->feature_set(g_api, "draw_distance", TORIRS_FEATURE_UNSET);
    client->feature_set(g_api, "camera_zoom_band", TORIRS_FEATURE_UNSET);
    CHECK(g_core->rules.features.painter_draw_distance == said);
    CHECK(g_core->rules.camera.zoom_closest == nearest);
    OK("a rule of the revision is another one for this player, and the revision's again");
}

static void
test_items(void)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);
    int const own_obj = 1205;
    int32_t const node = make_cell(own_obj);
    int const own = UITree_CompItemSceneId(tree, node);
    int held;
    int last;

    g_cell = PluginSnapshots_MakeWidgetRef(g_core->interface, node);
    look();
    held = g_core->interface->assets.locked_count;
    for( int i = 0; i < 100; i++ )
        cover_with(1100 + i);
    CHECK(UITree_CompItemId(tree, node) == 1199);
    last = UITree_CompItemSceneId(tree, node);
    CHECK(last > 0 && last != own);
    look();
    CHECK(is_held(own));
    CHECK(is_held(last));
    CHECK(g_core->interface->assets.locked_count <= held + 1);
    OK("a hundred items over the game's own: the last one is locked, and the game's");

    cover_with(-1);
    frames(2);
    CHECK(UITree_CompItemId(tree, node) == own_obj);
    CHECK(UITree_CompItemSceneId(tree, node) == own);
    look();
    CHECK(is_held(own));
    CHECK(!is_held(last));
    /* A script may have hidden it since. */
    CHECK(is_listed(node) || UITree_NodeOrAncestorDisplayHidden(tree, node));
    OK("it takes its own away: the game's is there again, and nothing else is locked");

    /* The game puts another one there: the plugin's goes for good. */
    cover_with(1100);
    GameCore_SetComponentObj(g_core, node, own_obj, 1, 0);
    look();
    CHECK(UITree_CompItemId(tree, node) == own_obj);
    cover_with(1101);
    look();
    CHECK(is_held(UITree_CompItemSceneId(tree, node)));
    PluginHost_SetEnabled(
        g_core->plugins->host, PluginHost_IndexOf(g_core->plugins->host, "book"), false);
    look();
    CHECK(UITree_CompItemId(tree, node) == own_obj);
    CHECK(is_held(UITree_CompItemSceneId(tree, node)));
    CHECK(g_core->interface->assets.locked_count <= held + 1);
    PluginHost_SetEnabled(
        g_core->plugins->host, PluginHost_IndexOf(g_core->plugins->host, "book"), true);
    frames(2);
    OK("nor is anything of it left when the game writes there, or when the plugin ends");
}

static void
test_kept(char const* settings)
{
    struct ToriRS_PluginHost* host;
    int of;

    start(GAME_PLUGINS_ALL, true, settings);
    host = g_core->plugins->host;
    of = PluginHost_IndexOf(host, KEEPS);
    CHECK(of >= 0);
    CHECK(PluginHost_IsRunning(host, of));
    CHECK(strcmp(PluginHost_ConfigGet(host, of, "true_color"), "#102030") == 0);
    end();
    OK("a setting is there the next time");
}

/* ---- polygons ---- */

static bool
inside(
    int const* xs,
    int const* ys,
    int count,
    double x,
    double y)
{
    bool is = false;

    for( int i = 0, j = count - 1; i < count; j = i++ )
        if( (ys[i] > y) != (ys[j] > y) &&
            x < (double)(xs[j] - xs[i]) * (y - ys[i]) / (ys[j] - ys[i]) + xs[i] )
            is = !is;
    return is;
}

/* How far it is to the next edge. */
static double
to_edge(
    int const* xs,
    int const* ys,
    int count,
    double x,
    double y)
{
    double least = 1e18;

    for( int i = 0; i < count; i++ )
    {
        int const j = (i + 1) % count;
        double const dx = xs[j] - xs[i];
        double const dy = ys[j] - ys[i];
        double t = ((x - xs[i]) * dx + (y - ys[i]) * dy) / (dx * dx + dy * dy);
        double ex;
        double ey;

        t = t < 0 ? 0 : t > 1 ? 1 : t;
        ex = x - xs[i] - t * dx;
        ey = y - ys[i] - t * dy;
        if( ex * ex + ey * ey < least )
            least = ex * ex + ey * ey;
    }
    return least;
}

/* How many of the filled pieces have the point. */
static int
pieces_at(
    struct PluginDrawing const* d,
    double x,
    double y)
{
    int xs[256];
    int ys[256];
    int n = 0;
    int have = 0;

    for( int i = 0; i < d->count; i++ )
        if( d->items[i].kind == UITREE_ENTITY_OVERLAY_POLY_BEGIN )
            n = 0;
        else if( d->items[i].kind == UITREE_ENTITY_OVERLAY_POLY_POINT )
        {
            CHECK(n < 256);
            xs[n] = d->items[i].x;
            ys[n++] = d->items[i].y;
        }
        else if( d->items[i].kind == UITREE_ENTITY_OVERLAY_POLY_END )
            have += inside(xs, ys, n, x, y);
    return have;
}

static void
check_polygon(
    int const* xs,
    int const* ys,
    int count)
{
    struct PluginDrawing d = { 0 };
    int in = 0;

    (void)PluginDrawing_AddPolygon(&d, xs, ys, count, 0x112233, 255, 0, 0);
    for( int y = 0; y < 120; y++ )
        for( int x = 0; x < 120; x++ )
        {
            if( to_edge(xs, ys, count, x + 0.5, y + 0.5) < 2.3 )
                continue; /* the corners of a piece are whole pixels */
            CHECK(pieces_at(&d, x + 0.5, y + 0.5) == (int)inside(xs, ys, count, x + 0.5, y + 0.5));
            in += inside(xs, ys, count, x + 0.5, y + 0.5);
        }
    CHECK(in > 500);
    PluginDrawing_Free(&d);
}

#define POLYGON(xs, ys) check_polygon(xs, ys, (int)(sizeof(xs) / sizeof((xs)[0])))

static void
test_polygons(void)
{
    static int const square_x[] = { 10, 100, 100, 10 };
    static int const square_y[] = { 10, 10, 100, 100 };
    static int const ell_x[] = { 10, 50, 50, 110, 110, 10 };
    static int const ell_y[] = { 10, 10, 70, 70, 110, 110 };
    static int const star_x[] = { 60, 93, 7, 113, 27 };
    static int const star_y[] = { 5, 110, 45, 45, 110 };
    static int const tie_x[] = { 10, 110, 10, 110 };
    static int const tie_y[] = { 10, 100, 100, 10 };
    static int const comb_x[] = { 5, 20, 35, 50, 65, 80, 95, 110, 110, 5 };
    static int const comb_y[] = { 10, 80, 10, 80, 10, 80, 10, 80, 110, 110 };

    POLYGON(square_x, square_y);
    POLYGON(ell_x, ell_y);
    POLYGON(star_x, star_y);
    POLYGON(tie_x, tie_y);
    POLYGON(comb_x, comb_y);
    OK("a filled polygon covers what the even-odd rule says, each pixel once");
}

/* ---- none is on: as everybody has it who has not asked for one ---- */

static bool
nothing_of_them(void)
{
    return !g_core->plugins && ToriMem_Plugins()->live_blocks == 0;
}

static void
item_falls(int obj)
{
    struct World const* const world = g_core->world->root;

    GameCore_AddItem(
        g_core,
        (struct GameWorldTile){ .x = world->_base_tile_x + 50, .z = world->_base_tile_z + 50 },
        &(struct PktObjAdd){ .obj_id = obj, .count = 1 },
        0);
}

static void
test_off(void)
{
    int calls = 0;

    CHECK(recording_open(1));
    start(GAME_PLUGINS_ALL, false, SETTINGS);
    log_in();
    GameCore_OpenInterface(g_core, -1, TOP, 0);
    for( int tick = 0; tick < 100; tick++ )
    {
        send_tick(&g_server, tick);
        frames(FRAMES);
        CHECK(nothing_of_them());
        calls += server_waiting(&g_server) == 0;
    }
    CHECK(calls == 100);
    OK("no plugin is on: 100 ticks, no host, and not a byte of theirs");

    CHECK(g_core->cannon_varp > 0);
    GameCore_SetVarp(g_core, g_core->cannon_varp, 0);
    CHECK(nothing_of_them());
    GameCore_SetVarp(g_core, g_core->cannon_varp, 12345);
    CHECK(g_core->plugins);
    CHECK(PluginHost_Started(g_core->plugins->host));
    CHECK(PluginHost_Count(g_core->plugins->host) == 4);
    frames(5);
    end();
    OK("a cannon stands: the client's own four are there, and no others");

    start(GAME_PLUGINS_ALL, false, SETTINGS);
    log_in();
    CHECK(g_core->raid_group > 0);
    CHECK(nothing_of_them());
    GameCore_NotifyPluginsInterfaceChanged(g_core, TOP, true);
    CHECK(nothing_of_them());
    GameCore_NotifyPluginsInterfaceChanged(g_core, g_core->raid_group, true);
    CHECK(g_core->plugins);
    end();
    OK("so they are for the raid's interface");

    start(GAME_PLUGINS_ALL, false, SETTINGS);
    log_in();
    for( int i = 0; i < 2; i++ )
    {
        struct WorldEntity_ObjStack const item = { .element_id = 1,
                                                   .obj_id = i ? NEST : NEST + 100,
                                                   .count = 1 };

        CHECK(nothing_of_them());
        GameCore_NotifyPluginsItemChanged(g_core, &item, PLUGIN_ITEM_ADDED);
    }
    CHECK(g_core->plugins);
    end();
    OK("and for a bird's nest");

    start(GAME_PLUGINS_ALL, false, SETTINGS);
    log_in();
    for( int tick = 0; tick < 5; tick++ ) /* until there is a map */
    {
        send_tick(&g_server, tick);
        frames(FRAMES);
    }
    CHECK(g_core->highlights.has_active_group); /* the game's own */
    CHECK(nothing_of_them());
    item_falls(NEST + 100);
    GameCore_LoadPluginForHighlights(g_core);
    CHECK(nothing_of_them());
    item_falls(MARK_OF_GRACE);
    GameCore_LoadPluginForHighlights(g_core);
    CHECK(g_core->plugins);
    end();
    OK("and for a thing in the world that a script marks: a mark of grace");
    RsproxRecording_Free(&g_rec);
}

/* ---- their window, on surfaces that only remember ---- */

static struct
{
    struct ToriRSChromeRailSnapshot rail;
    int selects; /* of the rail's entries: this one is pressed. 0: none */
    int begun;
    struct
    {
        char text[64];
        int x;
        int y;
    } words[512];
    int word_count;
    int click_x; /* 0: none */
    int click_y;
    char const* typed; /* NULL: nothing */
    int height;        /* 0: 900 */
    bool rail_lost;
    bool page_lost;
    int rails; /* so often was each drawn */
    int icons;
    int pages;
} g_surface;

static int
surface_begin(void* user)
{
    g_surface.begun++;
    return 1;
}

static void
surface_end(void* user)
{
    g_surface.begun--;
}

static int
surface_rail(
    void* user,
    struct ToriRSChromeRailSnapshot const* rail)
{
    g_surface.rail = *rail;
    g_surface.rails++;
    return 1;
}

static int
surface_icon(
    void* user,
    struct ToriRSChromeRailIcon const* icon)
{
    g_surface.icons++;
    return 1;
}

static int
surface_rail_lost(void* user)
{
    bool const lost = g_surface.rail_lost;

    g_surface.rail_lost = false;
    return lost;
}

static int
surface_page_lost(void* user)
{
    return g_surface.page_lost;
}

static int
surface_rail_poll(
    void* user,
    struct ToriRSChromeRailIntent* out,
    int max)
{
    if( !g_surface.selects )
        return 0;
    *out = (struct ToriRSChromeRailIntent){
        .kind = TORIRS_CHROME_RAIL_INTENT_SELECT,
        .plugin_index = g_surface.selects,
        .selection_generation = g_surface.rail.selection_generation,
        .sequence = 1,
    };
    g_surface.selects = 0;
    return 1;
}

static int
surface_size(
    void* user,
    int* width,
    int* height)
{
    *width = 300;
    *height = g_surface.height ? g_surface.height : 900;
    return 1;
}

static int
surface_input(
    void* user,
    struct ToriRSChromeSurfaceInput* out)
{
    if( g_surface.typed )
    {
        *out = (struct ToriRSChromeSurfaceInput){ .mouse_x = -1, .mouse_y = -1 };
        snprintf(out->text, sizeof(out->text), "%s", g_surface.typed);
        g_surface.typed = NULL;
        return 1;
    }
    if( !g_surface.click_x )
        return 0;
    *out = (struct ToriRSChromeSurfaceInput){
        .mouse_x = g_surface.click_x, .mouse_y = g_surface.click_y, .mouse_down = 1, .mouse_up = 1
    };
    g_surface.click_x = 0;
    return 1;
}

static void
surface_prims(
    void* user,
    struct ToriRSChromePrim const* prims,
    int count,
    int width,
    int height,
    int scale,
    ToriRSChromeNative_Pixels pixels,
    void* pixels_user)
{
    g_surface.word_count = 0;
    g_surface.pages++;
    g_surface.page_lost = false;
    for( int i = 0; i < count && g_surface.word_count < 512; i++ )
        if( prims[i].kind == TORIRS_CHROME_PRIM_TEXT && prims[i].text )
        {
            snprintf(
                g_surface.words[g_surface.word_count].text,
                sizeof(g_surface.words[0].text),
                "%s",
                prims[i].text);
            g_surface.words[g_surface.word_count].x = prims[i].x;
            g_surface.words[g_surface.word_count++].y = prims[i].y;
        }
}

static struct ToriRSChromeExec const g_surfaces = {
    .begin = surface_begin,
    .end = surface_end,
    .rail_sync = surface_rail,
    .rail_icon = surface_icon,
    .rail_poll = surface_rail_poll,
    .take_rail_snapshot_request = surface_rail_lost,
    .surface_size = surface_size,
    .surface_input = surface_input,
    .surface_prims = surface_prims,
    .surface_stale = surface_page_lost,
};

static int
find_words(char const* words)
{
    for( int i = 0; i < g_surface.word_count; i++ )
        if( strcmp(g_surface.words[i].text, words) == 0 )
            return i;
    CHECK(!"the page has no such line");
    return -1;
}

/* The switch is at the right end of the line that has the plugin's name. */
static void
click_switch_of(char const* title)
{
    g_surface.click_y = g_surface.words[find_words(title)].y + 4;
    g_surface.click_x = 270;
}

static void
click_beside(
    char const* words,
    int right)
{
    int const at = find_words(words);

    g_surface.click_x = g_surface.words[at].x + 2 + right;
    g_surface.click_y = g_surface.words[at].y + 4;
}

static char const*
read_settings(void)
{
    static char text[65536];
    FILE* const file = fopen(SETTINGS, "r");

    CHECK(file);
    text[fread(text, 1, sizeof(text) - 1, file)] = '\0';
    fclose(file);
    return text;
}

static bool
is_on_page(char const* words)
{
    for( int i = 0; i < g_surface.word_count; i++ )
        if( strstr(g_surface.words[i].text, words) )
            return true;
    return false;
}

static void
press_keys(
    enum LibToriRS_KeyCode held,
    enum LibToriRS_KeyCode key)
{
    struct ToriRS_CmdBus* const bus = GameCore_CommandBus(g_core);

    (void)CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, held);
    (void)CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, key);
    frames(1);
    (void)CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_UP, key);
    (void)CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_UP, held);
}

/* What the window is drawn on has lost it all: it is drawn once more, and only once. */
static void
test_lost(void)
{
    int const rails = g_surface.rails;
    int const icons = g_surface.icons;
    int const pages = g_surface.pages;

    frames(20);
    CHECK(g_surface.rails == rails);
    CHECK(g_surface.pages == pages);
    g_surface.rail_lost = g_surface.page_lost = true;
    frames(20);
    CHECK(g_surface.rails == rails + 1);
    CHECK(g_surface.pages == pages + 1);
    CHECK(g_surface.icons == icons + g_surface.rail.entry_count - 1);
    OK("nothing changes, and nothing is drawn; what was lost is drawn again");
}

/* "Manage Plugins" in the logout tab of 2004. */
static void
test_menu_row(void)
{
    struct UIMinimenuOption const manage = { .action = RS_MINIMENU_ACTION_PLUGIN_PANEL };
    struct UIMinimenuOption const other = { .action = RS_MINIMENU_ACTION_CHAT_FILTER };

    CHECK(!GameCore_RunManagePluginsRow(g_core, &other));
    CHECK(GameCore_RunManagePluginsRow(g_core, &manage));
    frames(3);
    CHECK(!GameCore_GetPluginWindowContent(g_core)->open);
    CHECK(GameCore_RunManagePluginsRow(g_core, &manage));
    frames(3);
    CHECK(GameCore_GetPluginWindowContent(g_core)->open);
    OK("the row \"Manage Plugins\" closes the page and opens it");
}

/* The platform's half has no part in it: the clipboard is whoever's it is who runs this. */
static void
test_field(int plugin)
{
    struct PluginWindow* const window = g_window;
    char const pasted[] = "7";
    bool keyboard = false; /* the phone's */

    click_beside(PluginHost_Title(g_core->plugins->host, plugin), 0);
    frames(3);
    CHECK(is_on_page("Back to plugins"));
    click_beside(FIELD_HAS, 60); /* the caret goes behind it */
    frames(2);
    CHECK(PluginPage_HasFocus(g_core->plugin_page));
    CHECK(GameCore_SendKeysToPlugins(g_core));
    g_core->features.has_screen_keyboard = true;
    CHECK(GameCore_TakeKeyboardRequest(g_core, &keyboard));
    CHECK(keyboard);
    g_core->features.has_screen_keyboard = false;
    g_surface.typed = "34";
    frames(2);
    CHECK(is_on_page(FIELD_HAS "34"));
    g_window = NULL;
    press_keys(TORIRSK_CTRL, TORIRSK_V);
    CHECK(GameCore_GetPluginWindowContent(g_core)->requests_clipboard);
    CHECK(!GameCore_GetPluginWindowContent(g_core)->clipboard_text);
    (void)CmdBus_Push(
        GameCore_CommandBus(g_core), PLUGIN_WINDOW_PASTED, pasted, sizeof(pasted) - 1);
    frames(1);
    CHECK(!GameCore_GetPluginWindowContent(g_core)->requests_clipboard);
    press_keys(TORIRSK_CTRL, TORIRSK_C);
    CHECK(strcmp(GameCore_GetPluginWindowContent(g_core)->clipboard_text, FIELD_HAS "347") == 0);
    frames(1);
    CHECK(!GameCore_GetPluginWindowContent(g_core)->clipboard_text);
    g_window = window;
    OK("a field of the page takes letters and what is pasted, and gives what is copied");
}

/* A plugin of an older day knows less of the struct, and gets no more than it knows. */
static void
test_older_status_reader(void)
{
    struct ToriRS_PluginEngine const table = PluginExec_Table(g_core);
    struct ToriRS_ClientMonitor out;

    memset(&out, 0x5a, sizeof(out));
    out.struct_size = offsetof(struct ToriRS_ClientMonitor, renderer);
    table.client_monitor(g_core, &out);
    CHECK(out.fps == 42 && out.budget_us == 20000);
    CHECK(out.renderer == 0x5a5a5a5a);
    CHECK(out.struct_size == offsetof(struct ToriRS_ClientMonitor, renderer));
}

/* The page of the client's own settings: "Status" is at its end. */
static void
test_status(void)
{
    char tasks[64];
    int const before = g_measurements;
    struct TaskWorkersStats sealed;

    CHECK(!g_core->status);
    CHECK(GameCore_GetStatusRequest(g_core) == STATUS_NOT_SHOWN);
    g_surface.height = 2400;            /* all of it is seen */
    click_beside("Client Settings", 0); /* it is always on */
    frames(3);
    CHECK(is_on_page("Off: telemetry is off"));
    CHECK(!g_core->status);
    OK("without telemetry the page says so, and nothing is measured");
    click_beside("Back to plugins", 0);
    frames(2);
    ToriTelemetry_Init(); /* as the client does: it is on */
    click_beside("Client Settings", 0);
    frames(3); /* one opens it, one draws it with dashes, and one with what was measured */
    CHECK(g_core->status);
    CHECK(is_on_page("Frame rate"));
    CHECK(!is_on_page("not available") && !is_on_page("not compiled"));
    CHECK(g_measurements == before + 1);
    CHECK(is_on_page("42 fps"));
    CHECK(is_on_page("4.1 avg, 9.2 p99, 31.3 max ms"));
    CHECK(is_on_page("A GPU") && is_on_page("Its driver") && is_on_page("77 MB"));
    CHECK(is_on_page("25%, CPU n/a on this platform"));
    CHECK(is_on_page("120 of 240 MB"));
    CHECK(is_on_page("assets 80, scene 40 MB"));
    CHECK(is_on_page("333 MB resident"));
    CHECK(is_on_page("in 700 B/s, out 2.0 KB/s"));
    CHECK(is_on_page("6 voices, 7 dropped, 8 stolen"));
    CHECK(is_on_page("lost"));
    sealed = TaskWorkers_Stats(Background_Workers(g_core->background));
    CHECK(sealed.here > 0);
    snprintf(tasks, sizeof(tasks), "%d thread, %d inline", sealed.worker, sealed.here);
    CHECK(is_on_page(tasks)); /* the game's own */
    test_older_status_reader();
    OK("the page \"Status\" shows what the platform has measured, and what the game knows");

    frames(250);
    CHECK(g_measurements - before >= 11 && g_measurements - before <= 13);
    OK("in 5.5 seconds it was measured %d times", g_measurements - before);

    click_beside("Back to plugins", 0);
    frames(3);
    CHECK(!g_core->status);
    CHECK(GameCore_GetStatusRequest(g_core) == STATUS_NOT_SHOWN);
    CHECK(g_measurements - before <= 13);
    click_beside("Client Settings", 0);
    frames(2);
    CHECK(g_core->status);
    g_surface.selects = TORIRS_CHROME_SHELL_PAGE_MANAGE; /* the window closes with it */
    frames(3);
    CHECK(!GameCore_GetPluginWindowContent(g_core)->open);
    CHECK(!g_core->status);
    OK("another page, or none: nothing is asked for and nothing is held");
    g_surface.height = 0;
    g_surface.selects = TORIRS_CHROME_SHELL_PAGE_MANAGE;
    frames(3);
    ToriTelemetry_SetMaster(0);
}

static void
test_window(void)
{
    struct ToriRS_PluginHost* host;
    int of;

    (void)unlink(SETTINGS);
    memset(&g_surface, 0, sizeof(g_surface));
    g_window = PluginWindow_New(&g_surfaces);
    g_host.features.has_plugin_window = true;
    start(GAME_PLUGINS_ALL, false, SETTINGS);
    log_in();
    CHECK(!g_core->plugins);
    CHECK(g_surface.rail.entry_count == 1);
    CHECK(g_surface.rail.entries[0].kind == TORIRS_CHROME_RAIL_ENTRY_MANAGE);
    CHECK(!g_surface.begun);
    OK("no plugin is on: a button beside the game, and nothing behind it");

    g_surface.selects = TORIRS_CHROME_SHELL_PAGE_MANAGE;
    frames(10);
    CHECK(g_core->plugins);
    CHECK(g_surface.begun == 1);
    CHECK(g_surface.word_count > 5);
    host = g_core->plugins->host;
    of = PluginHost_IndexOf(host, KEEPS);
    CHECK(!PluginHost_IsRunning(host, of));
    click_switch_of(PluginHost_Title(host, of));
    frames(3);
    CHECK(PluginHost_IsRunning(host, of));
    click_switch_of(PluginHost_Title(host, of));
    frames(3);
    CHECK(!PluginHost_IsRunning(host, of));
    click_switch_of(PluginHost_Title(host, of));
    frames(3);
    OK("it is pressed: all of them are listed, none is on; one is switched on, off, and on");
    test_lost();

    g_surface.selects = TORIRS_CHROME_SHELL_PAGE_MANAGE;
    frames(3);
    CHECK(!g_surface.begun);
    CHECK(!GameCore_GetPluginWindowContent(g_core)->open);
    g_surface.selects = TORIRS_CHROME_SHELL_PAGE_MANAGE;
    frames(3);
    CHECK(g_surface.begun == 1);
    CHECK(is_on_page(PluginHost_Title(host, of)));
    OK("pressed once more it closes, and then it is there again");
    test_menu_row();
    test_status();
    test_field(of);

    end();
    PluginWindow_Free(g_window);
    CHECK(!g_surface.begun);
    CHECK(Plugins_HasSavedSettings(read_settings()));
    g_host.features.has_plugin_window = false;
    g_window = NULL;
    OK("the client is closed, and so is the page; the settings say that it is on");
}

static void
test_settings_say(void)
{
    CHECK(!Plugins_HasSavedSettings(""));
    CHECK(!Plugins_HasSavedSettings(
        "; a comment, camera=1\n[plugin:a]\nenabled=0\ncolour=#FF0000\n"));
    CHECK(Plugins_HasSavedSettings("[plugin:a]\nenabled=0\n\n[plugin:b]\nenabled=1\n"));
    CHECK(Plugins_HasSavedSettings("[plugin:feature-flags]\ncamera_zoom=Off\n"));
    (void)unlink(SETTINGS);
    OK("only settings in which one is on, or of how the client behaves, call for plugins");
}

int
main(void)
{
    char const* const settings = SETTINGS;
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    int npcs = 0;
    int npcs_gone = 0;
    int items_gone = 0;
    long long before;

    (void)send_named; /* recorded_server.h has more than this test needs */
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_MES", "0", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    test_polygons();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("plugins: the rest SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    PlatformX_IO_InitScriptPath(g_px, "script");
    (void)mkdir("v4/build", 0777);
    (void)mkdir("v4/build/plugins_test", 0777);
    test_settings_say(); /* and the last run's are gone */

    before = (long long)ToriMem_LiveTotal();
    g_revision = load_revision(MANIFEST);
    for( int i = 0; recording_open(i); i++ )
    {
        start(GAME_PLUGINS_ALL, true, settings);
        turn_all_on();
        log_in();
        GameCore_OpenInterface(g_core, -1, TOP, 0);
        test_told();
        npcs += g_book.npcs_came;
        npcs_gone += g_book.npcs_went;
        items_gone += g_book.items_went;
        test_menu();
        test_items();
        test_does();
        test_rules();
        end();
        RsproxRecording_Free(&g_rec);
    }
    CHECK(npcs > 1 && npcs_gone > 0 && items_gone > 0);
    test_kept(settings);

    test_off();
    CHECK(recording_open(0));
    test_window();
    RsproxRecording_Free(&g_rec);
    CHECK(recording_open(0));
    start(GAME_PLUGINS_NONE, false, NULL);
    log_in();
    CHECK(!g_core->plugins);
    CHECK(!GameCore_SendCommandToPlugins(g_core, "book of names"));
    end();
    CHECK(g_book.frames == 0);
    OK("a client without plugins has nothing of them");

    RsproxRecording_Free(&g_rec);
    Revision_Free(g_revision);
    ToriMem_PagePoolRelease();
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");

    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    ToriMem_Shutdown();
    printf("plugins: PASS\n");
    return 0;
}
