/* The agent port's verbs for the window of the plugins, which stands beside the game: a hidden run
 * has nothing there that could be clicked. What is on its page is said as data, and what is done
 * there goes onto the bus as from the window itself (pluginwindow/plugin_window.h). */
#include "cmd/cmdbus.h"
#include "game/game_core.h"
#include "input/torirs_input.h"
#include "platform/agent_port_verbs.h"
#include "platform/screenshot.h"
#include "pluginwindow/plugin_window.h"
#include "ui/torirs_chrome_exec.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct PluginWindowContent const*
require_content(struct AgentCtx* ctx)
{
    struct PluginWindowContent const* const content =
        GameCore_GetPluginWindowContent(ctx->app->core);

    if( !content )
        Agent_ReplyError(ctx, "this run has no window of plugins");
    return content;
}

static void
write_page_entry(
    struct AgentJsonWriter* out,
    struct ToriRSChromePrim const* drawn)
{
    if( drawn->kind == TORIRS_CHROME_PRIM_LINE )
        return;
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KRect(out, "rect", drawn->x, drawn->y, drawn->w, drawn->h);
    if( drawn->kind == TORIRS_CHROME_PRIM_TEXT )
        AgentJsonW_KStr(out, "text", drawn->text ? drawn->text : "");
    else if( drawn->kind == TORIRS_CHROME_PRIM_SPRITE )
        AgentJsonW_KInt(out, "sprite", drawn->sprite_scene_id);
    else
        AgentJsonW_KBool(out, "filled", drawn->filled);
    AgentJsonW_KInt(out, "colour", (long long)drawn->color);
    AgentJsonW_KBool(
        out,
        "visible",
        drawn->y < drawn->clip.y + drawn->clip.h && drawn->y + drawn->h > drawn->clip.y);
    AgentJsonW_ObjEnd(out);
}

/* `<folder>/<sprite>.png` of each that is here. */
static void
save_page_sprites(
    struct PluginWindowContent const* content,
    char const* folder)
{
    for( int i = 0; i < content->sprite_count; i++ )
    {
        struct PluginWindowSprite const* const sprite = &content->sprites[i];
        char path[512];

        if( !sprite->argb || sprite->width <= 0 || sprite->height <= 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%d.png", folder, sprite->id);
        (void)Screenshot_WritePng(path, (int const*)sprite->argb, sprite->width, sprite->height);
    }
}

/* The entries of its rail, and what is drawn on the page, in order and in the page's pixels. */
static enum AgentVerbResult
answer_plugin_window(struct AgentCtx* ctx)
{
    struct PluginWindowContent const* const content = require_content(ctx);
    struct AgentJsonWriter* out;
    char const* folder = NULL;

    if( !content || Agent_ArgString(ctx, "sprites", &folder) < 0 )
        return AGENT_VERB_DONE;
    if( folder )
        save_page_sprites(content, folder);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_Key(out, "rail");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < content->rail.entry_count; i++ )
    {
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "title", content->rail.entries[i].title);
        AgentJsonW_KInt(out, "plugin", content->rail.entries[i].plugin_index);
        AgentJsonW_KBool(
            out,
            "open",
            content->rail.expanded &&
                content->rail.selected_entry == content->rail.entries[i].plugin_index);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_KBool(out, "open", content->open);
    AgentJsonW_KInts(out, "size", (int[]){ content->page_width, content->page_height }, 2);
    AgentJsonW_Key(out, "page");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; content->open && i < content->page_count; i++ )
        write_page_entry(out, &content->page[i]);
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

static enum AgentVerbResult
press_rail_entry(struct AgentCtx* ctx)
{
    struct PluginWindowContent const* const content = require_content(ctx);
    char const* title;

    if( !content || !Agent_NeedString(ctx, "title", &title) )
        return AGENT_VERB_DONE;
    for( int i = 0; i < content->rail.entry_count; i++ )
    {
        struct ToriRSChromeRailEntry const* const entry = &content->rail.entries[i];
        struct ToriRSChromeRailIntent const intent = {
            .kind = entry->is_button ? TORIRS_CHROME_RAIL_INTENT_PRESS
                                     : TORIRS_CHROME_RAIL_INTENT_SELECT,
            .plugin_index = entry->plugin_index,
            .selection_generation = content->rail.selection_generation,
            .sequence = (uint64_t)ctx->frame,
        };

        if( !AgentVerbs_ContainsText(entry->title, title) )
            continue;
        (void)CmdBus_Push(ctx->bus, PLUGIN_WINDOW_PRESSED, &intent, sizeof(intent));
        Agent_ReplyOk(ctx);
        return AGENT_VERB_DONE;
    }
    Agent_ReplyError(ctx, "the rail has no \"%s\"", title);
    return AGENT_VERB_DONE;
}

enum PageInputPhase
{
    PAGE_POINTER_MOVES,
    PAGE_BUTTON_GOES_DOWN,
    PAGE_BUTTON_COMES_UP,
    PAGE_INPUT_IS_DONE
};

/* A frame for each: move, press, let go. */
static int
step_page_input(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct ToriRSChromeSurfaceInput input = {
        .mouse_x = op->ints[0],
        .mouse_y = op->ints[1],
        .wheel = op->phase == PAGE_POINTER_MOVES ? op->ints[2] : 0,
        .mouse_down = op->phase == PAGE_BUTTON_GOES_DOWN && op->ints[2] == 0,
        .mouse_up = op->phase == PAGE_BUTTON_COMES_UP && op->ints[2] == 0,
    };

    if( op->phase >= PAGE_INPUT_IS_DONE )
    {
        Agent_ReplyOk(ctx);
        return 1;
    }
    if( op->phase == PAGE_BUTTON_COMES_UP )
        snprintf(input.text, sizeof(input.text), "%s", op->text);
    (void)CmdBus_Push(ctx->bus, PLUGIN_WINDOW_INPUT, &input, sizeof(input));
    op->phase++;
    return 0;
}

/* A click on the page, or `wheel` over it; `text` is typed after it. */
static enum AgentVerbResult
push_page_input(struct AgentCtx* ctx)
{
    struct AgentOp* op;
    char const* text = "";
    int x;
    int y;
    int wheel = 0;

    if( !Agent_NeedInt(ctx, "x", &x) || !Agent_NeedInt(ctx, "y", &y) ||
        Agent_ArgInt(ctx, "wheel", &wheel) < 0 || Agent_ArgString(ctx, "text", &text) < 0 ||
        !require_content(ctx) )
        return AGENT_VERB_DONE;
    op = Agent_OpArm(ctx, step_page_input, 0);
    op->phase = PAGE_POINTER_MOVES;
    op->ints[0] = x;
    op->ints[1] = y;
    op->ints[2] = wheel;
    snprintf(op->text, sizeof(op->text), "%s", text);
    return AGENT_VERB_PENDING;
}

/* v3's agent server has a table for the editor's links, which v4 has not. */
struct AgentVerb const g_agent_verbs_links[] = {
    { "plugin_window",
     "sprites", 0,
     answer_plugin_window, "The rail and the open page; `sprites`: a folder for its pictures." },
    { "plugin_press", "title", 0, press_rail_entry, "An entry of that rail." },
    { "plugin_page_input", "x y wheel text", 0, push_page_input, "A click on the page." },
    { 0 },
};
