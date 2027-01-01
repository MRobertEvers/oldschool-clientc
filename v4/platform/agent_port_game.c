/* The agent port's verbs that say what is in the game. */
#include "log/torirs_log.h"
#include "platform/agent_port_verbs.h"
#include "platform/platform_x.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum
{
    INSTANCE_TILE_X = 6400, /* the server's instances lie from here on */
    REST_FRAMES = 3         /* the pointer rests on an npc before it is pressed */
};

static void
write_rect(
    struct AgentJsonWriter* out,
    struct SnapshotRect rect)
{
    AgentJsonW_KRect(out, "rect", rect.x, rect.y, rect.width, rect.height);
}

/* ---- game ---- */

static void
write_player(
    struct AgentJsonWriter* out,
    struct GameSnapshot const* now)
{
    int const goal[2] = { now->walks_to_x, now->walks_to_z };

    AgentJsonW_Key(out, "player");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KStr(out, "name", now->player_name);
    AgentJsonW_KInt(out, "x", now->player_x);
    AgentJsonW_KInt(out, "z", now->player_z);
    AgentJsonW_KInt(out, "level", now->player_level);
    AgentJsonW_KBool(out, "instance", now->player_x >= INSTANCE_TILE_X);
    AgentJsonW_KBool(out, "idle", now->player_is_idle);
    AgentJsonW_KInt(out, "animation", now->player_animation);
    AgentJsonW_KInt(out, "run_energy", now->run_energy);
    if( goal[0] != now->player_x || goal[1] != now->player_z )
        AgentJsonW_KInts(out, "walking_to", goal, 2);
    AgentJsonW_ObjEnd(out);
}

static void
write_menu(
    struct AgentJsonWriter* out,
    struct GameSnapshot const* now)
{
    AgentJsonW_Key(out, "minimenu");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KBool(out, "visible", now->menu_is_open);
    if( now->menu_is_open )
    {
        write_rect(out, now->menu_rect);
        AgentJsonW_Key(out, "entries");
        AgentJsonW_ArrBegin(out);
        for( int i = 0; i < now->menu_row_count; i++ )
        {
            AgentJsonW_ObjBegin(out);
            AgentJsonW_KInt(out, "index", i);
            AgentJsonW_KStr(out, "text", now->menu_rows[i].text);
            write_rect(out, now->menu_rows[i].rect);
            AgentJsonW_ObjEnd(out);
        }
        AgentJsonW_ArrEnd(out);
    }
    AgentJsonW_ObjEnd(out);
}

static void
write_dialogue(
    struct AgentJsonWriter* out,
    struct GameSnapshot const* now)
{
    if( now->option_count > 0 )
    {
        AgentJsonW_Key(out, "dialog");
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "title", now->options_title);
        AgentJsonW_Key(out, "options");
        AgentJsonW_ArrBegin(out);
        for( int i = 0; i < now->option_count; i++ )
            AgentJsonW_Str(out, now->options[i]);
        AgentJsonW_ArrEnd(out);
        AgentJsonW_ObjEnd(out);
    }
    if( !now->page_kind )
        return;
    AgentJsonW_Key(out, "page");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KStr(out, "kind", now->page_kind);
    if( now->page_speaker[0] )
        AgentJsonW_KStr(out, "speaker", now->page_speaker);
    AgentJsonW_KStr(out, "text", now->page_text);
    if( now->page_continue[0] )
        AgentJsonW_KStr(out, "continue", now->page_continue);
    AgentJsonW_ObjEnd(out);
}

static void
write_chat(
    struct AgentJsonWriter* out,
    struct GameSnapshot const* now,
    int lines)
{
    AgentJsonW_Key(out, "chat");
    AgentJsonW_ArrBegin(out);
    for( int i = (lines < now->chat_count ? lines : now->chat_count) - 1; i >= 0; i-- )
    {
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "serial", now->chat[i].serial);
        AgentJsonW_KInt(out, "type", now->chat[i].type);
        if( now->chat[i].sender[0] )
            AgentJsonW_KStr(out, "sender", now->chat[i].sender);
        AgentJsonW_KStr(out, "text", now->chat[i].text);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_KInt(out, "chat_cursor", now->chat_count > 0 ? now->chat[0].serial : 0);
}

static enum AgentVerbResult
answer_game(struct AgentCtx* ctx)
{
    struct SnapshotQuestion question = AgentVerbs_EmptyQuestion();
    struct AgentJsonWriter* out;
    struct GameSnapshot now;
    int lines = 10;

    if( Agent_ArgInt(ctx, "chat_lines", &lines) < 0 ||
        Agent_ArgInt(ctx, "varp", &question.varp) < 0 ||
        Agent_ArgInt(ctx, "varbit", &question.varbit) < 0 )
        return AGENT_VERB_DONE;
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KBool(out, "logged_in", now.in_game);
    AgentJsonW_KStr(out, "screen", now.screen);
    AgentJsonW_KBool(out, "connected", now.connected);
    AgentJsonW_KInt(out, "tick", now.server_ticks);
    AgentJsonW_KBool(out, "map_loading", now.map_is_loading);
    if( now.has_player )
        write_player(out, &now);
    write_menu(out, &now);
    AgentJsonW_KStr(out, "armed", now.armed);
    AgentJsonW_KStr(out, "hover", now.hover);
    write_chat(out, &now, lines);
    write_dialogue(out, &now);
    AgentJsonW_KInts(out, "camera", (int[]){ now.camera_yaw, now.camera_pitch }, 2);
    AgentJsonW_KInts(out, "levels", now.skill_level, SNAPSHOT_SKILLS);
    AgentJsonW_KInts(out, "base_levels", now.skill_base, SNAPSHOT_SKILLS);
    AgentJsonW_KInts(out, "xp", now.skill_xp, SNAPSHOT_SKILLS);
    if( question.varp >= 0 )
        AgentJsonW_KInt(out, "varp", now.varp_value);
    if( question.varbit >= 0 )
        AgentJsonW_KInt(out, "varbit", now.varbit_value);
    Agent_ReplyEnd(ctx);
    GameSnapshot_Free(&now);
    return AGENT_VERB_DONE;
}

/* ---- npcs, players, locs, items ---- */

static void
write_entity(
    struct AgentJsonWriter* out,
    struct SnapshotEntity const* e)
{
    AgentJsonW_KInt(out, "slot", e->slot);
    AgentJsonW_KInt(out, "id", e->type);
    AgentJsonW_KStr(out, "name", e->name);
    AgentJsonW_KInt(out, "x", e->x);
    AgentJsonW_KInt(out, "z", e->z);
    AgentJsonW_KInt(out, "level", e->level);
    AgentJsonW_KInt(out, "count", e->count);
    AgentJsonW_KInts(out, "size", (int[]){ e->width, e->depth }, 2);
    AgentJsonW_KInt(out, "shape", e->shape);
    AgentJsonW_KInt(out, "animation", e->animation);
    AgentJsonW_KInt(out, "health", e->health);
    if( e->on_screen )
        AgentJsonW_KInts(out, "screen", (int[]){ e->screen_x, e->screen_y }, 2);
    AgentJsonW_KBool(out, "visible", e->on_screen && !e->covered);
    AgentJsonW_Key(out, "ops");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < SNAPSHOT_OPTIONS; i++ )
        if( e->options[i][0] )
            AgentJsonW_Str(out, e->options[i]);
    AgentJsonW_ArrEnd(out);
}

static bool
is_wanted(
    struct SnapshotEntity const* e,
    char const* name,
    int type,
    int slot)
{
    return (!name || AgentVerbs_ContainsText(e->name, name)) && (type < 0 || e->type == type) &&
           (slot < 0 || e->slot == slot);
}

static enum AgentVerbResult
answer_entities(
    struct AgentCtx* ctx,
    enum SnapshotList list,
    char const* list_name,
    char const* type_name)
{
    struct SnapshotQuestion question = AgentVerbs_EmptyQuestion();
    struct AgentJsonWriter* out;
    struct GameSnapshot now;
    char const* name = NULL;
    int type = -1;
    int limit = 64;
    int count = 0;

    if( Agent_ArgString(ctx, "name", &name) < 0 || Agent_ArgInt(ctx, type_name, &type) < 0 ||
        Agent_ArgInt(ctx, "limit", &limit) < 0 )
        return AGENT_VERB_DONE;
    question.lists = list;
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_Key(out, list_name);
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < now.entity_count; i++ )
    {
        if( !is_wanted(&now.entities[i], name, type, -1) || count++ >= limit )
            continue;
        AgentJsonW_ObjBegin(out);
        write_entity(out, &now.entities[i]);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_KInt(out, "count", count);
    if( count > limit )
        AgentJsonW_KBool(out, "truncated", 1);
    Agent_ReplyEnd(ctx);
    GameSnapshot_Free(&now);
    return AGENT_VERB_DONE;
}

static enum AgentVerbResult
answer_npcs(struct AgentCtx* ctx)
{
    return answer_entities(ctx, SNAPSHOT_NPCS, "npcs", "npc_id");
}

static enum AgentVerbResult
answer_players(struct AgentCtx* ctx)
{
    return answer_entities(ctx, SNAPSHOT_PLAYERS, "players", "player_id");
}

static enum AgentVerbResult
answer_locs(struct AgentCtx* ctx)
{
    return answer_entities(ctx, SNAPSHOT_LOCS, "locs", "loc_id");
}

static enum AgentVerbResult
answer_items(struct AgentCtx* ctx)
{
    return answer_entities(ctx, SNAPSHOT_GROUND_ITEMS, "items", "obj_id");
}

/* ---- npc_click ---- */

/* The one in view that is nearest the middle. NULL: none. */
static struct SnapshotEntity const*
find_nearest_in_view(
    struct GameSnapshot const* now,
    char const* name,
    int type,
    int slot)
{
    struct SnapshotEntity const* best = NULL;
    long best_distance = 0;

    for( int i = 0; i < now->entity_count; i++ )
    {
        struct SnapshotEntity const* const e = &now->entities[i];
        long const across = e->screen_x - now->width / 2;
        long const down = e->screen_y - now->height / 2;
        long const distance = across * across + down * down;

        if( !e->on_screen || e->covered || !is_wanted(e, name, type, slot) ||
            (best && distance >= best_distance) )
            continue;
        best = e;
        best_distance = distance;
    }
    return best;
}

/* It may have walked on while the pointer came to rest. */
static int
is_npc_still_there(
    struct AgentCtx* ctx,
    struct AgentOp* op,
    int slot)
{
    struct SnapshotQuestion question = AgentVerbs_EmptyQuestion();
    struct SnapshotEntity const* npc;
    struct GameSnapshot now;
    int x;
    int y;
    int there;

    Agent_PointerAt(ctx, &x, &y);
    question.lists = SNAPSHOT_NPCS;
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    npc = find_nearest_in_view(&now, NULL, -1, slot);
    there = npc && abs(npc->screen_x - x) <= 8 && abs(npc->screen_y - y) <= 8;
    GameSnapshot_Free(&now);
    if( !there )
        Agent_ReplyError(ctx, "the npc has walked on before the press: ask again");
    return there;
}

static void
answer_npc_click(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct SnapshotQuestion const question = AgentVerbs_EmptyQuestion();
    struct AgentJsonWriter* const out = Agent_ReplyBegin(ctx);
    struct GameSnapshot now;
    int x;
    int y;

    Agent_PointerAt(ctx, &x, &y);
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    AgentJsonW_KInt(out, "x", x);
    AgentJsonW_KInt(out, "y", y);
    write_menu(out, &now);
    Agent_ReplyEnd(ctx);
    GameSnapshot_Free(&now);
}

static enum AgentVerbResult
push_npc_click(struct AgentCtx* ctx)
{
    struct SnapshotQuestion question = AgentVerbs_EmptyQuestion();
    struct SnapshotEntity const* npc;
    struct GameSnapshot now;
    char const* name = NULL;
    unsigned mods = 0;
    int button = 0;
    int type = -1;
    int slot = -1;

    if( Agent_ArgString(ctx, "name", &name) < 0 || Agent_ArgInt(ctx, "npc_id", &type) < 0 ||
        Agent_ArgInt(ctx, "slot", &slot) < 0 || Agent_ArgButton(ctx, &button) < 0 ||
        Agent_ArgMods(ctx, &mods) < 0 )
        return AGENT_VERB_DONE;
    question.lists = SNAPSHOT_NPCS;
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    npc = find_nearest_in_view(&now, name, type, slot);
    if( npc )
    {
        struct AgentOp* const op = Agent_ScriptArm(ctx, is_npc_still_there, answer_npc_click);

        Agent_ScriptModsDown(ctx, op, mods);
        Agent_ScriptMove(op, npc->screen_x, npc->screen_y);
        Agent_ScriptFrames(op, REST_FRAMES);
        Agent_ScriptCall(op, npc->slot);
        Agent_ScriptDown(op, button, npc->screen_x, npc->screen_y);
        Agent_ScriptFrames(op, 1);
        Agent_ScriptUp(op, button, npc->screen_x, npc->screen_y);
        Agent_ScriptModsUp(ctx, op, mods);
    }
    else
        Agent_ReplyError(ctx, "no such npc is in view");
    GameSnapshot_Free(&now);
    return npc ? AGENT_VERB_PENDING : AGENT_VERB_DONE;
}

/* ---- where a tile is ---- */

static enum AgentVerbResult
answer_tile_to_screen(struct AgentCtx* ctx)
{
    struct SnapshotQuestion question = AgentVerbs_EmptyQuestion();
    struct AgentJsonWriter* out;
    struct GameSnapshot now;

    if( !Agent_NeedInt(ctx, "x", &question.tile_x) || !Agent_NeedInt(ctx, "z", &question.tile_z) ||
        Agent_ArgInt(ctx, "height", &question.tile_height) < 0 )
        return AGENT_VERB_DONE;
    question.wants_tile = true;
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    if( !now.tile_is_loaded )
        Agent_ReplyError(ctx, "the tile is not in the map that is loaded");
    else
    {
        out = Agent_ReplyBegin(ctx);
        AgentJsonW_KInt(out, "x", now.tile_screen_x);
        AgentJsonW_KInt(out, "y", now.tile_screen_y);
        AgentJsonW_KBool(out, "visible", now.tile_is_in_view && !now.tile_is_covered);
        if( now.tile_is_covered || !now.tile_is_in_view )
            AgentJsonW_KStr(out, "why", now.tile_is_covered ? "covered" : "off_view");
        Agent_ReplyEnd(ctx);
    }
    GameSnapshot_Free(&now);
    return AGENT_VERB_DONE;
}

/* ---- the interface ---- */

static void
write_component(
    struct AgentJsonWriter* out,
    struct SnapshotComponent const* c)
{
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KInt(out, "group", c->component >> 16);
    AgentJsonW_KInt(out, "component", c->component & 0xffff);
    AgentJsonW_KInt(out, "child", c->child);
    AgentJsonW_KInt(out, "kind", c->kind);
    write_rect(out, c->rect);
    if( c->scrolled_out )
        AgentJsonW_KBool(out, "scrolled_out", 1);
    if( c->obj >= 0 )
    {
        AgentJsonW_KInt(out, "obj", c->obj);
        AgentJsonW_KInt(out, "count", c->count);
    }
    if( c->text[0] )
        AgentJsonW_KStr(out, "text", c->text);
    AgentJsonW_Key(out, "ops");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < SNAPSHOT_COMPONENT_OPTIONS; i++ )
        if( c->options[i][0] )
            AgentJsonW_Str(out, c->options[i]);
    AgentJsonW_ArrEnd(out);
    AgentJsonW_ObjEnd(out);
}

static bool
holds_word(
    struct SnapshotComponent const* c,
    char const* word)
{
    bool found = AgentVerbs_ContainsText(c->text, word);

    for( int i = 0; i < SNAPSHOT_COMPONENT_OPTIONS && !found; i++ )
        found = AgentVerbs_ContainsText(c->options[i], word);
    return found;
}

static enum AgentVerbResult
answer_components(struct AgentCtx* ctx)
{
    struct SnapshotQuestion question = AgentVerbs_EmptyQuestion();
    struct AgentJsonWriter* out;
    struct GameSnapshot now;
    char const* text = NULL;

    if( Agent_ArgInt(ctx, "group", &question.component_group) < 0 ||
        Agent_ArgString(ctx, "text", &text) < 0 )
        return AGENT_VERB_DONE;
    question.lists = SNAPSHOT_COMPONENTS;
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_Key(out, "components");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < now.component_count; i++ )
        if( !text || holds_word(&now.components[i], text) )
            write_component(out, &now.components[i]);
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    GameSnapshot_Free(&now);
    return AGENT_VERB_DONE;
}

struct AgentVerb const g_agent_verbs_game[] = {
    { "game",
     "chat_lines varp varbit", 0,
     answer_game, "The player, the menu, what was said, the dialogue, the skills." },
    { "npcs", "name npc_id limit", 0, answer_npcs, "Who is there, and where on the canvas." },
    { "players", "name player_id limit", 0, answer_players, "The players, as npcs." },
    { "locs", "name loc_id limit", 0, answer_locs, "The locs that have an option." },
    { "items", "name obj_id limit", 0, answer_items, "What lies on the ground." },
    { "npc_click",
     "name npc_id slot button mods", AGENT_VERB_INPUT,
     push_npc_click, "Presses the one that is nearest the middle of the view." },
    { "tile_to_screen", "x z level height", 0, answer_tile_to_screen, "Where a tile is drawn." },
    { "components",
     "group text", 0,
     answer_components, "What of the interface can be seen: its place, its text, its options." },
    { 0 },
};
