/*
 * --scriptrun: quest-driver test scripts run INSIDE the server, at CPU speed,
 * by sessionless bots that perceive only what a client would be sent.
 *
 *   torirsserver --scriptrun <test.lua> [--bots N] [--name NAME] [--ticks N]
 *                [--script-root DIR] [--session DIR] [--quiet]
 *                [--tick-ms N] [--control-port N] [--record PATH]
 *
 * THE BOT. One sessionless player per seat (as the bot runner makes them,
 * torirs_server_botrun.c), each with
 *   - a perceived world (scriptrun/scriptrun_core.c): every payload the server
 *     addresses to it (ToriRSServer.packet_sink) decoded with the client's own
 *     parser and entity decoders into the client's own world model;
 *   - a Lua state running the quest driver's parts -- the very list the client
 *     plugin loads (plugin/torirs_plugin_drive_parts.h) -- with api.drive bound
 *     here: reads answer from the perceived world, inputs become the packets a
 *     client sends and go through ToriRSServer_WorldHandle, the one door every
 *     client packet takes.
 * Nothing a bot reads comes from server state: a verb whose only source would
 * be the server answers "unsupported", as it does on a client with no embedded
 * server. Screen verbs (pointer, menus, camera, shots) answer "unsupported".
 * The server's own tick log is the exception, as it is on the client: the
 * raid harness grades from it (t.ticklog), it never feeds a decision.
 *
 * THE CLOCK. No delay between ticks. Each tick: every bot's await is
 * re-tested and its script resumed, inputs land through the packet door, then
 * the world ticks and its packets reach the bots. A script acting on tick n's
 * packets reaches the server on tick n + 1, as a client's click would.
 * `--tick-ms N` paces the loop to at least N ms a tick instead (600 is a live
 * server's clock), for a run something outside the process acts on.
 *
 * THE RECORDING. `--record PATH` writes the first bot's session to PATH as an
 * RSProx recording (torirs_server_recording.h): every payload it is handed,
 * which is every packet a client in its place would be sent, stamped on the
 * tick clock -- 600 ms a tick from the run's start, whatever the loop's own
 * pace -- so the client's replay plays a run made in seconds at a live
 * server's speed (the account site's staff Tests page, website_site_tests.c).
 * Only the server's side is in it: the bot's inputs are not packets until the
 * world decodes them. A bot that relogs (t.relog) ends its recording at the
 * disconnect.
 *
 * THE CONTROL LINK. `--control-port N` listens on 127.0.0.1:N for the game
 * server's control link (torirs_server_control.h, first byte 0xED): the editor
 * server's live link attaches to a running scriptrun exactly as it does to a
 * socket host, and a RELOAD reaches the bots' world at the next tick
 * boundary. No game logins are taken on that port; a connection whose first
 * byte is not 0xED is closed.
 */

#include "torirs_server.h"
#include "mem/torirs_mem.h"
#include "game/rs_effect_log.h"
#include "torirs_server_boot.h"
#include "torirs_server_content.h"
#include "torirs_server_db.h"
#include "torirs_server_control.h"
#include "torirs_server_host.h"
#include "torirs_server_wire.h"
#include "torirsserver/wire/core/wire_if_inbound.h"
#include "torirsserver/wire/core/wire_in.h"
#include "torirs_server_scene.h"
#include "torirs_server_save.h"
#include "torirs_server_recording.h"
#include "torirs_server_vessel.h"
#include "world/map/collision_map.h"
#include "features/features.h"
#include <rscache.h>

#include "game/rs_entity_sync.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/pktnames.h"
#include "net/torirs_control.h"
#include "plugin/torirs_drive_pick.h"
#include "plugin/torirs_plugin_drive_parts.h"
#include "scriptrun/scriptrun_core.h"
#include "world/entity_npc.h"
#include "world/entity_player.h"
#include "world/world.h"

/* Through the repo root (see the Makefile note on --scriptrun). */
#include "3rd/lua/lauxlib.h"
#include "3rd/lua/lua.h"
#include "3rd/lua/lualib.h"
#include "plugin/torirs_drive_plan_lua.h"
#include "plugin/torirs_drive_cox_lua.h"
#include "net/chat_huffman.h"
#include "net/jbase37.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define scriptrun_mkdir(p) _mkdir(p)
#else
#define scriptrun_mkdir(p) mkdir(p, 0755)
#endif

enum
{
    SCRIPTRUN_BOTS_MAX = 8,
    /* api_drive.loc_find's id list and loc_copies' rows: the client's caps
     * (DRIVE_UI_LOC_QUERY_IDS, lua_drive_loc_copies). */
    SCRIPTRUN_LOC_QUERY_IDS = 256,
    SCRIPTRUN_LOC_COPIES_CAP = 1024,
};

enum ScriptBotState
{
    SCRIPTBOT_START = 0,
    SCRIPTBOT_AWAIT,
    SCRIPTBOT_DONE,
};

struct ScriptRun;

/* One input packet waiting for the tick boundary. */
struct ScriptrunInput
{
    int name;
    int len;
    uint8_t payload[256];
};

enum
{
    SCRIPTRUN_INPUTS = 64,
    /* The side panel a fresh login shows (the stone order in TAB_NAMES). */
    SCRIPTRUN_TAB_INVENTORY = 3,
    SCRIPTRUN_TAB_EQUIPMENT = 4,
    SCRIPTRUN_TAB_PRAYER = 5,
    SCRIPTRUN_TAB_MAGIC = 6,
};

struct ScriptBot
{
    struct ScriptRun* run;
    int index;
    char name[32];
    struct ToriRSServerPlayer* player;
    struct ScriptrunCore* core;
    lua_State* L;
    lua_State* co;
    int co_ref;
    /* The server tick the bot logged in on (its scene is answered after it). */
    int login_tick;
    /* load and pcall, kept for the bootstrap alone (bot_lua_init). */
    int bootstrap_load_ref;
    int bootstrap_pcall_ref;
    enum ScriptBotState state;
    int await_level_ref;
    int await_kind;      /* an event kind, or -1 for any (with a match) */
    /* A resume sent this step, stamped once the coroutine yields: the
     * client's flush raises resume_answered after the verb has armed its
     * await (app_cs2_flush.c), never inside the verb. */
    int resume_stamp_pending;
    int resume_stamp_component;
    /* Inputs sent this step, handed to the server at the next tick (a
     * client's packets reach the server only at a boundary, and what the
     * server says back arrives only after that tick). */
    struct ScriptrunInput inputs[SCRIPTRUN_INPUTS];
    int input_count;
    /* The side panel showing: client-local, set by tab(); a panel that is
     * not showing is display-hidden to the client's dispatcher. */
    int tab;
    int await_match_ref; /* LUA_NOREF, or a 1-arg predicate over the event */
    /* The last event serial the pump has read: the client's g_event_cursor
     * (torirs_plugin_drive.c). One cursor for the bot, never one per await:
     * arming an await does not move it (lua_drive_await). */
    int event_cursor;
    int await_deadline;
    char await_note[128];
    int finished;
    int exit_code;
    int rows, pass, fail;
    int errored;
    /* The backpack cell whose "Use" row is armed (the client's objsel): a
     * use-on press sends it as the selected item. Any other press drops it,
     * as a click elsewhere does on the client. armed_slot -1: none. */
    int armed_com;
    int armed_slot;
    int armed_obj;
    /* The spellbook component whose "Cast" row is armed (the client's spell
     * selection, drive_pointer_spell_arm): a select press on a target sends
     * the spell's target packet. Dropped by any other press, as armed_slot
     * is; arming one drops the other. -1: none. */
    int armed_spell;
    /* That spell's target mask (bits 11..16 of its effective events, shifted
     * down): which world things its "Cast" row may land on. */
    int armed_spell_mask;
    /* drive.relog: a disconnect and a fresh login under the same name, as a
     * client that dropped and dialled back does (d_relog). The phase moves
     * at the tick boundary in the run loop: OUT removes the player through
     * ToriRSServer_WorldRemovePlayer (the transport's own disconnect, so
     * [logout] runs and the save is written), OFFLINE waits relog_until, IN
     * logs a new player in from that save and resumes the script once its
     * login scene is answered. */
    int relog_phase;
    int relog_ticks;
    int relog_until;
};

enum
{
    SCRIPTBOT_RELOG_NONE = 0,
    SCRIPTBOT_RELOG_OUT,
    SCRIPTBOT_RELOG_OFFLINE,
    SCRIPTBOT_RELOG_IN,
};

struct ScriptRun
{
    struct ToriRSServer* srv;
    struct GameProtoRevTable const* rev;
    struct ScriptBot bots[SCRIPTRUN_BOTS_MAX];
    int count;
    char const* test_path;
    char const* script_root;
    char const* session_dir;
    /* --fixture: the save each seat logs in on ({seat} = 1-based seat). */
    char const* fixture;
    char* test_source;
    /* Every barrier name a run has marked, grown as it goes. It was a fixed
     * 256 behind an assert the optimised build compiles out, and the five-man
     * Hard Mode relay marks more than that: the 257th mark wrote past the
     * names into `barrier_ticks`, and the next lookup strcmp'd a tick count
     * as a pointer (EXC_BAD_ACCESS in d_barrier_present, relay r5a sa t2532,
     * 2026-10-12). */
    char** barriers;
    int* barrier_ticks;
    int barrier_count;
    int barrier_cap;
    int quiet;
    FILE* ledger;
    /* The server's cache (struct ToriRSServer.cache), borrowed for the bots:
     * the map files their scenes are built from and the interfaces they
     * read. NULL when the server has none. */
    struct RSCache_Dat2Disk* cache_disk;
    int check_collision;
    int checked_zone_x[SCRIPTRUN_BOTS_MAX], checked_zone_z[SCRIPTRUN_BOTS_MAX];
    int check_due[SCRIPTRUN_BOTS_MAX]; /* tick a scene's check runs, 0 none */
};

/* ------------------------------------------------------------- helpers */

static char*
read_file(
    char const* path,
    long* out_len)
{
    FILE* f = fopen(path, "rb");
    long len;
    char* buf;
    size_t got;

    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = ToriMem_Alloc(ToriMem_ServerPlayers(), (size_t)len + 1);
    assert(buf);
    got = fread(buf, 1, (size_t)len, f);
    fclose(f);
    buf[got] = '\0';
    if( out_len )
        *out_len = (long)got;
    return buf;
}

static void
put2(uint8_t* out, int v)
{
    out[0] = (uint8_t)((v >> 8) & 0xff);
    out[1] = (uint8_t)(v & 0xff);
}

static void
put4(uint8_t* out, int v)
{
    out[0] = (uint8_t)((v >> 24) & 0xff);
    out[1] = (uint8_t)((v >> 16) & 0xff);
    out[2] = (uint8_t)((v >> 8) & 0xff);
    out[3] = (uint8_t)(v & 0xff);
}

/* OPLOC<n> / OPOBJ<n>'s canonical body into `out`; returns its length. */
static int
tile_body(uint8_t* out, size_t cap, int x, int z, int id)
{
    struct RsprotBuf w;

    rsprot_buf_wrap(&w, out, cap);
    wire_in_tile(&w, x, z, id);
    assert(rsprot_buf_ok(&w));
    return (int)w.wpos;
}

static int64_t
now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The client answers a scene -- the login's and every rebuild's -- with
 * MAP_BUILD_COMPLETE once it has built it; the bot's scene is its perceived
 * world, built the moment the REBUILD is decoded, so it answers at once. The
 * login burst (ToriRSServer_WorldLoginFinish) waits on this. */
static void
scene_ack(struct ToriRSServerPlayer* player)
{
    if( player->login_scene_pending || player->rebuild_scene_pending )
    {
        ToriRSServer_WorldInput(player, PKTOUT_NAME_MAP_BUILD_COMPLETE, NULL, 0);
    }
}

static struct ScriptBot*
bot_of(lua_State* L)
{
    struct ScriptBot* bot = (struct ScriptBot*)lua_touserdata(L, lua_upvalueindex(1));
    assert(bot);
    return bot;
}

static int
push_result(
    lua_State* L,
    char const* result,
    char const* detail)
{
    lua_pushstring(L, result);
    if( detail )
        lua_pushstring(L, detail);
    else
        lua_pushnil(L);
    return 2;
}

static int
panel_showing(
    struct ScriptBot const* bot,
    int component);

/* Queue one input for the next tick boundary. */
static void
handle(
    struct ScriptBot* bot,
    int name,
    uint8_t const* payload,
    int len)
{
    struct ScriptrunInput* in;

    assert(len >= 0);
    assert(len <= (int)sizeof(in->payload));
    assert(bot->input_count < SCRIPTRUN_INPUTS);
    in = &bot->inputs[bot->input_count++];
    in->name = name;
    in->len = len;
    if( len > 0 )
        memcpy(in->payload, payload, (size_t)len);
}

/* The boundary: every bot's inputs, in send order, into the server just
 * before its tick runs -- queued exactly as a client's packets are
 * (ToriRSServer_WorldInput), so the tick handles them and their answers leave
 * with it. The boundary has already queued the scene ack ahead of them. */
static void
flush_inputs(struct ScriptBot* bot)
{
    /* Offline mid-relog: nothing to send them to. */
    if( !bot->player )
    {
        bot->input_count = 0;
        return;
    }
    for( int i = 0; i < bot->input_count; i++ )
    {
        struct ScriptrunInput const* in = &bot->inputs[i];
        ToriRSServer_WorldInput(bot->player, in->name, in->len > 0 ? in->payload : NULL, in->len);
    }
    bot->input_count = 0;
}

static int
cheb(int ax, int az, int bx, int bz)
{
    int dx = ax > bx ? ax - bx : bx - ax;
    int dz = az > bz ? az - bz : bz - az;
    return dx > dz ? dx : dz;
}

/* The ORDER a pool read answers in: the live client's (torirs_plugin_drive_ui.c
 * drive_ui_distance2 and its stable nearest-first insertion), squared distance
 * with ties left in pool order. The RADIUS stays Chebyshev, as the client's
 * drive_ui_within_radius is. A caller that takes the first row of an id
 * (QD.drive._target_tile) must get the same copy on both lanes: unsorted objs
 * put an older brew stack four tiles off ahead of the one underfoot, and the
 * relay's healing exchange walked on scriptrun where live picked up (relay ra,
 * Verzik's door, 2026-10-11). */
static long
dist2(int ax, int az, int bx, int bz)
{
    long dx = ax - bx;
    long dz = az - bz;
    return dx * dx + dz * dz;
}

struct PoolOrder
{
    int idx;
    long dist;
};

static int
pool_order_cmp(void const* a, void const* b)
{
    struct PoolOrder const* pa = a;
    struct PoolOrder const* pb = b;
    if( pa->dist != pb->dist )
        return pa->dist < pb->dist ? -1 : 1;
    return pa->idx < pb->idx ? -1 : (pa->idx > pb->idx);
}

/* -------------------------------------------------- scheduler verbs */

static int
d_tick(lua_State* L)
{
    lua_pushinteger(L, bot_of(L)->core->tick);
    return 1;
}

static int
d_server_tick(lua_State* L)
{
    lua_pushstring(L, "ok");
    lua_pushinteger(L, bot_of(L)->core->tick);
    return 2;
}

/* The camera's read side (scriptrun_core.h `cam`), in the shapes the client's
 * verbs answer with (plugin/torirs_plugin_drive_pointer.c
 * drive_camera_op_name / drive_camera_push_event / lua_drive_camera_state /
 * lua_drive_camera_events), so t.cutscene.await reads one sequence on both
 * clients. The eye's own pose (x, z, yaw, pitch, zoom) is not answered: a
 * headless client has no eye. */
static char const*
camera_op_name(int op)
{
    if( op == CAM_SCRIPT_OP_MOVETO )
        return "moveto";
    if( op == CAM_SCRIPT_OP_LOOKAT )
        return "lookat";
    if( op == CAM_SCRIPT_OP_SHAKE )
        return "shake";
    if( op == CAM_SCRIPT_OP_RESET )
        return "reset";
    if( op == CAM_SCRIPT_OP_SMOOTHRESET )
        return "smoothreset";
    if( op == CAM_SCRIPT_OP_ROTATEBY )
        return "rotateby";
    if( op == CAM_SCRIPT_OP_ROTATETO )
        return "rotateto";
    if( op == CAM_SCRIPT_OP_LOOKAT_CYCLES )
        return "lookat_cycles";
    return NULL;
}

static void
camera_push_event(
    lua_State* L,
    struct CamScriptEvent const* event)
{
    assert(event);
    lua_newtable(L);
    lua_pushinteger(L, event->serial);
    lua_setfield(L, -2, "serial");
    lua_pushstring(L, camera_op_name(event->op));
    lua_setfield(L, -2, "op");
    lua_pushinteger(L, event->tick);
    lua_setfield(L, -2, "tick");
    if( event->op == CAM_SCRIPT_OP_MOVETO || event->op == CAM_SCRIPT_OP_LOOKAT )
    {
        lua_pushinteger(L, event->world_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, event->world_z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, event->height);
        lua_setfield(L, -2, "height");
        lua_pushinteger(L, event->rate);
        lua_setfield(L, -2, "speed");
        lua_pushinteger(L, event->rate2);
        lua_setfield(L, -2, "speed2");
    }
    else if( event->op == CAM_SCRIPT_OP_SHAKE )
    {
        lua_pushinteger(L, event->rate);
        lua_setfield(L, -2, "axis");
        lua_pushinteger(L, event->height);
        lua_setfield(L, -2, "amplitude");
        lua_pushinteger(L, event->rate2);
        lua_setfield(L, -2, "speed");
    }
}

/* api.drive.camera_state() -> ("ok", {server_driven, serial, last_op,
 * last_target = {x, z, height, op}}). */
static int
d_camera_state(lua_State* L)
{
    struct CamScript const* cam = &bot_of(L)->core->cam;
    int serial = CamScript_Serial(cam);

    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushboolean(L, CamScript_IsScripted(cam) != 0);
    lua_setfield(L, -2, "server_driven");
    lua_pushinteger(L, serial);
    lua_setfield(L, -2, "serial");
    if( serial > 0 )
    {
        lua_pushstring(L, camera_op_name(CamScript_Event(cam, serial)->op));
        lua_setfield(L, -2, "last_op");
    }
    for( int s = serial; s > 0 && s > serial - CAM_SCRIPT_EVENTS; s-- )
    {
        struct CamScriptEvent const* event = CamScript_Event(cam, s);

        if( event->op != CAM_SCRIPT_OP_MOVETO && event->op != CAM_SCRIPT_OP_LOOKAT )
            continue;
        lua_newtable(L);
        lua_pushinteger(L, event->world_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, event->world_z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, event->height);
        lua_setfield(L, -2, "height");
        lua_pushstring(L, camera_op_name(event->op));
        lua_setfield(L, -2, "op");
        lua_setfield(L, -2, "last_target");
        break;
    }
    return 2;
}

/* api.drive.camera_events(since) -> ("ok", {event...}, oldest). */
static int
d_camera_events(lua_State* L)
{
    struct CamScript const* cam = &bot_of(L)->core->cam;
    int since = (int)luaL_optinteger(L, 1, 0);
    int serial = CamScript_Serial(cam);
    int oldest = serial - CAM_SCRIPT_EVENTS + 1;
    int index = 1;

    if( oldest < 1 )
        oldest = 1;
    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int s = since + 1 > oldest ? since + 1 : oldest; s <= serial; s++ )
    {
        camera_push_event(L, CamScript_Event(cam, s));
        lua_rawseti(L, -2, index++);
    }
    lua_pushinteger(L, oldest);
    return 3;
}

static int
d_settled(lua_State* L)
{
    lua_pushboolean(L, 1);
    return 1;
}

/* The kind an await names (game/rs_event_ring.h's names, the client's), -1
 * for none: "none" is no kind here, where the client filters on it. */
static int
event_kind(char const* name)
{
    int kind = RS_EventKindFromName(name);
    return kind > SCRIPTRUN_EV_NONE ? kind : -1;
}

static void
push_event(
    lua_State* L,
    struct RS_Event const* ev)
{
    lua_createtable(L, 0, 7);
    lua_pushinteger(L, ev->serial);
    lua_setfield(L, -2, "serial");
    lua_pushstring(L, RS_EventKindName(ev->kind));
    lua_setfield(L, -2, "kind");
    lua_pushinteger(L, ev->cycle);
    lua_setfield(L, -2, "cycle");
    lua_pushinteger(L, ev->a);
    lua_setfield(L, -2, "a");
    lua_pushinteger(L, ev->b);
    lua_setfield(L, -2, "b");
    lua_pushinteger(L, ev->c);
    lua_setfield(L, -2, "c");
    lua_pushinteger(L, ev->d);
    lua_setfield(L, -2, "d");
}

/* TORIRS_DRIVE_AWAIT_TRACE=1: the client's await trace line for line
 * (torirs_plugin_drive.c drive_await_trace), prefixed with the bot. */
static void
await_trace(
    struct ScriptBot const* bot,
    char const* how,
    char const* note)
{
    static int on = -1;
    if( on < 0 )
    {
        char const* e = getenv("TORIRS_DRIVE_AWAIT_TRACE");
        on = e && e[0] && e[0] != '0';
    }
    if( on )
        fprintf(stderr, "[%s] await-trace t%d %s '%s'\n", bot->name, bot->core->tick, how, note ? note : "");
}

/* await(descriptor, deadline): a `level` predicate re-tested each tick, and/or
 * an `event` kind whose events since the call are offered to `match`, exactly
 * as the client's scheduler does (plugin/torirs_plugin_drive.c). Deadlines are
 * server ticks. */
static int
d_await(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int deadline;
    int kind = -1; /* the client's: no `event` offers every kind to `match` */
    int has_match;
    int level_ref = LUA_NOREF;
    int match_ref = LUA_NOREF;
    char note[128] = "await";

    luaL_checktype(L, 1, LUA_TTABLE);
    deadline = (int)luaL_optinteger(L, 2, 0);
    lua_getfield(L, 1, "note");
    if( lua_isstring(L, -1) )
        snprintf(note, sizeof(note), "%s", lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "event");
    if( lua_isstring(L, -1) )
    {
        kind = event_kind(lua_tostring(L, -1));
        if( kind < 0 )
        {
            char detail[160];
            snprintf(detail, sizeof(detail), "scriptrun: no '%s' event here", lua_tostring(L, -1));
            lua_pop(L, 1);
            return push_result(L, "unsupported", detail);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "match");
    has_match = lua_isfunction(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, 1, "level");
    if( lua_isfunction(L, -1) )
    {
        lua_pushvalue(L, -1);
        if( lua_pcall(L, 0, 1, 0) != LUA_OK )
            return lua_error(L);
        if( lua_toboolean(L, -1) )
        {
            lua_pop(L, 2);
            await_trace(bot, "level-now", note);
            return push_result(L, "ok", NULL);
        }
        lua_pop(L, 1);
        if( deadline > 0 && lua_isyieldable(L) )
            level_ref = luaL_ref(L, LUA_REGISTRYINDEX); /* pops the level fn */
        else
            lua_pop(L, 1);
    }
    else
    {
        lua_pop(L, 1);
        if( !has_match )
            return luaL_error(L, "drive.await '%s': descriptor needs a level or a match predicate", note);
    }
    if( deadline <= 0 )
    {
        if( level_ref != LUA_NOREF )
            luaL_unref(L, LUA_REGISTRYINDEX, level_ref);
        return push_result(L, "timeout", note);
    }
    if( !lua_isyieldable(L) )
    {
        if( level_ref != LUA_NOREF )
            luaL_unref(L, LUA_REGISTRYINDEX, level_ref);
        return luaL_error(L, "drive.await '%s' would suspend inside an await predicate", note);
    }
    if( has_match )
    {
        lua_getfield(L, 1, "match");
        match_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    bot->await_level_ref = level_ref;
    bot->await_match_ref = match_ref;
    bot->await_kind = kind;
    bot->await_deadline = bot->core->tick + deadline;
    snprintf(bot->await_note, sizeof(bot->await_note), "%s", note);
    bot->state = SCRIPTBOT_AWAIT;
    await_trace(bot, "arm", note);
    return lua_yield(L, 0);
}

static int
d_report(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    if( !bot->run->quiet )
        fprintf(stderr, "[%s t%d] %s\n", bot->name, bot->core->tick, luaL_optstring(L, 1, ""));
    return 0;
}

static int
d_ledger(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* step;
    char const* verdict;
    char const* detail;
    char row[32];

    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "step");
    lua_getfield(L, 1, "verdict");
    lua_getfield(L, 1, "detail");
    step = lua_tostring(L, -3);
    verdict = lua_tostring(L, -2);
    detail = lua_tostring(L, -1);
    bot->rows++;
    if( verdict && strcmp(verdict, "PASS") == 0 )
        bot->pass++;
    else if( verdict && strcmp(verdict, "FAIL") == 0 )
        bot->fail++;
    fprintf(stdout, "[%s t%d] %-6s %s  %s\n", bot->name, bot->core->tick, verdict ? verdict : "?",
            step ? step : "?", detail ? detail : "");
    fflush(stdout);
    if( bot->run->ledger )
    {
        fprintf(bot->run->ledger, "%s\t%d\t%s\t%s\t%s\n", bot->name, bot->core->tick,
                step ? step : "", verdict ? verdict : "", detail ? detail : "");
        fflush(bot->run->ledger);
    }
    lua_pop(L, 3);
    snprintf(row, sizeof(row), "row %d", bot->rows);
    return push_result(L, "ok", row);
}

static int
d_finish(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    bot->finished = 1;
    bot->exit_code = (int)luaL_optinteger(L, 1, 0);
    return push_result(L, "ok", "finish");
}

/* drive.relog([offline_ticks]): the seat drops and dials back in as the same
 * character, `offline_ticks` (default 2) server ticks later. The live
 * client's t.session.relog goes through the logout button and the title
 * screen; a sessionless bot has neither, so the run loop does the two halves
 * a host does (a socket close, then a login) at its tick boundaries. Answers
 * once the new login's scene is answered; the seat may have a new pid. */
static int
d_relog(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int ticks = (int)luaL_optinteger(L, 1, 2);

    if( ticks < 0 )
        return luaL_error(L, "drive.relog: offline_ticks %d is negative", ticks);
    if( bot->relog_phase != SCRIPTBOT_RELOG_NONE )
        return luaL_error(L, "drive.relog: a relog is already under way");
    if( !lua_isyieldable(L) )
        return luaL_error(L, "drive.relog would suspend inside an await predicate");
    bot->relog_phase = SCRIPTBOT_RELOG_OUT;
    bot->relog_ticks = ticks;
    bot->await_level_ref = LUA_NOREF;
    bot->await_match_ref = LUA_NOREF;
    bot->await_kind = -1;
    bot->await_deadline = INT_MAX;
    snprintf(bot->await_note, sizeof(bot->await_note), "relog (%d ticks offline)", ticks);
    bot->state = SCRIPTBOT_AWAIT;
    return lua_yield(L, 0);
}

static int
d_session(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    lua_newtable(L);
    lua_pushstring(L, bot->run->session_dir ? bot->run->session_dir : ".");
    lua_setfield(L, -2, "dir");
    lua_pushstring(L, bot->run->test_path);
    lua_setfield(L, -2, "script");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "on_demand");
    return 1;
}

static int
d_status(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushstring(L, bot->finished ? "finished" : "running");
    lua_setfield(L, -2, "state");
    lua_pushinteger(L, bot->rows);
    lua_setfield(L, -2, "rows");
    lua_pushinteger(L, bot->pass);
    lua_setfield(L, -2, "pass");
    lua_pushinteger(L, bot->fail);
    lua_setfield(L, -2, "fail");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "on_demand");
    return 2;
}

/* ------------------------------------------------------------ symbols */

static int
pack_kind(char const* kind)
{
    static struct
    {
        char const* name;
        int kind;
    } const KINDS[] = {
        { "npc", TORIRSSERVER_PACK_NPC },
        { "obj", TORIRSSERVER_PACK_OBJ },
        { "loc", TORIRSSERVER_PACK_LOC },
        { "seq", TORIRSSERVER_PACK_SEQ },
        { "spotanim", TORIRSSERVER_PACK_SPOTANIM },
        { "inv", TORIRSSERVER_PACK_INV },
        { "varp", TORIRSSERVER_PACK_VARP },
        { "varbit", TORIRSSERVER_PACK_VARBIT },
        { "interface", TORIRSSERVER_PACK_INTERFACE },
        { "component", TORIRSSERVER_PACK_COMPONENT },
        { "stat", TORIRSSERVER_PACK_STAT },
    };
    for( size_t i = 0; i < sizeof(KINDS) / sizeof(KINDS[0]); i++ )
        if( strcmp(KINDS[i].name, kind) == 0 )
            return KINDS[i].kind;
    return -1;
}

static int
d_symbol(lua_State* L)
{
    char const* kind = luaL_checkstring(L, 1);
    char const* name = luaL_checkstring(L, 2);
    int pk = pack_kind(kind);
    int id;

    if( pk < 0 )
        return luaL_error(L, "drive.symbol: unknown kind '%s'", kind);
    id = ToriRSServer_ContentSymbol((enum ToriRSServerPackKind)pk, name);
    if( id < 0 )
    {
        lua_pushstring(L, "not_found");
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, "ok");
    lua_pushinteger(L, id);
    return 2;
}

static int
d_symbol_name(lua_State* L)
{
    char const* kind = luaL_checkstring(L, 1);
    int id = (int)luaL_checkinteger(L, 2);
    int pk = pack_kind(kind);
    char const* name;

    if( pk < 0 )
        return luaL_error(L, "drive.symbol_name: unknown kind '%s'", kind);
    name = ToriRSServer_ContentSymbolName((enum ToriRSServerPackKind)pk, id);
    if( !name || !name[0] )
    {
        lua_pushstring(L, "not_found");
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, "ok");
    lua_pushstring(L, name);
    return 2;
}

static int
d_component(lua_State* L)
{
    char const* symbol = luaL_checkstring(L, 1);
    int sub = (int)luaL_optinteger(L, 2, -1);
    int id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, symbol);

    if( id < 0 )
    {
        lua_pushstring(L, "not_found");
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, "ok");
    /* A slot of an if_setevents component (a store's items, a list's rows)
     * travels in the id's high bits, as the client's child widget carries its
     * own sub: d_if_click sends it, where it used to send 0xffff and the
     * server's last_slot read -1 (the ToB supply chest bought nothing, relay
     * rl7). With no sub the id is the component's, as before. */
    lua_pushinteger(L, sub >= 0 ? ((lua_Integer)id | ((lua_Integer)(sub + 1) << 32)) : (lua_Integer)id);
    return 2;
}

/* --------------------------------------------------------------- me */

static int
d_player_tile(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int x, z, level;

    if( !ScriptrunCore_LocalTile(bot->core, &x, &z, &level) )
        return push_result(L, "not_found", "not placed yet");
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushinteger(L, x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, z);
    lua_setfield(L, -2, "z");
    lua_pushinteger(L, level);
    lua_setfield(L, -2, "level");
    return 2;
}

static void
los_push_bool(
    lua_State* L,
    char const* name,
    int value)
{
    lua_pushboolean(L, value ? 1 : 0);
    lua_setfield(L, -2, name);
}

static void
los_push_int(
    lua_State* L,
    char const* name,
    int value)
{
    lua_pushinteger(L, (lua_Integer)value);
    lua_setfield(L, -2, name);
}

/* api_drive.server_los(level, sx, sz, sw, sh, dx, dz, dw, dh) -> "ok", reading:
 * the client's verb (plugin/torirs_plugin_drive_los.c) with the same fields,
 * read from this process's server. Lets a scriptrun ask the server's own line
 * routines (ToriRSServer_LosQuery) instead of answering "unsupported". */
static int
d_server_los(lua_State* L)
{
    struct ToriRSServerLosReading reading;
    int level = (int)luaL_checkinteger(L, 1);
    int sx = (int)luaL_checkinteger(L, 2);
    int sz = (int)luaL_checkinteger(L, 3);
    int sw = (int)luaL_checkinteger(L, 4);
    int sh = (int)luaL_checkinteger(L, 5);
    int dx = (int)luaL_checkinteger(L, 6);
    int dz = (int)luaL_checkinteger(L, 7);
    int dw = (int)luaL_checkinteger(L, 8);
    int dh = (int)luaL_checkinteger(L, 9);

    if( sw < 1 || sh < 1 || dw < 1 || dh < 1 )
        return luaL_error(L, "drive.server_los: footprint %dx%d -> %dx%d has a side below 1", sw,
                          sh, dw, dh);
    if( level < 0 || level > 3 )
        return luaL_error(L, "drive.server_los: level %d is out of range", level);
    ToriRSServer_LosQuery(level, sx, sz, sw, sh, dx, dz, dw, dh, &reading);

    lua_pushstring(L, "ok");
    lua_createtable(L, 0, 12);
    los_push_bool(L, "line_of_sight", reading.line_of_sight);
    los_push_bool(L, "approached", reading.approached);
    los_push_bool(L, "line_of_walk", reading.line_of_walk);
    los_push_bool(L, "intersect", reading.intersect);
    los_push_bool(L, "in_scene", reading.in_scene);
    los_push_int(L, "gap", reading.gap);
    los_push_int(L, "src_flags", reading.src_flags);
    los_push_int(L, "dst_flags", reading.dst_flags);
    los_push_bool(L, "blockers_truncated", reading.blockers_truncated);
    los_push_int(L, "tick", bot_of(L)->core->tick);
    lua_createtable(L, reading.blocker_count, 0);
    for( int i = 0; i < reading.blocker_count; i++ )
    {
        lua_createtable(L, 0, 3);
        los_push_int(L, "x", reading.blockers[i].x);
        los_push_int(L, "z", reading.blockers[i].z);
        los_push_int(L, "flags", reading.blockers[i].flags);
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "blockers");
    return 2;
}

/* api_drive.instance_zone(x, z, level) -> result, { template_x, template_z,
 * template_level, rotation }: the instance template zone the client was sent
 * for that tile (REBUILD_REGION; ScriptrunCore_InstanceZone). The live
 * client answers the same from its kept grid (lua_drive_instance_zone). */
static int
d_instance_zone(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int template_x, template_z, template_level, rotation;

    if( !ScriptrunCore_InstanceZone(
            bot->core, (int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3),
            &template_x, &template_z, &template_level, &rotation) )
        return push_result(L, "not_found", "no instance zone there");
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushinteger(L, template_x);
    lua_setfield(L, -2, "template_x");
    lua_pushinteger(L, template_z);
    lua_setfield(L, -2, "template_z");
    lua_pushinteger(L, template_level);
    lua_setfield(L, -2, "template_level");
    lua_pushinteger(L, rotation);
    lua_setfield(L, -2, "rotation");
    return 2;
}

static struct WorldEntity_Player*
local_player(struct ScriptBot* bot)
{
    int world_idx;
    int pid = bot->core->esync->local_pid >= 0 ? bot->core->esync->local_pid : 2047;

    if( !RS_EntitySync_FindPlayer(bot->core->esync, pid, &world_idx, NULL) )
        return NULL;
    return World_EntityPoolGet(&bot->core->world->entities.player, world_idx);
}

static int
d_player_idle(lua_State* L)
{
    struct WorldEntity_Player* me = local_player(bot_of(L));
    lua_pushstring(L, "ok");
    lua_pushboolean(L, !me || me->pathing.route_length == 0);
    return 2;
}

/*
 * api_drive.vessel() -> ("ok", reading): the quest driver's one vessel read
 * (sail.lua), with the client's two halves (torirs_plugin_drive_state.c
 * lua_drive_vessel), field for field:
 *
 *   - SERVER: the hull under the bot's own feet. The client reads it from its
 *     embedded server, the one place a drive verb is allowed the server's
 *     word; this runner IS that server, so the same read is the same answer.
 *   - CLIENT: whether the bot's perceived world (scriptrun_core.c, from
 *     WORLDENTITY_INFO) has that hull live under the same view id, and the
 *     transform it was last sent. A server hull the bot never heard of is a
 *     wire failure, and a sail verb must be able to say so.
 */
static char const*
vessel_state_name(enum ToriRSServerVesselState state)
{
    switch( state )
    {
    case TORIRSSERVER_VESSEL_IDLE:
        return "idle";
    case TORIRSSERVER_VESSEL_HEADING:
        return "heading";
    case TORIRSSERVER_VESSEL_TARGET:
        return "target";
    }
    return "?";
}

static void
set_int(lua_State* L, char const* key, int value)
{
    lua_pushinteger(L, value);
    lua_setfield(L, -2, key);
}

static int
d_vessel(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ToriRSServerPlayer* player = bot->player;
    struct ToriRSServerVessel* vessel;
    struct ScriptrunView const* view;

    assert(player);
    vessel = ToriRSServer_VesselAtTile(bot->run->srv, player->x, player->z);
    lua_pushstring(L, "ok");
    lua_createtable(L, 0, 24);
    lua_pushboolean(L, vessel != NULL);
    lua_setfield(L, -2, "aboard");
    set_int(L, "player_x", player->x);
    set_int(L, "player_z", player->z);
    set_int(L, "player_level", player->level);
    if( !vessel )
        return 2;

    set_int(L, "handle", vessel->index);
    set_int(L, "serial", vessel->serial);
    set_int(L, "view_id", vessel->view_id);
    set_int(L, "config_id", vessel->config_id);
    set_int(L, "level", vessel->level);
    set_int(L, "hull_x", vessel->fine_x >> 7);
    set_int(L, "hull_z", vessel->fine_z >> 7);
    set_int(L, "fine_x", vessel->fine_x);
    set_int(L, "fine_z", vessel->fine_z);
    set_int(L, "angle", vessel->angle);
    set_int(L, "heading", vessel->heading);
    set_int(L, "speed_tier", vessel->speed_tier);
    lua_pushstring(L, vessel_state_name(vessel->state));
    lua_setfield(L, -2, "state");
    lua_pushboolean(L, vessel->sails_set != 0);
    lua_setfield(L, -2, "sails_set");
    lua_pushboolean(L, vessel->anchored != 0);
    lua_setfield(L, -2, "anchored");
    lua_pushboolean(L, player->navigating_vessel == vessel->index &&
                           player->navigating_vessel_serial == vessel->serial);
    lua_setfield(L, -2, "at_helm");
    set_int(L, "arrivals", vessel->arrivals);
    lua_pushstring(L, vessel->arrival_last);
    lua_setfield(L, -2, "arrival_last");

    view = vessel->view_id > 0 && vessel->view_id < SCRIPTRUN_VIEWS
               ? &bot->core->views[vessel->view_id]
               : NULL;
    lua_pushboolean(L, view && view->live);
    lua_setfield(L, -2, "client_live");
    if( view && view->live )
    {
        set_int(L, "client_hull_x", view->fine_x >> 7);
        set_int(L, "client_hull_z", view->fine_z >> 7);
        set_int(L, "client_angle", view->angle);
    }
    return 2;
}

/* The packet model's RS_PlayerStats (DriveState_Skill reads the same
 * fields). `stated` stays true: the real client's is set by its plugin
 * presentation (last_seen_level), which this runner has none of. */
static int
d_skill(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct RS_PlayerStats const* stats = &bot->core->model.stats;
    int stat = (int)luaL_checkinteger(L, 1);

    if( stat < 0 || stat >= RS_PLAYER_STATS_SKILL_COUNT )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushinteger(L, stats->current_level[stat]);
    lua_setfield(L, -2, "level");
    lua_pushinteger(L, stats->base_level[stat]);
    lua_setfield(L, -2, "base_level");
    lua_pushinteger(L, stats->xp[stat]);
    lua_setfield(L, -2, "experience");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "stated");
    return 2;
}

/* api_drive.run_energy: UPDATE_RUNENERGY's raw value, as live reads it. */
static int
d_run_energy(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);

    lua_pushstring(L, "ok");
    lua_pushinteger(L, bot->core->model.stats.run_energy_raw);
    return 2;
}

/* The model's VarPManager. not_found past what the client's array holds
 * (ScriptrunCore_VarpAddressable), as DriveState_Varp answers past its
 * count: the quest driver then reads the server's copy (var_content). */
static int
d_varp(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int id = (int)luaL_checkinteger(L, 1);

    if( !ScriptrunCore_VarpAddressable(bot->core, id) )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, VarPManager_GetVarp(&bot->core->model.varps, id));
    return 2;
}

/* api_drive.var_content: the server's own copy of a varp, for the vars the
 * client never holds (a content-allocated varp the client cannot address,
 * ScriptrunCore_VarpAddressable, or one declared transmit=no).  The
 * scriptrun twin of DriveState_VarpContent.
 *
 * The third answer is whether the varp ever reaches the client: content
 * declares it transmit=yes and the client's array can address it.  The
 * driver picks its channel from that static fact, as it does for a varbit:
 * the client's record of an unsent varp it CAN address is a confident 0, not
 * a not_found (Ratcatchers' King Rat flag, varp 7877, read 0 through a whole
 * fight once the client's array grew past it). */
static int
d_var_content(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int id = (int)luaL_checkinteger(L, 1);
    const struct ToriRSServerVarpDef* def;

    assert(bot->player);
    if( ToriRSServer_VarpSlot(id) < 0 )
        return push_result(L, "not_found", NULL);
    def = ToriRSServer_ContentVarp(id);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, (lua_Integer)ToriRSServer_VarpsGet(&bot->player->varps, id));
    lua_pushboolean(L, def && def->transmit && id < ToriRSServer_VarpClientCount());
    return 3;
}

/* api_drive.varbit_content(id) -> ("ok", value, base_varp, reaches_client):
 * the server's own copy of a varbit, for one whose base varp never reaches
 * the client -- the scriptrun twin of the plugin's
 * drive_state_varbit_content (torirs_plugin_drive_state.c), same answers.
 * Without it the driver read the bot's client record of an unsent varbit,
 * a confident 0: every farming patch's saved state since those carriers
 * stopped being sent (RSProx shows Jagex never sends them). */
static int
d_varbit_content(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int id = (int)luaL_checkinteger(L, 1);
    int base;
    int startbit;
    int endbit;
    const struct ToriRSServerVarpDef* def;

    assert(bot->player);
    if( !ToriRSServer_VarbitRange(id, &base, &startbit, &endbit) || ToriRSServer_VarpSlot(base) < 0 )
        return push_result(L, "not_found", NULL);
    def = ToriRSServer_ContentVarp(base);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, ToriRSServer_VarbitGet(bot->player, id));
    lua_pushinteger(L, base);
    lua_pushboolean(L, def && def->transmit && base < ToriRSServer_VarpClientCount());
    return 4;
}

static int
d_varbit(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int id = (int)luaL_checkinteger(L, 1);
    int value;

    if( !ScriptrunCore_Varbit(bot->core, id, &value) )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, value);
    return 2;
}

/* ------------------------------------------------------- containers */

/* The client's container ids are inv ids (93 backpack, 94 worn). */
static int
d_inv_count(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int inv_id = (int)luaL_checkinteger(L, 1);
    int obj_id = (int)luaL_checkinteger(L, 2);
    struct InvContainer const* inv = ScriptrunCore_Inv(bot->core, inv_id);

    if( !inv )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, InvManager_Total(&bot->core->model.invs, inv_id, obj_id));
    return 2;
}

static int
d_inv_slot(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int inv_id = (int)luaL_checkinteger(L, 1);
    int slot = (int)luaL_checkinteger(L, 2);
    struct InvContainer const* inv = ScriptrunCore_Inv(bot->core, inv_id);

    /* DriveState_InvSlot: a slot past the container's size is not_found. */
    if( !inv || slot < 0 || slot >= inv->slot_count )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushinteger(L, inv->slots[slot].obj_id);
    lua_setfield(L, -2, "obj_id");
    lua_pushinteger(L, inv->slots[slot].obj_id >= 0 ? inv->slots[slot].obj_count : 0);
    lua_setfield(L, -2, "count");
    return 2;
}

static int
d_inv_capacity(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int inv_id = (int)luaL_checkinteger(L, 1);
    struct InvContainer const* inv = ScriptrunCore_Inv(bot->core, inv_id);

    if( !inv )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, inv->slot_count);
    return 2;
}

/* ------------------------------------------------------------ world */

static void
push_npc_row(
    lua_State* L,
    struct ScriptBot* bot,
    struct WorldEntity_NPC const* npc)
{
    struct World* world = bot->core->world;
    int base_x = world->_base_tile_x;
    int base_z = world->_base_tile_z;
    int cycle = (int)world->cycle;
    /* The authoritative tile: routeX[0] (see scriptrun_core.h on why this
     * reads the route, not the per-cycle draw tile). */
    int tx = base_x + (npc->pathing.route_length > 0 ? npc->pathing.route_x[0]
                                                     : npc->grid_position.x);
    int tz = base_z + (npc->pathing.route_length > 0 ? npc->pathing.route_z[0]
                                                     : npc->grid_position.z);
    /* The newest SEQUENCE op until its length runs out (the client's
     * per-cycle step ends the track there): the same rule the live client's
     * row reads (torirs_plugin_drive_ui.c drive_ui_fill_npc_state). */
    int anim = (npc->seq_sent_id >= 0 && npc->seq_sent_id != 65535) ? npc->seq_sent_id : -1;
    int len;

    if( anim >= 0 )
    {
        len = ToriRSServer_SeqLengthCycles(anim);
        if( len > 0 && cycle - npc->seq_sent_cycle >= len )
            anim = -1;
    }

    lua_newtable(L);
    lua_pushinteger(L, npc->server_slot);
    lua_setfield(L, -2, "slot");
    lua_pushinteger(L, npc->npc_id);
    lua_setfield(L, -2, "npc_id");
    lua_pushinteger(L, npc->base_npc_id);
    lua_setfield(L, -2, "base_npc_id");
    lua_pushinteger(L, tx);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, tz);
    lua_setfield(L, -2, "z");
    lua_pushinteger(L, tx);
    lua_setfield(L, -2, "server_x");
    lua_pushinteger(L, tz);
    lua_setfield(L, -2, "server_z");
    lua_pushinteger(L, npc->grid_position.level);
    lua_setfield(L, -2, "level");
    lua_pushinteger(L, npc->element_id);
    lua_setfield(L, -2, "element_id");
    if( npc->combat.healthbar_type >= 0 )
    {
        int width = ToriRSServer_HealthbarWidth(npc->combat.healthbar_type);
        lua_pushinteger(L, npc->combat.healthbar_end_fill);
        lua_setfield(L, -2, "health_ratio");
        lua_pushinteger(L, width > 0 ? width : 30);
        lua_setfield(L, -2, "health_scale");
        lua_pushboolean(L, npc->combat.healthbar_end_cycle > cycle);
        lua_setfield(L, -2, "health_active");
    }
    else
    {
        lua_pushinteger(L, -1);
        lua_setfield(L, -2, "health_ratio");
        lua_pushinteger(L, -1);
        lua_setfield(L, -2, "health_scale");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "health_active");
    }
    {
        int hit_damage = -1, hit_cycle = 0;
        for( int i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
        {
            if( npc->combat.damage_start_cycles[i] > cycle || npc->combat.damage_cycles[i] <= cycle )
                continue;
            if( npc->combat.damage_start_cycles[i] < hit_cycle )
                continue;
            hit_cycle = npc->combat.damage_start_cycles[i];
            hit_damage = (int)npc->combat.damage_values[i];
        }
        lua_pushinteger(L, hit_damage);
        lua_setfield(L, -2, "hit_damage");
        lua_pushinteger(L, hit_cycle);
        lua_setfield(L, -2, "hit_cycle");
    }
    {
        /* every hitsplat showing now, in slot order (the live client's
         * DriveNpcRow.splat_*: damage, wire type, start cycle) */
        int k = 0;
        lua_newtable(L);
        for( int i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
        {
            if( npc->combat.damage_start_cycles[i] > cycle || npc->combat.damage_cycles[i] <= cycle )
                continue;
            lua_newtable(L);
            lua_pushinteger(L, (int)npc->combat.damage_values[i]);
            lua_setfield(L, -2, "damage");
            lua_pushinteger(L, (int)npc->combat.damage_types[i]);
            lua_setfield(L, -2, "type");
            lua_pushinteger(L, npc->combat.damage_start_cycles[i]);
            lua_setfield(L, -2, "start");
            lua_rawseti(L, -2, ++k);
        }
        lua_setfield(L, -2, "splats");
    }
    lua_pushstring(L, npc->labels->name);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, npc->chat.timer > 0 ? World_ChatText(world, &npc->chat) : "");
    lua_setfield(L, -2, "overhead");
    lua_pushinteger(L, npc->chat.timer > 0 ? npc->chat.timer : 0);
    lua_setfield(L, -2, "overhead_timer");
    lua_pushinteger(L, anim);
    lua_setfield(L, -2, "anim_id");
    lua_pushinteger(L, 0);
    lua_setfield(L, -2, "anim_frame");
    lua_pushinteger(L, npc->spotanim_packet_id);
    lua_setfield(L, -2, "spotanim_id");
    lua_pushinteger(L, npc->seq_sent_id);
    lua_setfield(L, -2, "seq_id");
    lua_pushinteger(L, npc->seq_sent_id >= 0 ? npc->seq_sent_cycle / SCRIPTRUN_CYCLES_PER_TICK : -1);
    lua_setfield(L, -2, "seq_tick");
    lua_pushinteger(L, npc->spotanim_sent_id);
    lua_setfield(L, -2, "spotanim_sent_id");
    /* The rev-239 customisations as the client decoded them: the first
     * overhead slot the server set (sprite group, frame), -1 for the type's
     * own; the first body-override model, -1 for the type's own. */
    lua_pushinteger(L, npc->headicon_custom ? npc->headicon_group[0] : -1);
    lua_setfield(L, -2, "headicon_group");
    lua_pushinteger(L, npc->headicon_custom ? npc->headicon_index[0] : -1);
    lua_setfield(L, -2, "headicon_index");
    lua_pushinteger(L, World_NpcBodyCustom(world, npc)->model_count > 0 ? World_NpcBodyCustom(world, npc)->models[0] : -1);
    lua_setfield(L, -2, "body_model");
    lua_pushinteger(L, npc->spotanim_sent_id >= 0
                           ? npc->spotanim_sent_cycle / SCRIPTRUN_CYCLES_PER_TICK
                           : -1);
    lua_setfield(L, -2, "spotanim_tick");
    lua_pushinteger(L, npc->facing.entity_id);
    lua_setfield(L, -2, "facing");
    if( npc->face_sent_x != 0 || npc->face_sent_z != 0 )
    {
        lua_pushinteger(L, npc->face_sent_x >> 1);
        lua_setfield(L, -2, "face_x");
        lua_pushinteger(L, npc->face_sent_z >> 1);
        lua_setfield(L, -2, "face_z");
        lua_pushinteger(L, npc->face_sent_cycle / SCRIPTRUN_CYCLES_PER_TICK);
        lua_setfield(L, -2, "face_tick");
    }
    else
    {
        lua_pushinteger(L, -1);
        lua_setfield(L, -2, "face_x");
        lua_pushinteger(L, -1);
        lua_setfield(L, -2, "face_z");
        lua_pushinteger(L, -1);
        lua_setfield(L, -2, "face_tick");
    }
    lua_pushinteger(L, npc->size > 0 ? npc->size : 1);
    lua_setfield(L, -2, "size");
    lua_pushinteger(L, -1);
    lua_setfield(L, -2, "pose_anim");
    lua_pushinteger(L, 0);
    lua_setfield(L, -2, "pose_frame");
    lua_pushstring(L, "");
    lua_setfield(L, -2, "pose_kind");
    lua_pushinteger(L, npc->idle_animations.readyanim);
    lua_setfield(L, -2, "ready_anim");
    lua_pushinteger(L, npc->idle_animations.walkanim);
    lua_setfield(L, -2, "walk_anim");
    lua_pushinteger(L, npc->idle_animations.turnanim);
    lua_setfield(L, -2, "turn_anim");
    lua_pushinteger(L, npc->idle_animations.runanim);
    lua_setfield(L, -2, "run_anim");
}

static int
d_npcs(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int radius = (int)luaL_optinteger(L, 1, 0); /* <= 0: all (drive_ui_within_radius) */
    struct World_EntityPool* pool = &bot->core->world->entities.npc;
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(bot->core, &px, &pz, &plevel);
    struct PoolOrder found[256];
    int n = 0;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolGet(pool, i);
        int tx, tz, d;
        if( !npc || npc->server_slot < 0 || n >= 256 )
            continue;
        tx = bot->core->world->_base_tile_x +
             (npc->pathing.route_length > 0 ? npc->pathing.route_x[0] : npc->grid_position.x);
        tz = bot->core->world->_base_tile_z +
             (npc->pathing.route_length > 0 ? npc->pathing.route_z[0] : npc->grid_position.z);
        d = have ? cheb(tx, tz, px, pz) : 0;
        if( have && radius > 0 && d > radius )
            continue;
        found[n].idx = i;
        found[n].dist = have ? dist2(tx, tz, px, pz) : 0;
        n++;
    }
    /* Nearest first, the client's order (dist2 above): a stable insertion,
     * so a tie keeps the World pool's order, as the client's does. */
    for( int a = 1; a < n; a++ )
    {
        int b = a;
        while( b > 0 && found[b - 1].dist > found[b].dist )
        {
            struct PoolOrder tmp = found[b];
            found[b] = found[b - 1];
            found[b - 1] = tmp;
            b--;
        }
    }
    lua_pushstring(L, "ok");
    lua_createtable(L, n, 0);
    for( int k = 0; k < n; k++ )
    {
        push_npc_row(L, bot, World_EntityPoolGet(pool, found[k].idx));
        lua_rawseti(L, -2, k + 1);
    }
    return 2;
}

static int
d_players(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct World* world = bot->core->world;
    struct World_EntityPool* pool = &world->entities.player;
    struct WorldEntity_Player* me = local_player(bot);
    int n = 0;

    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* p = World_EntityPoolGet(pool, i);
        int anim;
        if( !p )
            continue;
        /* The newest SEQUENCE op until its length runs out: the same rule
         * the live client's row reads (torirs_plugin_drive.c
         * drive_player_anim). The world here is never stepped, so the track
         * itself would never end. */
        anim = p->seq_sent_id;
        if( anim >= 0 )
        {
            int len = ToriRSServer_SeqLengthCycles(anim);
            if( len > 0 && (int)world->cycle - p->seq_sent_cycle >= len )
                anim = -1;
        }
        lua_newtable(L);
        lua_pushstring(L, World_PlayerName(world, p));
        lua_setfield(L, -2, "name");
        lua_pushinteger(L, world->_base_tile_x +
                               (p->pathing.route_length > 0 ? p->pathing.route_x[0] : p->grid_position.x));
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, world->_base_tile_z +
                               (p->pathing.route_length > 0 ? p->pathing.route_z[0] : p->grid_position.z));
        lua_setfield(L, -2, "z");
        /* the server's whole tile, the same reading as `x`/`z` here; the
         * client's rows carry the stepping tile in x/z and the server tile
         * under this name, so a bot reads server_x on both lanes */
        lua_pushinteger(L, world->_base_tile_x +
                               (p->pathing.route_length > 0 ? p->pathing.route_x[0] : p->grid_position.x));
        lua_setfield(L, -2, "server_x");
        lua_pushinteger(L, world->_base_tile_z +
                               (p->pathing.route_length > 0 ? p->pathing.route_z[0] : p->grid_position.z));
        lua_setfield(L, -2, "server_z");
        lua_pushinteger(L, p->grid_position.level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, p->server_pid);
        lua_setfield(L, -2, "pid");
        lua_pushboolean(L, p == me);
        lua_setfield(L, -2, "me");
        lua_pushinteger(L, anim);
        lua_setfield(L, -2, "anim");
        lua_pushinteger(L, p->idle_animations.readyanim);
        lua_setfield(L, -2, "readyanim");
        lua_pushinteger(L, p->idle_animations.walkanim);
        lua_setfield(L, -2, "walkanim");
        lua_pushinteger(L, p->idle_animations.runanim);
        lua_setfield(L, -2, "runanim");
        if( p == me )
        {
            struct ScriptrunCore const* c = bot->core;
            int last = c->own_seq_count - 1;
            lua_pushinteger(L, last >= 0 ? c->own_seq[last] : -1);
            lua_setfield(L, -2, "seq");
            /* In ticks, as the live client's (drive_push_own_animation:
             * "the tick in api_drive.tick's client ticks"); this pushed
             * cycles, thirty times the live lane's number. */
            lua_pushinteger(L, last >= 0 ? c->own_seq_tick[last] : -1);
            lua_setfield(L, -2, "seq_tick");
            lua_pushinteger(L, c->own_seq_starts);
            lua_setfield(L, -2, "seq_starts");
            lua_newtable(L);
            for( int h = 0; h < c->own_seq_count; h++ )
            {
                lua_newtable(L);
                lua_pushinteger(L, c->own_seq_n[h]);
                lua_setfield(L, -2, "n");
                lua_pushinteger(L, c->own_seq[h]);
                lua_setfield(L, -2, "seq");
                lua_pushinteger(L, c->own_seq_tick[h]);
                lua_setfield(L, -2, "tick");
                lua_pushinteger(L, (c->tick - c->own_seq_tick[h]) * SCRIPTRUN_CYCLES_PER_TICK);
                lua_setfield(L, -2, "age");
                lua_rawseti(L, -2, h + 1);
            }
            lua_setfield(L, -2, "seq_history");
        }
        lua_rawseti(L, -2, ++n);
    }
    return 2;
}

static int
d_projectiles(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int radius = (int)luaL_optinteger(L, 1, 0); /* <= 0: all (drive_ui_within_radius) */
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(c, &px, &pz, &plevel);
    int now = (int)c->world->cycle;
    int n = 0;

    static struct RS_EffectProjectile shots[RS_EFFECT_LOG_CAP / 2];
    int const logged = RS_EffectLog_Projectiles(
        &c->zone.effects, c->zone.effect_entries, shots, RS_EFFECT_LOG_CAP / 2);

    lua_pushstring(L, "ok");
    lua_newtable(L);
    /* The effect log's projectiles, oldest first, while their flight lasts
     * (DriveUi_Projectiles' rule: gone once elapsed passes end_delay). */
    for( int i = 0; i < logged; i++ )
    {
        struct RS_EffectProjectile const* p = &shots[i];
        int elapsed = now - p->cycle;
        if( elapsed > p->end_delay )
            continue;
        if( have && radius > 0 && cheb(px, pz, p->dst_x, p->dst_z) > radius )
            continue;
        lua_newtable(L);
        lua_pushinteger(L, -1);
        lua_setfield(L, -2, "seq");
        lua_pushinteger(L, 0);
        lua_setfield(L, -2, "seq_frame");
        lua_pushinteger(L, p->spotanim);
        lua_setfield(L, -2, "spotanim_id");
        lua_pushinteger(L, p->src_x);
        lua_setfield(L, -2, "src_x");
        lua_pushinteger(L, p->src_z);
        lua_setfield(L, -2, "src_z");
        lua_pushinteger(L, p->dst_x);
        lua_setfield(L, -2, "dst_x");
        lua_pushinteger(L, p->dst_z);
        lua_setfield(L, -2, "dst_z");
        lua_pushinteger(L, p->level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, p->target);
        lua_setfield(L, -2, "target");
        lua_pushinteger(L, p->target > 0 ? p->target - 1 : -1);
        lua_setfield(L, -2, "target_npc_slot");
        lua_pushboolean(L, elapsed >= p->start_delay);
        lua_setfield(L, -2, "launched");
        lua_pushinteger(L, p->end_delay - elapsed > 0 ? p->end_delay - elapsed : 0);
        lua_setfield(L, -2, "cycles_left");
        /* the flight as the server sent it (DriveProjectileRow.duration) */
        lua_pushinteger(L, p->end_delay);
        lua_setfield(L, -2, "duration");
        lua_pushinteger(L, 0);
        lua_setfield(L, -2, "element_id");
        lua_rawseti(L, -2, ++n);
    }
    return 2;
}

static int
d_spotanims(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int radius = (int)luaL_optinteger(L, 1, 0); /* <= 0: all (drive_ui_within_radius) */
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(c, &px, &pz, &plevel);
    int now = (int)c->world->cycle;
    int n = 0;

    static struct RS_EffectMapAnim anims[RS_EFFECT_LOG_CAP];
    int const logged =
        RS_EffectLog_MapAnims(&c->zone.effects, c->zone.effect_entries, anims, RS_EFFECT_LOG_CAP);

    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int i = 0; i < logged; i++ )
    {
        struct RS_EffectMapAnim const* a = &anims[i];
        int left;
        /* A floor graphic is listed RS_EFFECT_MAP_ANIM_LIFE_TICKS after it
         * lands (the server keeps no spotanim config to read its sequence
         * length from). */
        left = RS_EFFECT_MAP_ANIM_LIFE_CYCLES - (now - a->cycle);
        if( left < 0 )
            continue;
        if( have && radius > 0 && cheb(px, pz, a->x, a->z) > radius )
            continue;
        lua_newtable(L);
        lua_pushinteger(L, -1);
        lua_setfield(L, -2, "seq");
        lua_pushinteger(L, 0);
        lua_setfield(L, -2, "seq_frame");
        lua_pushinteger(L, a->spotanim);
        lua_setfield(L, -2, "spotanim_id");
        lua_pushinteger(L, a->x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, a->z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, a->level);
        lua_setfield(L, -2, "level");
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "active");
        lua_pushinteger(L, left > 0 ? left : 0);
        lua_setfield(L, -2, "cycles_left");
        lua_pushinteger(L, 0);
        lua_setfield(L, -2, "element_id");
        lua_rawseti(L, -2, ++n);
    }
    return 2;
}

/* api_drive.loc_anims(radius) -> "ok", { {x, z, level, shape, seq_id, tick},
 * ... } every LOC_ANIM received in the last SCRIPTRUN_LOC_ANIM_TICKS ticks,
 * oldest first, `tick` the tick that sent it (the live ring's rows,
 * torirs_plugin_drive_ui.c lua_drive_loc_anims). */
static int
d_loc_anims(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int radius = (int)luaL_optinteger(L, 1, 0); /* <= 0: all (drive_ui_within_radius) */
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(c, &px, &pz, &plevel);
    int n = 0;

    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int i = 0; i < c->zone.loc_anim_count; i++ )
    {
        struct ScriptrunLocAnim const* a = &c->zone.loc_anims[i];
        if( have && radius > 0 && cheb(px, pz, a->x, a->z) > radius )
            continue;
        lua_newtable(L);
        lua_pushinteger(L, a->x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, a->z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, a->level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, a->shape);
        lua_setfield(L, -2, "shape");
        lua_pushinteger(L, a->seq);
        lua_setfield(L, -2, "seq_id");
        lua_pushinteger(L, a->tick);
        lua_setfield(L, -2, "tick");
        lua_rawseti(L, -2, ++n);
    }
    return 2;
}

static int
d_objs(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int radius = (int)luaL_optinteger(L, 1, 0); /* <= 0: all (drive_ui_within_radius) */
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(c, &px, &pz, &plevel);
    int n = 0;

    int const count = ScriptrunCore_ObjCount(c);
    struct ScriptrunObjRow* rows =
        ToriMem_Calloc(ToriMem_ServerPlayers(), (size_t)count + 1, sizeof(*rows));
    struct PoolOrder* order =
        ToriMem_Calloc(ToriMem_ServerPlayers(), (size_t)count + 1, sizeof(*order));
    int const listed = ScriptrunCore_Objs(c, rows, count + 1);
    int kept = 0;

    assert(rows);
    assert(order);
    /* The rows in arrival order, as the real client's pool walks them; the
     * index breaks a distance tie in that order. */
    for( int i = 0; i < listed; i++ )
    {
        struct ScriptrunObjRow const* o = &rows[i];
        if( have && radius > 0 && cheb(px, pz, o->x, o->z) > radius )
            continue;
        order[kept].idx = i;
        order[kept].dist = have ? dist2(o->x, o->z, px, pz) : 0;
        kept++;
    }
    qsort(order, (size_t)kept, sizeof(order[0]), pool_order_cmp);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int k = 0; k < kept; k++ )
    {
        struct ScriptrunObjRow const* o = &rows[order[k].idx];
        lua_newtable(L);
        lua_pushinteger(L, o->obj_id);
        lua_setfield(L, -2, "obj_id");
        lua_pushinteger(L, o->count);
        lua_setfield(L, -2, "count");
        lua_pushinteger(L, o->x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, o->z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, o->level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, 0);
        lua_setfield(L, -2, "element_id");
        lua_rawseti(L, -2, ++n);
    }
    ToriMem_Free(ToriMem_ServerPlayers(), order);
    ToriMem_Free(ToriMem_ServerPlayers(), rows);
    return 2;
}

static void
loc_pick_origin(
    struct ScriptrunCore const* c,
    struct ScriptrunLoc const* l,
    int px,
    int pz,
    int plevel,
    int* ox,
    int* oz,
    int* olevel);

/* One loc row as api_drive.locs answers it. */
static void
push_loc_row(lua_State* L, struct ScriptrunCore* c, int i)
{
    struct ScriptrunLoc const* l = &c->locs[i];

    lua_newtable(L);
    lua_pushinteger(L, l->loc_id);
    lua_setfield(L, -2, "loc_id");
    lua_pushinteger(L, ScriptrunCore_LocResolvedId(c, l->loc_id));
    lua_setfield(L, -2, "resolved_loc_id");
    lua_pushinteger(L, l->x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, l->z);
    lua_setfield(L, -2, "z");
    lua_pushinteger(L, l->level);
    lua_setfield(L, -2, "level");
    lua_pushinteger(L, l->shape);
    lua_setfield(L, -2, "shape");
    lua_pushinteger(L, l->angle);
    lua_setfield(L, -2, "angle");
    /* The copy's name for world_op's pin: its slot in the core's loc
     * list, + 1 (stable for the session; 0 is no copy). The client names
     * a copy by its scene element; this lane has none. */
    lua_pushinteger(L, i + 1);
    lua_setfield(L, -2, "element_id");
}

static int
d_locs(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int radius = (int)luaL_optinteger(L, 1, 0); /* <= 0: all (drive_ui_within_radius) */
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(c, &px, &pz, &plevel);
    int n = 0;

    /* The loc list grows with the scene (loc_capacity), so the order is
     * sized by it rather than by a fixed array. */
    struct PoolOrder* order = ToriMem_Alloc(
        ToriMem_ServerPlayers(), sizeof(*order) * (size_t)(c->loc_count > 0 ? c->loc_count : 1));
    int kept = 0;

    assert(order);
    for( int i = 0; i < c->loc_count; i++ )
    {
        struct ScriptrunLoc const* l = &c->locs[i];
        int ox = px, oz = pz, olevel = plevel;
        if( have )
            loc_pick_origin(c, l, px, pz, plevel, &ox, &oz, &olevel);
        if( l->loc_id < 0 || (have && radius > 0 && cheb(ox, oz, l->x, l->z) > radius) )
            continue;
        order[kept].idx = i;
        order[kept].dist = have ? dist2(l->x, l->z, ox, oz) : 0;
        kept++;
    }
    qsort(order, (size_t)kept, sizeof(order[0]), pool_order_cmp);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int k = 0; k < kept; k++ )
    {
        push_loc_row(L, c, order[k].idx);
        lua_rawseti(L, -2, ++n);
    }
    ToriMem_Free(ToriMem_ServerPlayers(), order);
    return 2;
}

/* What one api_drive.loc_find / loc_copies read keeps: the client's
 * DriveLocQuery (plugin/torirs_plugin_drive_ui.c), over this lane's loc list. */
struct ScriptrunLocQuery
{
    int ids[SCRIPTRUN_LOC_QUERY_IDS];
    int n_ids;  /* 0: no id test */
    int either; /* the resolved multiloc child matches too */
    int radius; /* <= 0: all */
    int level;  /* -1: any */
    int at_tile;
    int tile_x, tile_z;
};

static int
loc_query_listed(struct ScriptrunLocQuery const* q, int id)
{
    for( int k = 0; k < q->n_ids; k++ )
        if( q->ids[k] == id )
            return 1;
    return 0;
}

/* d_locs's rows, in its order, kept where `q` matches; pushes "ok" and the
 * first `limit` of them, with `total` every match. */
static int
loc_query_push(lua_State* L, struct ScriptrunCore* c, struct ScriptrunLocQuery const* q, int limit)
{
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(c, &px, &pz, &plevel);
    struct PoolOrder* order = ToriMem_Alloc(
        ToriMem_ServerPlayers(), sizeof(*order) * (size_t)(c->loc_count > 0 ? c->loc_count : 1));
    int kept = 0;
    int n = 0;

    assert(order);
    for( int i = 0; i < c->loc_count; i++ )
    {
        struct ScriptrunLoc const* l = &c->locs[i];
        int ox = px, oz = pz, olevel = plevel;
        if( l->loc_id < 0 )
            continue;
        if( q->n_ids > 0 && !loc_query_listed(q, l->loc_id) &&
            !(q->either && loc_query_listed(q, ScriptrunCore_LocResolvedId(c, l->loc_id))) )
            continue;
        if( q->at_tile && (l->x != q->tile_x || l->z != q->tile_z) )
            continue;
        if( q->level >= 0 && l->level != q->level )
            continue;
        if( have )
            loc_pick_origin(c, l, px, pz, plevel, &ox, &oz, &olevel);
        if( have && q->radius > 0 && cheb(ox, oz, l->x, l->z) > q->radius )
            continue;
        order[kept].idx = i;
        order[kept].dist = have ? dist2(l->x, l->z, ox, oz) : 0;
        kept++;
    }
    qsort(order, (size_t)kept, sizeof(order[0]), pool_order_cmp);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int k = 0; k < kept && k < limit; k++ )
    {
        push_loc_row(L, c, order[k].idx);
        lua_rawseti(L, -2, ++n);
    }
    lua_pushinteger(L, kept);
    lua_setfield(L, -2, "total");
    ToriMem_Free(ToriMem_ServerPlayers(), order);
    return 2;
}

/* api_drive.loc_copies(loc_id, [radius]): every copy of the PLACED id,
 * nearest first, as the client's lua_drive_loc_copies. */
static int
d_loc_copies(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunLocQuery q;

    memset(&q, 0, sizeof(q));
    q.ids[0] = (int)luaL_checkinteger(L, 1);
    q.n_ids = 1;
    q.radius = (int)luaL_optinteger(L, 2, 0);
    q.level = -1;
    return loc_query_push(L, bot->core, &q, SCRIPTRUN_LOC_COPIES_CAP);
}

/* api_drive.loc_find(ids, [opts]): the client's lua_drive_loc_find. `ids` is
 * nil, an id, or a list; opts {rule = "either"|"placed", radius, level, x, z,
 * limit}. */
static int
d_loc_find(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunLocQuery q;
    int limit = 1;

    memset(&q, 0, sizeof(q));
    q.level = -1;
    q.either = 1;
    if( lua_isinteger(L, 1) )
    {
        q.ids[0] = (int)lua_tointeger(L, 1);
        q.n_ids = 1;
    }
    else if( lua_istable(L, 1) )
    {
        int n = (int)lua_rawlen(L, 1);
        luaL_argcheck(L, n >= 1 && n <= SCRIPTRUN_LOC_QUERY_IDS, 1, "loc_find: 1..256 ids");
        for( int k = 0; k < n; k++ )
        {
            int id;
            lua_rawgeti(L, 1, k + 1);
            id = (int)luaL_checkinteger(L, -1);
            lua_pop(L, 1);
            if( !loc_query_listed(&q, id) )
                q.ids[q.n_ids++] = id;
        }
    }
    else
        luaL_argcheck(L, lua_isnoneornil(L, 1), 1, "loc_find: an id, a list of ids, or nil");
    if( lua_istable(L, 2) )
    {
        lua_getfield(L, 2, "rule");
        if( !lua_isnil(L, -1) )
        {
            char const* rule = luaL_checkstring(L, -1);
            luaL_argcheck(L, !strcmp(rule, "either") || !strcmp(rule, "placed"), 2,
                "loc_find: rule is \"either\" or \"placed\"");
            q.either = !strcmp(rule, "either");
        }
        lua_pop(L, 1);
        lua_getfield(L, 2, "radius");
        q.radius = (int)luaL_optinteger(L, -1, 0);
        lua_pop(L, 1);
        lua_getfield(L, 2, "level");
        q.level = (int)luaL_optinteger(L, -1, -1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "limit");
        limit = (int)luaL_optinteger(L, -1, 1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "x");
        lua_getfield(L, 2, "z");
        if( !lua_isnil(L, -2) || !lua_isnil(L, -1) )
        {
            q.at_tile = 1;
            q.tile_x = (int)luaL_checkinteger(L, -2);
            q.tile_z = (int)luaL_checkinteger(L, -1);
        }
        lua_pop(L, 2);
    }
    luaL_argcheck(L, limit >= 1, 2, "loc_find: limit >= 1");
    return loc_query_push(L, bot->core, &q, limit);
}

/* api_drive.loc_element(element_id): the copy this lane names `element_id`
 * (its list slot + 1, d_locs's note), or not_found. */
static int
d_loc_element(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int element_id = (int)luaL_checkinteger(L, 1);
    int i = element_id - 1;

    if( i < 0 || i >= c->loc_count || c->locs[i].loc_id < 0 )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    push_loc_row(L, c, i);
    return 2;
}

/* api_drive.locs_of(radius, ids): d_locs's rows, in its order, kept only
 * where the loc id or its resolved multiloc child is one of `ids`, as the
 * client's lua_drive_locs_of keeps them. */
static int
d_locs_of(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int radius = (int)luaL_optinteger(L, 1, 0);
    int px = 0, pz = 0, plevel = 0;
    int have = ScriptrunCore_LocalTile(c, &px, &pz, &plevel);
    int n = 0, n_ids, ids[16];
    struct PoolOrder* order;
    int kept = 0;

    luaL_checktype(L, 2, LUA_TTABLE);
    n_ids = (int)lua_rawlen(L, 2);
    luaL_argcheck(L, n_ids >= 1 && n_ids <= 16, 2, "locs_of: 1..16 ids");
    for( int k = 0; k < n_ids; k++ )
    {
        lua_rawgeti(L, 2, k + 1);
        ids[k] = (int)luaL_checkinteger(L, -1);
        lua_pop(L, 1);
    }
    order = ToriMem_Alloc(
        ToriMem_ServerPlayers(), sizeof(*order) * (size_t)(c->loc_count > 0 ? c->loc_count : 1));
    assert(order);
    for( int i = 0; i < c->loc_count; i++ )
    {
        struct ScriptrunLoc const* l = &c->locs[i];
        int ox = px, oz = pz, olevel = plevel;
        if( have )
            loc_pick_origin(c, l, px, pz, plevel, &ox, &oz, &olevel);
        if( l->loc_id < 0 || (have && radius > 0 && cheb(ox, oz, l->x, l->z) > radius) )
            continue;
        order[kept].idx = i;
        order[kept].dist = have ? dist2(l->x, l->z, ox, oz) : 0;
        kept++;
    }
    /* the same sort as d_locs over the same rows, THEN the filter: the kept
     * rows' order is d_locs's order */
    qsort(order, (size_t)kept, sizeof(order[0]), pool_order_cmp);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int k = 0; k < kept; k++ )
    {
        int i = order[k].idx, j;
        struct ScriptrunLoc const* l = &c->locs[i];
        int resolved = ScriptrunCore_LocResolvedId(c, l->loc_id);
        for( j = 0; j < n_ids; j++ )
            if( l->loc_id == ids[j] || resolved == ids[j] )
                break;
        if( j == n_ids )
            continue;
        lua_newtable(L);
        lua_pushinteger(L, l->loc_id);
        lua_setfield(L, -2, "loc_id");
        lua_pushinteger(L, ScriptrunCore_LocResolvedId(c, l->loc_id));
        lua_setfield(L, -2, "resolved_loc_id");
        lua_pushinteger(L, l->x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, l->z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, l->level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, l->shape);
        lua_setfield(L, -2, "shape");
        lua_pushinteger(L, l->angle);
        lua_setfield(L, -2, "angle");
        lua_pushinteger(L, i + 1);
        lua_setfield(L, -2, "element_id");
        lua_rawseti(L, -2, ++n);
    }
    ToriMem_Free(ToriMem_ServerPlayers(), order);
    return 2;
}

/* --------------------------------------------------------- messages */

/* The model's RS_Chat, newest first, as DriveState_Messages reads it (the
 * store keeps RS_CHAT_MESSAGE_MAX lines). */
static int
d_messages(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct RS_Chat const* chat = &bot->core->model.chat;
    int count = (int)luaL_optinteger(L, 1, 20);

    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( int i = 0; i < chat->message_count && i < count; i++ )
    {
        struct RS_ChatMessage const* m = &chat->messages[i];
        lua_newtable(L);
        lua_pushinteger(L, m->type);
        lua_setfield(L, -2, "type");
        lua_pushinteger(L, m->serial);
        lua_setfield(L, -2, "serial");
        lua_pushstring(L, m->sender);
        lua_setfield(L, -2, "sender");
        lua_pushstring(L, m->text);
        lua_setfield(L, -2, "text");
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

/* The newest line's serial, 0 before the first (DriveState_MessageSerial). */
static int
d_message_serial(lua_State* L)
{
    struct RS_Chat const* chat = &bot_of(L)->core->model.chat;

    lua_pushstring(L, "ok");
    lua_pushinteger(L, chat->message_count > 0 ? chat->messages[0].serial : 0);
    return 2;
}

/* ----------------------------------------------------------- inputs */

/* api_drive.say(text) -> "ok" | "refused": a line of PUBLIC chat, as the
 * client's chatbox sends it -- MESSAGE_PUBLIC, its chat type, colour/effect 0, the Huffman
 * text (net/chat_huffman.h), in the body handle_message_public reads once a
 * wire's translator has run -- queued like every bot input for the next tick
 * boundary. Refused: a line the chatbox would not send (empty or over 80:
 * chat_huffman_says) and a "::" line (the chatbox
 * sends that as a command, not as chat). The line comes back to every player
 * in view, the speaker included, in the player-info chat block
 * (scriptrun_core.c player_apply_op), as it does to a client. */
static int
d_say(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* text = luaL_checkstring(L, 1);
    uint8_t payload[3 + CHAT_HUFFMAN_PACK_CAP(CHAT_HUFFMAN_TEXT_MAX)];
    int packed_len;

    if( !chat_huffman_says(text) )
        return push_result(L, "refused", "say: empty, over 80 characters, or a character chat cannot carry");
    if( text[0] == ':' && text[1] == ':' )
        return push_result(L, "refused", "say: a :: line is a command, not chat");
    /* The chat type the client picks from the line's start: "/" is the
     * friends chat (2), "//" a clan (3), anything else public (0). The
     * client keeps the slash in the text (RSProx index 236 [131155]). */
    payload[0] = text[0] != '/' ? 0 : (text[1] == '/' ? 3 : 2);
    payload[1] = 0; /* colour */
    payload[2] = 0; /* effect */
    packed_len = chat_huffman_pack(payload + 3, (int)sizeof(payload) - 3, text);
    handle(bot, PKTOUT_NAME_MESSAGE_PUBLIC, payload, 3 + packed_len);
    return push_result(L, "ok", "said");
}

static int
d_move_to(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    uint8_t payload[5];

    payload[0] = 0;
    put2(payload + 1, (int)luaL_checkinteger(L, 1));
    put2(payload + 3, (int)luaL_checkinteger(L, 2));
    handle(bot, PKTOUT_NAME_MOVE_GAMECLICK, payload, 5);
    return push_result(L, "ok", "walk sent");
}

/* The pressed row, as the client's _press_row answers it. */
static int
push_press(
    lua_State* L,
    char const* row_text,
    int element_id)
{
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushstring(L, row_text ? row_text : "");
    lua_setfield(L, -2, "row_text");
    lua_pushinteger(L, element_id);
    lua_setfield(L, -2, "element_id");
    return 2;
}

/* A press that is not a use-on drops whatever selection was armed, as a click
 * elsewhere does on the client. */
static void
disarm(struct ScriptBot* bot)
{
    bot->armed_slot = -1;
    bot->armed_spell = -1;
}

/* -------------------------------------------- what a component offers
 *
 * The client decides whether a click on a component produces a packet from
 * the component's EFFECTIVE events (app_minimenu_events_for_component ->
 * UIIfEventTable_Effective): the server's IF_SETEVENTS entry when there is one
 * -- a declared zero included -- and the cache-authored click mask only when
 * there is none. A slot of a container (a store row, a dynamic child) is the
 * container's entry for that sub-id and nothing else: the child has no cache
 * record of its own.
 *
 * The cache half is the client's own cache, decoded here the way the client
 * decodes it (rscache's dat2 component reader; IF1 folds its button-2 target
 * mask in at bit 11), one interface at a time on first use and kept for the
 * run (if_cache_free). */
struct IfCacheEntry
{
    int iface;
    struct RSCache_Dat2ComponentPack* pack; /* NULL: the cache has no such interface */
};
static struct IfCacheEntry* g_if_cache;
static int g_if_cache_count;
static int g_if_cache_cap;

static void
if_cache_free(void)
{
    for( int i = 0; i < g_if_cache_count; i++ )
        if( g_if_cache[i].pack )
            RSCache_Dat2ComponentPackFree(g_if_cache[i].pack);
    ToriMem_Free(ToriMem_ServerPlayers(), g_if_cache);
    g_if_cache = NULL;
    g_if_cache_count = 0;
    g_if_cache_cap = 0;
}

static struct RSCache_Dat2Component const*
cache_component(
    struct ScriptBot const* bot,
    int component)
{
    struct RSCache_Dat2Disk* disk = bot->run->cache_disk;
    int iface = (component >> 16) & 0xffff;
    struct RSCache_Dat2ComponentPack* pack = NULL;
    int i;

    if( !disk )
        return NULL;
    for( i = 0; i < g_if_cache_count; i++ )
        if( g_if_cache[i].iface == iface )
            break;
    if( i == g_if_cache_count )
    {
        int table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_INTERFACES);
        struct RSCache_Dat2DiskArchive* archive = RSCache_Dat2DiskArchiveNewLoad(disk, table, iface);
        if( archive && RSCache_Dat2DiskArchiveInitMetadata(disk, archive) )
            pack = RSCache_Dat2ComponentPackNewFromArchive(
                archive, iface,
                RSCache_Dat2ComponentDecodeRevFromProfile(
                    RSCache_Dat2DiskProfile(disk), RSCACHE_DAT2_COMPONENT_INDEX_REVISION_UNKNOWN));
        if( archive )
            RSCache_Dat2DiskArchiveFree(archive);
        if( g_if_cache_count == g_if_cache_cap )
        {
            g_if_cache_cap = g_if_cache_cap ? g_if_cache_cap * 2 : 64;
            g_if_cache = ToriMem_Realloc(
                ToriMem_ServerPlayers(), g_if_cache, (size_t)g_if_cache_cap * sizeof(*g_if_cache));
            assert(g_if_cache);
        }
        g_if_cache[g_if_cache_count].iface = iface;
        g_if_cache[g_if_cache_count].pack = pack;
        i = g_if_cache_count++;
    }
    pack = g_if_cache[i].pack;
    if( !pack )
        return NULL;
    for( int c = 0; c < pack->component_count; c++ )
        if( pack->components[c] && pack->components[c]->id == component )
            return pack->components[c];
    return NULL;
}

/* The events the client acts on for (`component`, `sub`): sub >= 0 is a slot
 * of a container, answered by the server's entry alone. */
static unsigned
effective_events(
    struct ScriptBot const* bot,
    int component,
    int sub)
{
    unsigned events = 0;
    struct RSCache_Dat2Component const* comp;

    if( ScriptrunCore_IfEvents(bot->core, component, sub, &events) )
        return events;
    if( sub >= 0 )
        return 0;
    comp = cache_component(bot, component);
    return comp ? (unsigned)comp->clickMask : 0;
}

/* The six target bits of a component's effective events, shifted down
 * (TORIRS_TARGET_MASK_*: obj 1, npc 2, loc 4, player 8, held 0x20). */
enum
{
    TARGET_SHIFT = 11,
    TARGET_BITS = 0x3F,
    TARGET_OBJ = 0x01,
    TARGET_NPC = 0x02,
    IF1_BUTTON_OK = 1,
    IF1_BUTTON_TARGET = 2,
    IF1_BUTTON_CLOSE = 3,
    IF1_BUTTON_TOGGLE = 4,
    IF1_BUTTON_SELECT = 5,
    IF1_BUTTON_CONTINUE = 6,
};

/* NULL when the client would send IF_BUTTON op `op` for this press, else why
 * not. rs_minimenu_build.c add_component_rows: a numbered op row needs its bit
 * in the effective events (a local on_op hook still runs without one, but
 * method3476 sends nothing); an IF1 widget with no server entry offers instead
 * the one row its cache button type names, and only OK (with no client code),
 * Toggle and Select send IF_BUTTON. The op's TEXT is not tested: the client
 * reads it off the live node, where a clientscript may have set it. */
/* Whether an IF1 widget offers the one row its button type gives it: NULL when
 * it does, or why the client would send nothing for a click on it. */
static char const*
if1_row_refusal(struct RSCache_Dat2Component const* comp)
{
    assert(comp);
    switch( comp->buttonType )
    {
    case IF1_BUTTON_OK:
        if( comp->clientCode == 0 || (comp->option && comp->option[0]) )
            return NULL;
        return "an IF1 OK button with client code and no option text offers no row";
    case IF1_BUTTON_TOGGLE:
    case IF1_BUTTON_SELECT:
        return (comp->option && comp->option[0]) ? NULL : "an IF1 button with no option text offers no row";
    case IF1_BUTTON_TARGET:
        return "an IF1 target button arms a spell (spell_arm), it sends no IF_BUTTON";
    case IF1_BUTTON_CLOSE:
        return "an IF1 close button closes the modal (key escape), it sends no IF_BUTTON";
    case IF1_BUTTON_CONTINUE:
        return "an IF1 continue button resumes the pause, it sends no IF_BUTTON";
    }
    return "an IF1 widget with no button type and no server events offers no row";
}

static char const*
if_click_refusal(
    struct ScriptBot const* bot,
    int component,
    int sub,
    int op)
{
    unsigned events = 0;
    struct RSCache_Dat2Component const* comp;

    if( sub >= 0 || ScriptrunCore_IfEvents(bot->core, component, -1, &events) )
    {
        events = effective_events(bot, component, sub);
        return (events & (1u << op)) ? NULL
                                     : "the server has not armed that op (IF_SETEVENTS) on it";
    }
    comp = cache_component(bot, component);
    if( !comp )
        return "no such component in the client's cache";
    if( comp->if3 )
        return ((unsigned)comp->clickMask & (1u << op)) ? NULL
                                                        : "the cache arms no such op and the "
                                                          "server has armed none (IF_SETEVENTS)";
    if( op != 1 )
        return "an IF1 widget offers no numbered op but its button type's one row";
    return if1_row_refusal(comp);
}

/* The op-less press (op 0): IF_BUTTON with the component alone, what the client
 * sends for a static IF1 button (app_send_if_button) and Jagex's does too
 * (RSProx index 4448 [1878]: `[if_button] com=ratcatcher_flute:rc_flute_d`).
 * Content binds it as [if_button,<com>]; the numbered IF_BUTTONX never reaches
 * that trigger. NULL when the press is one the client would send. */
static char const*
if_plain_click_refusal(
    struct ScriptBot const* bot,
    int component,
    int sub)
{
    struct RSCache_Dat2Component const* comp;

    if( sub >= 0 )
        return "a dynamic child is pressed as (container, sub): op 1, not the op-less press";
    comp = cache_component(bot, component);
    if( !comp )
        return "no such component in the client's cache";
    if( comp->if3 )
        return "an IF3 component is pressed by a numbered op; the op-less press is an IF1 button's";
    return if1_row_refusal(comp);
}

/* A spell button's target mask, as the client arms it (app_minimenu.c, the
 * TGT_BUTTON row: app_component_target_mask) -- the effective events' target
 * bits for IF3, and for an IF1 TARGET button the same bits its cache record
 * carries. 0: the button offers no "Cast" row at all. */
static int
spell_target_mask(
    struct ScriptBot const* bot,
    int component)
{
    return (int)((effective_events(bot, component, -1) >> TARGET_SHIFT) & TARGET_BITS);
}


/* The client's draw distance: TORIRS_DRAW_DISTANCE as the client reads it
 * (app_world_paint.c), else the boot default. */
static int
scriptrun_draw_distance(void)
{
    char const* dd = getenv("TORIRS_DRAW_DISTANCE");
    int v;
    if( dd && dd[0] != '\0' && sscanf(dd, "%d", &v) == 1 && v > 0 )
        return v;
    return DRIVE_PICK_DRAW_DISTANCE_DEFAULT;
}

/* A loc's reach is measured from the origin its pick used (loc_pick_origin:
 * a deck loc's own view), so a ship's deck rows at their staging tiles stay
 * pressable from the deck. */
static int
push_loc_beyond_draw(
    lua_State* L,
    struct ScriptrunCore* c,
    struct ScriptrunLoc const* l,
    int px,
    int pz,
    int plevel);

/* A press on a copy the client would not draw (torirs_drive_pick.h
 * DrivePick_Pressable): pushes `not_visible` and answers 1, as the live client
 * refuses it; 0 when the copy is within reach. */
static int
push_beyond_draw(
    lua_State* L,
    int x,
    int z,
    int px,
    int pz)
{
    char text[160];
    int reach = scriptrun_draw_distance();
    if( DrivePick_Pressable(x, z, px, pz, reach) )
        return 0;
    snprintf(text, sizeof(text),
             "the copy at %d,%d is beyond the draw distance (%d tiles from %d,%d): the client does "
             "not draw it, so nothing can press it",
             x, z, reach, px, pz);
    push_result(L, "not_visible", text);
    return 1;
}

/* The tile a perceived npc stands on: its route head, as d_npcs reads it.
 * This client never runs the movers that advance grid_position
 * (ScriptrunCore_BeginTick sets only the cycle), so grid_position stays at the
 * npc's last placement: a sheep herded 29 tiles from where it was added read
 * as still standing there, and every press on it was refused as beyond the
 * draw distance (Sheep Herder, 2026-11-26). */
static void
npc_world_tile(
    struct ScriptrunCore const* c,
    struct WorldEntity_NPC const* npc,
    int* x,
    int* z)
{
    assert(c);
    assert(npc);
    *x = c->world->_base_tile_x +
         (npc->pathing.route_length > 0 ? npc->pathing.route_x[0] : npc->grid_position.x);
    *z = c->world->_base_tile_z +
         (npc->pathing.route_length > 0 ? npc->pathing.route_z[0] : npc->grid_position.z);
}

/* The nearest perceived npc of a content type (base or live rung), or the
 * pinned element: the copy a player would click. NULL: none in view. */
static struct WorldEntity_NPC const*
pick_npc(
    struct ScriptrunCore* c,
    int type_id,
    int want_element,
    int px,
    int pz,
    int plevel)
{
    struct World_EntityPool* pool = &c->world->entities.npc;
    struct WorldEntity_NPC const* best = NULL;
    int best_d = 1 << 30;
    int best_tx = 0, best_tz = 0;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolGet(pool, i);
        int tx, tz, d;
        if( !npc || npc->server_slot < 0 || (npc->npc_id != type_id && npc->base_npc_id != type_id) )
            continue;
        if( want_element >= 0 && npc->element_id != want_element )
            continue;
        npc_world_tile(c, npc, &tx, &tz);
        d = DrivePick_Distance(tx, tz, npc->grid_position.level, px, pz, plevel);
        if( DrivePick_Better(best != NULL, d, tx, tz, npc->server_slot, best_d, best_tx, best_tz,
                             best ? best->server_slot : 0) )
        {
            best_d = d;
            best_tx = tx;
            best_tz = tz;
            best = npc;
        }
    }
    return best;
}

/* Where a pick of loc row `l` is measured from: the player's tile -- unless
 * the player rides a deck and `l` is a ROOT loc (a dock's plank, a chartable
 * rock), which is reached from where the hull floats on the sea, as the
 * client's projected pick and the server's deck approach measure it. The
 * hull floats on the root plane the loc stands on; the deck's own plane is
 * not a root level. */
static void
loc_pick_origin(
    struct ScriptrunCore const* c,
    struct ScriptrunLoc const* l,
    int px,
    int pz,
    int plevel,
    int* ox,
    int* oz,
    int* olevel)
{
    *ox = px;
    *oz = pz;
    *olevel = plevel;
    if( l->view == 0 && c->local_view > 0 && c->views[c->local_view].live )
    {
        *ox = c->views[c->local_view].fine_x >> 7;
        *oz = c->views[c->local_view].fine_z >> 7;
        *olevel = l->level;
    }
}

static int
push_loc_beyond_draw(
    lua_State* L,
    struct ScriptrunCore* c,
    struct ScriptrunLoc const* l,
    int px,
    int pz,
    int plevel)
{
    int ox, oz, olevel;
    loc_pick_origin(c, l, px, pz, plevel, &ox, &oz, &olevel);
    return push_beyond_draw(L, l->x, l->z, ox, oz);
}

/* The nearest perceived loc of a type, or the pinned copy (d_locs'
 * element_id: the list slot + 1). Another floor's copy only when this floor
 * has none (a loc's level is its cache level: a bridge's differs). */
static struct ScriptrunLoc const*
pick_loc(
    struct ScriptrunCore* c,
    int type_id,
    int want_element,
    int px,
    int pz,
    int plevel)
{
    struct ScriptrunLoc const* best = NULL;
    int best_d = 1 << 30;

    for( int i = 0; i < c->loc_count; i++ )
    {
        struct ScriptrunLoc const* l = &c->locs[i];
        int d;
        if( l->loc_id != type_id )
            continue;
        int ox, oz, olevel;
        if( want_element > 0 && i + 1 != want_element )
            continue;
        loc_pick_origin(c, l, px, pz, plevel, &ox, &oz, &olevel);
        d = DrivePick_Distance(l->x, l->z, l->level, ox, oz, olevel);
        if( DrivePick_Better(best != NULL, d, l->x, l->z, 0, best_d, best ? best->x : 0, best ? best->z : 0, 0) )
        {
            best_d = d;
            best = l;
        }
    }
    return best;
}

/* world_op(kind, type_id, option [, element_id]): the client's
 * DrivePointer_WorldOp -- the op on an instance of a CONTENT TYPE, `no_row`
 * when its config offers no such op -- sent as the packet the row sends.
 * The client takes the first copy it finds; this takes the nearest, or the
 * named copy when the caller pins one (an attack's reach_element). Answers
 * the pressed row ({row_text, element_id}) where the client answers nothing:
 * the callers that press through the menu read it. */
/* api_drive.cast_npc(npc_id, spell_component, [element_id]) -> result
 *
 * A spell cast on an npc: what the client does with the spell's "Cast" row
 * armed (drive_pointer_spell_arm) and the npc's "Cast <spell> -> <npc>" row
 * pressed, which leaves as OPNPCT (the npc's slot, the spell's component).
 * The spellbook is a side panel: a spell on a display-hidden spellbook is
 * refused as the client refuses it (app_minimenu_ui_pick_live_reason). The
 * copy is the named element when one is given, else the nearest, as
 * d_world_op. Rune and level checks are the server's ([apnpct,...]). */
static int
d_cast_npc(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    int type_id = (int)luaL_checkinteger(L, 1);
    int component = (int)luaL_checkinteger(L, 2);
    int want_element = (int)luaL_optinteger(L, 3, -1);
    struct World_EntityPool* pool = &c->world->entities.npc;
    struct WorldEntity_NPC const* best = NULL;
    int best_d = 1 << 30;
    int best_tx = 0, best_tz = 0;
    int px = 0, pz = 0, plevel = 0;
    uint8_t payload[8];

    if( !panel_showing(bot, component) )
        return push_result(L, "refused", "the spell's panel is display-hidden");
    if( (spell_target_mask(bot, component) & TARGET_NPC) == 0 )
        return push_result(L, "refused", "the spell offers no Cast row on an npc: its effective "
                                         "events carry no npc target bit");
    if( !ScriptrunCore_LocalTile(c, &px, &pz, &plevel) )
        return push_result(L, "not_found", "not placed yet");
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolGet(pool, i);
        int tx, tz, d;
        if( !npc || npc->server_slot < 0 || (npc->npc_id != type_id && npc->base_npc_id != type_id) )
            continue;
        if( want_element >= 0 && npc->element_id != want_element )
            continue;
        npc_world_tile(c, npc, &tx, &tz);
        d = DrivePick_Distance(tx, tz, npc->grid_position.level, px, pz, plevel);
        if( DrivePick_Better(best != NULL, d, tx, tz, npc->server_slot, best_d, best_tx, best_tz,
                             best ? best->server_slot : 0) )
        {
            best_d = d;
            best_tx = tx;
            best_tz = tz;
            best = npc;
        }
    }
    if( !best )
        return push_result(L, "not_found", want_element >= 0 ? "that npc copy is not in view"
                                                              : "no such npc in view");
    if( push_beyond_draw(L, best_tx, best_tz, px, pz) )
        return 2;
    put2(payload, best->server_slot);
    put4(payload + 2, component);
    handle(bot, PKTOUT_NAME_OPNPCT, payload, 6);
    return push_result(L, "ok", NULL);
}

/* The nearest ground copy of obj type_id (another floor's only when this one
 * has none), copied out: the row list is freed before return. */
static int
pick_ground_obj(
    struct ScriptrunCore* c,
    int type_id,
    int px,
    int pz,
    int plevel,
    struct ScriptrunObjRow* out)
{
    int const count = ScriptrunCore_ObjCount(c);
    struct ScriptrunObjRow* rows =
        ToriMem_Calloc(ToriMem_ServerPlayers(), (size_t)count + 1, sizeof(*rows));
    int listed;
    struct ScriptrunObjRow const* best = NULL;
    int best_d = 1 << 30;

    assert(rows);
    listed = ScriptrunCore_Objs(c, rows, count + 1);
    for( int i = 0; i < listed; i++ )
    {
        struct ScriptrunObjRow const* o = &rows[i];
        int d;
        if( o->obj_id != type_id )
            continue;
        /* Another floor's copy only when this floor has none (a loc's
         * level is its cache level: a bridge's differs). */
        d = DrivePick_Distance(o->x, o->z, o->level, px, pz, plevel);
        if( DrivePick_Better(best != NULL, d, o->x, o->z, 0, best_d, best ? best->x : 0, best ? best->z : 0, 0) )
        {
            best_d = d;
            best = o;
        }
    }
    if( best )
        *out = *best;
    ToriMem_Free(ToriMem_ServerPlayers(), rows);
    return best != NULL;
}

static int
d_world_op(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    char const* kind = luaL_checkstring(L, 1);
    int type_id = (int)luaL_checkinteger(L, 2);
    int op = (int)luaL_checkinteger(L, 3);
    int want_element = (int)luaL_optinteger(L, 4, -1);
    int px = 0, pz = 0, plevel = 0;
    uint8_t payload[8];

    if( op <= 0 )
        return push_result(L, "unsupported", "scriptrun: Examine needs a client");
    if( op > 5 )
        return push_result(L, "no_row", "op above 5");
    if( !ScriptrunCore_LocalTile(c, &px, &pz, &plevel) )
        return push_result(L, "not_found", "not placed yet");

    if( strcmp(kind, "npc") == 0 )
    {
        struct WorldEntity_NPC const* best = pick_npc(c, type_id, want_element, px, pz, plevel);
        const struct ToriRSServerNpcInfo* info;
        disarm(bot);
        if( !best )
            return push_result(L, "not_found", want_element >= 0 ? "that npc copy is not in view"
                                                                  : "no such npc in view");
        {
            int bx, bz;
            npc_world_tile(c, best, &bx, &bz);
            if( push_beyond_draw(L, bx, bz, px, pz) )
                return 2;
        }
        /* The rows are the LIVE record's (the rung the core spawned and
         * re-resolves on every varp change). */
        info = ToriRSServer_NpcInfoRecord(best->npc_id);
        if( !info || !info->ops[op - 1] || !info->ops[op - 1][0] )
            return push_result(L, "no_row", "the npc offers no such op");
        put2(payload, best->server_slot);
        payload[2] = 0;
        handle(bot, PKTOUT_NAME_OPNPC1 + (op - 1), payload, 3);
        return push_press(L, info->ops[op - 1], best->element_id);
    }
    if( strcmp(kind, "loc") == 0 )
    {
        struct ScriptrunLoc const* best = pick_loc(c, type_id, want_element, px, pz, plevel);
        char const* row;
        disarm(bot);
        if( !best )
            return push_result(L, "not_found", "no such loc in view");
        if( push_loc_beyond_draw(L, c, best, px, pz, plevel) )
            return 2;
        row = ScriptrunCore_LocRowOpName(c, best, op);
        if( !row )
            return push_result(L, "no_row", "the loc offers no such op");
        handle(bot, PKTOUT_NAME_OPLOC1 + (op - 1), payload,
               tile_body(payload, sizeof(payload), best->x, best->z, best->loc_id));
        return push_press(L, row, -1);
    }
    if( strcmp(kind, "obj") == 0 )
    {
        struct ScriptrunObjRow pick;
        struct ScriptrunObjRow const* best = &pick;

        if( !pick_ground_obj(c, type_id, px, pz, plevel, &pick) )
            return push_result(L, "not_found", "no such object on the ground in view");
        if( push_beyond_draw(L, best->x, best->z, px, pz) )
            return 2;
        handle(bot, PKTOUT_NAME_OPOBJ1 + (op - 1), payload,
               tile_body(payload, sizeof(payload), best->x, best->z, best->obj_id));
        return push_press(L, op == 3 ? "Take" : "", -1);
    }
    return luaL_error(L, "drive.world_op: unknown kind '%s'", kind);
}

/*
 * loc_row(option, name [, radius [, loc_id]]) -> ("ok", {row_text, element_id}) |
 * not_found
 *
 * The minimenu row "<option> <name>" on the nearest loc within `radius`
 * (default 16) whose resolved name holds `name` and one of whose ops holds
 * `option` (a string, or a table of alternatives) -- the row sail.lua's
 * deck hunt right-clicks for on a client, where a deck loc (the helm, a
 * cargo hold) is picked through its view's world and the OPLOC leaves at
 * its staging tile (app_minimenu.c UI_MINIMENU_PICK_SCENERY with the view
 * id). Here the deck's locs are rows at those same staging tiles
 * (scriptrun_core.c core_rebuild_worldentity and the deck's zone changes),
 * so the press is an OPLOC there, as world_op sends one.
 */
static int
loc_row_option_hit(
    lua_State* L,
    char const* op_name)
{
    if( lua_type(L, 1) == LUA_TTABLE )
    {
        int n = (int)lua_rawlen(L, 1);
        for( int k = 1; k <= n; k++ )
        {
            int hit;
            lua_rawgeti(L, 1, k);
            hit = lua_isstring(L, -1) && strstr(op_name, lua_tostring(L, -1)) != NULL;
            lua_pop(L, 1);
            if( hit )
                return 1;
        }
        return 0;
    }
    return strstr(op_name, luaL_checkstring(L, 1)) != NULL;
}

static int
d_loc_row(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    char const* name = luaL_checkstring(L, 2);
    int radius = (int)luaL_optinteger(L, 3, 16);
    int want_id = (int)luaL_optinteger(L, 4, -1); /* a loc id, or -1: any */
    int px = 0, pz = 0, plevel = 0;
    struct ScriptrunLoc const* best = NULL;
    int best_op = 0;
    int best_d = 1 << 30;
    char row[160];
    uint8_t payload[8];

    if( lua_type(L, 1) != LUA_TTABLE )
        luaL_checkstring(L, 1);
    if( !ScriptrunCore_LocalTile(c, &px, &pz, &plevel) )
        return push_result(L, "not_found", "not placed yet");
    for( int i = 0; i < c->loc_count; i++ )
    {
        struct ScriptrunLoc const* l = &c->locs[i];
        char const* loc_name;
        int d;
        int ox, oz, olevel;

        loc_pick_origin(c, l, px, pz, plevel, &ox, &oz, &olevel);
        if( l->loc_id < 0 || cheb(ox, oz, l->x, l->z) > radius )
            continue;
        if( want_id >= 0 && l->loc_id != want_id && ScriptrunCore_LocResolvedId(c, l->loc_id) != want_id )
            continue;
        loc_name = ScriptrunCore_LocName(c, l->loc_id);
        /* An empty `name` asks for the row alone: a loc whose config names
         * nothing (a placed mast's "Work") still offers its op row. */
        if( name[0] && (!loc_name || !strstr(loc_name, name)) )
            continue;
        d = DrivePick_Distance(l->x, l->z, l->level, ox, oz, olevel);
        if( best && d >= best_d )
            continue;
        for( int op = 1; op <= 5; op++ )
        {
            char const* op_name = ScriptrunCore_LocRowOpName(c, l, op);
            if( op_name && loc_row_option_hit(L, op_name) )
            {
                best = l;
                best_op = op;
                best_d = d;
                break;
            }
        }
    }
    if( !best )
    {
        int deck_rows = 0;
        for( int i = 0; i < c->loc_count; i++ )
            if( c->locs[i].view > 0 && c->locs[i].loc_id >= 0 )
                deck_rows++;
        snprintf(row, sizeof(row),
                 "no loc within %d of %d,%d level %d offers that row (homed view %d, %d deck "
                 "loc rows)",
                 radius, px, pz, plevel, c->local_view, deck_rows);
        return push_result(L, "not_found", row);
    }
    if( push_loc_beyond_draw(L, c, best, px, pz, plevel) )
        return 2;
    disarm(bot);
    {
        char const* best_name = ScriptrunCore_LocName(c, best->loc_id);
        snprintf(row, sizeof(row), "%s%s%s", ScriptrunCore_LocRowOpName(c, best, best_op),
                 best_name ? " " : "", best_name ? best_name : "");
    }
    handle(bot, PKTOUT_NAME_OPLOC1 + (best_op - 1), payload,
           tile_body(payload, sizeof(payload), best->x, best->z, best->loc_id));
    return push_press(L, row, (int)(best - c->locs) + 1);
}

/* world_use(kind, type_id [, element_id]): the armed backpack item used on
 * the nearest (or pinned) copy of a content type -- the client's held-item
 * row, which collapses the target's menu to one "Use <item> -> <target>" row
 * (add_world_select_row) and leaves as OPLOCU / OPNPCU with the selected
 * cell in the tail (osrs239_inbound.c put_useon_tail). The selection is
 * spent by the press, as the client's is.
 *
 * With a SPELL armed (d_spell_arm) the one row is "Cast <spell> -> <npc>"
 * and it leaves as OPNPCT, the body d_cast_npc sends; on a ground obj
 * (Telekinetic Grab) "Cast <spell> -> <obj>" leaves as OPOBJT: p2 x, p2 z,
 * p2 obj, p4 spell (handle_opobjt). A spell on a loc is not modelled here
 * and answers unsupported. */
static int
d_world_use(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    char const* kind = luaL_checkstring(L, 1);
    int type_id = (int)luaL_checkinteger(L, 2);
    int want_element = (int)luaL_optinteger(L, 3, -1);
    int px = 0, pz = 0, plevel = 0;
    uint8_t payload[16];
    struct RsprotBuf w;

    if( bot->armed_slot < 0 && bot->armed_spell < 0 )
        return push_result(L, "refused", "no item or spell is armed");
    if( !ScriptrunCore_LocalTile(c, &px, &pz, &plevel) )
        return push_result(L, "not_found", "not placed yet");
    if( bot->armed_spell >= 0 )
    {
        struct WorldEntity_NPC const* best;
        int spell = bot->armed_spell;
        if( strcmp(kind, "obj") == 0 )
        {
            struct ScriptrunObjRow pick;
            if( (bot->armed_spell_mask & TARGET_OBJ) == 0 )
                return push_result(L, "refused", "the armed spell's target mask has no obj bit: a "
                                                 "ground obj offers no Cast row for it");
            if( !pick_ground_obj(c, type_id, px, pz, plevel, &pick) )
                return push_result(L, "not_found", "no such object on the ground in view");
            if( push_beyond_draw(L, pick.x, pick.z, px, pz) )
                return 2;
            rsprot_buf_wrap(&w, payload, sizeof(payload));
            wire_in_tile(&w, pick.x, pick.z, pick.obj_id);
            rsprot_p4_1234(&w, (uint32_t)spell);
            disarm(bot);
            handle(bot, PKTOUT_NAME_OPOBJT, payload, (int)w.wpos);
            push_press(L, "Cast", -1);
            lua_pushstring(L, "cast");
            lua_setfield(L, -2, "row_action");
            return 2;
        }
        if( strcmp(kind, "npc") != 0 )
            return push_result(L, "unsupported", "scriptrun: a spell on a loc is not modelled");
        if( (bot->armed_spell_mask & TARGET_NPC) == 0 )
            return push_result(L, "refused", "the armed spell's target mask has no npc bit: an "
                                             "npc offers no Cast row for it");
        best = pick_npc(c, type_id, want_element, px, pz, plevel);
        if( !best )
            return push_result(L, "not_found", "no such npc in view");
        {
            int bx, bz;
            npc_world_tile(c, best, &bx, &bz);
            if( push_beyond_draw(L, bx, bz, px, pz) )
                return 2;
        }
        put2(payload, best->server_slot);
        put4(payload + 2, spell);
        disarm(bot);
        handle(bot, PKTOUT_NAME_OPNPCT, payload, 6);
        push_press(L, "Cast", best->element_id);
        lua_pushstring(L, "cast");
        lua_setfield(L, -2, "row_action");
        return 2;
    }
    if( strcmp(kind, "loc") == 0 )
    {
        struct ScriptrunLoc const* best = pick_loc(c, type_id, want_element, px, pz, plevel);
        if( !best )
            return push_result(L, "not_found", "no such loc in view");
        if( push_loc_beyond_draw(L, c, best, px, pz, plevel) )
            return 2;
        rsprot_buf_wrap(&w, payload, sizeof(payload));
        wire_in_tile(&w, best->x, best->z, best->loc_id);
        wire_in_useon(&w, bot->armed_obj, bot->armed_slot, bot->armed_com);
        disarm(bot);
        handle(bot, PKTOUT_NAME_OPLOCU, payload, (int)w.wpos);
    }
    else if( strcmp(kind, "npc") == 0 )
    {
        struct WorldEntity_NPC const* best = pick_npc(c, type_id, want_element, px, pz, plevel);
        if( !best )
            return push_result(L, "not_found", "no such npc in view");
        {
            int bx, bz;
            npc_world_tile(c, best, &bx, &bz);
            if( push_beyond_draw(L, bx, bz, px, pz) )
                return 2;
        }
        rsprot_buf_wrap(&w, payload, sizeof(payload));
        wire_in_index(&w, best->server_slot);
        wire_in_useon(&w, bot->armed_obj, bot->armed_slot, bot->armed_com);
        disarm(bot);
        handle(bot, PKTOUT_NAME_OPNPCU, payload, (int)w.wpos);
    }
    else
        return luaL_error(L, "drive.world_use: kind '%s' has no use-on here", kind);
    /* row_action: the press took the held-item row (QD.player._select_row_is_held). */
    push_press(L, "Use", -1);
    lua_pushstring(L, "use");
    lua_setfield(L, -2, "row_action");
    return 2;
}

/* IF_BUTTONX: g4 component, g2 sub, g2 obj, g1 op (wire_if_button_decode). */
static void
send_if_buttonx(
    struct ScriptBot* bot,
    int component,
    int sub,
    int obj,
    int op)
{
    uint8_t payload[11];
    struct WireIfButton button = { 0 };
    struct RsprotBuf w;

    button.component_id = component;
    button.sub = sub;
    button.object_id = obj;
    button.op = op;
    rsprot_buf_wrap(&w, payload, sizeof(payload));
    wire_in_if_button(&w, &button, 0);
    handle(bot, PKTOUT_NAME_IF_BUTTONX, payload, (int)w.wpos);
}

/* IF_BUTTON: g4 component, nothing else (handle_if_button) -- the op-less
 * press of a static IF1 button. */
static void
send_if_button(
    struct ScriptBot* bot,
    int component)
{
    uint8_t payload[4];

    put4(payload, component);
    handle(bot, PKTOUT_NAME_IF_BUTTON, payload, 4);
}

/* IF_SUBOP: IF_BUTTONX plus g1 subop, the op's submenu entry 0-based on the
 * wire (the client's net_out_opheld_subop). */
static void
send_if_subop(
    struct ScriptBot* bot,
    int component,
    int sub,
    int obj,
    int op,
    int subop)
{
    uint8_t payload[12];
    struct WireIfButton button = { 0 };
    struct RsprotBuf w;

    button.component_id = component;
    button.sub = sub;
    button.object_id = obj;
    button.op = op;
    button.subop = subop;
    rsprot_buf_wrap(&w, payload, sizeof(payload));
    wire_in_if_button(&w, &button, 1);
    handle(bot, PKTOUT_NAME_IF_SUBOP, payload, (int)w.wpos);
}

/* What the client builds for a backpack cell (game/rs_minimenu_build.c
 * add_obj_cell_rows): the cell's rows come from the server's IF_SETEVENTS for
 * (component, slot) and NOTHING else -- no cache fallback on the cell path, so
 * a cell the server never armed (or whose group was closed or reopened since)
 * offers no rows at all and the client sends nothing. These are the three
 * tests it makes; a press that fails one is refused here as it is there. */
enum
{
    CELL_TARGET_SHIFT = 11, /* TORIRS_TARGET_MASK_IF3_SHIFT: the "Use" row */
    CELL_TARGET_BITS = 0x3F,
    CELL_USEABLE_ON = 1 << 21, /* UITREE_FLAG_USEABLE_ON: a use-on target */
};

static unsigned
cell_events(
    struct ScriptBot const* bot,
    int component,
    int slot)
{
    unsigned events = 0;
    if( !ScriptrunCore_IfEvents(bot->core, component, slot, &events) )
        return 0;
    return events;
}

/* Arm a backpack cell's "Use" row. Idempotent for the cell already armed,
 * as DrivePointer_InvArm is: nothing is sent either way. */
static int
arm_cell(
    lua_State* L,
    struct ScriptBot* bot,
    int component,
    int slot,
    int obj)
{
    if( !panel_showing(bot, component) )
        return push_result(L, "refused", "the node or an ancestor of it is display-hidden");
    if( ((cell_events(bot, component, slot) >> CELL_TARGET_SHIFT) & CELL_TARGET_BITS) == 0 )
        return push_result(L, "refused", "the cell offers no Use row: the server has not armed "
                                         "its target bits (IF_SETEVENTS)");
    if( bot->armed_slot == slot && bot->armed_com == component && bot->armed_obj == obj )
        return push_result(L, "ok", "already armed, nothing sent");
    bot->armed_com = component;
    bot->armed_slot = slot;
    bot->armed_obj = obj;
    bot->armed_spell = -1;
    return push_result(L, "ok", "armed");
}

/* api_drive.spell_arm(component): the spell's "Cast" row, which sends
 * nothing -- the client only remembers the selection, and the next press on
 * a target carries it (d_world_use). A spell on a display-hidden spellbook is
 * refused, as d_cast_npc refuses it. */
static int
d_spell_arm(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);

    int mask;

    if( !panel_showing(bot, component) )
        return push_result(L, "refused", "the spell's panel is display-hidden");
    mask = spell_target_mask(bot, component);
    if( mask == 0 )
        return push_result(L, "refused", "the button offers no Cast row: its effective events "
                                         "carry no target bits");
    if( bot->armed_spell == component )
        return push_result(L, "ok", "already armed, nothing sent");
    disarm(bot);
    bot->armed_spell = component;
    bot->armed_spell_mask = mask;
    return push_result(L, "ok", "armed");
}

/* A backpack cell's held op: OPHELD1..5 go out as the rev-239 backpack's
 * IF_BUTTONX ops 2, 3, 4, 6, 7 (wire_if_button_backpack_op); with arg 6, a
 * 1-based submenu entry of that op, as IF_SUBOP. */
static int
d_inv_op(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);
    int slot = (int)luaL_checkinteger(L, 2);
    int obj = (int)luaL_checkinteger(L, 3);
    int option = (int)luaL_checkinteger(L, 5);
    int subop = (int)luaL_optinteger(L, 6, 0);
    static int const IF_OP[6] = { 0, 2, 3, 4, 6, 7 };

    if( option == -1 )
        return arm_cell(L, bot, component, slot, obj);
    if( option < 1 || option > 5 )
        return push_result(L, "refused", "held op out of range");
    if( !panel_showing(bot, component) )
        return push_result(L, "refused", "the node or an ancestor of it is display-hidden");
    if( (cell_events(bot, component, slot) & (1u << IF_OP[option])) == 0 )
        return push_result(L, "refused", "the cell offers no such row: the server has not armed "
                                         "that op (IF_SETEVENTS)");
    disarm(bot);
    if( subop > 0 )
    {
        send_if_subop(bot, component, slot, obj, IF_OP[option], subop - 1);
        return push_result(L, "ok", "held op submenu entry sent");
    }
    send_if_buttonx(bot, component, slot, obj, IF_OP[option]);
    return push_result(L, "ok", "held op sent");
}

/* api_drive.inv_arm(component, slot, obj, count): the cell's "Use" row,
 * which sends nothing -- the client only remembers the selection. */
static int
d_inv_arm(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    return arm_cell(L, bot, (int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
                    (int)luaL_checkinteger(L, 3));
}

/* api_drive.inv_use_on(component, slot, obj, count): the armed item used on
 * this cell -- OPHELDU's canonical body, target then selection
 * (osrs239_inbound.c's IF_BUTTONT translation, handle_opheldu). */
static int
d_inv_use_on(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);
    int slot = (int)luaL_checkinteger(L, 2);
    int obj = (int)luaL_checkinteger(L, 3);
    uint8_t payload[20];
    struct RsprotBuf w;

    if( bot->armed_slot < 0 )
        return push_result(L, "refused", "no item is armed");
    if( !panel_showing(bot, component) )
        return push_result(L, "refused", "the node or an ancestor of it is display-hidden");
    if( (cell_events(bot, component, slot) & CELL_USEABLE_ON) == 0 )
        return push_result(L, "refused", "the cell is not a use-on target: the server has not "
                                         "armed it useable_on (IF_SETEVENTS)");
    rsprot_buf_wrap(&w, payload, sizeof(payload));
    wire_in_held_on_held(&w, obj, slot, component, bot->armed_obj, bot->armed_slot,
                         bot->armed_com);
    disarm(bot);
    handle(bot, PKTOUT_NAME_OPHELDU, payload, (int)w.wpos);
    return push_result(L, "ok", "use-on sent");
}

/* Buttons whose click is a clientscript's cc_resume_pausebutton, not an
 * IF_BUTTON. The cache's torirs_stone_btn_bind gives each one an onop of
 * torirs_stone_btn_click, which resumes the pausebutton on a hidden cc child
 * of `resume` whose sub is the answer -- so the client sends
 * RESUME_PAUSEBUTTON(resume, sub) and nothing else. This runner has no
 * clientscripts, so the press sends that packet itself, as d_option_row's
 * rows do for chatbox_multi_init's. Each row is one torirs_stone_btn_bind
 * call in the clientscript named. */
static struct
{
    char const* button;
    char const* resume;
    int sub;
} const STONE_BUTTONS[] = {
    /* torirs_tutorial_experience_prompt (Tutorial Island, ~tutorial_ask_experience) */
    { "tutorial_player_experience:button_new", "tutorial_player_experience:content", 1 },
    { "tutorial_player_experience:button_returning", "tutorial_player_experience:content", 2 },
    { "tutorial_player_experience:button_experienced", "tutorial_player_experience:content", 3 },
    /* poh_add_room_op (652): a room button resumes the list layer's hidden
     * child whose sub is the button's room type (poh_add_room_init's
     * ~poh_add_room_initbutton(y, <room type>, ...); poh_room:room_type). */
    { "poh_add_room:parlour", "poh_add_room:list", 1 },
    { "poh_add_room:garden", "poh_add_room:list", 2 },
    { "poh_add_room:kitchen", "poh_add_room:list", 3 },
    { "poh_add_room:dining_room", "poh_add_room:list", 4 },
    { "poh_add_room:bedroom", "poh_add_room:list", 5 },
    { "poh_add_room:games_room", "poh_add_room:list", 6 },
    { "poh_add_room:skillhall", "poh_add_room:list", 7 },
    { "poh_add_room:questhall", "poh_add_room:list", 9 },
    { "poh_add_room:chapel", "poh_add_room:list", 11 },
    { "poh_add_room:workshop", "poh_add_room:list", 12 },
    { "poh_add_room:study", "poh_add_room:list", 13 },
    { "poh_add_room:portalroom", "poh_add_room:list", 14 },
    { "poh_add_room:throneroom", "poh_add_room:list", 15 },
    { "poh_add_room:oubliette", "poh_add_room:list", 16 },
    { "poh_add_room:dungeon_corridor", "poh_add_room:list", 17 },
    { "poh_add_room:dungeon_cross", "poh_add_room:list", 18 },
    { "poh_add_room:dungeon_stairs", "poh_add_room:list", 19 },
    { "poh_add_room:dungeon_treasure", "poh_add_room:list", 20 },
    { "poh_add_room:formal_garden", "poh_add_room:list", 21 },
    { "poh_add_room:combat_room", "poh_add_room:list", 22 },
    { "poh_add_room:costume_room", "poh_add_room:list", 23 },
    { "poh_add_room:menagerie_indoors", "poh_add_room:list", 24 },
    { "poh_add_room:menagerie_outdoors", "poh_add_room:list", 25 },
    { "poh_add_room:superior_garden", "poh_add_room:list", 26 },
    { "poh_add_room:achievement_gallery", "poh_add_room:list", 27 },
    { "poh_add_room:portalnexus", "poh_add_room:list", 28 },
    { "poh_add_room:leaguehall", "poh_add_room:list", 29 },
    /* torirs_if458_select (1405): furniture row N (enum_1461) resumes
     * poh_furniture_creation:contents (458:2) at sub N. */
    { "poh_furniture_creation:01", "poh_furniture_creation:contents", 1 },
    { "poh_furniture_creation:02", "poh_furniture_creation:contents", 2 },
    { "poh_furniture_creation:03", "poh_furniture_creation:contents", 3 },
    { "poh_furniture_creation:04", "poh_furniture_creation:contents", 4 },
    { "poh_furniture_creation:05", "poh_furniture_creation:contents", 5 },
    { "poh_furniture_creation:06", "poh_furniture_creation:contents", 6 },
    { "poh_furniture_creation:07", "poh_furniture_creation:contents", 7 },
    { "poh_furniture_creation:08", "poh_furniture_creation:contents", 8 },
    { "poh_furniture_creation:09", "poh_furniture_creation:contents", 9 },
    { "poh_furniture_creation:10", "poh_furniture_creation:contents", 10 },
    { "poh_furniture_creation:11", "poh_furniture_creation:contents", 11 },
    { "poh_furniture_creation:12", "poh_furniture_creation:contents", 12 },
    { "poh_furniture_creation:13", "poh_furniture_creation:contents", 13 },
    { "poh_furniture_creation:14", "poh_furniture_creation:contents", 14 },
    { "poh_furniture_creation:15", "poh_furniture_creation:contents", 15 },
    { "poh_furniture_creation:16", "poh_furniture_creation:contents", 16 },
    { "poh_furniture_creation:17", "poh_furniture_creation:contents", 17 },
    { "poh_furniture_creation:18", "poh_furniture_creation:contents", 18 },
    { "poh_furniture_creation:19", "poh_furniture_creation:contents", 19 },
    { "poh_furniture_creation:20", "poh_furniture_creation:contents", 20 },
    { "poh_furniture_creation:21", "poh_furniture_creation:contents", 21 },
    { "poh_furniture_creation:22", "poh_furniture_creation:contents", 22 },
    { "poh_furniture_creation:23", "poh_furniture_creation:contents", 23 },
    { "poh_furniture_creation:24", "poh_furniture_creation:contents", 24 },
    { "poh_furniture_creation:25", "poh_furniture_creation:contents", 25 },
    { "poh_furniture_creation:26", "poh_furniture_creation:contents", 26 },
    { "poh_furniture_creation:27", "poh_furniture_creation:contents", 27 },
    { "poh_furniture_creation:28", "poh_furniture_creation:contents", 28 },
    { "poh_furniture_creation:29", "poh_furniture_creation:contents", 29 },
    { "poh_furniture_creation:30", "poh_furniture_creation:contents", 30 },
    { "poh_furniture_creation:31", "poh_furniture_creation:contents", 31 },
};

/* 1 when `component` is a stone button and its press was sent. */
static int
stone_button_press(
    struct ScriptBot* bot,
    int component)
{
    uint8_t payload[6];

    for( size_t i = 0; i < sizeof(STONE_BUTTONS) / sizeof(STONE_BUTTONS[0]); i++ )
    {
        if( ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, STONE_BUTTONS[i].button) !=
            component )
            continue;
        int resume = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, STONE_BUTTONS[i].resume);
        assert(resume >= 0);
        put4(payload, resume);
        put2(payload + 4, STONE_BUTTONS[i].sub);
        handle(bot, PKTOUT_NAME_RESUME_PAUSEBUTTON, payload, 6);
        return 1;
    }
    return 0;
}

/* Lists whose rows are clientscript children whose onop resumes the server's
 * pause on the LIST at the row's own sub, not an IF_BUTTON: the sailing boat
 * selector (sailing_boat_selection_button_press, 8632: `cc_find(anchor,
 * boat_slot)` then cc_resume_pausebutton on that primary -- 934's
 * boats_click_layer at the boat's slot 1..5, which `~sailing_select_owned`
 * reads back as last_slot). A press of (list, sub) sends
 * RESUME_PAUSEBUTTON(list, sub) when the server armed the resume
 * (`~sailing_select_owned` arms the rows 1..5 with the click and op1 bits,
 * as Jagex does), and nothing else. */
static char const* const RESUME_ROW_LISTS[] = {
    "sailing_boat_selection:boats_click_layer",
};

/* Buttons whose onop is a clientscript answering the server's
 * p_countdialog with a fixed number (resume_countdialog), not an IF_BUTTON:
 * the client sends RESUME_P_COUNTDIALOG(value) and nothing else. The port
 * task info (942) sets them per draw (torirs_sailing_port_task_info.cs2):
 * its confirm button (942:10, torirs_sailing_port_task_confirm_op, 8903)
 * answers 1 -- Accept task / Cancel task -- and its back button (942:8,
 * torirs_sailing_port_task_back_op) answers 0. Pressed only while that
 * interface is open, as the onop exists only while it is drawn. */
static struct
{
    char const* button;
    char const* iface;
    int value;
} const COUNT_BUTTONS[] = {
    { "port_task_info:select", "port_task_info", 1 },
    { "port_task_info:cancel", "port_task_info", 0 },
};

/* 1 when `component` is a count button and its press was answered (pushed). */
static int
count_button_press(
    lua_State* L,
    struct ScriptBot* bot,
    int component,
    int* pushed)
{
    uint8_t payload[4];

    for( size_t i = 0; i < sizeof(COUNT_BUTTONS) / sizeof(COUNT_BUTTONS[0]); i++ )
    {
        if( ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, COUNT_BUTTONS[i].button) != component )
            continue;
        if( !ScriptrunCore_InterfaceOpen(
                bot->core, ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, COUNT_BUTTONS[i].iface)) )
        {
            *pushed = push_result(L, "refused", "the button's interface is not open");
            return 1;
        }
        put4(payload, COUNT_BUTTONS[i].value);
        handle(bot, PKTOUT_NAME_RESUME_P_COUNTDIALOG, payload, 4);
        *pushed = push_result(L, "ok", "count button: resume_p_countdialog sent");
        return 1;
    }
    return 0;
}

/* api_drive.set_heading(heading) -> ok | refused
 *
 * The client's "Set heading" row (app_wev.c app_sailing_heading_at, the
 * launch model's heading selector) as it leaves: SET_HEADING with the 16-point
 * compass heading. The screen ring that picks the heading is the client's; the
 * packet is the same either way. */
static int
d_set_heading(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int heading = (int)luaL_checkinteger(L, 1);
    uint8_t payload[1];

    if( heading < 0 || heading > 15 )
        return push_result(L, "refused", "heading out of 0..15");
    disarm(bot);
    payload[0] = (uint8_t)heading;
    handle(bot, PKTOUT_NAME_SET_HEADING, payload, 1);
    return push_result(L, "ok", "set_heading sent");
}

/* 1 when (`component`, `sub`) is a resume row and its press was answered
 * (ok or refused, pushed); 0 when it is not one. */
static int
resume_row_press(
    lua_State* L,
    struct ScriptBot* bot,
    int component,
    int sub,
    int* pushed)
{
    uint8_t payload[6];

    for( size_t i = 0; i < sizeof(RESUME_ROW_LISTS) / sizeof(RESUME_ROW_LISTS[0]); i++ )
    {
        if( ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, RESUME_ROW_LISTS[i]) != component )
            continue;
        if( sub < 0 )
        {
            *pushed = push_result(L, "refused", "a resume list is pressed on a row: name its sub");
            return 1;
        }
        if( (effective_events(bot, component, sub) & 1u) == 0 )
        {
            *pushed = push_result(L, "refused", "the server has not armed the row's resume "
                                                "(if_addresumebutton)");
            return 1;
        }
        put4(payload, component);
        put2(payload + 4, sub);
        bot->core->resume_pending = component;
        handle(bot, PKTOUT_NAME_RESUME_PAUSEBUTTON, payload, 6);
        *pushed = push_result(L, "ok", "resume row: resume_pausebutton sent");
        return 1;
    }
    return 0;
}

/* The make-menu (interface 270, `~skill_multi`). Its eighteen item buttons
 * send no IF_BUTTON: the server arms each with if_addresumebutton (the click
 * bit only) and the button's onop, skillmulti_itembutton_triggered (2052),
 * resumes the pausebutton on the button's hidden child whose sub-id is the
 * chosen quantity -- or on sub 0 when the menu's mode carries no quantity
 * (enum_5178). The quantity is the client-only %varc200, which
 * skillmulti_setup (2046) seeds from its default-quantity argument, clamped
 * per mode (enum_1810) and then by skillmulti_quantitybuttons_set (2055).
 * That seeding is modelled here; the 1/5/10/X/All buttons that change it are
 * client-only and are not -- their presses are refused like any unarmed op. */
static int
enum_int(
    char const* symbol,
    int key)
{
    struct ToriRSServerEnumDef const* def = ToriRSServer_ContentEnum(symbol);
    assert(def);
    for( int i = 0; i < def->count; i++ )
        if( def->values[i].key == key )
            return def->values[i].value;
    return def->default_int;
}

static int
skillmulti_quantity(struct ScriptrunCore const* c)
{
    int max = c->skillmulti_max;
    int q = c->skillmulti_default;

    /* skillmulti_setup's clamp. */
    if( enum_int("enum_1810", c->skillmulti_mode) )
    {
        max = max < 1 ? 1 : (max > 28 ? 28 : max);
        q = q < 1 ? 1 : (q > max ? max : q);
    }
    else if( max > 5 )
    {
        max = 10;
        q = q > 5 ? 10 : (q > 1 ? 5 : 1);
    }
    else if( max > 1 )
    {
        max = 5;
        q = q > 1 ? 5 : 1;
    }
    else
        max = q = 1;
    /* skillmulti_quantitybuttons_set's, on the same numbers. */
    if( enum_int("enum_1810", c->skillmulti_mode) )
        q = q < 1 ? 1 : (q > max ? max : q);
    else
    {
        q = q > 5 ? 10 : (q > 1 ? 5 : 1);
        q = q > max ? max : q;
    }
    return q;
}

/* 1 when `component` is a make-menu item button and its press was answered
 * (ok or refused, pushed); 0 when it is not one. */
static int
skillmulti_press(
    lua_State* L,
    struct ScriptBot* bot,
    int component,
    int* pushed)
{
    static char const* const CELLS = "abcdefghijklmnopqr";
    struct ScriptrunCore* c = bot->core;
    char symbol[32];
    int sub = 0;
    uint8_t payload[6];

    for( int i = 0; CELLS[i]; i++ )
    {
        snprintf(symbol, sizeof(symbol), "skillmulti:%c", CELLS[i]);
        if( ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, symbol) == component )
            break;
        if( !CELLS[i + 1] )
            return 0;
    }
    if( !c->skillmulti_valid )
    {
        *pushed = push_result(L, "refused", "no skillmulti_setup has run for this menu");
        return 1;
    }
    if( enum_int("enum_5178", c->skillmulti_mode) )
    {
        sub = skillmulti_quantity(c);
        if( sub < 1 || sub > 28 )
        {
            *pushed = push_result(L, "refused", "the quantity is out of 1..28: the button plays "
                                                "pillory_wrong and resumes nothing");
            return 1;
        }
    }
    /* The hidden child the script resumes on is one the server armed. */
    if( (effective_events(bot, component, sub) & 1u) == 0 )
    {
        *pushed = push_result(L, "refused", "the server has not armed the button's resume "
                                            "(if_addresumebutton)");
        return 1;
    }
    put4(payload, component);
    put2(payload + 4, sub);
    handle(bot, PKTOUT_NAME_RESUME_PAUSEBUTTON, payload, 6);
    *pushed = push_result(L, "ok", "skillmulti item button: resume_pausebutton sent");
    return 1;
}

static int
d_if_click(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    lua_Integer handle = luaL_checkinteger(L, 1);
    int component = (int)(handle & 0xffffffff);
    int sub = (int)(handle >> 32) - 1;   /* d_component's slot, -1: none */
    int op = (int)luaL_optinteger(L, 2, 1);

    if( op < 0 || op > 10 )
        return push_result(L, "refused", "op out of range");
    if( !panel_showing(bot, component) )
        return push_result(L, "refused", "the node or an ancestor of it is display-hidden");
    disarm(bot);
    if( op == 0 )
    {
        char const* why = if_plain_click_refusal(bot, component, sub);

        if( why )
            return push_result(L, "refused", why);
        send_if_button(bot, component);
        return push_result(L, "ok", "op-less button sent (IF_BUTTON)");
    }
    if( op == 1 && sub < 0 && stone_button_press(bot, component) )
        return push_result(L, "ok", "stone button: resume_pausebutton sent");
    if( op == 1 && sub < 0 )
    {
        int pushed = 0;
        if( skillmulti_press(L, bot, component, &pushed) )
            return pushed;
    }
    if( op == 1 )
    {
        int pushed = 0;
        if( resume_row_press(L, bot, component, sub, &pushed) )
            return pushed;
        if( sub < 0 && count_button_press(L, bot, component, &pushed) )
            return pushed;
    }
    {
        char const* why = if_click_refusal(bot, component, sub, op);
        if( why )
            return push_result(L, "refused", why);
    }
    send_if_buttonx(bot, component, sub >= 0 ? sub : 0xffff, WIRE_IF_OBJ_NONE, op);
    return push_result(L, "ok", "button sent");
}

/*
 * api_drive.sail_build(part) -> ok | refused | not_found  (part: a dbrow symbol)
 *
 * The shipyard catalogue's "Build" row. Its rows are clientscript children of
 * sailing_customisation:facility_click_layer (torirs_sailing_custom_build_op,
 * 8832), each an overlay whose onop is torirs_sailing_custom_confirm (8834):
 * `if_script_trigger(-852562543, facility_click_layer, <row sub>, <facility
 * dbrow>, 0, "ii")`. The server reads only the dbrow (last_item) and the
 * IF_BUTTON1 the trigger becomes (torirs_server_world.c, the sailing
 * customisation route); the row's sub is the overlay's draw index, which this
 * runner has no clientscript to compute, so the press names row 0 -- armed
 * with the rest (`if_setevents(facility_click_layer, 0, 511, op1)`). The
 * catalogue must be open and the row armed, or there is nothing to press.
 */
enum
{
    SAIL_BUILD_TRIGGER_CRC = -852562543,
};

static int
put_zigzag(uint8_t* out, int value)
{
    uint32_t v = ((uint32_t)value << 1) ^ (uint32_t)-(value < 0);
    int n = 0;

    while( v >= 128 )
    {
        out[n++] = (uint8_t)((v & 127) | 128);
        v >>= 7;
    }
    out[n++] = (uint8_t)v;
    return n;
}

static int
d_sail_build(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* part = luaL_checkstring(L, 1);
    int dbrow = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_DBROW, part);
    int iface = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "sailing_customisation");
    int layer = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT,
                                           "sailing_customisation:facility_click_layer");
    uint8_t args[16];
    uint8_t payload[48];
    int n = 0;
    struct RsprotBuf w;

    if( dbrow < 0 )
        return push_result(L, "not_found", "no such dbrow");
    if( iface < 0 || layer < 0 )
        return push_result(L, "not_found", "sailing_customisation:facility_click_layer");
    if( !ScriptrunCore_InterfaceOpen(bot->core, iface) )
        return push_result(L, "refused", "the shipyard catalogue (sailing_customisation) is not open");
    if( (effective_events(bot, layer, 0) & (1u << 1)) == 0 )
        return push_result(L, "refused", "the server has not armed the catalogue's rows (IF_SETEVENTS op 1)");
    disarm(bot);
    /* Child 0, no item, the layer and the call site's crc, then the zigzag
     * ints: the canonical body (wire_in_if_script_trigger). */
    n += put_zigzag(args + n, dbrow);
    n += put_zigzag(args + n, 0);
    rsprot_buf_wrap(&w, payload, sizeof(payload));
    {
        int written =
            wire_in_if_script_trigger(&w, 0, WIRE_IF_OBJ_NONE, layer, SAIL_BUILD_TRIGGER_CRC, args, n);

        assert(written);
        (void)written;
    }
    handle(bot, PKTOUT_NAME_IF_SCRIPT_TRIGGER, payload, (int)w.wpos);
    return push_result(L, "ok", "build row: if_script_trigger sent");
}

/* A chatmenu row's id, as option_row hands it out: the rows are clientscript
 * children with no content symbol, and answering one is RESUME_PAUSEBUTTON on
 * chatmenu:options with the row as its sub (chat.rs2 ~p_choice_open's
 * if_addresumebutton). */
enum
{
    OPTION_ROW_BASE = -1000,
};

static int
d_resume(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);
    int asked = component;
    int sub = -1;
    uint8_t payload[6];

    if( component <= OPTION_ROW_BASE )
    {
        sub = OPTION_ROW_BASE - component;
        component = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "chatmenu:options");
        if( component < 0 )
            return push_result(L, "not_found", "chatmenu:options");
    }
    /* objectbox (193) has no continue component: objbox_setbuttons (2868)
     * cc_creates the row under 193:0, and its listener (objbox_listener,
     * 2869) resumes through the secondary pointer `.cc_find(button, 0)` --
     * child 0 of 193:0. So the continue the client sends is (193:0, sub 0),
     * never 193:0 bare, which it offers no row for. */
    else if( component == ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "objectbox:universe") )
        sub = 0;
    /* api_drive.resume(component, sub): a button a clientscript built as a
     * child of `component` and answers with cc_resume_pausebutton (the raids
     * party board's buttons, enum_1538 / enum_1539). Scriptrun has no
     * clientscript VM to press the child, so the caller names its sub. */
    else if( lua_gettop(L) >= 2 && !lua_isnil(L, 2) )
        sub = (int)luaL_checkinteger(L, 2);
    /* The client builds a resume row only on what the server armed with the
     * click bit (if_addresumebutton's IF_SETEVENTS; a chatmenu row is
     * chatmenu:options at its sub) or on an IF1 Continue button
     * (rs_minimenu_build.c add_component_rows). */
    if( (effective_events(bot, component, sub) & 1u) == 0 )
    {
        struct RSCache_Dat2Component const* comp = sub < 0 ? cache_component(bot, component) : NULL;
        if( !comp || comp->if3 || comp->buttonType != IF1_BUTTON_CONTINUE )
            return push_result(L, "refused", "the component offers no resume row: the server has "
                                             "not armed it (if_addresumebutton)");
    }
    put4(payload, component);
    put2(payload + 4, sub);
    /* Pending BEFORE the send: the server handles the input inline and its
     * answer (the next page's IF_OPENSUB) lands inside handle(), clearing it. */
    bot->core->resume_pending = asked;
    handle(bot, PKTOUT_NAME_RESUME_PAUSEBUTTON, payload, 6);
    /* resume_answered: a = the id the caller resumed on, as the client stamps
     * the component its own resume seam fired for -- raised by bot_resume
     * once this coroutine yields. */
    bot->resume_stamp_pending = 1;
    bot->resume_stamp_component = asked;
    return push_result(L, "ok", "resumed");
}

static int
host_component(void)
{
    return ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "chatbox:chatmodal");
}

/* The side tabs. A stone press is the stone's own clientscript switching the
 * panel (a varc; the client keeps that), AND -- like any component op -- an
 * IF_BUTTON1 on the live frame's stone when op 1 is in the stone's effective
 * events. The cache arms it on every stone (`clickmask=2`), so a stock client
 * reports every tab it opens; the server only ever sees `<live top>:stoneN`.
 * `tab_by_name` answers the standard stone order under the NAMES the
 * client's [tabs] map carries (revconfig/osrs239/client_revconfig_osrs239.ini), so
 * a test's t.ui.tab("options") means the same tab on both lanes; this table
 * used to say settings/emote/skills/quest, and a test written here could not
 * open its tab on the client. */
static char const* const TAB_NAMES[] = {
    "combat", "stats", "quests", "inventory", "equipment", "prayer", "magic",
    "clan", "account", "friends", "logout", "options", "emotes", "music",
};

static int
d_tab(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int tab = (int)luaL_checkinteger(L, 1);
    if( tab < 0 || tab >= (int)(sizeof(TAB_NAMES) / sizeof(TAB_NAMES[0])) )
        return push_result(L, "no_row", "no such tab");
    bot->tab = tab;
    {
        char const* top = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_INTERFACE, bot->core->toplevel);
        char symbol[96];
        int stone;
        if( top )
        {
            snprintf(symbol, sizeof(symbol), "%s:stone%d", top, tab);
            stone = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, symbol);
            if( stone > 0 && (effective_events(bot, stone, -1) & (1u << 1)) )
            {
                send_if_buttonx(bot, stone, 0xffff, WIRE_IF_OBJ_NONE, 1);
                return push_result(L, "ok", "tab switched; the stone's op 1 sent");
            }
        }
    }
    return push_result(L, "ok", "tab switched (the stone's op 1 is not armed: nothing sent)");
}

/* Is the panel holding `component` showing?  The backpack, the worn tab, the
 * prayer book and the spellbook are side panels: only the selected tab's is displayed, and the
 * client's dispatcher refuses a press on a display-hidden node
 * (app_minimenu.c app_minimenu_ui_pick_live_reason). */
static int
panel_showing(
    struct ScriptBot const* bot,
    int component)
{
    int group = (component >> 16) & 0xffff;
    int inventory = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "inventory");
    int prayer = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "prayerbook");
    int spellbook = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "magic_spellbook");
    int worn = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "wornitems");

    if( group == inventory )
        return bot->tab == SCRIPTRUN_TAB_INVENTORY;
    if( group == prayer )
        return bot->tab == SCRIPTRUN_TAB_PRAYER;
    if( group == spellbook )
        return bot->tab == SCRIPTRUN_TAB_MAGIC;
    if( group == worn )
        return bot->tab == SCRIPTRUN_TAB_EQUIPMENT;
    return 1;
}

static int
d_tab_by_name(lua_State* L)
{
    char const* name = luaL_checkstring(L, 1);
    (void)bot_of(L);
    for( int i = 0; i < (int)(sizeof(TAB_NAMES) / sizeof(TAB_NAMES[0])); i++ )
        if( strcmp(name, TAB_NAMES[i]) == 0 )
        {
            lua_pushstring(L, "ok");
            lua_pushinteger(L, i);
            return 2;
        }
    lua_pushstring(L, "no_row");
    lua_pushnil(L);
    return 2;
}

/* api.drive.route(x, z [, {size, run, from = {x, z}}]): the client's
 * lua_drive_route / DriveUi_Route, over this bot's own collision map (the
 * client's collision_map_route_tiles, the server's own flood), with the
 * client's OSRS click features.  Same answer shape. */
enum
{
    SCRIPTRUN_ROUTE_CAP = 4000,
};

/* api_drive.plan(spec): the raider's beam search over this bot's own
 * collision map (plugin/torirs_drive_plan_lua.h; the client's lua_drive_plan
 * is the same code over the client's map). */
static int
d_plan(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    struct World* world = c->world;
    struct CollisionMap* cm;
    int px = 0, pz = 0, level = 0;

    luaL_checktype(L, 1, LUA_TTABLE);
    if( !c->have_collision || !ScriptrunCore_LocalTile(c, &px, &pz, &level) )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = world->collision_maps[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    return DrivePlanLua(L, 1, cm, world->_base_tile_x, world->_base_tile_z, world->_scene_size, px, pz);
}

/* The relay's heavy Lua in C: the same functions the client binds
 * (plugin/torirs_drive_plan_lua.h). */
static int
d_yellow_chains(lua_State* L)
{
    return DriveYellowChainsLua(L);
}

static int
d_yellow_match(lua_State* L)
{
    return DriveYellowMatchLua(L);
}

static int
d_tiles_nearest(lua_State* L)
{
    return DriveTilesNearestLua(L);
}

static int
d_sote_guard(lua_State* L)
{
    return DriveSoteGuardLua(L);
}

/* api_drive.bloat_first_bad(spec, x, z, at): over this bot's collision map,
 * as d_aplan reads it. */
static int
d_bloat_first_bad(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    struct World* world = c->world;
    struct CollisionMap* cm;
    int px = 0, pz = 0, level = 0;

    luaL_checktype(L, 1, LUA_TTABLE);
    if( !c->have_collision || !ScriptrunCore_LocalTile(c, &px, &pz, &level) )
    {
        lua_pushstring(L, "not_visible");
        return 1;
    }
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = world->collision_maps[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        return 1;
    }
    return DriveBloatFirstBadLua(L, 1, cm, world->_base_tile_x, world->_base_tile_z);
}

/* api_drive.npc_stall(x, z, size, tx, tz, steps): a naive npc walk over this
 * bot's collision map (plugin/torirs_drive_cox_lua.h DriveNpcStallLua; the
 * client's lua_drive_npc_stall is the same code over the client's map). */
static int
d_npc_stall(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    struct World* world = c->world;
    struct CollisionMap* cm;
    int px = 0, pz = 0, level = 0;

    if( !c->have_collision || !ScriptrunCore_LocalTile(c, &px, &pz, &level) )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = world->collision_maps[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    return DriveNpcStallLua(L, 1, cm, world->_base_tile_x, world->_base_tile_z);
}

/* api_drive.npc_sees(x, z, size, tx, tz): the watcher sight test over this
 * bot's collision map (plugin/torirs_drive_cox_lua.h DriveNpcSeesLua). */
static int
d_npc_sees(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    struct World* world = c->world;
    struct CollisionMap* cm;
    int px = 0, pz = 0, level = 0;

    if( !c->have_collision || !ScriptrunCore_LocalTile(c, &px, &pz, &level) )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = world->collision_maps[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    return DriveNpcSeesLua(L, 1, cm, world->_base_tile_x, world->_base_tile_z);
}

/* api_drive.meet_rank(spec): Verzik P3's ball meeting-tile rank, the same
 * pure-geometry C as the client's lua_drive_meet_rank
 * (plugin/torirs_drive_plan_lua.h DriveMeetRankLua). */
static int
d_meet_rank(lua_State* L)
{
    return DriveMeetRankLua(L, 1);
}

/* api_drive.aplan(spec): the ToB v2 action planner over this bot's own
 * collision map (plugin/torirs_drive_plan_lua.h DriveActionPlanLua; the
 * client's lua_drive_aplan is the same code over the client's map). */
static int
d_aplan(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    struct World* world = c->world;
    struct CollisionMap* cm;
    int px = 0, pz = 0, level = 0;

    luaL_checktype(L, 1, LUA_TTABLE);
    if( !c->have_collision || !ScriptrunCore_LocalTile(c, &px, &pz, &level) )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = world->collision_maps[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    return DriveActionPlanLua(L, 1, cm, world->_base_tile_x, world->_base_tile_z, world->_scene_size, px, pz);
}

static int
d_route(lua_State* L)
{
    static int path_x[SCRIPTRUN_ROUTE_CAP];
    static int path_z[SCRIPTRUN_ROUTE_CAP];
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore* c = bot->core;
    struct World* world = c->world;
    struct ToriRS_FeatureTable const* features = ToriRS_Features_OSRS();
    struct CollisionNearestOpts nearest_opts = { 0 };
    struct CollisionApproach approach = { 0 };
    int x = (int)luaL_checkinteger(L, 1);
    int z = (int)luaL_checkinteger(L, 2);
    int size = 0, run = 0, range = -1, start_x = -1, start_z = -1;
    int px = 0, pz = 0, level = 0;
    int base_x, base_z, src_x, src_z, arrive_x, arrive_z, nearest = 0, steps, per, ticks;
    struct CollisionMap* cm;

    if( lua_gettop(L) >= 3 && !lua_isnil(L, 3) )
    {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_getfield(L, 3, "from");
        if( !lua_isnil(L, -1) )
        {
            luaL_checktype(L, -1, LUA_TTABLE);
            lua_getfield(L, -1, "x");
            start_x = (int)luaL_checkinteger(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "z");
            start_z = (int)luaL_checkinteger(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        lua_getfield(L, 3, "size");
        if( !lua_isnil(L, -1) )
            size = (int)luaL_checkinteger(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 3, "run");
        if( !lua_isnil(L, -1) )
        {
            luaL_checktype(L, -1, LUA_TBOOLEAN);
            run = lua_toboolean(L, -1);
        }
        lua_pop(L, 1);
        lua_getfield(L, 3, "range");
        if( !lua_isnil(L, -1) )
            range = (int)luaL_checkinteger(L, -1);
        lua_pop(L, 1);
    }
    luaL_argcheck(L, size >= 0, 3, "opts.size is an entity size, 0 or more");
    luaL_argcheck(L, range < 0 || size > 0, 3, "opts.range needs opts.size: it is a range to an entity");
    if( !c->have_collision || !ScriptrunCore_LocalTile(c, &px, &pz, &level) )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = world->collision_maps[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    base_x = world->_base_tile_x;
    base_z = world->_base_tile_z;
    src_x = (start_x >= 0 ? start_x : px) - base_x;
    src_z = (start_z >= 0 ? start_z : pz) - base_z;
    if( src_x < 0 || src_z < 0 || src_x >= world->_scene_size || src_z >= world->_scene_size ||
        x - base_x < 0 || z - base_z < 0 || x - base_x >= world->_scene_size || z - base_z >= world->_scene_size )
    {
        lua_pushstring(L, "refused");
        lua_pushnil(L);
        return 2;
    }
    if( size > 0 )
    {
        collision_approach_from_shape(-2, 0, size, size, 0, 1, &approach);
        nearest_opts.range = features->op_click_nearest_range;
        nearest_opts.max_dist = 100;
        nearest_opts.rank_by_rect_distance = features->nearest_ranks_by_rect_distance;
        nearest_opts.unbounded = 0;
    }
    else
    {
        collision_nearest_opts_from_model(features->ground_click_nearest_model, &nearest_opts);
        nearest_opts.unbounded = features->ground_click_nearest_unbounded;
    }
    arrive_x = x - base_x;
    arrive_z = z - base_z;
    steps = collision_map_route_tiles(cm, src_x, src_z, x - base_x, z - base_z, size > 0 ? &approach : NULL,
                                      &nearest_opts, path_x, path_z, SCRIPTRUN_ROUTE_CAP, &nearest, &arrive_x,
                                      &arrive_z);
    if( steps < 0 )
    {
        lua_pushstring(L, "not_found");
        lua_pushnil(L);
        return 2;
    }
    per = run ? 2 : 1;
    /* a ranged interaction's walk, cut where the server fires it (the
     * client's DriveUi_Route does the same, through the same function) */
    if( range >= 0 && size > 0 )
    {
        steps = collision_route_cut_in_range(cm, src_x, src_z, path_x, path_z, steps, per, x - base_x, z - base_z,
                                             size, range);
        arrive_x = steps > 0 ? path_x[steps - 1] : src_x;
        arrive_z = steps > 0 ? path_z[steps - 1] : src_z;
    }
    ticks = (steps + per - 1) / per;
    lua_pushstring(L, "ok");
    lua_createtable(L, 0, 6);
    lua_createtable(L, steps, 0);
    for( int i = 0; i < steps; i++ )
    {
        lua_createtable(L, 0, 3);
        lua_pushinteger(L, path_x[i] + base_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, path_z[i] + base_z);
        lua_setfield(L, -2, "z");
        lua_pushboolean(L, run && (i % 2) == 1);
        lua_setfield(L, -2, "run");
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "tiles");
    lua_createtable(L, ticks, 0);
    for( int i = 0; i < ticks; i++ )
    {
        int k = (i + 1) * per - 1;
        if( k > steps - 1 )
            k = steps - 1;
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, path_x[k] + base_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, path_z[k] + base_z);
        lua_setfield(L, -2, "z");
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "ticks");
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, arrive_x + base_x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, arrive_z + base_z);
    lua_setfield(L, -2, "z");
    lua_setfield(L, -2, "arrive");
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, start_x >= 0 ? start_x : px);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, start_x >= 0 ? start_z : pz);
    lua_setfield(L, -2, "z");
    lua_setfield(L, -2, "from");
    lua_pushboolean(L, nearest != 0);
    lua_setfield(L, -2, "nearest");
    lua_pushboolean(L, run != 0);
    lua_setfield(L, -2, "run");
    return 2;
}

static int
d_modal_group(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int host = host_component();
    int group = host >= 0 ? ScriptrunCore_MountedAt(bot->core, host) : -1;

    if( group < 0 )
        return push_result(L, "not_found", "nothing under chat_modal_host");
    lua_pushstring(L, "ok");
    lua_pushinteger(L, group);
    return 2;
}

/* Whether a modal is up: the live client's DriveUi_ModalLive asks whether its
 * modal host is mounted. Here that is a mount at this player's main- or
 * side-modal slot, the targets if_openmain / if_opensub(sidemodal) send. */
static int
d_modal_live(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int live = ScriptrunCore_MountedAt(bot->core, ToriRSServer_PlayerMainmodal(bot->player)) >= 0 ||
               ScriptrunCore_MountedAt(bot->core, ToriRSServer_PlayerSidemodal(bot->player)) >= 0;

    lua_pushstring(L, "ok");
    lua_pushboolean(L, live);
    return 2;
}

static int
d_pause_pending(lua_State* L)
{
    lua_pushstring(L, "ok");
    lua_pushinteger(L, bot_of(L)->core->resume_pending);
    return 2;
}

static int
d_meslayer_mode(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, bot->core->count_prompt);
    return 2;
}

/* api_drive.count_answer(value) -> ok | refused: the number typed into an
 * open p_countdialog prompt. The client sends RESUME_P_COUNTDIALOG(value) when
 * its "Enter amount:" box is submitted; scriptrun has no chatbox to type in,
 * so this sends the packet itself, and only while a prompt is up. */
static int
d_count_answer(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int value = (int)luaL_checkinteger(L, 1);
    uint8_t payload[4];

    if( bot->core->count_prompt == 0 )
        return push_result(L, "refused", "no count prompt is open");
    put4(payload, value);
    handle(bot, PKTOUT_NAME_RESUME_P_COUNTDIALOG, payload, 4);
    bot->core->count_prompt = 0;
    return push_result(L, "ok", "resume_p_countdialog sent");
}

/* The continue seams are pause buttons of the mounted page: armed while the
 * page is up AND the server armed it -- the same test d_resume refuses on, so
 * a page the server opened with no continue (Thurgo's pie box, objbox_setbuttons
 * "" and no events, RSProx index 4370 [552]) reads as one to wait out. */
static int
d_click_armed(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);
    int sub = -1;
    int armed;

    lua_pushstring(L, "ok");
    if( !ScriptrunCore_InterfaceOpen(bot->core, (component >> 16) & 0xffff) )
    {
        lua_pushboolean(L, 0);
        return 2;
    }
    if( component == ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "objectbox:universe") )
        sub = 0;
    armed = (effective_events(bot, component, sub) & 1u) != 0;
    if( !armed && sub < 0 )
    {
        struct RSCache_Dat2Component const* comp = cache_component(bot, component);
        armed = comp && !comp->if3 && comp->buttonType == IF1_BUTTON_CONTINUE;
    }
    lua_pushboolean(L, armed);
    return 2;
}

/* The component's own hidden flag, as the client keeps it: the server's last
 * IF_SETHIDE since the group was last unloaded (ScriptrunCore_SetHide), else
 * the cache's `hidden=`. Interface
 * 233 ships all 25 skill icons hidden and the server shows one
 * (levelup.rs2), so "never told" must read as the cache's yes, not as shown. */
static int
d_widget_own_hidden(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);
    int sent = ScriptrunCore_SetHide(bot->core, component);
    int hidden;

    if( sent >= 0 )
        hidden = sent;
    else
    {
        struct RSCache_Dat2Component const* comp = cache_component(bot, component);
        hidden = comp && comp->hidden;
    }
    lua_pushstring(L, "ok");
    lua_pushboolean(L, hidden);
    return 2;
}

/* chatmenu's title and rows: the clientscript chatbox_multi_init's two
 * strings -- the header, then the rows joined with '|' -- which is what the
 * client's CS2 builds the rows from. */
static int
d_options(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptrunCore const* c = bot->core;
    int iface = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "chatmenu");
    char rows[SCRIPTRUN_TEXT];
    int n = 0;

    if( iface < 0 || !ScriptrunCore_InterfaceOpen(c, iface) || c->last_script.serial == 0 )
        return push_result(L, "not_found", "no chatmenu up");
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushstring(L, c->last_script.str_args[0]);
    lua_setfield(L, -2, "title");
    lua_newtable(L);
    snprintf(rows, sizeof(rows), "%s", c->last_script.str_args[1]);
    for( char* save = NULL, *tok = strtok_r(rows, "|", &save); tok; tok = strtok_r(NULL, "|", &save) )
    {
        lua_pushstring(L, tok);
        lua_rawseti(L, -2, ++n);
    }
    lua_setfield(L, -2, "rows");
    return 2;
}

static int
d_option_row(lua_State* L)
{
    int row = (int)luaL_checkinteger(L, 1);
    (void)bot_of(L);
    if( row < 1 || row > 5 )
        return luaL_error(L, "drive.option_row: row must be 1..5");
    lua_pushstring(L, "ok");
    lua_pushinteger(L, OPTION_ROW_BASE - row);
    return 2;
}

static int
d_close_modal(lua_State* L)
{
    handle(bot_of(L), PKTOUT_NAME_CLOSE_MODAL, NULL, 0);
    return push_result(L, "ok", "closed");
}

/* api_drive.key(name, down): the one key whose effect reaches the server.
 * On the live client Escape runs the top level's key script, whose
 * `if_close` sends CLOSE_MODAL (app_cs2_flush.c, rev-230 method9167); this
 * runner has no clientscripts, so the press sends the packet itself. Every
 * other key stays unsupported: a key that changed nothing here must not
 * answer ok. */
static int
d_key(lua_State* L)
{
    char const* name = luaL_checkstring(L, 1);
    int down = lua_toboolean(L, 2);

    if( strcmp(name, "escape") != 0 )
        return push_result(L, "unsupported", "scriptrun: only escape reaches the server");
    if( down )
        handle(bot_of(L), PKTOUT_NAME_CLOSE_MODAL, NULL, 0);
    return push_result(L, "ok", down ? "close_modal sent" : "released");
}

/* A typed ::command, as the client sends it: CLIENT_CHEAT, a newline-ended
 * string (torirs_server_world.c handle_cheat). Its answer is the game message
 * the bot is sent, which QD.cheat awaits. */
static int
d_cheat(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* text = luaL_checkstring(L, 1);
    uint8_t payload[200];
    int len;

    while( *text == ':' )
        text++;
    len = snprintf((char*)payload, sizeof(payload), "%s\n", text);
    if( len <= 0 || len >= (int)sizeof(payload) )
        return push_result(L, "refused", "cheat text too long");
    handle(bot, PKTOUT_NAME_CLIENT_CHEAT, payload, len);
    return push_result(L, "ok", "sent");
}

/* api_drive.settings_var(kind, id, value) -> ok | refused
 *
 * What a client's All Settings panel sends after a row writes a var: the
 * TORIRS_CONTROL_SETTINGS_VAR frame (net/torirs_control.h), queued with the
 * bot's packets exactly as the session queues a client's
 * (TORIRSSERVER_INPUT_SETTINGS_VAR). `kind` is "varbit" or "varp". Scriptrun
 * only: a client reaches the same frame by clicking the row, whose apply hub
 * this runner has no clientscripts to run; the server decides, as it does for
 * a client, whether the player may have it (ToriRSServer_SettingsVarWrite). */
static int
d_settings_var(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* kind = luaL_checkstring(L, 1);
    lua_Integer const id = luaL_checkinteger(L, 2);
    lua_Integer const value = luaL_checkinteger(L, 3);
    uint8_t payload[TORIRS_CONTROL_SETTINGS_VAR_BYTES];
    uint32_t wire_kind;

    if( strcmp(kind, "varbit") == 0 )
        wire_kind = TORIRS_CONTROL_SETTINGS_VARBIT;
    else if( strcmp(kind, "varp") == 0 )
        wire_kind = TORIRS_CONTROL_SETTINGS_VARP;
    else
        return push_result(L, "refused", "kind is varbit or varp");
    torirs_control_put_u32(payload, wire_kind);
    torirs_control_put_u32(payload + 4, (uint32_t)id);
    torirs_control_put_u32(payload + 8, (uint32_t)value);
    handle(bot, TORIRSSERVER_INPUT_SETTINGS_VAR, payload, (int)sizeof(payload));
    return push_result(L, "ok", "sent");
}

/* api_drive.resume_namedialog(text) -> ok | refused
 *
 * RESUME_P_NAMEDIALOG with `text`, as an interface's own clientscript sends
 * it (the house board's row arrow: poh_board_send_name). Scriptrun-only: the
 * client reaches the same packet by clicking the row, which this runner
 * cannot, having no clientscripts. */
static int
d_resume_namedialog(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* text = luaL_checkstring(L, 1);
    uint8_t payload[200];
    int len;

    len = snprintf((char*)payload, sizeof(payload), "%s", text);
    if( len < 0 || len + 1 >= (int)sizeof(payload) )
        return push_result(L, "refused", "name text too long");
    payload[len] = 0;
    handle(bot, PKTOUT_NAME_RESUME_P_NAMEDIALOG, payload, len + 1);
    return push_result(L, "ok", "resume_p_namedialog sent");
}

/* api_drive.friend_add(name) -> ok | refused
 *
 * FRIENDLIST_ADD with the name's base-37, the packet the client's Add Friend
 * prompt sends (net_out_friendlist_add, app_cs2_flush.c); the live client's
 * twin is torirs_plugin_drive_state.c's lua_drive_friend_add. Scriptrun has no
 * friends tab to type into. A Yama duo's partner joins only a mutual friend
 * (`p_findmutualfriend`, the Voice's Join). */
static int
d_friend_add(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* text = luaL_checkstring(L, 1);
    uint8_t payload[8];
    int64_t name37;

    if( text[0] == '\0' || strlen(text) > 12 )
        return push_result(L, "refused", "friend_add: a name is 1..12 characters");
    name37 = (int64_t)strtobase37(text);
    if( name37 == 0 )
        return push_result(L, "refused", "friend_add: not a name");
    for( int i = 0; i < 8; i++ )
        payload[i] = (uint8_t)(((uint64_t)name37 >> (56 - 8 * i)) & 0xff);
    handle(bot, PKTOUT_NAME_FRIENDLIST_ADD, payload, 8);
    return push_result(L, "ok", "friendlist_add sent");
}

/* api_drive.resume_objdialog(obj) -> ok
 *
 * RESUME_P_OBJDIALOG with `obj`: the client's item search answered (the Grand
 * Exchange's "What would you like to buy?", RSProx index 4426 [90]). Scriptrun
 * has no clientscripts to type into, so the test names the item. */
static int
d_resume_objdialog(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    lua_Integer obj = luaL_checkinteger(L, 1);
    uint8_t payload[4];
    struct RsprotBuf w;

    rsprot_buf_wrap(&w, payload, sizeof(payload));
    wire_in_resume_object(&w, (int)obj);
    handle(bot, PKTOUT_NAME_RESUME_P_OBJDIALOG, payload, (int)w.wpos);
    return push_result(L, "ok", "resume_p_objdialog sent");
}

/* api_drive.resume_stringdialog(text) -> ok | refused
 *
 * RESUME_P_STRINGDIALOG with `text`, as Tutorial Island's display name box
 * sends what was typed into it ahead of its "Look up name" click
 * (torirs_search_commit; RSProx index 4289 [18]). Scriptrun-only, like
 * resume_namedialog: the client types it, and this runner has no
 * clientscripts to type into. */
static int
d_resume_stringdialog(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* text = luaL_checkstring(L, 1);
    uint8_t payload[200];
    int len;

    len = snprintf((char*)payload, sizeof(payload), "%s", text);
    if( len < 0 || len + 1 >= (int)sizeof(payload) )
        return push_result(L, "refused", "string text too long");
    payload[len] = 0;
    handle(bot, PKTOUT_NAME_RESUME_P_STRINGDIALOG, payload, len + 1);
    return push_result(L, "ok", "resume_p_stringdialog sent");
}

/* api_drive.if_drag(src_component, src_sub, dst_component, dst_sub) -> ok
 *
 * INV_BUTTOND (rev-230's IfButtonD), the packet a drag between two dynamic
 * children sends, in its canonical body (wire_in_inv_buttond,
 * handle_inv_buttond). The objs are "no item" (-1): the server reads the endpoint
 * contents from its own state. The live
 * client reaches it with QD.ui.drag's pixel drag, which this runner, having
 * no layout, cannot make (the Portal Nexus configuration list). */

/* api_drive.resume_script(component, sub) -> ok | refused | not_found
 *
 * RESUME_PAUSEBUTTON(component, sub) as an interface's own clientscript sends
 * it -- the CS2 resume_pausebutton op -- with no server-armed resume row in
 * between (api_drive.resume models a press on one of those). The Portal
 * Nexus teleport list answers its p_pausebutton this way: a row click runs a
 * clientscript that resumes telenexus_teleport:key_listeners with the row. */
static int
d_resume_script(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* sym = luaL_checkstring(L, 1);
    int sub = (int)luaL_checkinteger(L, 2);
    int component = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, sym);
    uint8_t payload[6];

    if( component < 0 )
        return push_result(L, "not_found", sym);
    if( !ScriptrunCore_InterfaceOpen(bot->core, (component >> 16) & 0xffff) )
        return push_result(L, "refused", "the component's interface is not open");
    put4(payload, component);
    put2(payload + 4, sub);
    bot->core->resume_pending = component;
    handle(bot, PKTOUT_NAME_RESUME_PAUSEBUTTON, payload, 6);
    return push_result(L, "ok", "resume_pausebutton sent");
}

static int
d_if_drag(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* src_sym = luaL_checkstring(L, 1);
    int src_slot = (int)luaL_checkinteger(L, 2);
    char const* dst_sym = luaL_checkstring(L, 3);
    int dst_slot = (int)luaL_checkinteger(L, 4);
    int src = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, src_sym);
    int dst = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, dst_sym);
    uint8_t payload[20];
    struct RsprotBuf w;

    if( src < 0 )
        return push_result(L, "not_found", src_sym);
    if( dst < 0 )
        return push_result(L, "not_found", dst_sym);
    if( !ScriptrunCore_InterfaceOpen(bot->core, (src >> 16) & 0xffff) )
        return push_result(L, "refused", "the drag's interface is not open");
    rsprot_buf_wrap(&w, payload, sizeof(payload));
    wire_in_inv_buttond(&w, src, WIRE_IF_OBJ_NONE, src_slot, dst, WIRE_IF_OBJ_NONE, dst_slot);
    handle(bot, PKTOUT_NAME_INV_BUTTOND, payload, (int)w.wpos);
    return push_result(L, "ok", "inv_buttond sent");
}

/* --------------------------------------------------------- interfaces */

static int
d_widget_presented(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);

    /* An IF_SETHIDE the server sent counts, as on the client; the cache's
     * own hidden flag and a hidden parent layer are not modelled here
     * (ScriptrunCore_SetHide). */
    lua_pushstring(L, "ok");
    lua_pushboolean(L, ScriptrunCore_InterfaceOpen(bot->core, (component >> 16) & 0xffff) &&
                           panel_showing(bot, component) &&
                           ScriptrunCore_SetHide(bot->core, component) != 1);
    return 2;
}

/* api_drive.widget_model(component) -> ("ok", {kind, id}): what the real
 * client's DriveRead_WidgetModel answers, from the same store (the core's
 * UIIfModels): "npc", "obj" or "model" with its id, and "none", -1 for no
 * model or a player portrait, which carries no identity to check. */
static int
d_widget_model(lua_State* L)
{
    static char const* const KIND_NAMES[] = { "none", "npc", "obj", "model" };
    struct ScriptBot* bot = bot_of(L);
    int component = (int)luaL_checkinteger(L, 1);
    struct UIIfHead const* head = ScriptrunCore_Head(bot->core, component);
    int kind = 0;
    int id = -1;

    if( head && head->kind == UI_IFHEAD_NPC )
        kind = 1;
    else if( head && head->kind == UI_IFHEAD_OBJ )
        kind = 2;
    else if( head && head->kind == UI_IFHEAD_MODEL )
        kind = 3;
    if( kind != 0 )
        id = head->npc_id;
    lua_pushstring(L, "ok");
    lua_createtable(L, 0, 2);
    lua_pushstring(L, KIND_NAMES[kind]);
    lua_setfield(L, -2, "kind");
    lua_pushinteger(L, id);
    lua_setfield(L, -2, "id");
    return 2;
}

static int
d_group_present(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    int group = (int)luaL_checkinteger(L, 1);

    lua_pushstring(L, "ok");
    lua_pushboolean(L, ScriptrunCore_InterfaceOpen(bot->core, group));
    return 2;
}

/* The quest list's rows. On the live client clientscript 2633
 * (questlist_draw_2633) builds one text child per quest under questlist:list,
 * each child's sub being that quest's `quest:id` and its text the quest's
 * `quest:displayname` -- the same key `[if_button2,questlist:list]` hands to
 * `~quest_journal_open_by_id(last_slot)`. This runner has no clientscripts,
 * so every row read back "" and ui.journal_open found no quest by name. The
 * text is read off the quest table here instead, for a sub naming a quest,
 * while the list is mounted. (The clientscript's "MQ: " and " (Beta)"
 * decorations are left off; the driver matches those by containment.) */
static char const*
questlist_row_text(struct ScriptBot const* bot, lua_Integer id)
{
    static int list = -2;
    static int iface = -2;
    int table_id;
    const struct ToriRSServerDbTable* table;
    int id_col;
    int name_col;
    int sub = (int)(id >> 32) - 1;

    if( list == -2 )
        list = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "questlist:list");
    if( iface == -2 )
        iface = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "questlist");
    if( sub < 0 || list < 0 || (int)(id & 0xffffffff) != list )
        return NULL;
    if( iface < 0 || !ScriptrunCore_InterfaceOpen(bot->core, iface) )
        return NULL;
    table_id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_DBTABLE, "quest");
    table = table_id >= 0 ? ToriRSServer_DbTable(table_id) : NULL;
    if( !table )
        return NULL;
    id_col = ToriRSServer_DbColumnIndex(table, "id");
    name_col = ToriRSServer_DbColumnIndex(table, "displayname");
    if( id_col < 0 || name_col < 0 )
        return NULL;
    for( int i = 0, rows = ToriRSServer_DbRowCount(table_id); i < rows; i++ )
    {
        const struct ToriRSServerDbRow* row = ToriRSServer_DbRowInTable(table_id, i);
        const struct ToriRSServerDbRowColumn* ids;
        const struct ToriRSServerDbRowColumn* names;

        if( !row )
            continue;
        ids = ToriRSServer_DbRowColumn(row, id_col);
        if( !ids || ids->count < 1 || ids->values[0].value != sub )
            continue;
        names = ToriRSServer_DbRowColumn(row, name_col);
        return names && names->count >= 1 ? names->values[0].text : NULL;
    }
    return NULL;
}

static int
d_widget_text(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    lua_Integer id = luaL_checkinteger(L, 1);
    char const* text = questlist_row_text(bot, id);

    if( !text )
        text = ScriptrunCore_Text(bot->core, (int)id);
    /* The client: "" if it has none. */
    lua_pushstring(L, "ok");
    lua_pushstring(L, text ? text : "");
    return 2;
}

/* ------------------------------------------------------------- party */

static int
d_party(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ScriptRun* run = bot->run;

    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushinteger(L, bot->index + 1);
    lua_setfield(L, -2, "role");
    lua_pushinteger(L, run->count);
    lua_setfield(L, -2, "size");
    lua_newtable(L);
    for( int i = 0; i < run->count; i++ )
    {
        lua_pushstring(L, run->bots[i].name);
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "names");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "frame_locked");
    return 2;
}

static int
d_barrier_mark(lua_State* L)
{
    struct ScriptRun* run = bot_of(L)->run;
    char const* file = luaL_checkstring(L, 1);

    for( int i = 0; i < run->barrier_count; i++ )
        if( strcmp(run->barriers[i], file) == 0 )
            return push_result(L, "ok", NULL);
    if( run->barrier_count == run->barrier_cap )
    {
        int cap = run->barrier_cap ? run->barrier_cap * 2 : 256;
        char** names =
            ToriMem_Realloc(ToriMem_ServerPlayers(), run->barriers, (size_t)cap * sizeof(*names));
        assert(names);
        int* ticks = ToriMem_Realloc(
            ToriMem_ServerPlayers(), run->barrier_ticks, (size_t)cap * sizeof(*ticks));
        assert(ticks);
        run->barriers = names;
        run->barrier_ticks = ticks;
        run->barrier_cap = cap;
    }
    run->barriers[run->barrier_count] = ToriMem_Strdup(ToriMem_ServerPlayers(), file);
    assert(run->barriers[run->barrier_count]);
    /* STAMPED WITH THE TICK, honoured from the next tick on -- the live
     * lane's rule (torirs_plugin_drive.c lua_drive_barrier_present: a mark
     * carries its writer's lockstep tick and is present only to a reader a
     * boundary later). Before this a mark counted at once, so a party whose
     * members were already waiting passed a barrier in the tick the leader
     * marked it, one tick before the live party did, and every player
     * action after it sat one tick earlier than the live lane's against
     * Verzik's unchanged clock (2026-10-09: the two tick logs differed by
     * exactly that tick from the first consume on). */
    run->barrier_ticks[run->barrier_count] = bot_of(L)->core->tick;
    run->barrier_count++;
    return push_result(L, "ok", NULL);
}

static int
d_barrier_present(lua_State* L)
{
    struct ScriptRun* run = bot_of(L)->run;
    char const* file = luaL_checkstring(L, 1);

    for( int i = 0; i < run->barrier_count; i++ )
        if( strcmp(run->barriers[i], file) == 0 )
            return push_result(L, run->barrier_ticks[i] < bot_of(L)->core->tick ? "ok" : "not_found", NULL);
    return push_result(L, "not_found", NULL);
}

/* ------------------------------------------------- the server's log */

static int
d_ticklog_start(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ToriRSServer* srv = bot->run->srv;

    /* The client's: <session>/ticklog.tsv when the run has a session
     * (torirs_plugin_drive_ticklog.c lua_drive_ticklog_start). */
    if( !ToriRSServer_TicklogEnabled(srv) )
    {
        char path[1024];
        path[0] = '\0';
        if( bot->run->session_dir )
            snprintf(path, sizeof(path), "%s/ticklog.tsv", bot->run->session_dir);
        ToriRSServer_TicklogEnable(srv, path[0] ? path : NULL);
    }
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushinteger(L, (lua_Integer)ToriRSServer_TicklogStartTick());
    lua_setfield(L, -2, "start_tick");
    lua_pushinteger(L, (lua_Integer)srv->tick);
    lua_setfield(L, -2, "tick");
    lua_pushinteger(L, (lua_Integer)ToriRSServer_TicklogCount());
    lua_setfield(L, -2, "serial");
    lua_pushstring(L, bot->run->session_dir ? bot->run->session_dir : "");
    lua_setfield(L, -2, "path");
    return 2;
}

/* A row as torirs_plugin_drive_ticklog.c drive_ticklog_push_row builds it. */
static void
push_ticklog_row(
    lua_State* L,
    struct ToriRSServerTicklogRow const* row)
{
    lua_createtable(L, 0, 11);
    lua_pushinteger(L, (lua_Integer)row->serial);
    lua_setfield(L, -2, "serial");
    lua_pushinteger(L, (lua_Integer)row->tick);
    lua_setfield(L, -2, "tick");
    lua_pushstring(L, ToriRSServer_TicklogKindName(row->kind));
    lua_setfield(L, -2, "kind");
    lua_pushinteger(L, (lua_Integer)row->a);
    lua_setfield(L, -2, "a");
    lua_pushinteger(L, (lua_Integer)row->b);
    lua_setfield(L, -2, "b");
    lua_pushinteger(L, (lua_Integer)row->c);
    lua_setfield(L, -2, "c");
    lua_pushinteger(L, (lua_Integer)row->d);
    lua_setfield(L, -2, "d");
    lua_pushinteger(L, (lua_Integer)row->e);
    lua_setfield(L, -2, "e");
    lua_pushinteger(L, (lua_Integer)row->f);
    lua_setfield(L, -2, "f");
    lua_pushinteger(L, (lua_Integer)row->g);
    lua_setfield(L, -2, "g");
    if( row->label[0] )
    {
        lua_pushstring(L, row->label);
        lua_setfield(L, -2, "label");
    }
}

/* api.drive.ticklog([after_serial], [max], [kind], [slot]): the client's
 * lua_drive_ticklog -- rows in the array part, then next_serial, serial,
 * tick. */
static int
d_ticklog(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ToriRSServer* srv = bot->run->srv;
    int after = (int)luaL_optinteger(L, 1, 0);
    int max = (int)luaL_optinteger(L, 2, 8192);
    int slot = (int)luaL_optinteger(L, 4, -1);
    int kind = -1;
    struct ToriRSServerTicklogRow* rows;
    int count;
    uint32_t next_serial;

    if( !lua_isnoneornil(L, 3) )
    {
        if( lua_type(L, 3) != LUA_TSTRING )
            return luaL_error(L, "drive.ticklog: kind wants a row kind's name or nil");
        kind = ToriRSServer_TicklogKindFromName(lua_tostring(L, 3));
        if( kind < 0 )
            return luaL_error(L, "drive.ticklog: no row kind '%s'", lua_tostring(L, 3));
    }
    if( !ToriRSServer_TicklogEnabled(srv) )
    {
        lua_pushstring(L, "refused");
        lua_pushnil(L);
        return 2;
    }
    if( after < 0 )
        return luaL_error(L, "drive.ticklog: after_serial %d is negative", after);
    if( max <= 0 || max > 8192 )
        max = 8192;
    rows = ToriMem_Alloc(ToriMem_ServerPlayers(), (size_t)max * sizeof(*rows));
    assert(rows);
    count = ToriRSServer_TicklogReadFiltered((uint32_t)after, kind, slot, rows, max, &next_serial);
    lua_pushstring(L, "ok");
    lua_createtable(L, count, 3);
    for( int i = 0; i < count; i++ )
    {
        push_ticklog_row(L, &rows[i]);
        lua_rawseti(L, -2, i + 1);
    }
    ToriMem_Free(ToriMem_ServerPlayers(), rows);
    lua_pushinteger(L, (lua_Integer)next_serial);
    lua_setfield(L, -2, "next_serial");
    lua_pushinteger(L, (lua_Integer)ToriRSServer_TicklogCount());
    lua_setfield(L, -2, "serial");
    lua_pushinteger(L, (lua_Integer)srv->tick);
    lua_setfield(L, -2, "tick");
    return 2;
}

static int
d_ticklog_mark(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    char const* label = luaL_checkstring(L, 1);
    uint32_t serial;

    if( !ToriRSServer_TicklogEnabled(bot->run->srv) )
    {
        lua_pushstring(L, "refused");
        lua_pushnil(L);
        return 2;
    }
    serial = ToriRSServer_TicklogMark(label);
    lua_pushstring(L, "ok");
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, (lua_Integer)serial);
    lua_setfield(L, -2, "serial");
    lua_pushinteger(L, (lua_Integer)bot->run->srv->tick);
    lua_setfield(L, -2, "tick");
    return 2;
}

/* The world slot the tick log keys by, for this bot's client slot. */
static int
d_server_npc_slot(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    struct ToriRSServer* srv = bot->run->srv;
    int client_slot = (int)luaL_checkinteger(L, 1);
    int top = srv->npc_slot_max < TORIRSSERVER_NPC_MAX ? srv->npc_slot_max : TORIRSSERVER_NPC_MAX;

    for( int w = 0; w < top; w++ )
        if( srv->npcs[w].active && ToriRSServer_SlotMapClient(bot->player, w) == client_slot )
        {
            lua_pushstring(L, "ok");
            lua_pushinteger(L, w);
            return 2;
        }
    return push_result(L, "not_found", NULL);
}

static int
d_seq_length(lua_State* L)
{
    int cycles = ToriRSServer_SeqLengthCycles((int)luaL_checkinteger(L, 1));
    if( cycles <= 0 )
        return push_result(L, "not_found", NULL);
    lua_pushstring(L, "ok");
    lua_pushinteger(L, cycles);
    return 2;
}

/* ------------------------------------------------------ unsupported */

static int
d_unsupported(lua_State* L)
{
    char const* name = lua_tostring(L, lua_upvalueindex(2));
    char detail[128];

    snprintf(detail, sizeof(detail), "scriptrun: drive.%s needs a client", name ? name : "?");
    return push_result(L, "unsupported", detail);
}

static int
d_noop(lua_State* L)
{
    (void)L;
    return 0;
}

/* Every verb the client registers (plugin/torirs_plugin_drive*.c). Those not
 * bound above answer "unsupported" rather than being nil, so a part that probes
 * a capability degrades the way it does on a client without it. */
static char const* const CLIENT_VERBS[] = {
    "action_for_slot", "aplan", "bloat_first_bad", "botdrive", "camera", "camera_events", "camera_pose", "camera_state",
    "camera_turn_release", "camera_turn_toward", "click_armed", "events", "forget_varps",
    "inv_cast", "launch_answer", "launch_close",
    "launch_command", "launch_open", "launch_spawn", "launch_status", "loc_copies",
    "loc_variants", "locs_of", "meet_rank", "menu_rect", "menu_row_find", "menu_rows", "menu_visible", "meslayer_mode",
    "modal_group", "modal_live", "model_points", "model_pose", "mouse_button", "mouse_move",
    "move_near", "npc_pose", "npc_record", "op_available", "option_row", "options",
    "party_host", "pause_pending", "pick_holds", "pick_point", "play", "player_delayed",
    "plan", "pump", "quit", "render_frame", "render_skip", "route", "say", "screen_position", "server_los",
    "server_npc_pack", "shot", "sote_guard", "start", "stop", "tab", "tab_by_name", "tests",
    "text", "tiles_nearest", "var_content", "varbit_base", "view_attach",
    "view_detach", "view_interact", "view_status", "view_watcher", "widget_at",
    "widget_bounds", "widget_own_hidden", "world_gate", "yellow_chains", "yellow_match",
};

static void
bind(
    lua_State* L,
    struct ScriptBot* bot,
    char const* name,
    lua_CFunction fn)
{
    lua_pushlightuserdata(L, bot);
    lua_pushcclosure(L, fn, 1);
    lua_setfield(L, -2, name);
}

static void
push_drive_table(
    lua_State* L,
    struct ScriptBot* bot)
{
    lua_newtable(L);
    for( size_t i = 0; i < sizeof(CLIENT_VERBS) / sizeof(CLIENT_VERBS[0]); i++ )
    {
        lua_pushlightuserdata(L, bot);
        lua_pushstring(L, CLIENT_VERBS[i]);
        lua_pushcclosure(L, d_unsupported, 2);
        lua_setfield(L, -2, CLIENT_VERBS[i]);
    }
    bind(L, bot, "tick", d_tick);
    bind(L, bot, "server_tick", d_server_tick);
    bind(L, bot, "camera_state", d_camera_state);
    bind(L, bot, "camera_events", d_camera_events);
    bind(L, bot, "settled", d_settled);
    bind(L, bot, "await", d_await);
    bind(L, bot, "report", d_report);
    bind(L, bot, "ledger", d_ledger);
    bind(L, bot, "finish", d_finish);
    bind(L, bot, "session", d_session);
    bind(L, bot, "relog", d_relog);
    bind(L, bot, "status", d_status);
    bind(L, bot, "symbol", d_symbol);
    bind(L, bot, "symbol_name", d_symbol_name);
    bind(L, bot, "component", d_component);
    bind(L, bot, "cheat", d_cheat);
    bind(L, bot, "key", d_key);
    bind(L, bot, "resume_namedialog", d_resume_namedialog);
    bind(L, bot, "settings_var", d_settings_var);
    bind(L, bot, "friend_add", d_friend_add);
    bind(L, bot, "resume_objdialog", d_resume_objdialog);
    bind(L, bot, "resume_stringdialog", d_resume_stringdialog);
    bind(L, bot, "if_drag", d_if_drag);
    bind(L, bot, "resume_script", d_resume_script);
    bind(L, bot, "player_tile", d_player_tile);
    bind(L, bot, "server_los", d_server_los);
    bind(L, bot, "instance_zone", d_instance_zone);
    bind(L, bot, "player_idle", d_player_idle);
    bind(L, bot, "vessel", d_vessel);
    bind(L, bot, "skill", d_skill);
    bind(L, bot, "run_energy", d_run_energy);
    bind(L, bot, "varp", d_varp);
    bind(L, bot, "var_server", d_varp);
    bind(L, bot, "var_content", d_var_content);
    bind(L, bot, "varbit", d_varbit);
    bind(L, bot, "varbit_server", d_varbit);
    bind(L, bot, "varbit_content", d_varbit_content);
    bind(L, bot, "inv_count", d_inv_count);
    bind(L, bot, "inv_slot", d_inv_slot);
    bind(L, bot, "inv_capacity", d_inv_capacity);
    bind(L, bot, "npcs", d_npcs);
    bind(L, bot, "players", d_players);
    bind(L, bot, "projectiles", d_projectiles);
    bind(L, bot, "spotanims", d_spotanims);
    bind(L, bot, "objs", d_objs);
    bind(L, bot, "locs", d_locs);
    bind(L, bot, "loc_anims", d_loc_anims);
    bind(L, bot, "loc_copies", d_loc_copies);
    bind(L, bot, "loc_find", d_loc_find);
    bind(L, bot, "loc_element", d_loc_element);
    bind(L, bot, "messages", d_messages);
    bind(L, bot, "message_serial", d_message_serial);
    bind(L, bot, "move_to", d_move_to);
    bind(L, bot, "world_op", d_world_op);
    bind(L, bot, "world_use", d_world_use);
    bind(L, bot, "spell_arm", d_spell_arm);
    bind(L, bot, "inv_arm", d_inv_arm);
    bind(L, bot, "inv_use_on", d_inv_use_on);
    bind(L, bot, "cast_npc", d_cast_npc);
    bind(L, bot, "inv_op", d_inv_op);
    bind(L, bot, "if_click", d_if_click);
    bind(L, bot, "sail_build", d_sail_build);
    bind(L, bot, "loc_row", d_loc_row);
    bind(L, bot, "set_heading", d_set_heading);
    bind(L, bot, "resume", d_resume);
    bind(L, bot, "close_modal", d_close_modal);
    bind(L, bot, "widget_presented", d_widget_presented);
    bind(L, bot, "widget_model", d_widget_model);
    bind(L, bot, "group_present", d_group_present);
    bind(L, bot, "widget_text", d_widget_text);
    bind(L, bot, "modal_group", d_modal_group);
    bind(L, bot, "modal_live", d_modal_live);
    bind(L, bot, "tab", d_tab);
    bind(L, bot, "route", d_route);
    bind(L, bot, "plan", d_plan);
    bind(L, bot, "aplan", d_aplan);
    bind(L, bot, "meet_rank", d_meet_rank);
    bind(L, bot, "yellow_chains", d_yellow_chains);
    bind(L, bot, "yellow_match", d_yellow_match);
    bind(L, bot, "tiles_nearest", d_tiles_nearest);
    bind(L, bot, "sote_guard", d_sote_guard);
    bind(L, bot, "bloat_first_bad", d_bloat_first_bad);
    bind(L, bot, "npc_stall", d_npc_stall);
    bind(L, bot, "npc_sees", d_npc_sees);
    bind(L, bot, "locs_of", d_locs_of);
    bind(L, bot, "say", d_say);
    bind(L, bot, "tab_by_name", d_tab_by_name);
    bind(L, bot, "pause_pending", d_pause_pending);
    bind(L, bot, "meslayer_mode", d_meslayer_mode);
    bind(L, bot, "count_answer", d_count_answer);
    bind(L, bot, "click_armed", d_click_armed);
    bind(L, bot, "widget_own_hidden", d_widget_own_hidden);
    bind(L, bot, "options", d_options);
    bind(L, bot, "option_row", d_option_row);
    bind(L, bot, "party", d_party);
    bind(L, bot, "barrier_mark", d_barrier_mark);
    bind(L, bot, "barrier_present", d_barrier_present);
    bind(L, bot, "ticklog_start", d_ticklog_start);
    bind(L, bot, "ticklog", d_ticklog);
    bind(L, bot, "ticklog_mark", d_ticklog_mark);
    bind(L, bot, "server_npc_slot", d_server_npc_slot);
    bind(L, bot, "seq_length", d_seq_length);
    bind(L, bot, "pump", d_noop);
    /* A capability a part may branch on: this host has no screen. */
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "scriptrun");
}

static int
core_log(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    if( !bot->run->quiet )
        fprintf(stderr, "[%s] %s\n", bot->name, luaL_optstring(L, 1, ""));
    return 0;
}

static int
core_screen(lua_State* L)
{
    struct ScriptBot* bot = bot_of(L);
    /* enum AppScreen: the title (10) once the server's LOGOUT or
     * LOGOUT_WITHREASON has landed, as the real client's App_Logout puts it
     * up; the gameframe (30) until then. */
    lua_pushinteger(L, bot->core->logged_out ? 10 : 30);
    return 1;
}

/* --------------------------------------------------------- Lua state */

/* The bootstrap: what tools/quest_gate/run.py's wrapper does. The setup list
 * runs through QD.core_setup_run (script/plugins/quest_driver/core.lua), the
 * ONE setup loop the wrapper and a watched Play run too -- the login-grant
 * wait and every cheat waited on until its effect reaches this bot -- then
 * run(t), then finish. It used to run the list with a fixed t.ticks(2) on
 * either side and no waits, and so entered every test a tick from the live
 * client: every absolute stamp in the two tick logs differed (2026-10-12).
 *
 * A legs file (`legs = { { name =, run = } ... }`, docs/quest_authoring/
 * relay.md) becomes the one run that drives every leg in one sitting
 * (t.core_legs_drive, no checkpoint to start from), as a watched Play's
 * QD.core_run_test makes it and run.py's full run does. Without this a legs
 * file failed at t0 here: the account site's Tests page played Forgettable
 * Tale as a recording of nothing but the login (2026-11-22). */
static char const* const BOOTSTRAP =
    "local src, t, path, load, pcall = ...\n"
    "local chunk, err = load(src, '=' .. path, 't')\n"
    "if not chunk then error('test does not compile: ' .. tostring(err)) end\n"
    "local QUEST = chunk()\n"
    "if type(QUEST) == 'table' and QUEST.legs ~= nil then\n"
    "  local legs_quest = QUEST\n"
    "  QUEST = { setup = legs_quest.setup, run = function(t)\n"
    "    return t.core_legs_drive(legs_quest, { from = nil, only = false, tile = nil })\n"
    "  end }\n"
    "end\n"
    "if type(QUEST) ~= 'table' or type(QUEST.run) ~= 'function' then\n"
    "  error('test did not return { run = function(t) ... end }'\n"
    "    .. ' or { legs = { { name =, run = function(t) ... end }, ... } }')\n"
    "end\n"
    "if QUEST.setup ~= nil and type(QUEST.setup) ~= 'table' then\n"
    "  error('test setup is a ' .. type(QUEST.setup) .. ', not a table of cheat lines')\n"
    "end\n"
    "local ok, e = pcall(t.core_setup_run(QUEST.setup, QUEST.run), t)\n"
    "if not ok then t.step('script-error', 'FAIL', tostring(e)) ; t.finish(1) ; return end\n"
    "t.finish(0)\n";

static int
bot_lua_init(struct ScriptBot* bot)
{
    struct ScriptRun* run = bot->run;
    static luaL_Reg const LIBS[] = {
        { LUA_GNAME, luaopen_base },
        { LUA_TABLIBNAME, luaopen_table },
        { LUA_STRLIBNAME, luaopen_string },
        { LUA_MATHLIBNAME, luaopen_math },
        { LUA_UTF8LIBNAME, luaopen_utf8 },
        { NULL, NULL },
    };
    char path[1024];
    char* composed = NULL;
    size_t composed_len = 0;
    lua_State* L;

    L = luaL_newstate();
    assert(L);
    bot->L = L;
    for( luaL_Reg const* lib = LIBS; lib->name; lib++ )
    {
        luaL_requiref(L, lib->name, lib->func, 1);
        lua_pop(L, 1);
    }
    /* The plugin host's sandbox (torirs_plugin_lua.c lua_open_sandbox_libs):
     * the same globals removed, so a part that calls one of them fails to
     * load here exactly as it fails on the live client. The bootstrap alone
     * keeps load and pcall, handed to it as arguments. */
    lua_getglobal(L, "load");
    bot->bootstrap_load_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_getglobal(L, "pcall");
    bot->bootstrap_pcall_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    {
        static char const* const REMOVE[] = {
            "dofile", "loadfile", "load", "require", "print", "warn",
            "pcall", "xpcall", "setmetatable", "getmetatable",
        };
        for( size_t i = 0; i < sizeof(REMOVE) / sizeof(REMOVE[0]); i++ )
        {
            lua_pushnil(L);
            lua_setglobal(L, REMOVE[i]);
        }
    }

    /* The parts, in the client's order, then the plugin file last: the only
     * one with a top-level `return plugin`. */
    for( int i = 0; i <= DRIVE_SCRIPT_PART_COUNT; i++ )
    {
        long len = 0;
        char* src;
        snprintf(path, sizeof(path), "%s/%s", run->script_root,
                 i < DRIVE_SCRIPT_PART_COUNT ? DRIVE_SCRIPT_PARTS[i] : "plugins/quest_driver.lua");
        src = read_file(path, &len);
        if( !src )
        {
            fprintf(stderr, "scriptrun: cannot read %s\n", path);
            ToriMem_Free(ToriMem_ServerPlayers(), composed);
            return 0;
        }
        composed =
            ToriMem_Realloc(ToriMem_ServerPlayers(), composed, composed_len + (size_t)len + 2);
        assert(composed);
        memcpy(composed + composed_len, src, (size_t)len);
        composed_len += (size_t)len;
        composed[composed_len++] = '\n';
        ToriMem_Free(ToriMem_ServerPlayers(), src);
    }
    if( luaL_loadbuffer(L, composed, composed_len, "=quest-driver") != LUA_OK )
    {
        fprintf(stderr, "scriptrun: the driver does not compile: %s\n", lua_tostring(L, -1));
        ToriMem_Free(ToriMem_ServerPlayers(), composed);
        return 0;
    }
    ToriMem_Free(ToriMem_ServerPlayers(), composed);
    if( lua_pcall(L, 0, 1, 0) != LUA_OK )
    {
        fprintf(stderr, "scriptrun: the driver did not load: %s\n", lua_tostring(L, -1));
        return 0;
    }
    /* plugin.on_start(api) */
    lua_getfield(L, -1, "on_start");
    lua_newtable(L);
    push_drive_table(L, bot);
    lua_setfield(L, -2, "drive");
    lua_newtable(L);
    bind(L, bot, "log", core_log);
    bind(L, bot, "screen", core_screen);
    lua_setfield(L, -2, "core");
    if( lua_pcall(L, 1, 0, 0) != LUA_OK )
    {
        fprintf(stderr, "scriptrun: on_start failed: %s\n", lua_tostring(L, -1));
        return 0;
    }
    lua_pop(L, 1); /* plugin */

    /* QD_PARTY: what the launcher writes for a party seat
     * (torirs_plugin_drive.c drive_push_party); a solo run sets none. */
    if( run->count > 1 )
    {
        lua_newtable(L);
        lua_pushinteger(L, bot->index + 1);
        lua_setfield(L, -2, "role");
        lua_pushinteger(L, run->count);
        lua_setfield(L, -2, "size");
        lua_createtable(L, run->count, 0);
        for( int seat = 0; seat < run->count; seat++ )
        {
            lua_pushstring(L, run->bots[seat].name);
            lua_rawseti(L, -2, seat + 1);
        }
        lua_setfield(L, -2, "names");
        lua_setglobal(L, "QD_PARTY");
    }

    bot->co = lua_newthread(L);
    bot->co_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    if( luaL_loadstring(bot->co, BOOTSTRAP) != LUA_OK )
    {
        fprintf(stderr, "scriptrun: bootstrap: %s\n", lua_tostring(bot->co, -1));
        return 0;
    }
    lua_pushstring(bot->co, run->test_source);
    lua_getglobal(bot->co, "QD_ROOT");
    lua_pushstring(bot->co, run->test_path);
    lua_rawgeti(bot->co, LUA_REGISTRYINDEX, bot->bootstrap_load_ref);
    lua_rawgeti(bot->co, LUA_REGISTRYINDEX, bot->bootstrap_pcall_ref);
    bot->state = SCRIPTBOT_START;
    bot->await_level_ref = LUA_NOREF;
    bot->await_match_ref = LUA_NOREF;
    bot->await_kind = 0;
    return 1;
}

/* The client's per-resume instruction budget (torirs_plugin_lua.c
 * PLUGIN_LUA_STEP_BUDGET, armed on the coroutine before every resume): a
 * script that does more work than this between two waits dies on the live
 * client, so it must die here too. */
enum
{
    SCRIPTRUN_STEP_BUDGET = 400000,
};

static void
step_budget_hook(
    lua_State* L,
    lua_Debug* debug)
{
    (void)debug;
    luaL_error(L, "instruction budget exhausted (%d)", SCRIPTRUN_STEP_BUDGET);
}

/* TORIRS_SCRIPTRUN_PROFILE=<file>: a sampling profile of the driver's Lua, one
 * sample every PROF_EVERY instructions of a resume. A resume that runs at least
 * TORIRS_SCRIPTRUN_PROFILE_MIN instructions (default 100000) writes its samples
 * by function (inclusive, by the chunk line the function is defined on) and by
 * current line (self). The budget is still enforced at the same count. */
enum
{
    PROF_EVERY = 1000,
    PROF_SLOTS = 4096,
    PROF_DEPTH = 24,
};

struct ProfSlot
{
    int key;
    int n;
};

static struct
{
    FILE* out;
    int min;
    int budget;
    int samples;
    struct ProfSlot incl[PROF_SLOTS];
    struct ProfSlot self[PROF_SLOTS];
} g_prof;

static void
prof_add(
    struct ProfSlot* tab,
    int key)
{
    unsigned h = (unsigned)key * 2654435761u;
    for( int i = 0; i < PROF_SLOTS; i++ )
    {
        struct ProfSlot* slot = &tab[(h + (unsigned)i) % PROF_SLOTS];
        if( slot->n == 0 )
        {
            slot->key = key;
            slot->n = 1;
            return;
        }
        if( slot->key == key )
        {
            slot->n++;
            return;
        }
    }
}

static void
prof_hook(
    lua_State* L,
    lua_Debug* debug)
{
    (void)debug;
    lua_Debug ar;
    int seen[PROF_DEPTH];
    int nseen = 0;

    g_prof.samples++;
    if( g_prof.samples * PROF_EVERY >= g_prof.budget )
        luaL_error(L, "instruction budget exhausted (%d)", SCRIPTRUN_STEP_BUDGET);
    if( lua_getstack(L, 0, &ar) && lua_getinfo(L, "l", &ar) )
        prof_add(g_prof.self, ar.currentline);
    for( int level = 0; level < 64 && nseen < PROF_DEPTH && lua_getstack(L, level, &ar); level++ )
    {
        int dup = 0;
        if( !lua_getinfo(L, "S", &ar) || ar.linedefined <= 0 )
            continue;
        for( int i = 0; i < nseen; i++ )
            if( seen[i] == ar.linedefined )
                dup = 1;
        if( dup )
            continue;
        seen[nseen++] = ar.linedefined;
        prof_add(g_prof.incl, ar.linedefined);
    }
}

static int
prof_cmp(
    void const* a,
    void const* b)
{
    return ((struct ProfSlot const*)b)->n - ((struct ProfSlot const*)a)->n;
}

static void
prof_dump(
    char const* who,
    int tick,
    int status)
{
    if( g_prof.samples * PROF_EVERY >= g_prof.min )
    {
        fprintf(g_prof.out, "resume %s t%d instr~%d status %d\n", who, tick, g_prof.samples * PROF_EVERY, status);
        qsort(g_prof.incl, PROF_SLOTS, sizeof(g_prof.incl[0]), prof_cmp);
        qsort(g_prof.self, PROF_SLOTS, sizeof(g_prof.self[0]), prof_cmp);
        for( int i = 0; i < 25 && g_prof.incl[i].n > 0; i++ )
            fprintf(g_prof.out, "  incl %d %d\n", g_prof.incl[i].key, g_prof.incl[i].n);
        for( int i = 0; i < 25 && g_prof.self[i].n > 0; i++ )
            fprintf(g_prof.out, "  self %d %d\n", g_prof.self[i].key, g_prof.self[i].n);
        fflush(g_prof.out);
    }
    memset(g_prof.incl, 0, sizeof(g_prof.incl));
    memset(g_prof.self, 0, sizeof(g_prof.self));
    g_prof.samples = 0;
}

/* Resume with `nargs` already pushed; settle the state from the outcome. */
static void
bot_resume(
    struct ScriptBot* bot,
    int nargs)
{
    int nres = 0;
    int status;

    /* TORIRS_SCRIPTRUN_STEP_BUDGET lowers it, to measure a script's headroom
     * (never raises it past the client's). */
    {
        static int budget = 0;
        if( budget == 0 )
        {
            char const* e = getenv("TORIRS_SCRIPTRUN_STEP_BUDGET");
            budget = e && atoi(e) > 0 && atoi(e) < SCRIPTRUN_STEP_BUDGET ? atoi(e) : SCRIPTRUN_STEP_BUDGET;
        }
        if( g_prof.out == NULL && getenv("TORIRS_SCRIPTRUN_PROFILE") )
        {
            char const* m = getenv("TORIRS_SCRIPTRUN_PROFILE_MIN");
            g_prof.out = fopen(getenv("TORIRS_SCRIPTRUN_PROFILE"), "a");
            assert(g_prof.out);
            g_prof.min = m && atoi(m) > 0 ? atoi(m) : 100000;
        }
        if( g_prof.out )
        {
            g_prof.budget = budget;
            lua_sethook(bot->co, prof_hook, LUA_MASKCOUNT, PROF_EVERY);
        }
        else
            lua_sethook(bot->co, step_budget_hook, LUA_MASKCOUNT, budget);
    }
    status = lua_resume(bot->co, bot->L, nargs, &nres);
    lua_sethook(bot->co, NULL, 0, 0);
    if( g_prof.out )
        prof_dump(bot->name, bot->core->tick, status);

    if( bot->resume_stamp_pending )
    {
        bot->resume_stamp_pending = 0;
        ScriptrunCore_Event(bot->core, SCRIPTRUN_EV_RESUME_ANSWERED, bot->resume_stamp_component, 0, 0, 0);
    }
    if( status == LUA_YIELD )
    {
        lua_pop(bot->co, nres);
        return;
    }
    if( status != LUA_OK )
    {
        fprintf(stdout, "[%s t%d] FAIL   script-error  %s\n", bot->name, bot->core->tick,
                lua_tostring(bot->co, -1));
        bot->errored = 1;
        bot->fail++;
        if( !bot->finished )
        {
            bot->finished = 1;
            bot->exit_code = 1;
        }
    }
    bot->state = SCRIPTBOT_DONE;
}

/* Settle the armed await: "ok" when its edge or level came, else "timeout". */
static void
bot_settle(
    struct ScriptBot* bot,
    int satisfied)
{
    if( bot->await_level_ref != LUA_NOREF )
        luaL_unref(bot->L, LUA_REGISTRYINDEX, bot->await_level_ref);
    if( bot->await_match_ref != LUA_NOREF )
        luaL_unref(bot->L, LUA_REGISTRYINDEX, bot->await_match_ref);
    bot->await_level_ref = LUA_NOREF;
    bot->await_match_ref = LUA_NOREF;
    bot->await_kind = 0;
    bot->state = SCRIPTBOT_DONE;
    if( satisfied )
    {
        lua_pushstring(bot->co, "ok");
        lua_pushnil(bot->co);
    }
    else
    {
        lua_pushstring(bot->co, "timeout");
        lua_pushstring(bot->co, bot->await_note);
    }
    bot_resume(bot, 2);
}

/* The client's pump reads at most this many events a frame
 * (drive_pump_once's `struct RS_Event events[32]`). */
enum
{
    SCRIPTRUN_PUMP_BATCH = 32
};

/*
 * ONE PUMP: the client's drive_pump_once (torirs_plugin_drive.c), step for
 * step. Read the next batch past the bot's cursor; offer it in order to the
 * armed await; when an event settles it and the resume arms a NEW await, offer
 * that one the rest of the SAME batch (the client's R3) -- so an event read
 * before the new await was armed can settle it, as it does live. Then the
 * (possibly new) await's level, then its deadline. 1 when it resumed.
 *
 * Before this each await only saw events raised after its own call, so a
 * script that answered a dialogue and then awaited the next server_tick
 * waited one tick longer on scriptrun than live, where that tick's fence sat
 * later in the batch that settled the dialogue: the Maiden leader's first
 * gear switch landed a tick after the live leader's (seed sa, 2026-10-09),
 * and every action after it sat a tick late against her clock.
 */
static int
bot_step_once(struct ScriptBot* bot)
{
    struct ScriptrunCore* c = bot->core;
    int from;
    int batch_end;
    int resumed = 0;

    if( bot->state == SCRIPTBOT_START )
    {
        /* An on-demand Play's cursor starts at the ring's newest entry
         * (drive_demand_begin): what came before is not this script's. */
        bot->event_cursor = (int)c->events.newest_serial;
        bot->state = SCRIPTBOT_DONE; /* until it yields */
        bot_resume(bot, 5);
        return 1;
    }

    from = bot->event_cursor + 1;
    if( from < (int)c->events.newest_serial - SCRIPTRUN_EVENTS + 1 )
        from = (int)c->events.newest_serial - SCRIPTRUN_EVENTS + 1;
    batch_end = (int)c->events.newest_serial;
    if( batch_end - from + 1 > SCRIPTRUN_PUMP_BATCH )
        batch_end = from + SCRIPTRUN_PUMP_BATCH - 1;
    if( batch_end >= from )
        bot->event_cursor = batch_end;

    if( bot->state != SCRIPTBOT_AWAIT )
        return 0;

    /* Predicates run on the main state: they are plain functions. */
    for( int serial = from; serial <= batch_end; serial++ )
    {
        struct RS_Event const* ev =
            RS_EventRing_At(&c->events, c->event_entries, SCRIPTRUN_EVENTS, (uint32_t)serial);
        int matched;

        if( bot->state != SCRIPTBOT_AWAIT )
            return resumed;
        if( bot->await_match_ref == LUA_NOREF )
            continue;
        if( bot->await_kind >= 0 && ev->kind != bot->await_kind )
            continue;
        lua_rawgeti(bot->L, LUA_REGISTRYINDEX, bot->await_match_ref);
        push_event(bot->L, ev);
        if( lua_pcall(bot->L, 1, 1, 0) != LUA_OK )
        {
            char const* error = lua_tostring(bot->L, -1);
            fprintf(stdout, "[%s t%d] NOTE   await match error: %s\n", bot->name, c->tick,
                    error ? error : "?");
            lua_pop(bot->L, 1);
            continue;
        }
        matched = lua_toboolean(bot->L, -1);
        lua_pop(bot->L, 1);
        if( matched )
        {
            char how[64];
            snprintf(how, sizeof(how), "event %s %d/%d", RS_EventKindName(ev->kind), serial - from + 1,
                     batch_end - from + 1);
            await_trace(bot, how, bot->await_note);
            bot_settle(bot, 1);
            resumed = 1;
        }
    }
    if( bot->state != SCRIPTBOT_AWAIT )
        return resumed;

    if( bot->await_level_ref != LUA_NOREF )
    {
        int satisfied = 0;
        lua_rawgeti(bot->L, LUA_REGISTRYINDEX, bot->await_level_ref);
        if( lua_pcall(bot->L, 0, 1, 0) != LUA_OK )
        {
            char const* error = lua_tostring(bot->L, -1);
            fprintf(stdout, "[%s t%d] NOTE   await level error: %s\n", bot->name, c->tick,
                    error ? error : "?");
        }
        else
            satisfied = lua_toboolean(bot->L, -1);
        lua_pop(bot->L, 1);
        if( satisfied )
        {
            await_trace(bot, "level", bot->await_note);
            bot_settle(bot, 1);
            return 1;
        }
    }
    if( c->tick >= bot->await_deadline )
    {
        await_trace(bot, "timeout", bot->await_note);
        bot_settle(bot, 0);
        return 1;
    }
    return resumed;
}

/* The client pumps once a frame and runs several frames to a server tick,
 * so within a tick a bot is pumped again while it resumes, or while events
 * are left past its cursor (more than one batch arrived) -- bounded. */
static void
bot_step(struct ScriptBot* bot)
{
    for( int pass = 0; pass < 32; pass++ )
    {
        int resumed = bot_step_once(bot);
        if( !resumed && bot->event_cursor >= (int)bot->core->events.newest_serial )
            break;
    }
}

/* drive.relog's halves, at the tick boundary (d_relog). OUT is the transport's
 * disconnect: [logout] runs and the character is saved where it stands. IN
 * is a fresh login under the same name -- a new client, so a new core, and
 * possibly a new pid -- loading that save, as a client dialling back does. */
static void
relog_tick(
    struct ScriptRun* run,
    struct ScriptBot* bot)
{
    struct ToriRSServer* srv = run->srv;

    if( bot->relog_phase == SCRIPTBOT_RELOG_OUT )
    {
        fprintf(stderr, "scriptrun: %s (pid %d) disconnects at %d,%d,%d for %d tick(s)\n",
                bot->name, bot->player->pid, bot->player->x, bot->player->z, bot->player->level,
                bot->relog_ticks);
        ToriRSServer_WorldRemovePlayer(srv, bot->player);
        bot->player = NULL;
        bot->input_count = 0;
        bot->relog_until = (int)srv->tick + bot->relog_ticks;
        bot->relog_phase = SCRIPTBOT_RELOG_OFFLINE;
    }
    if( bot->relog_phase == SCRIPTBOT_RELOG_OFFLINE && (int)srv->tick >= bot->relog_until )
    {
        struct ToriRSServerPlayer* player;

        ScriptrunCore_Free(bot->core);
        bot->core = ScriptrunCore_New(run->rev);
        bot->core->cache_disk = run->cache_disk;
        bot->core->skillmulti_script =
            ToriRSServer_ContentConstantInt("clientscript_skillmulti_init", -1);
        bot->core->menu_script =
            ToriRSServer_ContentConstantInt("clientscript_chatbox_multi_init", -1);
        bot->core->count_script = ToriRSServer_ContentConstantInt("clientscript_meslayer_mode7", -1);
        player = ToriRSServer_WorldAddPlayer(srv, NULL);
        assert(player);
        bot->player = player;
        ScriptrunCore_SetLocalIndex(bot->core, ToriRSServer_WirePlayerIndex(player->pid));
        ToriRSServer_WorldPlayerInit(player);
        ToriRSServer_WorldSetDisplayName(player, bot->name);
        srv->active_player = player;
        ToriRSServer_WorldLogin(player);
        bot->login_tick = (int)srv->tick;
        bot->tab = SCRIPTRUN_TAB_INVENTORY;
        disarm(bot);
        bot->event_cursor = (int)bot->core->events.newest_serial;
        bot->relog_phase = SCRIPTBOT_RELOG_IN;
        fprintf(stderr, "scriptrun: %s logs back in as pid %d at %d,%d,%d\n", bot->name,
                player->pid, player->x, player->z, player->level);
    }
    else if( bot->relog_phase == SCRIPTBOT_RELOG_IN && (int)srv->tick > bot->login_tick + 1 &&
             !bot->player->login_scene_pending )
    {
        bot->relog_phase = SCRIPTBOT_RELOG_NONE;
        bot_settle(bot, 1);
    }
}

/* ----------------------------------------------- the collision check */

/*
 * The bot's collision against the server's, word for word, over every tile
 * both hold. Run once per scene (--check-collision). A mismatch is a tile the
 * bot would route through, or around, differently from the server.
 */
static void
check_collision(
    struct ScriptRun* run,
    struct ScriptBot* bot)
{
    struct ScriptrunCore const* c = bot->core;
    int base_x = c->world->_base_tile_x;
    int base_z = c->world->_base_tile_z;

    if( !c->have_collision )
    {
        fprintf(stdout, "[%s] collision check: no collision built (zone %d,%d)\n", bot->name,
                c->rebuild_zone_x, c->rebuild_zone_z);
        return;
    }
    fprintf(stdout,
            "[%s] collision check: zone %d,%d base %d,%d, %d squares, %d locs placed; server base "
            "%d,%d\n",
            bot->name, c->rebuild_zone_x, c->rebuild_zone_z, base_x, base_z, c->collision_squares,
            c->collision_locs, ToriRSServer_SceneBaseX(), ToriRSServer_SceneBaseZ());
    for( int level = 0; level < COLLISION_LEVELS; level++ )
    {
        int compared = 0, words = 0, walk = 0, shown = 0;
        int bot_blocked = 0, srv_blocked = 0;
        int only_server = 0, only_bot = 0;
        int bits_server[32] = { 0 }, bits_bot[32] = { 0 };

        for( int sx = 0; sx < 104; sx++ )
        {
            for( int sz = 0; sz < 104; sz++ )
            {
                int x = base_x + sx, z = base_z + sz;
                int mine, theirs, my_walk, their_walk;
                if( !ToriRSServer_SceneContains(x, z) )
                    continue;
                mine = ScriptrunCore_CollisionFlags(c, level, x, z);
                theirs = ToriRSServer_SceneTileFlags(level, x, z);
                if( mine < 0 )
                    continue;
                compared++;
                my_walk = (mine & COLL_FLAG_WALK_BLOCKED) != 0;
                their_walk = ToriRSServer_SceneWalkBlocked(level, x, z);
                bot_blocked += my_walk;
                srv_blocked += their_walk;
                if( mine != theirs )
                {
                    words++;
                    for( int b = 0; b < 31; b++ )
                    {
                        int m = (mine >> b) & 1, t = (theirs >> b) & 1;
                        if( t && !m )
                            bits_server[b]++;
                        if( m && !t )
                            bits_bot[b]++;
                    }
                }
                if( my_walk != their_walk )
                {
                    walk++;
                    if( their_walk )
                        only_server++;
                    else
                        only_bot++;
                    if( shown < 6 )
                    {
                        fprintf(stdout, "    level %d tile %d,%d: bot %s (0x%06x) server %s (0x%06x)\n",
                                level, x, z, my_walk ? "BLOCKED" : "open", mine,
                                their_walk ? "BLOCKED" : "open", theirs);
                        /* The bot's locs within 7 tiles, to name the stamp. */
                        for( int li = 0; li < c->loc_count && shown == 0; li++ )
                        {
                            struct ScriptrunLoc const* l = &c->locs[li];
                            if( l->x <= x && l->x > x - 7 && l->z <= z && l->z > z - 7 &&
                                (l->level == level || l->level == level + 1) && l->shape == 10 )
                                fprintf(stdout, "      bot loc %d '%s' at %d,%d,%d shape %d angle %d%s\n",
                                        l->loc_id,
                                        ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_LOC, l->loc_id)
                                            ? ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_LOC, l->loc_id) : "?",
                                        l->x, l->z, l->level, l->shape, l->angle,
                                        l->loc_id < 0 ? " (removed)" : "");
                        }
                        shown++;
                    }
                }
            }
        }
        fprintf(stdout,
                "  level %d: %d tiles compared, walk-blocked bot %d / server %d, %d walk "
                "mismatches (server-only %d, bot-only %d), %d differing collision words\n",
                level, compared, bot_blocked, srv_blocked, walk, only_server, only_bot, words);
        for( int b = 0; b < 31; b++ )
            if( bits_server[b] || bits_bot[b] )
                fprintf(stdout, "    bit 0x%06x: set by server only on %d tiles, by bot only on %d\n",
                        1 << b, bits_server[b], bits_bot[b]);
    }
    fflush(stdout);
    (void)run;
}

/* ------------------------------------------------------------ the feed */

static void
scriptrun_sink(
    struct ToriRSServerPlayer* player,
    int opcode,
    int pkt_name,
    const uint8_t* payload,
    int len,
    void* ctx)
{
    struct ScriptRun* run = (struct ScriptRun*)ctx;
    static int debug = -1;

    if( debug < 0 )
    {
        char const* v = getenv("TORIRS_SCRIPTRUN_DEBUG");
        debug = v && *v && *v != '0';
    }
    for( int i = 0; i < run->count; i++ )
    {
        if( run->bots[i].player == player && run->bots[i].core )
        {
            int unhandled = run->bots[i].core->unhandled;
            ScriptrunCore_Packet(run->bots[i].core, opcode, payload, len);
            if( debug )
            {
                fprintf(stderr, "scriptrun: %s <- %s (%d bytes)%s", run->bots[i].name,
                        ToriRSServer_WirePktName(pkt_name), len,
                        run->bots[i].core->unhandled != unhandled ? " UNPARSED" : "");
                if( run->bots[i].core->unhandled != unhandled )
                    for( int b = 0; b < len && b < 24; b++ )
                        fprintf(stderr, " %02x", payload[b]);
                fprintf(stderr, "\n");
            }
            return;
        }
    }
}

/* A control frame (net/torirs_control.h), to the bot it was addressed to. */
static void
scriptrun_control_sink(
    struct ToriRSServerPlayer* player,
    int type,
    const uint8_t* payload,
    int len,
    void* ctx)
{
    struct ScriptRun* run = (struct ScriptRun*)ctx;

    for( int i = 0; i < run->count; i++ )
        if( run->bots[i].player == player && run->bots[i].core )
            ScriptrunCore_Control(run->bots[i].core, type, payload, len);
}

/* ------------------------------------------------------------ the run */

/* Copy the seat's fixture to the bot's save path. The path is taken as given,
 * else under the script root, else under its tests/raids/fixtures (a test
 * table's own `fixture` field is relative to that). */
static int
fixture_install(
    struct ScriptRun const* run,
    int seat,
    char const* bot_name,
    char const* script_root)
{
    char pattern[512];
    char path[1024];
    char const* dest = ToriRSServer_SavePath(bot_name);
    FILE* in = NULL;
    FILE* out;
    char* at;

    snprintf(pattern, sizeof(pattern), "%s", run->fixture);
    at = strstr(pattern, "{seat}");
    if( at )
    {
        char tail[512];
        snprintf(tail, sizeof(tail), "%s", at + 6);
        snprintf(at, sizeof(pattern) - (size_t)(at - pattern), "%d%s", seat, tail);
    }
    for( int i = 0; i < 3 && !in; i++ )
    {
        if( i == 0 )
            snprintf(path, sizeof(path), "%s", pattern);
        else if( i == 1 )
            snprintf(path, sizeof(path), "%s/%s", script_root, pattern);
        else
            snprintf(path, sizeof(path), "%s/tests/raids/fixtures/%s", script_root, pattern);
        in = fopen(path, "rb");
    }
    if( !in )
    {
        fprintf(stderr, "scriptrun: fixture %s not found (as given, under %s, or its tests/raids/fixtures)\n",
                pattern, script_root);
        return 0;
    }
    assert(dest);
    assert(*dest);
    out = fopen(dest, "wb");
    if( !out )
    {
        fclose(in);
        fprintf(stderr, "scriptrun: cannot write %s\n", dest);
        return 0;
    }
    /* tools/quest_gate/run.py write_session_fixture: the first `name = ...`
     * line becomes the seat's account, or every seat logs in under the
     * fixture's one name and no raider can find another by name. */
    {
        int renamed = 0;
        char line[1024];
        while( fgets(line, sizeof(line), in) )
        {
            if( !renamed && strncmp(line, "name", 4) == 0 )
            {
                char const* rest = line + 4;
                while( *rest == ' ' || *rest == '\t' )
                    rest++;
                if( *rest == '=' )
                {
                    fprintf(out, "name = %s\n", bot_name);
                    renamed = 1;
                    continue;
                }
            }
            fputs(line, out);
        }
        fclose(in);
        fclose(out);
        if( !renamed )
        {
            fprintf(stderr, "scriptrun: fixture %s has no `name = ...` line to rewrite\n", path);
            return 0;
        }
    }
    fprintf(stderr, "scriptrun: %s logs in on %s\n", bot_name, path);
    return 1;
}

int
ToriRSServer_ScriptRun(
    struct ToriRSServer* srv,
    const struct ToriRSServerBootConfig* config,
    int argc,
    char** argv)
{
    static struct ScriptRun run;
    char const* name = "srun";
    int bots = 1;
    int ticks_max = 6000;
    int tick_ms = 0;
    int control_port = 0;
    int control_fd = -1;
    char const* record_path = NULL;
    int64_t record_base_ms = 0;
    int64_t started;
    int ticks_run = 0;
    int status = 0;

    assert(srv);
    assert(config);
    memset(&run, 0, sizeof(run));
    run.srv = srv;
    run.script_root = "script";
    if( argc < 3 )
    {
        fprintf(stderr, "usage: torirsserver --scriptrun <test.lua> [--bots N] [--name NAME] "
                        "[--ticks N] [--script-root DIR] [--session DIR] [--quiet] "
                        "[--tick-ms N] [--control-port N] [--record PATH]\n");
        return 2;
    }
    run.test_path = argv[2];
    for( int i = 3; i < argc; i++ )
    {
        if( strcmp(argv[i], "--bots") == 0 && i + 1 < argc )
            bots = atoi(argv[++i]);
        else if( strcmp(argv[i], "--name") == 0 && i + 1 < argc )
            name = argv[++i];
        else if( strcmp(argv[i], "--ticks") == 0 && i + 1 < argc )
            ticks_max = atoi(argv[++i]);
        else if( strcmp(argv[i], "--script-root") == 0 && i + 1 < argc )
            run.script_root = argv[++i];
        else if( strcmp(argv[i], "--session") == 0 && i + 1 < argc )
            run.session_dir = argv[++i];
        else if( strcmp(argv[i], "--fixture") == 0 && i + 1 < argc )
            run.fixture = argv[++i];
        else if( strcmp(argv[i], "--quiet") == 0 )
            run.quiet = 1;
        else if( strcmp(argv[i], "--tick-ms") == 0 && i + 1 < argc )
            tick_ms = atoi(argv[++i]);
        else if( strcmp(argv[i], "--control-port") == 0 && i + 1 < argc )
            control_port = atoi(argv[++i]);
        else if( strcmp(argv[i], "--check-collision") == 0 )
            run.check_collision = 1;
        else if( strcmp(argv[i], "--record") == 0 && i + 1 < argc )
            record_path = argv[++i];
    }
    if( bots < 1 || bots > SCRIPTRUN_BOTS_MAX )
    {
        fprintf(stderr, "scriptrun: --bots must be 1..%d\n", SCRIPTRUN_BOTS_MAX);
        return 2;
    }
    run.test_source = read_file(run.test_path, NULL);
    if( !run.test_source )
    {
        fprintf(stderr, "scriptrun: cannot read %s\n", run.test_path);
        return 2;
    }
    /* The bots decode the selected revision -- the server's cache revision,
     * TORIRSSERVER_CACHE_REVISION -- with the client's own parser, so the world
     * writes that revision's bytes whatever the standalone server's default
     * wire is. TORIRS_SCRIPTRUN_REV=osrs242 (or any revision both ends have)
     * runs the same test on that pair: both ends are chosen by the one name. */
    {
        char const* rev_name = getenv("TORIRS_SCRIPTRUN_REV");
        char default_rev[16];

        if( !rev_name || !rev_name[0] )
        {
            snprintf(default_rev, sizeof(default_rev), "osrs%d", ToriRSServer_CacheRevision());
            rev_name = default_rev;
        }
        run.rev = GameProtoRev_ByName(rev_name);
        srv->wire = ToriRSServer_WireByName(rev_name);
        if( !run.rev || !srv->wire )
        {
            fprintf(stderr, "scriptrun: unknown TORIRS_SCRIPTRUN_REV '%s'\n", rev_name);
            return 2;
        }
    }

    /* The bots' client side reads the map files its scene is built from
     * through the server's own handle, opened once at boot with its map keys
     * (ToriRSServer_CacheOpen); a second handle on the same files is what
     * this used to open. */
    run.cache_disk = srv->cache;
    if( !run.cache_disk )
        fprintf(stderr, "scriptrun: no cache at %s: the bots have no collision\n",
                config->cache_dir);
    if( run.session_dir )
    {
        char ledger_path[1100];
        snprintf(ledger_path, sizeof(ledger_path), "%s/ledger.tsv", run.session_dir);
        run.ledger = fopen(ledger_path, "w");
    }

    /* The fixture: the real runner logs each seat in on the test's save
     * (tools/raid_gate/run.py). The saves live in the session, never in the
     * shared `saves`, so a run neither reads nor writes anyone's account. */
    if( run.fixture )
    {
        static char saves[1024];
        if( !run.session_dir )
        {
            fprintf(stderr, "scriptrun: --fixture needs --session (the saves live there)\n");
            status = 2;
            goto out;
        }
        snprintf(saves, sizeof(saves), "%s/saves", run.session_dir);
        scriptrun_mkdir(saves);
        setenv("TORIRSSERVER_SAVES", saves, 1);
    }

    /* The feed first: the login burst is the first thing a client decodes. */
    srv->packet_sink = scriptrun_sink;
    srv->control_sink = scriptrun_control_sink;
    srv->packet_sink_ctx = &run;

    /*
     * THE GATE'S WORLD, so the same --name is the same run on both lanes
     * (the owner, 2026-10-09: "Given the same seeds, you should expect the
     * scriptrun and the live client runner's ticklog to be identical"):
     *
     * - the bots are named as tools/quest_gate/run.py party_accounts names a
     *   party's accounts -- the run name's save-file stem, at most nine
     *   characters, then _p<seat> -- because a player's random stream is
     *   keyed by its name (ToriRSServer_WorldPlayerRandom);
     * - the npc run seed is the first account's name, as run.py exports it
     *   (TORIRSSERVER_RUN_NAME), read by ToriRSServer_WorldInit;
     * - the world is built as the embed builds it (torirs_server_embed.c):
     *   the global npc population included, so every npc slot the raid's
     *   spawns take is the slot the live world hands out.
     * Before this the scriptrun world was never WorldInit'd: no run seed
     * (the legacy tile-and-life streams), ten npcs where the live world had
     * a thousand, and bots named <name><seat>.
     */
    {
        static char stem[10];
        static char leader[32];
        int n = 0;
        for( char const* at = name; *at && n < 9; at++ )
        {
            unsigned char c = (unsigned char)*at;
            if( isalnum(c) )
                stem[n++] = (char)tolower(c);
            else if( c == '_' || c == '-' || c == ' ' )
                stem[n++] = '_';
        }
        stem[n] = '\0';
        snprintf(leader, sizeof(leader), "%s_p1", stem);
        setenv("TORIRSSERVER_RUN_NAME", leader, 1);
        ToriRSServer_WorldInit(srv, ToriRSServer_BootZone(config->home_x),
                               ToriRSServer_BootZone(config->home_z));
        for( int i = 0; i < bots; i++ )
            snprintf(run.bots[i].name, sizeof(run.bots[i].name), "%s_p%d", stem, i + 1);
    }

    for( int i = 0; i < bots; i++ )
    {
        struct ScriptBot* bot = &run.bots[i];
        struct ToriRSServerPlayer* player;

        bot->run = &run;
        bot->index = i;
        bot->tab = SCRIPTRUN_TAB_INVENTORY;
        disarm(bot);
        bot->core = ScriptrunCore_New(run.rev);
        bot->core->cache_disk = run.cache_disk;
        bot->core->skillmulti_script =
            ToriRSServer_ContentConstantInt("clientscript_skillmulti_init", -1);
        bot->core->menu_script =
            ToriRSServer_ContentConstantInt("clientscript_chatbox_multi_init", -1);
        bot->core->count_script = ToriRSServer_ContentConstantInt("clientscript_meslayer_mode7", -1);
        run.count = i + 1;
        player = ToriRSServer_WorldAddPlayer(srv, NULL);
        assert(player);
        bot->player = player;
        /* What the login response tells a client, before anything else: its
         * slot in the GPI namespace (torirs_server_wire.h). */
        ScriptrunCore_SetLocalIndex(bot->core, ToriRSServer_WirePlayerIndex(player->pid));
        ToriRSServer_WorldPlayerInit(player);
        ToriRSServer_WorldSetDisplayName(player, bot->name);
        if( run.fixture && !fixture_install(&run, i + 1, bot->name, run.script_root) )
        {
            status = 2;
            goto out;
        }
        srv->active_player = player;
        if( record_path && i == 0 )
        {
            /* The tick clock starts now: the header's timestamp is the run's
             * wall start, every delta after it 600 ms a tick. */
            record_base_ms = (int64_t)time(NULL) * 1000;
            ToriRSServer_RecordingClockSet(record_base_ms);
            if( !ToriRSServer_RecordingOpenPath(player, record_path) )
            {
                status = 2;
                goto out;
            }
        }
        ToriRSServer_WorldLogin(player);
        /* No MAP_BUILD_COMPLETE here: the bot has not been sent the login's
         * scene yet. It answers it from the loop, a boundary later (login_tick
         * below), as a client does. */
        bot->login_tick = (int)srv->tick;
        fprintf(stderr, "scriptrun: %s is pid %d at %d,%d\n", bot->name, player->pid, player->x,
                player->z);
    }
    for( int i = 0; i < run.count; i++ )
    {
        if( !bot_lua_init(&run.bots[i]) )
        {
            status = 2;
            goto out;
        }
    }

    if( control_port < 0 || control_port > 65535 )
    {
        fprintf(stderr, "scriptrun: --control-port must be 1..65535\n");
        status = 2;
        goto out;
    }
    if( control_port > 0 )
    {
        control_fd = ToriRSServer_ControlListenOpen(control_port);
        if( control_fd < 0 )
        {
            status = 2;
            goto out;
        }
    }
    started = now_ms();
    for( int t = 0; t < ticks_max; t++ )
    {
        int live = 0;
        int64_t tick_started = now_ms();

        /* SIGTERM / SIGINT (torirs_server_main.c): a launched lane is stopped
         * that way by the editor server's LIVE_DETACH. */
        if( ToriRSServer_HostShutdownRequested() )
        {
            fprintf(stderr, "scriptrun: stopped by a signal at tick %d\n", t);
            break;
        }

        for( int i = 0; i < run.count; i++ )
            relog_tick(&run, &run.bots[i]);
        for( int i = 0; i < run.count; i++ )
        {
            struct ScriptrunCore* c = run.bots[i].core;
            ScriptrunCore_BeginTick(c, (int)srv->tick);
            /* A scene's check waits a few ticks: its zone loc packets (runtime
             * spawns, doors) follow the rebuild. */
            if( run.check_collision && c->have_scene &&
                (c->rebuild_zone_x != run.checked_zone_x[i] ||
                 c->rebuild_zone_z != run.checked_zone_z[i]) )
            {
                run.checked_zone_x[i] = c->rebuild_zone_x;
                run.checked_zone_z[i] = c->rebuild_zone_z;
                run.check_due[i] = c->tick + 3;
            }
            if( run.check_due[i] && c->tick >= run.check_due[i] )
            {
                run.check_due[i] = 0;
                check_collision(&run, &run.bots[i]);
            }
        }
        for( int i = 0; i < run.count; i++ )
        {
            struct ScriptBot* bot = &run.bots[i];
            /* A client answers a scene it has RECEIVED: the login's arrives
             * with the output of the boundary that logged it in (on the live
             * party the login and that boundary's world tick are one pump,
             * torirs_server_embed.c), so the earliest MAP_BUILD_COMPLETE is
             * the NEXT boundary's input. Acking at the login itself started
             * the login burst -- and [login]'s new-player seed, and so
             * every later tick -- one tick ahead of the live client: every
             * absolute stamp in the two tick logs differed by one
             * (2026-10-12, relay f1/f2). A rebuild later on is acked from
             * here, the boundary after the tick that sent it, as before. */
            if( bot->player && (int)srv->tick > bot->login_tick )
                scene_ack(bot->player);
            if( !bot->finished )
                bot_step(bot);
            if( !bot->finished && bot->state != SCRIPTBOT_DONE )
                live++;
        }
        if( live == 0 )
            break;
        /* A party Play ends with its leader (the Scripts tab's Stop ends the
         * members' clients): a member parked on a barrier the leader will
         * never reach would otherwise run out its whole deadline. */
        if( run.count > 1 && (run.bots[0].finished || run.bots[0].state == SCRIPTBOT_DONE) )
        {
            fprintf(stderr, "scriptrun: the leader %s ended at tick %d; the party ends with it\n",
                    run.bots[0].name, run.bots[0].core->tick);
            break;
        }
        for( int i = 0; i < run.count; i++ )
            flush_inputs(&run.bots[i]);
        /* Before the tick: its first step (ToriRSServer_ControlTick) reads
         * what an adopted link sent. */
        if( control_fd >= 0 )
            ToriRSServer_ControlListenPump(control_fd);
        /* The tick's packets are stamped one tick on from the last. */
        if( record_base_ms )
            ToriRSServer_RecordingClockSet(record_base_ms + (int64_t)(ticks_run + 1) * 600);
        ToriRSServer_WorldTick(srv);
        ticks_run++;
        if( tick_ms > 0 )
        {
            int64_t left = tick_ms - (now_ms() - tick_started);
            /* The control link is answered between ticks, as the host
             * answers it (ToriRSServer_ControlBetweenTicks): sleep in slices
             * while one is open. */
            while( left > 0 )
            {
                struct timespec pause;
                int const slice = ToriRSServer_ControlWaitMs();
                int64_t const step = slice >= 0 && left > slice ? slice : left;
                pause.tv_sec = (time_t)(step / 1000);
                pause.tv_nsec = (long)((step % 1000) * 1000000);
                nanosleep(&pause, NULL);
                if( slice >= 0 )
                {
                    if( control_fd >= 0 )
                        ToriRSServer_ControlListenPump(control_fd);
                    ToriRSServer_ControlBetweenTicks(srv);
                }
                left = tick_ms - (now_ms() - tick_started);
            }
        }
    }
    if( getenv("TORIRS_SCRIPTRUN_DEBUG") )
    {
        for( int i = 0; i < run.count; i++ )
        {
            struct ScriptrunCore* c = run.bots[i].core;
            struct World_EntityPool* pp = &c->world->entities.player;
            struct World_EntityPool* np = &c->world->entities.npc;
            fprintf(stderr, "scriptrun: %s (server truth %d,%d) perceives: scene %d zone %d,%d base %d,%d local_pid %d "
                            "players %d npcs %d msgs %d invs:",
                    run.bots[i].name, run.bots[i].player ? run.bots[i].player->x : -1,
                    run.bots[i].player ? run.bots[i].player->z : -1,
                    c->have_scene, c->rebuild_zone_x, c->rebuild_zone_z,
                    c->world->_base_tile_x, c->world->_base_tile_z, c->esync->local_pid, pp->count,
                    np->count, c->model.chat.next_message_serial);
            for( int k = 0; k < c->model.invs.container_count; k++ )
                fprintf(stderr, " %d(size %d)", c->model.invs.containers[k].inv_id,
                        c->model.invs.containers[k].slot_count);
            fprintf(stderr, "\n");
            for( int k = World_EntityPoolHead(pp); k != WORLD_ENTITY_NIL; k = World_EntityPoolNext(pp, k) )
            {
                struct WorldEntity_Player* p = World_EntityPoolGet(pp, k);
                fprintf(stderr, "  player pid %d '%s' route %d,%d len %d grid %d,%d\n", p->server_pid,
                        World_PlayerName(c->world, p), p->pathing.route_x[0], p->pathing.route_z[0], p->pathing.route_length,
                        p->grid_position.x, p->grid_position.z);
            }
            for( int m = 0; m < c->model.chat.message_count && m < 6; m++ )
                fprintf(stderr, "  msg %s\n", c->model.chat.messages[m].text);
        }
    }
    {
        int64_t ms = now_ms() - started;
        int failed = 0;
        for( int i = 0; i < run.count; i++ )
        {
            struct ScriptBot* bot = &run.bots[i];
            if( !bot->finished )
                fprintf(stdout, "[%s] UNFINISHED (await '%s' at tick %d)\n", bot->name,
                        bot->await_note, bot->core->tick);
            fprintf(stdout, "[%s] rows %d pass %d fail %d exit %d packets %d\n", bot->name,
                    bot->rows, bot->pass, bot->fail, bot->exit_code, bot->core->packets);
            if( !bot->finished || bot->fail > 0 || bot->exit_code != 0 )
                failed = 1;
        }
        fprintf(stdout, "SCRIPTRUN %s: %d ticks in %lld ms (%.0f ticks/s, %.1fx real time)\n",
                failed ? "FAIL" : "PASS", ticks_run, (long long)ms,
                ms > 0 ? ticks_run * 1000.0 / (double)ms : 0.0,
                ms > 0 ? ticks_run * 600.0 / (double)ms : 0.0);
        status = failed ? 1 : 0;
    }
out:
    if( record_base_ms )
    {
        /* What the last tick gathered is written at its end; the file is
         * closed with the bot's slot. */
        if( run.count > 0 && run.bots[0].player )
            ToriRSServer_RecordingPark(run.bots[0].player);
        ToriRSServer_RecordingClockSet(0);
    }
    if( control_fd >= 0 )
    {
        ToriRSServer_ControlListenClose(control_fd);
        ToriRSServer_ControlCloseAll();
    }
    srv->packet_sink = NULL;
    srv->control_sink = NULL;
    srv->packet_sink_ctx = NULL;
    for( int i = 0; i < run.count; i++ )
    {
        if( run.bots[i].L )
            lua_close(run.bots[i].L);
        ScriptrunCore_Free(run.bots[i].core);
    }
    ScriptrunCore_FreeLocConfigs();
    if_cache_free();
    /* The bots' planner tables (d_aplan, d_yellow_chains), made on first use. */
    action_plan_free();
    for( int i = 0; i < run.barrier_count; i++ )
        ToriMem_Free(ToriMem_ServerPlayers(), run.barriers[i]);
    ToriMem_Free(ToriMem_ServerPlayers(), run.barriers);
    ToriMem_Free(ToriMem_ServerPlayers(), run.barrier_ticks);
    ToriMem_Free(ToriMem_ServerPlayers(), run.test_source);
    if( run.ledger )
        fclose(run.ledger);
    return status;
}
