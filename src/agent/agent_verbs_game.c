/*
 * The agent server's game verbs (docs/AGENT_API.md): what a player would read
 * off the screen of a client that is in the game -- whether it is logged in,
 * where the local player stands (and whether that is a map instance), the
 * right-click menu, the last chat lines, the dialogue's options and the page
 * of dialogue showing -- the npcs, and `chat`, which says a line.
 *
 * The tree has a driver that reads exactly these for quest tests
 * (src/plugin/torirs_plugin_drive*.c, docs/archive/2026-09/QUEST_DRIVER_DESIGN.md), but every
 * one of its units compiles to nothing without the embedded server
 * (TORIRS_EMBED_SERVER, off in an ordinary client build), so its readers
 * cannot be called from here. What they read is not the server's, though: it
 * is the App's own state. So this reads the same fields the same way, each
 * named beside its read:
 *
 *   the player's tile   App_LocalPlayerTiles (app.h, built everywhere)
 *   chat                app->chat.messages, as DriveState_Messages does
 *   dialogue options    the dialog_options_* roles, as DriveChat_Options does
 *   the dialogue page   the dialog_npc_*, dialog_player_*, dialog_mesbox_* and
 *                       dialog_objbox_* roles (revconfig's roles file, which
 *                       every client loads): a page's text, its speaker and
 *                       its continue line, while its nodes are on screen
 *   the npcs            app->world->entities.npc, as drive.npc_pose walks it,
 *                       each placed by App_NpcElementScreenPosition (app.h)
 *
 * What the driver gets FROM the embedded server -- server varps, the content
 * pack's symbols for a widget that has no role -- has no source here, and the
 * verbs leave it out rather than guess.
 */

#include "agent/agent_verbs.h"

#if !defined(__EMSCRIPTEN__)

#include "app.h"
#include "engine/cache_provider.h"
#include "game/rs_chat.h"
#include "input/torirs_input.h"
#include "net/net.h"
#include "perf/client_monitor.h"
#include "telemetry/telemetry.h"
#include "plugin/porcelain/torirs_porcelain.h"
#include "plugin/torirs_plugin_host.h"
#include "ui/uitree.h"
#include "ui/uitree_role.h"
#include "world/world.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Rows a chat menu can hold (the driver's DRIVE_CHAT_OPTIONS_ROW_MAX). */
#define AGENT_DIALOG_ROWS 5
/** The first tile x of the server's map instance pool: map square 100
 *  (torirsserver's MAPINSTANCE_SCAN_X0, the content's
 *  ^map_instance_pool_min_x). */
#define AGENT_INSTANCE_POOL_TILE_X (100 * 64)

/** The text of the node a revconfig role names, when the role is live and is
 *  a text node; else NULL. */
static const char*
agent_role_text(
    struct App* app,
    const char* role)
{
    int node;
    int32_t index;

    if( !app->tree )
        return NULL;
    index = UITree_RoleNodeByName(app->tree, &app->ui_roles, role);
    if( index < 0 )
        return NULL;
    node = index;
    if( UITree_CompType(app->tree, node) != UIELEM_RS_TEXT )
        return NULL;
    return UITree_CompRsText(app->tree, node)->text ? UITree_CompRsText(app->tree, node)->text : "";
}

/** The same, only while the node is on screen: neither it nor anything above
 *  it hidden or reclaimed (a closed page's nodes can outlive it). */
static const char*
agent_role_text_showing(
    struct App* app,
    const char* role)
{
    int32_t index;

    if( !app->tree )
        return NULL;
    index = UITree_RoleNodeByName(app->tree, &app->ui_roles, role);
    if( index < 0 || UITree_ComponentHiddenOrOrphaned(app->tree, index) )
        return NULL;
    return agent_role_text(app, role);
}

/**
 * A component's text as a person reads it: `<br>` is a space, every other
 * `<...>` tag (a colour, an image) is dropped. The page an npc speaks is
 * stored "Hello there.<br>Can I help you?".
 */
static void
agent_plain_text(
    const char* text,
    char* out,
    size_t out_size)
{
    size_t used = 0;

    assert(out_size > 0);
    for( const char* c = text; *c && used + 1 < out_size; c++ )
    {
        if( *c == '<' )
        {
            const char* close = strchr(c, '>');
            if( close )
            {
                if( strncmp(c, "<br>", 4) == 0 && used > 0 && out[used - 1] != ' ' )
                    out[used++] = ' ';
                c = close;
                continue;
            }
        }
        out[used++] = *c;
    }
    out[used] = '\0';
}

/** A page of dialogue the chat box can show, by the roles of its parts
 *  (revconfig's dialog_* roles: chat_left, chat_right, messagebox,
 *  messagebox_titled, objectbox). NULL: the page has no such part. */
struct AgentPage
{
    const char* kind;
    const char* text;
    const char* speaker;
    const char* proceed;
};

static const struct AgentPage k_agent_pages[] = {
    { "npc", "dialog_npc_text", "dialog_npc_name", "dialog_npc_continue" },
    { "player", "dialog_player_text", "dialog_player_name", "dialog_player_continue" },
    { "mesbox", "dialog_mesbox_text", NULL, "dialog_mesbox_continue" },
    { "mesbox", "dialog_mesbox_titled_text", "dialog_mesbox_titled_title", "dialog_mesbox_titled_continue" },
    { "objbox", "dialog_objbox_text", NULL, NULL },
    { "objbox", "dialog_objbox_double_text", NULL, "dialog_objbox_double_continue" },
};

/**
 * "page": the page of dialogue showing in the chat box, when one is: its
 * kind, who speaks, what it says, and its continue line. A dozen role
 * lookups (remembered by the role table until the tree changes) and one
 * ancestor walk each: nothing here scans the tree.
 */
static void
agent_write_page(
    struct App* app,
    struct AgentJsonWriter* out)
{
    for( size_t i = 0; i < sizeof(k_agent_pages) / sizeof(k_agent_pages[0]); i++ )
    {
        const struct AgentPage* page = &k_agent_pages[i];
        const char* text = agent_role_text_showing(app, page->text);
        const char* part;
        char plain[1024];

        if( !text )
            continue;
        AgentJsonW_Key(out, "page");
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "kind", page->kind);
        part = page->speaker ? agent_role_text_showing(app, page->speaker) : NULL;
        if( part && part[0] )
        {
            agent_plain_text(part, plain, sizeof(plain));
            AgentJsonW_KStr(out, "speaker", plain);
        }
        agent_plain_text(text, plain, sizeof(plain));
        AgentJsonW_KStr(out, "text", plain);
        part = page->proceed ? agent_role_text_showing(app, page->proceed) : NULL;
        if( part && part[0] )
        {
            agent_plain_text(part, plain, sizeof(plain));
            AgentJsonW_KStr(out, "continue", plain);
        }
        AgentJsonW_ObjEnd(out);
        return;
    }
}

static const char*
agent_screen_name(int screen)
{
    if( screen == APP_SCREEN_GAME )
        return "game";
    if( screen == APP_SCREEN_CONNECTING )
        return "connecting";
    if( screen == APP_SCREEN_TITLE )
        return "title";
    return "boot";
}

static enum AgentVerbResult
verb_game(struct AgentCtx* ctx)
{
    struct App* app = ctx->app;
    struct AgentJsonWriter* out;
    int chat_lines = 10;
    int true_x = 0;
    int true_z = 0;
    int level = 0;
    int dest_x = 0;
    int dest_z = 0;
    int flag_x = 0;
    int flag_z = 0;
    int draw_x = 0;
    int draw_z = 0;
    bool idle = false;

    if( Agent_ArgInt(ctx, "chat_lines", &chat_lines) < 0 )
        return AGENT_VERB_DONE;
    if( chat_lines < 0 || chat_lines > RS_CHAT_MESSAGE_MAX )
    {
        Agent_ReplyError(ctx, "\"chat_lines\" is 0..%d, not %d", RS_CHAT_MESSAGE_MAX, chat_lines);
        return AGENT_VERB_DONE;
    }

    out = Agent_ReplyBegin(ctx);
    /* In the game: a session is up and the gameframe is rooted. An offline
     * boot (no connection) never is. */
    AgentJsonW_KBool(out, "logged_in",
        app->net && app->net->state == TORIRS_NET_GAME && RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_GAME);
    AgentJsonW_KStr(out, "screen", agent_screen_name(RS_ClientPhase_Screen(&app->phase)));
    AgentJsonW_KBool(out, "connected", app->net != NULL && app->net->state != TORIRS_NET_DISCONNECTED);

    /* Absent until the local player has spawned. */
    if( App_LocalPlayerTiles(app, &true_x, &true_z, &level, &dest_x, &dest_z, &flag_x, &flag_z, &draw_x, &draw_z) )
    {
        AgentJsonW_Key(out, "player");
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "name", app->chat.username);
        /* The server's whole tile, not where the walking figure is drawn. */
        AgentJsonW_KInt(out, "x", true_x);
        AgentJsonW_KInt(out, "z", true_z);
        AgentJsonW_KInt(out, "level", level);
        /* Standing in a runtime map instance: the server stamps every one in
         * its pool band, map squares x >= 100 (the content's
         * ^map_instance_pool_min_x), where no static square is. */
        AgentJsonW_KBool(out, "instance", true_x >= AGENT_INSTANCE_POOL_TILE_X);
        if( App_LocalPlayerIdle(app, &idle) )
            AgentJsonW_KBool(out, "idle", idle);
        /* Where the walk in progress ends, when it is not here. */
        if( dest_x != true_x || dest_z != true_z )
        {
            int const dest[2] = { dest_x, dest_z };
            AgentJsonW_KInts(out, "walking_to", dest, 2);
        }
        AgentJsonW_ObjEnd(out);
    }

    AgentJsonW_Key(out, "minimenu");
    Agent_WriteMinimenu(ctx, out);

    /* Oldest first, the newest last, as the chat box reads. */
    AgentJsonW_Key(out, "chat");
    AgentJsonW_ArrBegin(out);
    {
        int const count = app->chat.message_count < chat_lines ? app->chat.message_count : chat_lines;
        for( int i = count - 1; i >= 0; i-- )
        {
            const struct RS_ChatMessage* message = &app->chat.messages[i];
            AgentJsonW_ObjBegin(out);
            AgentJsonW_KInt(out, "type", message->type);
            if( message->sender[0] )
                AgentJsonW_KStr(out, "sender", message->sender);
            AgentJsonW_KStr(out, "text", message->text);
            AgentJsonW_ObjEnd(out);
        }
    }
    AgentJsonW_ArrEnd(out);
    /* The cursor `log` (source chat) continues from. */
    AgentJsonW_KInt(out, "chat_cursor", app->chat.message_count > 0 ? app->chat.messages[0].serial : 0);

    /* A dialogue's menu: its title and its rows, when the first two rows are
     * both live (one alone can answer mid-rebuild; the driver's readiness
     * floor). Absent when no menu is up. */
    if( agent_role_text(app, "dialog_options_row_1") && agent_role_text(app, "dialog_options_row_2") )
    {
        const char* title = agent_role_text(app, "dialog_options_title");

        AgentJsonW_Key(out, "dialog");
        AgentJsonW_ObjBegin(out);
        if( title )
            AgentJsonW_KStr(out, "title", title);
        AgentJsonW_Key(out, "options");
        AgentJsonW_ArrBegin(out);
        for( int row = 1; row <= AGENT_DIALOG_ROWS; row++ )
        {
            char role[40];
            const char* text;

            snprintf(role, sizeof(role), "dialog_options_row_%d", row);
            text = agent_role_text(app, role);
            if( !text )
                break;
            AgentJsonW_Str(out, text);
        }
        AgentJsonW_ArrEnd(out);
        AgentJsonW_ObjEnd(out);
    }
    agent_write_page(app, out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- chat ------------------------------------------------------------------------
 *
 * A line of chat, or a "::cheat", said without typing it. The chat box's own
 * Enter ends in one of two CS2 commands -- docheat(<the line after "::">) or
 * chat_sendpublic(<the line>) -- and each queues one RS_CS2SocialSend on the
 * host for the App to turn into a packet this frame (rs_cs2_host.c,
 * app_cs2_flush.c). This queues the same entry.
 *
 * Why not `type`: the chat box takes typed characters only while the game
 * has the keyboard, which a dialogue's "Enter amount", an open interface's
 * search box, or the editor's own chrome all take away. A verb that says the
 * line either says it or refuses with the reason.
 *
 * What it cannot do is make a server take a cheat: one from a login that is
 * not staff is dropped without an answer (torirsserver's handle_cheat). That
 * is what "::tele ... did nothing" was on 2026-11-11, typed or sent: the
 * session's play account was not staff. A game server the editor starts now
 * gives its players staff (torirs_maped_live.c, TORIRSSERVER_STAFF_LEVEL), and the
 * reply carries a note when this login is not.
 */
static enum AgentVerbResult
verb_chat(struct AgentCtx* ctx)
{
    struct App* app = ctx->app;
    struct RS_CS2Host* host = &app->host;
    struct RS_CS2SocialSend send;
    struct AgentJsonWriter* out;
    const char* text = NULL;
    int cheat;

    if( !Agent_NeedString(ctx, "text", &text) )
        return AGENT_VERB_DONE;
    cheat = text[0] == ':' && text[1] == ':';
    if( cheat )
        text += 2;
    if( !text[0] )
    {
        Agent_ReplyError(ctx, "\"text\" is empty: give the line to say, or \"::\" and a cheat (\"::tele 0_50_50_22_18\")");
        return AGENT_VERB_DONE;
    }
    if( strlen(text) >= sizeof(send.text) )
    {
        Agent_ReplyError(ctx, "\"text\" is %u bytes; a chat line holds %u", (unsigned)strlen(text),
            (unsigned)sizeof(send.text) - 1);
        return AGENT_VERB_DONE;
    }
    if( !app->net || app->net->state != TORIRS_NET_GAME || RS_ClientPhase_Screen(&app->phase) != APP_SCREEN_GAME )
    {
        Agent_ReplyError(ctx, "this client is not in the game (its screen is \"%s\"): nothing would hear the line",
            agent_screen_name(RS_ClientPhase_Screen(&app->phase)));
        return AGENT_VERB_DONE;
    }
    if( host->social_send_count >= RS_CS2_HOST_SOCIAL_SEND_MAX )
    {
        Agent_ReplyError(ctx, "the client already has %d requests queued for the server this frame: wait a frame and "
                              "say it again",
            host->social_send_count);
        return AGENT_VERB_DONE;
    }
    /* Through the host's own push: the queue is a ring (social_send_head),
     * and an entry written at [count] went to a slot the drain does not read
     * next -- the first line was said, every later one was lost. */
    memset(&send, 0, sizeof(send));
    send.kind = cheat ? RS_CS2_SOCIAL_SEND_CHEAT : RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC;
    snprintf(send.text, sizeof(send.text), "%s", text);
    RS_CS2Host_SendPush(host, &send);

    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "sent", cheat ? "cheat" : "public");
    AgentJsonW_KStr(out, "text", text);
    /* A server takes a cheat from staff (or from anyone, in its dev mode)
     * and answers a player's with nothing at all: say when this login is
     * not staff, so silence afterwards has a reason. */
    if( cheat && app->net->staff_mod_level < 2 )
        AgentJsonW_KStr(out, "note",
            "this login is not staff, so its server may ignore the cheat without a word; a game server the "
            "editor started takes its players' cheats (restart it if an older editor started it)");
    /* What the server says back lands in the chat box: `log source=chat
     * since=<this>` reads it. */
    AgentJsonW_KInt(out, "chat_cursor", app->chat.message_count > 0 ? app->chat.messages[0].serial : 0);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- npcs ----------------------------------------------------------------------
 *
 * An npc wanders, so a point read off a screenshot is stale by the time it is
 * clicked: on 2026-11-09 a quest could only be played from outside by sweeping
 * the pointer over the scene and reading the hover text until it named the
 * npc. `npcs` lists the npcs the client has, each with its tile and where its
 * body is drawn now; `npc_click` finds one by name and presses on it in the
 * same breath, and refuses instead of pressing the ground when it walked off.
 */

/** Rows `npcs` gives unless asked for more, and the most it will. */
#define AGENT_NPCS_DEFAULT 64
#define AGENT_NPCS_MAX 512
/** Frames the pointer rests on an npc before the press (the game picks what
 *  is under the pointer on a frame of its own). */
#define AGENT_NPC_HOVER_FRAMES 3
/** How far an npc's body may move under the resting pointer and still be
 *  what the press lands on. */
#define AGENT_NPC_MOVED_PX 14

enum
{
    NC_ELEMENT,
    NC_SLOT,
    NC_ID,
    NC_PX,
    NC_PY,
    NC_TILE_X,
    NC_TILE_Z,
    NC_LEVEL,
};

/** An npc's name as its menu rows read: the entity's own, else its type's,
 *  with the <col=...> tags taken out. */
static void
agent_npc_name(
    struct App* app,
    const struct WorldEntity_NPC* npc,
    char* out,
    size_t out_size)
{
    const char* name = npc->labels->name;
    size_t used = 0;
    int in_tag = 0;

    assert(out_size > 0);
    if( !name[0] && app->provider )
    {
        struct ToriRS_Npctype const* type = CacheProvider_NpctypeGet(app->provider, npc->npc_id);
        if( type )
            name = type->name;
    }
    for( const char* c = name; *c && used + 1 < out_size; c++ )
    {
        if( *c == '<' )
            in_tag = 1;
        else if( *c == '>' && in_tag )
            in_tag = 0;
        else if( !in_tag )
            out[used++] = *c;
    }
    out[used] = '\0';
}

/** 1 when `text` holds `part`, letter case aside. An empty `part` is in
 *  everything. */
static int
agent_text_holds(
    const char* text,
    const char* part)
{
    size_t n;

    assert(text);
    assert(part);
    n = strlen(part);
    if( n == 0 )
        return 1;
    for( ; *text; text++ )
    {
        size_t i = 0;
        while( i < n && text[i] && tolower((unsigned char)text[i]) == tolower((unsigned char)part[i]) )
            i++;
        if( i == n )
            return 1;
    }
    return 0;
}

/** 1 when `npc` is one the request names: by `id` when one was given (>= 0),
 *  by `name` when one was (non-NULL), every synced npc with neither. */
static int
agent_npc_wanted(
    struct App* app,
    const struct WorldEntity_NPC* npc,
    const char* name,
    int id)
{
    char plain[64];

    if( npc->server_slot < 0 )
        return 0;
    if( id >= 0 && npc->npc_id != id && npc->base_npc_id != id )
        return 0;
    /* No `name` in the request is the request's own case (every npc the id
     * test let through), answered here rather than handed to the matcher. */
    if( !name )
        return 1;
    agent_npc_name(app, npc, plain, sizeof(plain));
    return agent_text_holds(plain, name);
}

static enum AgentVerbResult
verb_npcs(struct AgentCtx* ctx)
{
    struct App* app = ctx->app;
    struct AgentJsonWriter* out;
    struct World_EntityPool* pool;
    const char* name = NULL;
    int id = -1;
    int limit = AGENT_NPCS_DEFAULT;
    int matched = 0;
    int written = 0;

    /* "npc_id", not "id": that member is the request's own number. */
    if( Agent_ArgString(ctx, "name", &name) < 0 || Agent_ArgInt(ctx, "npc_id", &id) < 0
        || Agent_ArgInt(ctx, "limit", &limit) < 0 )
        return AGENT_VERB_DONE;
    if( limit < 1 || limit > AGENT_NPCS_MAX )
    {
        Agent_ReplyError(ctx, "\"limit\" is 1..%d, not %d", AGENT_NPCS_MAX, limit);
        return AGENT_VERB_DONE;
    }
    if( !app->world )
    {
        Agent_ReplyError(ctx, "no world is loaded yet: wait until \"ready\" and ask again");
        return AGENT_VERB_DONE;
    }

    out = Agent_ReplyBegin(ctx);
    AgentJsonW_Key(out, "npcs");
    AgentJsonW_ArrBegin(out);
    pool = &app->world->entities.npc;
    /* The npc entity pool (a few hundred), walked once per request. */
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolGet(pool, i);
        char plain[64];
        int px = 0;
        int py = 0;
        int on_screen;

        if( !npc || !agent_npc_wanted(app, npc, name, id) )
            continue;
        matched++;
        if( written >= limit )
            continue;
        written++;
        agent_npc_name(app, npc, plain, sizeof(plain));
        on_screen = App_NpcElementScreenPosition(app, npc->element_id, &px, &py) >= 0;
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "slot", npc->server_slot);
        AgentJsonW_KInt(out, "id", npc->npc_id);
        AgentJsonW_KStr(out, "name", plain);
        AgentJsonW_KInt(out, "x", app->world->_base_tile_x + npc->grid_position.x);
        AgentJsonW_KInt(out, "z", app->world->_base_tile_z + npc->grid_position.z);
        AgentJsonW_KInt(out, "level", npc->grid_position.level);
        /* Where its body is drawn now, when that is in the World view and
         * nothing of the client's is drawn over it. */
        if( on_screen )
        {
            int const point[2] = { px, py };
            AgentJsonW_KInts(out, "screen", point, 2);
        }
        /* The game's own interfaces count: in a stretched gameframe the 3D view
         * runs under the chat box and the side panel, and a body drawn there
         * was "visible" while a click on it landed on the panel (2026-11-11). */
        AgentJsonW_KBool(out, "visible", on_screen && !App_PointerOwnedByUi(app, px, py));
        AgentJsonW_Key(out, "ops");
        AgentJsonW_ArrBegin(out);
        for( int op = 0; op < 5; op++ )
            if( npc->labels->actions[op].name[0] && (npc->visible_ops & (1u << op)) )
                AgentJsonW_Str(out, npc->labels->actions[op].name);
        AgentJsonW_ArrEnd(out);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_KInt(out, "count", matched);
    if( matched > written )
        AgentJsonW_KBool(out, "truncated", 1);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/** The script's CALL before the press: the npc must still be under the
 *  resting pointer. */
static int
npc_click_check(
    struct AgentCtx* ctx,
    struct AgentOp* op,
    int value)
{
    int x = 0;
    int y = 0;

    (void)value;
    if( App_NpcElementScreenPosition(ctx->app, op->ints[NC_ELEMENT], &x, &y) < 0 )
    {
        Agent_ReplyError(ctx, "the npc left the view before the press (nothing was clicked): ask again");
        return 0;
    }
    if( abs(x - op->ints[NC_PX]) > AGENT_NPC_MOVED_PX || abs(y - op->ints[NC_PY]) > AGENT_NPC_MOVED_PX )
    {
        Agent_ReplyError(ctx, "the npc walked from (%d, %d) to (%d, %d) before the press (nothing was clicked): ask "
                              "again",
            op->ints[NC_PX], op->ints[NC_PY], x, y);
        return 0;
    }
    return 1;
}

static void
npc_click_finish(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct AgentJsonWriter* out = Agent_ReplyBegin(ctx);

    AgentJsonW_Key(out, "npc");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KInt(out, "slot", op->ints[NC_SLOT]);
    AgentJsonW_KInt(out, "id", op->ints[NC_ID]);
    AgentJsonW_KStr(out, "name", op->text);
    AgentJsonW_KInt(out, "x", op->ints[NC_TILE_X]);
    AgentJsonW_KInt(out, "z", op->ints[NC_TILE_Z]);
    AgentJsonW_KInt(out, "level", op->ints[NC_LEVEL]);
    AgentJsonW_ObjEnd(out);
    AgentJsonW_KInt(out, "x", op->ints[NC_PX]);
    AgentJsonW_KInt(out, "y", op->ints[NC_PY]);
    /* A right click opens the menu: its rows, for ui_click to press one. */
    AgentJsonW_Key(out, "minimenu");
    Agent_WriteMinimenu(ctx, out);
    Agent_ReplyEnd(ctx);
}

static enum AgentVerbResult
verb_npc_click(struct AgentCtx* ctx)
{
    struct App* app = ctx->app;
    struct World_EntityPool* pool;
    struct WorldEntity_NPC const* best = NULL;
    struct WorldEntity_NPC const* off_screen = NULL;
    struct AgentOp* op;
    const char* name = NULL;
    unsigned mods = 0;
    int button = TORIRSM_LEFT;
    int id = -1;
    int slot = -1;
    int best_x = 0;
    int best_y = 0;
    long best_distance = 0;
    int centre_x;
    int centre_y;

    if( Agent_ArgString(ctx, "name", &name) < 0 || Agent_ArgInt(ctx, "npc_id", &id) < 0
        || Agent_ArgInt(ctx, "slot", &slot) < 0 || Agent_ArgButton(ctx, &button) < 0
        || Agent_ArgMods(ctx, &mods) < 0 )
        return AGENT_VERB_DONE;
    if( !name && id < 0 && slot < 0 )
    {
        Agent_ReplyError(ctx, "say which npc: \"name\" (part of it will do), \"npc_id\" (its type) or \"slot\" "
                              "(one copy, from npcs)");
        return AGENT_VERB_DONE;
    }
    if( !app->world )
    {
        Agent_ReplyError(ctx, "no world is loaded yet: wait until \"ready\" and ask again");
        return AGENT_VERB_DONE;
    }

    /* Of the copies on screen, the one nearest the middle of the view: a body
     * at the edge is mostly clipped (App_NpcScreenPosition's rule). */
    centre_x = app->world_views.emit_desc.x + app->world_views.emit_desc.w / 2;
    centre_y = app->world_views.emit_desc.y + app->world_views.emit_desc.h / 2;
    pool = &app->world->entities.npc;
    /* The npc entity pool (a few hundred), walked once per request. */
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolGet(pool, i);
        long distance;
        int x = 0;
        int y = 0;

        if( !npc || !agent_npc_wanted(app, npc, name, id) || (slot >= 0 && npc->server_slot != slot) )
            continue;
        if( App_NpcElementScreenPosition(app, npc->element_id, &x, &y) < 0 || App_PointerOwnedByUi(app, x, y) )
        {
            off_screen = npc;
            continue;
        }
        distance = (long)(x - centre_x) * (x - centre_x) + (long)(y - centre_y) * (y - centre_y);
        if( best && distance >= best_distance )
            continue;
        best = npc;
        best_distance = distance;
        best_x = x;
        best_y = y;
    }
    if( !best )
    {
        if( off_screen )
            Agent_ReplyError(ctx, "that npc is at tile %d,%d level %d but not in view (or a window covers it): walk "
                                  "or turn the camera to it, then ask again",
                app->world->_base_tile_x + off_screen->grid_position.x,
                app->world->_base_tile_z + off_screen->grid_position.z, off_screen->grid_position.level);
        else
            Agent_ReplyError(ctx, "no such npc is in the scene: npcs lists the ones that are");
        return AGENT_VERB_DONE;
    }

    op = Agent_ScriptArm(ctx, npc_click_check, npc_click_finish);
    op->ints[NC_ELEMENT] = best->element_id;
    op->ints[NC_SLOT] = best->server_slot;
    op->ints[NC_ID] = best->npc_id;
    op->ints[NC_PX] = best_x;
    op->ints[NC_PY] = best_y;
    op->ints[NC_TILE_X] = app->world->_base_tile_x + best->grid_position.x;
    op->ints[NC_TILE_Z] = app->world->_base_tile_z + best->grid_position.z;
    op->ints[NC_LEVEL] = best->grid_position.level;
    agent_npc_name(app, best, op->text, sizeof(op->text));
    Agent_ScriptModsDown(ctx, op, mods);
    Agent_ScriptMove(op, best_x, best_y);
    Agent_ScriptFrames(op, AGENT_NPC_HOVER_FRAMES);
    /* The press goes down only while the npc is still under the pointer. */
    Agent_ScriptCall(op, 0);
    Agent_ScriptDown(op, button, best_x, best_y);
    Agent_ScriptFrames(op, 1);
    Agent_ScriptUp(op, button, best_x, best_y);
    Agent_ScriptModsUp(ctx, op, mods);
    return AGENT_VERB_PENDING;
}

/*
 * A plugin's page: open it as its rail stone does, close the plugin window as
 * its close does, and read the page's rows as the plugin host holds them --
 * the model every presenter (the in-canvas page, the macOS rail, the
 * browser's DOM) draws from. A hidden window has no rail to click, and the
 * `ui` verb reads the developer chrome, not this.
 */
static enum AgentVerbResult
verb_plugin_page(struct AgentCtx* ctx)
{
    struct App* app = ctx->app;
    struct AgentJsonWriter* out;
    char const* name = NULL;
    int open = -1;
    int active;
    int shown;
    uint32_t generation;

    if( Agent_ArgString(ctx, "name", &name) < 0 || Agent_ArgBool(ctx, "open", &open) < 0 )
        return AGENT_VERB_DONE;
    if( !app->plugins )
    {
        Agent_ReplyError(ctx, "this client runs no plugins");
        return AGENT_VERB_DONE;
    }
    if( open >= 0 )
    {
        if( !name )
        {
            Agent_ReplyError(ctx, "\"open\" needs \"name\": the plugin id whose page to open (\"client-settings\")");
            return AGENT_VERB_DONE;
        }
        if( !App_PluginPageOpen(app, name, open) )
        {
            char pages[256];
            size_t used = 0;
            pages[0] = '\0';
            for( int i = 0; i < PluginHost_Count(app->plugins) && used < sizeof(pages); i++ )
                if( PluginHost_PanelHasPage(app->plugins, i) )
                {
                    int const wrote = snprintf(pages + used, sizeof(pages) - used, "%s%s", used ? ", " : "",
                        PluginHost_Name(app->plugins, i));
                    if( wrote < 0 )
                        break;
                    used += (size_t)wrote;
                }
            Agent_ReplyError(ctx, "no running plugin \"%s\" has a page; these do: %s", name,
                used ? pages : "none");
            return AGENT_VERB_DONE;
        }
    }

    active = PluginHost_PanelActive(app->plugins);
    shown = PluginHost_PanelShownPlugin(app->plugins);
    generation = PluginHost_PanelSelectionGeneration(app->plugins);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KInt(out, "frame", ctx->frame);
    AgentJsonW_KStr(out, "active", active >= 0 ? PluginHost_Name(app->plugins, active) : "");
    /* What on_panel_shown last said: the page a plugin was told is up. */
    AgentJsonW_KStr(out, "shown", shown >= 0 ? PluginHost_Name(app->plugins, shown) : "");
    AgentJsonW_KInt(out, "monitor_armed", ClientMonitor_Armed());
#if TORIRS_CLIENT_MONITOR
    /* The transport's ops: "plain" is its own kind's table, "twin" the
     * monitor's counting one. */
    {
        int const transport = ClientMonitor_TransportState();
        AgentJsonW_KStr(out, "transport_ops", transport < 0 ? "none" : transport ? "twin" : "plain");
    }
#endif
    if( name )
    {
        struct Porcelain* const handle = Porcelain_HandleForTesting(name);
        if( handle )
            AgentJsonW_KInt(out, "timers", Porcelain_TimerCount(handle));
    }
    AgentJsonW_Key(out, "rows");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; active >= 0 && i < PluginHost_PanelWidgetCount(app->plugins, generation); i++ )
    {
        struct ToriRS_PanelWidget const* w = PluginHost_PanelWidgetAt(app->plugins, generation, i);
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "id", w->id);
        AgentJsonW_KInt(out, "kind", w->kind);
        if( w->label[0] )
            AgentJsonW_KStr(out, "label", w->label);
        if( w->text[0] )
            AgentJsonW_KStr(out, "text", w->text);
        if( w->value )
            AgentJsonW_KInt(out, "value", w->value);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/*
 * The client's telemetry (src/telemetry/telemetry.h, docs/TELEMETRY.md): the
 * master and every source's bit, set (on=, source= with source_on=) and read,
 * the self-meter's counts since boot and its rates since this verb's previous
 * call, and the ring sink's newest lines.
 */
static enum AgentVerbResult
verb_telemetry(struct AgentCtx* ctx)
{
    static struct ToriTelemetrySnapshot before;
    static int have_before;
    struct ToriTelemetrySnapshot now;
    struct ToriTelemetryRates rates;
    struct ToriTelemetryCosts costs;
    struct AgentJsonWriter* out;
    char const* source = NULL;
    int on = -1;
    int source_on = -1;
    char mask[24];

    if( Agent_ArgBool(ctx, "on", &on) < 0 || Agent_ArgString(ctx, "source", &source) < 0 ||
        Agent_ArgBool(ctx, "source_on", &source_on) < 0 )
        return AGENT_VERB_DONE;
    if( (on >= 0 || source) && !ToriTelemetry_Compiled() )
    {
        Agent_ReplyError(ctx, "this client was built without telemetry (make TELEMETRY=0)");
        return AGENT_VERB_DONE;
    }
    if( source )
    {
        int const id = ToriTelemetry_SourceFind(source);
        if( id < 0 )
        {
            Agent_ReplyError(ctx, "no telemetry source \"%s\" (docs/TELEMETRY.md)", source);
            return AGENT_VERB_DONE;
        }
        if( source_on < 0 )
        {
            Agent_ReplyError(ctx, "source= needs source_on=true or false");
            return AGENT_VERB_DONE;
        }
        ToriTelemetry_SetSource((enum ToriTelemetrySource)id, source_on);
    }
    if( on >= 0 )
        ToriTelemetry_SetMaster(on);

    ToriTelemetry_Calibrate();
    ToriTelemetry_Snapshot(&now);
    memset(&rates, 0, sizeof(rates));
    if( have_before )
        ToriTelemetry_Rates(&before, &now, &rates);
    ToriTelemetry_Costs(&costs);

    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KInt(out, "frame", ctx->frame);
    AgentJsonW_KBool(out, "compiled", ToriTelemetry_Compiled());
    AgentJsonW_KBool(out, "on", ToriTelemetry_Master());
    snprintf(mask, sizeof(mask), "0x%016llx", (unsigned long long)ToriTelemetry_Mask());
    AgentJsonW_KStr(out, "mask", mask);
    AgentJsonW_KDbl(out, "frames", (double)now.frames);
    AgentJsonW_KBool(out, "rated", have_before);
    AgentJsonW_KDbl(out, "seconds", rates.seconds);
    AgentJsonW_KDbl(out, "rated_frames", rates.frames);
    AgentJsonW_KDbl(out, "us_per_frame", rates.us_per_frame);
    AgentJsonW_KDbl(out, "hooks_per_frame", rates.hooks_per_frame);
    AgentJsonW_KDbl(out, "events_per_min", rates.events_per_min);
    AgentJsonW_KDbl(out, "bytes_per_min", rates.bytes_per_min);
    AgentJsonW_KDbl(out, "upload_bytes_per_min", rates.upload_bytes_per_min);
    AgentJsonW_Key(out, "costs_ns");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KDbl(out, "clock", costs.clock_ns);
    AgentJsonW_KDbl(out, "hook", costs.hook_ns);
    AgentJsonW_KDbl(out, "byte", costs.byte_ns);
    AgentJsonW_ObjEnd(out);
    AgentJsonW_Key(out, "sources");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < TORI_TELEM_SRC_COUNT; i++ )
    {
        enum ToriTelemetrySource const src = (enum ToriTelemetrySource)i;
        if( !ToriTelemetry_SourceHere(src) )
            continue;
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "id", i);
        AgentJsonW_KStr(out, "name", ToriTelemetry_SourceName(src));
        AgentJsonW_KStr(out, "class", ToriTelemetry_ClassName(ToriTelemetry_SourceClass(src)));
        AgentJsonW_KBool(out, "on", ToriTelemetry_On(src));
        AgentJsonW_KBool(out, "wanted", ToriTelemetry_SourceWanted(src));
        AgentJsonW_KInt(out, "level", ToriTelemetry_Level(src));
        AgentJsonW_KDbl(out, "hooks", (double)now.src[i].hooks);
        AgentJsonW_KDbl(out, "clock_reads", (double)now.src[i].clock_reads);
        AgentJsonW_KDbl(out, "bytes", (double)now.src[i].bytes);
        AgentJsonW_KDbl(out, "events", (double)now.src[i].events);
        AgentJsonW_KDbl(out, "us_per_frame", rates.src[i].us_per_frame);
        AgentJsonW_KDbl(out, "hooks_per_frame", rates.src[i].hooks_per_frame);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    {
        static char lines[TORI_TELEM_RING_LINES * TORI_TELEM_RING_LINE_MAX];
        int srcs[TORI_TELEM_RING_LINES];
        int const n = ToriTelemetry_RingCopy(lines, TORI_TELEM_RING_LINES, srcs);
        AgentJsonW_Key(out, "ring");
        AgentJsonW_ArrBegin(out);
        for( int i = 0; i < n; i++ )
            AgentJsonW_Str(out, lines + (size_t)i * TORI_TELEM_RING_LINE_MAX);
        AgentJsonW_ArrEnd(out);
    }
    Agent_ReplyEnd(ctx);
    before = now;
    have_before = 1;
    return AGENT_VERB_DONE;
}

const struct AgentVerb g_agent_verbs_game[] = {
    { "telemetry", "on source source_on", 0, verb_telemetry,
        "The client's telemetry: turn the master (on=) or one source (source=, source_on=) on or off, and read every "
        "source's bit, level and self-meter counts, the rates since the previous call and the ring's newest lines." },
    { "plugin_page", "name open", 0, verb_plugin_page,
        "A plugin's page as data: open it (name, open=true) as its rail stone does, close the plugin window "
        "(open=false), and read the rows the page holds now; a page opened this frame fills in a frame later." },
    { "game", "chat_lines", 0, verb_game,
        "The game as a player reads it: logged in, the local player's tile and whether it is in a map instance, the "
        "right-click menu, the last chat lines, a dialogue's options, and the page of dialogue showing." },
    { "chat", "text", 0, verb_chat,
        "Say a line in the game's chat, or run a \"::cheat\", as the chat box's Enter does, without typing it." },
    { "npcs", "name npc_id limit", 0, verb_npcs,
        "The npcs the client has: name, type id, tile, where each is drawn now, and its menu options." },
    { "npc_click", "name npc_id slot button mods", AGENT_VERB_INPUT, verb_npc_click,
        "Click an npc by name, type id or slot, where it stands this frame; refuses if it walked off first." },
    { NULL, NULL, 0, NULL, NULL },
};

#else /* __EMSCRIPTEN__ */

const struct AgentVerb g_agent_verbs_game[] = {
    { NULL, NULL, 0, NULL, NULL },
};

#endif
