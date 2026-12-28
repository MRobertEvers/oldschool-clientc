/*
 * The agent server's editor verbs (docs/AGENT_API.md): editor (the state a
 * person reads off the status bar and the panels), actions and action (the
 * hotkey table by id), tile_to_screen, screen_to_tile and world_click (the
 * World, by tile), and camera.
 *
 * Everything is read from struct EditorUi (editor/editor_ui.h) and asked of
 * the App through the same services the panels use
 * (struct EditorUiAppServices: the hover, the scene window, the camera), so
 * this file states no rule of the editor's a second time. The one thing it
 * computes itself is where a tile is on screen, with the projection the
 * App's overlays and the quest driver share (render/torirs_world_projection.h)
 * over the frame's camera and the World's viewport.
 */

#include "agent/agent_verbs.h"

#if !defined(__EMSCRIPTEN__)

#include "app.h"
#include "editor/editor.h"
#include "editor/editor_alloc.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "mem/torirs_mem.h"
#include "editor/editor_hotkeys.h"
#include "editor/editor_minimap.h"
#include "editor/editor_panel.h"
#include "editor/map_editor_app.h"
#include "editor/editor_ui.h"
#include "editor/editor_view.h"
#include "editor/editor_collision_view.h"
#include "editor/editor_view_state.h"
#include "world/map/collision_map.h"
#include <rscache.h>
#include "editor/live/live_panel.h"
#include "editor/panels/edpanels.h"
#include "input/torirs_input.h"
#include "render/torirs_world_projection.h"
#include "torirsmaped/torirs_maped_build.h"
#include "torirsmaped/torirs_maped_live.h"
#include "ui/dev_overlay.h"
#include "ui/uitree_debug_overlay.h"
#include "world/world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct EditorUi*
Agent_EditorUi(const struct AgentCtx* ctx)
{
    assert(ctx);
    assert(ctx->app);
    if( !App_MapEditor(ctx->app) || !App_MapEditor(ctx->app)->editor_panel.built )
        return NULL;
    return App_MapEditor(ctx->app)->editor_panel.ui;
}

struct EditorUi*
Agent_NeedEditor(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);

    if( eui )
        return eui;
    if( !App_MapEditor(ctx->app) )
        Agent_ReplyError(ctx, "not an editor window: this client was not booted with the map editor (hello's mode is "
                              "\"game\")");
    else
        Agent_ReplyError(ctx, "the editor's panels are not up yet: wait until \"ready\" and ask again");
    return NULL;
}

/** The level a request means when it names none, and the one the next edit
 *  goes to: the pinned plane, else the ground. */
static int
agent_edit_level(const struct EditorUi* eui)
{
    return eui->tools.edit_level >= 0 ? eui->tools.edit_level : 0;
}

/** The console lines said since `serial`, oldest first, as "lines". */
static void
agent_write_console_since(
    struct AgentJsonWriter* out,
    const struct EditorUi* eui,
    int serial)
{
    int fresh = eui->console_serial - serial;

    if( fresh < 0 || fresh > eui->console_count )
        fresh = eui->console_count;
    if( fresh > 40 )
        fresh = 40;
    AgentJsonW_Key(out, "lines");
    AgentJsonW_ArrBegin(out);
    for( int i = fresh - 1; i >= 0; i-- )
        AgentJsonW_Str(out, Editor_UiConsoleLine(eui, i));
    AgentJsonW_ArrEnd(out);
}

/* ---- editor ---------------------------------------------------------------------------- */

/** The World's camera as a pose read on `level`'s ground: 1 with `out`, 0
 *  when the window has no world or the eye is outside the loaded scene. */
static int
agent_camera_read(
    struct EditorUi* eui,
    int level,
    struct EditorViewCamera* out)
{
    if( !eui->app_services.world_camera )
        return 0;
    return eui->app_services.world_camera(eui->app_services.user_data, level, out);
}

/** The play client's agent port and its file from `session_dir`/session.json
 *  ("play": its editor server writes them, torirs_maped_session.h). Leaves
 *  both as they were when the session says none. */
static void
agent_session_play(
    const char* session_dir,
    int* port,
    char* port_file,
    size_t port_file_size)
{
    char path[AGENT_OP_TEXT + 32];
    char text[4096];
    const char* play;
    const char* at;
    FILE* file;
    size_t got;

    assert(session_dir);
    assert(port);
    assert(port_file);
    snprintf(path, sizeof(path), "%s/session.json", session_dir);
    file = fopen(path, "rb");
    if( !file )
        return;
    got = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[got] = '\0';
    play = strstr(text, "\"play\":");
    if( !play )
        return;
    at = strstr(play, "\"agent_port\":");
    if( at && atoi(at + 13) > 0 )
        *port = atoi(at + 13);
    at = strstr(play, "\"agent_port_file\": \"");
    if( at )
    {
        size_t n = 0;
        at += 20;
        /* JSON string: the session writer escapes only '"' and '\\'. */
        while( *at && *at != '"' && n + 1 < port_file_size )
        {
            if( *at == '\\' && at[1] )
                at++;
            port_file[n++] = *at++;
        }
        port_file[n] = '\0';
    }
}

static void
agent_write_camera(
    struct AgentJsonWriter* out,
    const struct EditorViewCamera* camera)
{
    AgentJsonW_ObjBegin(out);
    /* The tile the camera looks at, its plane, and the pose around it. */
    AgentJsonW_KInt(out, "x", camera->x / 128);
    AgentJsonW_KInt(out, "z", camera->z / 128);
    AgentJsonW_KInt(out, "level", camera->level);
    AgentJsonW_KInt(out, "yaw", camera->yaw);
    AgentJsonW_KInt(out, "pitch", camera->pitch);
    AgentJsonW_KInt(out, "zoom", camera->zoom);
    AgentJsonW_ObjEnd(out);
}

/** The History panel's rows as data, newest first (the panel lists only the
 *  rows it has room for): `count` groups, `applied` of them applied, and the
 *  newest rows' text with "undone " before the redo tail's. A test checks an
 *  edit took the place of the step undone last, by label, not by a count. */
static void
agent_write_history(
    struct AgentJsonWriter* out,
    const struct Editor_History* history)
{
    char name[EDITOR_HISTORY_LABEL_MAX + 64];
    char row[EDITOR_HISTORY_LABEL_MAX + 80];

    AgentJsonW_Key(out, "history");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KInt(out, "count", history->count);
    AgentJsonW_KInt(out, "applied", history->applied);
    AgentJsonW_Key(out, "rows");
    AgentJsonW_ArrBegin(out);
    for( int g = history->count - 1; g >= 0 && g >= history->count - 16; g-- )
    {
        Editor_HistoryGroupName(&history->groups[g], name, (int)sizeof(name));
        snprintf(row, sizeof(row), "%s%s", g >= history->applied ? "undone " : "", name);
        AgentJsonW_Str(out, row);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_ObjEnd(out);
}

static enum AgentVerbResult
verb_editor(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct App* app = ctx->app;
    struct AgentJsonWriter* out;
    const struct Editor_LiveModel* live;
    struct EditorViewCamera camera;
    struct EditorUiRect world;
    int hover[3];
    int base_x = 0;
    int base_z = 0;
    int size = 0;

    if( !eui )
        return AGENT_VERB_DONE;
    live = Editor_LivePanelModel(eui);
    world = Editor_UiWorldRect(eui);

    out = Agent_ReplyBegin(ctx);
    /* Closed panels (the editor's own toggle key) leave the world on screen
     * and nothing to press. */
    AgentJsonW_KBool(out, "panels_open", App_MapEditor(app)->editor_panel.visible != 0);
    AgentJsonW_KInt(out, "tool", (int)eui->tools.tool);
    AgentJsonW_KStr(out, "tool_name", Editor_ToolName(eui->tools.tool));
    /* -1: Auto, the plane under the pointer. */
    AgentJsonW_KInt(out, "level", eui->tools.edit_level);
    AgentJsonW_KStr(out, "workspace", Editor_UiWorkspaceName(eui->workspace));
    /* The revconfig the editor server serves (FACT_WORLD) and its revision;
     * saves go straight to `content_root`. */
    if( eui->revconfig.known )
    {
        AgentJsonW_KStr(out, "revconfig", eui->revconfig.name);
        AgentJsonW_KStr(out, "revision", eui->revconfig.rev);
        AgentJsonW_KStr(out, "content_root", eui->revconfig.content);
    }
    AgentJsonW_KBool(out, "writable", App_MapEditor(app)->session->writable != 0);
    if( !App_MapEditor(app)->session->writable && App_MapEditor(app)->session->read_only_reason[0] )
        AgentJsonW_KStr(out, "read_only_reason", App_MapEditor(app)->session->read_only_reason);
    /* The world saves go to (editor_alloc.h): the pack revconfig's own name,
     * "" for none, and whether this process takes client saves there. */
    AgentJsonW_KStr(out, "world", Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "");
    AgentJsonW_KStr(out, "world_kind", Editor_AllocWorldKindName(Editor_AllocActiveWorldKind()));
    /* Open documents with edits no save has taken yet. */
    AgentJsonW_KInt(out, "unsaved", Editor_DocUnsavedCount(&App_MapEditor(app)->session->doc));
    agent_write_history(out, Editor_GetHistory(App_MapEditor(app)->session));
    {
        /* What Save all writes, as (kind, key): the documents behind
         * `unsaved`, opened in this window or not. */
        struct Editor_DocRef refs[32];
        int const n = Editor_DocUnsavedList(&App_MapEditor(app)->session->doc, refs, 32);
        AgentJsonW_Key(out, "unsaved_docs");
        AgentJsonW_ArrBegin(out);
        for( int i = 0; i < n && i < 32; i++ )
            AgentJsonW_Str(out, refs[i].key);
        AgentJsonW_ArrEnd(out);
    }

    AgentJsonW_Key(out, "squares_open");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < App_MapEditor(app)->session->doc.square_count; i++ )
    {
        const struct Editor_Square* square = &App_MapEditor(app)->session->doc.squares[i];
        if( !square->loaded )
            continue;
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "x", square->map_x);
        AgentJsonW_KInt(out, "z", square->map_z);
        /* "" is the content tree's maps/. */
        if( App_MapEditor(app)->session->doc.square_storage[i][0] )
            AgentJsonW_KStr(out, "storage", App_MapEditor(app)->session->doc.square_storage[i]);
        if( square->dirty_map || square->dirty_loc )
            AgentJsonW_KBool(out, "unsaved", 1);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);

    AgentJsonW_Key(out, "selection");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KInt(out, "locs", eui->tools.loc_count);
    if( eui->tools.loc_count > 0 )
    {
        const struct Editor_LocRef* first = &eui->tools.locs[0];
        AgentJsonW_Key(out, "first_loc");
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "id", first->loc_id);
        AgentJsonW_KInt(out, "x", first->map_x * 64 + first->x);
        AgentJsonW_KInt(out, "z", first->map_z * 64 + first->z);
        AgentJsonW_KInt(out, "level", first->level);
        AgentJsonW_KInt(out, "shape", first->shape);
        AgentJsonW_KInt(out, "rotation", first->rotation);
        AgentJsonW_ObjEnd(out);
    }
    if( eui->tools.tile_valid )
    {
        int const tile[3] = { eui->tools.tile_x, eui->tools.tile_z, eui->tools.tile_level };
        AgentJsonW_KInts(out, "tile", tile, 3);
    }
    if( eui->tools.rect.valid )
    {
        int const rect[5] = { eui->tools.rect.x0, eui->tools.rect.z0, eui->tools.rect.x1, eui->tools.rect.z1,
            eui->tools.rect.level };
        /* [x0, z0, x1, z1, level], both corners inside. */
        AgentJsonW_KInts(out, "rect", rect, 5);
    }
    AgentJsonW_KInt(out, "spawns", Editor_Spawns_SelectionCount(eui));
    AgentJsonW_ObjEnd(out);

    /* What the catalog has picked: what Place stamps. */
    if( eui->tools.pick_kind >= 0 && eui->tools.pick_id >= 0 )
    {
        static const char* const k_kinds[] = { "loc", "npc", "obj" };
        AgentJsonW_Key(out, "pick");
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "kind", eui->tools.pick_kind < 3 ? k_kinds[eui->tools.pick_kind] : "?");
        AgentJsonW_KInt(out, "id", eui->tools.pick_id);
        AgentJsonW_KStr(out, "name", eui->tools.pick_name);
        AgentJsonW_ObjEnd(out);
    }

    if( eui->app_services.hover_tile
        && eui->app_services.hover_tile(eui->app_services.user_data, &hover[0], &hover[1], &hover[2]) )
        AgentJsonW_KInts(out, "hover_tile", hover, 3);

    /* The 3D view's box on the surface (all zero while the World panel is
     * closed), and the tiles the loaded scene holds. */
    AgentJsonW_KRect(out, "world_rect", world.x, world.y, world.w, world.h);
    if( eui->app_services.scene_window
        && eui->app_services.scene_window(eui->app_services.user_data, &base_x, &base_z, &size) )
    {
        AgentJsonW_Key(out, "scene");
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "x", base_x);
        AgentJsonW_KInt(out, "z", base_z);
        AgentJsonW_KInt(out, "size", size);
        AgentJsonW_ObjEnd(out);
    }
    if( agent_camera_read(eui, agent_edit_level(eui), &camera) )
    {
        AgentJsonW_Key(out, "camera");
        agent_write_camera(out, &camera);
    }

    AgentJsonW_KStr(out, "status", Editor_UiStatusText(eui));
    if( live )
    {
        /* As the Live panel words it: a RUN in flight, else how the last one
         * ended, else none yet. */
        const char* run = Editor_Live_Busy(eui) == 1 ? "running"
                          : live->run_serial > 0     ? (live->run_status == 0 ? "done"
                                                        : live->run_last_step == TORIRSMAPED_RUN_STEP_RESTART
                                                            ? "not_applied"
                                                            : "stopped")
                                                     : "idle";
        AgentJsonW_KStr(out, "run", run);
        if( live->run_step != TORIRSMAPED_RUN_STEP_IDLE )
            AgentJsonW_KStr(out, "run_step", ToriRSMapEd_RunStepName(live->run_step));
        if( live->run_serial > 0 && live->run_message[0] )
            AgentJsonW_KStr(out, "run_message", live->run_message);
        AgentJsonW_KStr(out, "live", ToriRSMapEd_LiveStateName(live->state));
        if( live->message[0] )
            AgentJsonW_KStr(out, "live_message", live->message);
        /* RUN's play client, while its process runs: who to drive next. Its
         * agent port is there once it listens (it was started with one when
         * this window has an agent port, torirs_maped_live.h). */
        /* An exited one too, with its status and the line that says why:
         * "no play" read as "never started" when the client had started
         * and died (a swap proof in WSL, 2026-12-13). */
        if( live->play_state == TORIRSMAPED_PLAY_STARTING || live->play_state == TORIRSMAPED_PLAY_ONLINE
            || live->play_state == TORIRSMAPED_PLAY_LOGGED_OUT || live->play_state == TORIRSMAPED_PLAY_EXITED )
        {
            int port = ToriRSMapEd_PlayAgentPort();
            char port_file[AGENT_OP_TEXT];
            snprintf(port_file, sizeof(port_file), "%s", ToriRSMapEd_PlayAgentPortFile());
            /* Started by the session's editor server in its own process: its
             * session.json says the play client's port. */
            if( !port_file[0] )
            {
                struct EditorHost_World world;
                if( Editor_HostMapEdWorld(&App_MapEditor(app)->session->host, &world) && world.session_dir[0] )
                    agent_session_play(world.session_dir, &port, port_file, sizeof(port_file));
            }
            AgentJsonW_Key(out, "play");
            AgentJsonW_ObjBegin(out);
            AgentJsonW_KStr(out, "state", ToriRSMapEd_PlayStateName(live->play_state));
            AgentJsonW_KInt(out, "pid", live->play_pid);
            if( live->play_account[0] )
                AgentJsonW_KStr(out, "account", live->play_account);
            if( live->play_state == TORIRSMAPED_PLAY_EXITED )
                AgentJsonW_KInt(out, "exit", live->play_exit);
            if( live->play_message[0] )
                AgentJsonW_KStr(out, "message", live->play_message);
            if( port > 0 )
                AgentJsonW_KInt(out, "port", port);
            if( port_file[0] )
                AgentJsonW_KStr(out, "port_file", port_file);
            AgentJsonW_ObjEnd(out);
        }
    }
    else
        AgentJsonW_KStr(out, "run", "idle");
    /* The ports the session's servers listen on: a script that wants to
     * connect something of its own reads them here. */
    if( Editor_HostIsMapEd(&App_MapEditor(app)->session->host) )
    {
        /* The session's ports, as its editor server said them (FACT_WORLD's
         * session fields, docs/MAPED_SESSIONS.md); an embedded server's live
         * binding otherwise. */
        struct EditorHost_World world;
        struct ToriRSMapEd* const embedded = Editor_HostMapEdEmbedServer(&App_MapEditor(app)->session->host);
        int ports[3];
        if( Editor_HostMapEdWorld(&App_MapEditor(app)->session->host, &world) && world.game_port > 0 )
        {
            AgentJsonW_Key(out, "session");
            AgentJsonW_ObjBegin(out);
            AgentJsonW_KStr(out, "dir", world.session_dir);
            AgentJsonW_KBool(out, "read_only", world.read_only);
            AgentJsonW_ObjEnd(out);
            AgentJsonW_Key(out, "ports");
            AgentJsonW_ObjBegin(out);
            AgentJsonW_KInt(out, "game", world.game_port);
            AgentJsonW_KInt(out, "js5", world.js5_port);
            AgentJsonW_KInt(out, "io", world.io_port);
            AgentJsonW_KInt(out, "debug", world.debug_port);
            AgentJsonW_ObjEnd(out);
        }
        else if( embedded && ToriRSMapEd_BoundPorts(embedded, ports) )
        {
            AgentJsonW_Key(out, "ports");
            AgentJsonW_ObjBegin(out);
            AgentJsonW_KInt(out, "game", ports[0]);
            AgentJsonW_KInt(out, "js5", ports[1]);
            AgentJsonW_KInt(out, "io", ports[2]);
            AgentJsonW_ObjEnd(out);
        }
    }
    AgentJsonW_KInt(out, "console_cursor", eui->console_serial);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- actions, action -------------------------------------------------------------------- */

/** The EDITOR_HK_CTX_* mask live now: what the App's key dispatcher resolved
 *  the keys in on its last frame; G alone before it has run. */
static unsigned
agent_live_contexts(const struct EditorUi* eui)
{
    return (eui->hotkey_contexts_valid ? eui->hotkey_contexts : 0u) | EDITOR_HK_CTX_G;
}

static enum AgentVerbResult
verb_actions(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentJsonWriter* out;
    const char* text = NULL;
    unsigned contexts;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgString(ctx, "text", &text) < 0 )
        return AGENT_VERB_DONE;
    contexts = agent_live_contexts(eui);

    out = Agent_ReplyBegin(ctx);
    AgentJsonW_Key(out, "actions");
    AgentJsonW_ArrBegin(out);
    for( int a = 0; a < EDITOR_HK_COUNT; a++ )
    {
        const struct Editor_HotkeyActionInfo* info = Editor_HotkeyInfo((enum Editor_HotkeyAction)a);

        if( text && !strstr(info->id, text) && !strstr(info->name, text) && !strstr(info->group, text) )
            continue;
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "id", info->id);
        AgentJsonW_KStr(out, "group", info->group);
        AgentJsonW_KStr(out, "name", info->name);
        /* In the `key` verb's own spelling ("ctrl+s"), so a chord read here
         * can be pressed there. */
        AgentJsonW_Key(out, "chords");
        AgentJsonW_ArrBegin(out);
        for( int c = 0; c < EDITOR_HK_CHORDS; c++ )
        {
            char chord[48];
            Editor_ChordFormat(eui->hotkeys.bind[a].chord[c], chord, (int)sizeof(chord));
            if( chord[0] )
                AgentJsonW_Str(out, chord);
        }
        AgentJsonW_ArrEnd(out);
        /* Its chord would fire now: a context it lives in is live (a loc is
         * selected, the pointer is over the World, ...). `action` runs it
         * whatever this says, as the command palette does. */
        AgentJsonW_KBool(out, "enabled", (info->contexts & contexts) != 0);
        /* A held action is a key held over the World (the camera's flight,
         * the click accelerators): `key` down / up, not `action`. */
        if( info->kind == EDITOR_HK_HELD )
            AgentJsonW_KBool(out, "held", 1);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

static int
action_step(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    struct AgentJsonWriter* out;
    const struct Editor_HotkeyActionInfo* info;

    if( ctx->frame < op->until_frame )
        return 0;
    if( !eui )
    {
        Agent_ReplyError(ctx, "the editor closed while the action ran");
        return 1;
    }
    info = Editor_HotkeyInfo((enum Editor_HotkeyAction)op->ints[0]);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "action", info->id);
    AgentJsonW_KStr(out, "name", info->name);
    /* Who ran it: the editor's panels at once, or the app a frame later (the
     * ones that need the world under the pointer). */
    AgentJsonW_KStr(out, "by", op->ints[2] ? "app" : "editor");
    /* What it said: a refusal is a sentence in the status bar and the
     * console ("Place refused: ..."), never silence. */
    AgentJsonW_KStr(out, "status", Editor_UiStatusText(eui));
    agent_write_console_since(out, eui, op->ints[1]);
    AgentJsonW_KInt(out, "console_cursor", eui->console_serial);
    Agent_ReplyEnd(ctx);
    return 1;
}

static enum AgentVerbResult
verb_action(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentOp* op;
    const struct Editor_HotkeyActionInfo* info;
    const struct Editor_CmdPalList* list;
    const char* id = NULL;
    int action;
    int row = -1;
    int serial;
    int app_bound = 0;

    if( !eui )
        return AGENT_VERB_DONE;
    /* "action", not "id": a request's "id" is the protocol's own. */
    if( !Agent_NeedString(ctx, "action", &id) )
        return AGENT_VERB_DONE;
    action = Editor_HotkeyFind(id);
    if( action < 0 )
    {
        Agent_ReplyError(ctx, "there is no action \"%s\": actions lists their ids", id);
        return AGENT_VERB_DONE;
    }
    info = Editor_HotkeyInfo((enum Editor_HotkeyAction)action);
    if( info->kind == EDITOR_HK_HELD )
    {
        Agent_ReplyError(ctx, "\"%s\" is a held action (%s): hold its chord with key's \"down\" and \"up\" instead", id,
            info->name);
        return AGENT_VERB_DONE;
    }
    if( !App_MapEditor(ctx->app)->editor_panel.visible )
    {
        Agent_ReplyError(ctx, "the editor's panels are closed, and its actions run only while they are open: open "
                              "them with the map editor's toggle key first");
        return AGENT_VERB_DONE;
    }
    serial = eui->console_serial;

    /*
     * As the command palette's row runs an action, which is the one existing
     * way to run one by name: where the menu bar does (Editor_HotkeyRun), and
     * when that answers 0 -- only the App can perform it: the camera, the
     * eyedroppers, Paste at the hovered tile -- left for the App's key
     * dispatcher to take on its next frame
     * (Editor_CmdPalette_TakePendingAction -> app_hk_run).
     *
     * The palette holds that queue and gives no way in but its row, so an
     * App-bound action goes through the row itself: the palette is opened,
     * searched for the action's id and its row run, all within this call, so
     * it is never drawn. Only those few pay for the search (the palette asks
     * the catalog about what was typed, as it does for a person).
     */
    if( !Editor_HotkeyRun(eui, (enum Editor_HotkeyAction)action) )
    {
        app_bound = 1;
        if( !Editor_CmdPalette_Open(eui) )
        {
            Agent_ReplyError(ctx, "this window has no command palette to run \"%s\" through", id);
            return AGENT_VERB_DONE;
        }
        Editor_CmdPalette_SetQuery(eui, info->id);
        list = Editor_CmdPalette_List(eui);
        for( int r = 0; list && r < list->row_count && row < 0; r++ )
            if( list->row_kind[r] == EDITOR_CMDPAL_ROW_ITEM && list->items[list->row_item[r]].kind == EDITOR_CMDPAL_KIND_ACTION
                && list->items[list->row_item[r]].target == action )
                row = r;
        if( row < 0 )
        {
            Editor_CmdPalette_Close(eui);
            Agent_ReplyError(ctx, "the command palette does not offer \"%s\", so it cannot be run by name: press its "
                                  "chord with key instead",
                id);
            return AGENT_VERB_DONE;
        }
        (void)Editor_CmdPalette_RunRow(eui, row);
    }
    RedrawRequest_Raise(&ctx->app->redraw_request);

    /* Two frames: the one the App takes an App-bound action on, and the one
     * that draws what it did. */
    op = Agent_OpArm(ctx, action_step, 0);
    op->ints[0] = action;
    op->ints[1] = serial;
    op->ints[2] = app_bound;
    op->until_frame = ctx->frame + 2;
    return AGENT_VERB_PENDING;
}

/* ---- the World by tile ------------------------------------------------------------------- */

enum AgentTileSight
{
    AGENT_TILE_VISIBLE = 0,
    /** Not in the loaded scene at all. */
    AGENT_TILE_NOT_LOADED,
    /** Behind the camera, or there is no world view this frame. */
    AGENT_TILE_BEHIND,
    /** Projects outside the World panel's body. */
    AGENT_TILE_OFF_VIEW,
    /** Inside it, under a panel drawn over the World. */
    AGENT_TILE_COVERED,
    /** On the loaded scene's first row or column, which the overlay
     *  projection does not place. */
    AGENT_TILE_SCENE_EDGE,
};

static const char*
agent_tile_sight_name(enum AgentTileSight sight)
{
    static const char* const k_names[] = { "visible",  "not_loaded", "behind_camera",
                                           "off_view", "covered",    "scene_edge" };
    return k_names[sight];
}

/** The same, as the end of "it is ...". */
static const char*
agent_tile_sight_words(enum AgentTileSight sight)
{
    static const char* const k_words[] = {
        "visible",
        "not in the loaded scene",
        "behind the camera",
        "outside the World view",
        "under a panel drawn over the World",
        "on the loaded scene's edge row, where nothing is placed on screen",
    };
    return k_words[sight];
}

/**
 * Where ABSOLUTE tile (x, z) of `level` is on the surface: its centre on that
 * level's ground, through the frame's camera into the World's viewport --
 * app_world_project_at's arithmetic (the App's overlays, ghosts and gizmo),
 * from its public parts. `eui` NULL is a game window: its World view is the
 * 3D viewport the frame was emitted into. `height` lifts the point that many
 * fine units (128 a tile) above the ground: the body of a loc whose foot is
 * behind something.
 */
static enum AgentTileSight
agent_tile_project(
    struct AgentCtx* ctx,
    struct EditorUi* eui,
    int x,
    int z,
    int level,
    int height,
    int* out_x,
    int* out_y)
{
    struct App* app = ctx->app;
    struct EditorUiRect world;
    int shown;
    int scene_x;
    int scene_z;
    int fine_x;
    int fine_z;

    *out_x = 0;
    *out_y = 0;
    if( eui )
    {
        world = Editor_UiWorldRect(eui);
        shown = Editor_UiWorldShown(eui);
    }
    else
    {
        world.x = app->world_views.emit_desc.x;
        world.y = app->world_views.emit_desc.y;
        world.w = app->world_views.emit_desc.w;
        world.h = app->world_views.emit_desc.h;
        shown = world.w > 0 && world.h > 0;
    }
    if( !app->world )
        return AGENT_TILE_NOT_LOADED;
    scene_x = x - app->world->_base_tile_x;
    scene_z = z - app->world->_base_tile_z;
    if( scene_x < 0 || scene_z < 0 || scene_x >= app->world->_scene_size || scene_z >= app->world->_scene_size )
        return AGENT_TILE_NOT_LOADED;
    fine_x = scene_x * 128 + 64;
    fine_z = scene_z * 128 + 64;
    /* The overlay projection refuses the scene's first row and column, and
     * keeps the reference's near plane at 50 (app_world_project_at). */
    if( fine_x < 128 || fine_z < 128 )
        return AGENT_TILE_SCENE_EDGE;
    if( !app->world_views.emit_valid || !app->world_views.frame )
        return AGENT_TILE_BEHIND;
    struct WorldPictureCamera eye;
    App_WorldPictureCamera(app, &eye);
    if( !ToriRS_WorldProjectPoint(&eye.camera, &eye.pos,
            app->world_views.emit_desc.x, app->world_views.emit_desc.y, app->world_views.emit_desc.w, app->world_views.emit_desc.h, 50, fine_x,
            /* The scene's y grows downward: above the ground is less. */
            World_HeightAt(app->world, fine_x, fine_z, level) - height, fine_z, out_x, out_y) )
        return AGENT_TILE_BEHIND;
    if( !shown || *out_x < world.x || *out_y < world.y || *out_x >= world.x + world.w
        || *out_y >= world.y + world.h )
        return AGENT_TILE_OFF_VIEW;
    /* The game's interfaces too (the play client's chat box and side panel
     * lie over its 3D view); in the editor that is its windows alone. */
    if( App_PointerOwnedByUi(app, *out_x, *out_y) )
        return AGENT_TILE_COVERED;
    return AGENT_TILE_VISIBLE;
}

/** x, z and the optional level of a tile request: 1, or 0 with the error
 *  written. With no level given: the editor's edit level, or in a game
 *  window (`eui` NULL) the plane the local player stands on. */
static int
agent_arg_tile(
    struct AgentCtx* ctx,
    const struct EditorUi* eui,
    int* out_x,
    int* out_z,
    int* out_level)
{
    if( eui )
        *out_level = agent_edit_level(eui);
    else
    {
        int tiles[8];
        *out_level = 0;
        if( App_LocalPlayerTiles(ctx->app, &tiles[0], &tiles[1], out_level, &tiles[2], &tiles[3], &tiles[4],
                &tiles[5], &tiles[6], &tiles[7]) )
            *out_level &= 3;
    }
    if( !Agent_NeedInt(ctx, "x", out_x) || !Agent_NeedInt(ctx, "z", out_z) )
        return 0;
    if( Agent_ArgInt(ctx, "level", out_level) < 0 )
        return 0;
    if( *out_level < 0 || *out_level > 3 )
    {
        Agent_ReplyError(ctx, "\"level\" is 0..3, not %d", *out_level);
        return 0;
    }
    return 1;
}

static void
agent_reply_not_loaded(
    struct AgentCtx* ctx,
    int x,
    int z)
{
    struct App const* app = ctx->app;

    if( !app->world )
        Agent_ReplyError(ctx, "no square is open, so tile %d,%d is nowhere on screen: open m%d_%d first", x, z, x / 64,
            z / 64);
    else if( !App_MapEditor(app) )
        /* A game window loads the scene around its player. */
        Agent_ReplyError(ctx, "tile %d,%d is not in the loaded scene (tiles %d,%d to %d,%d): move the player nearer "
                              "first (chat \"::tele ...\", or the editor's Place player)",
            x, z, app->world->_base_tile_x, app->world->_base_tile_z,
            app->world->_base_tile_x + app->world->_scene_size - 1,
            app->world->_base_tile_z + app->world->_scene_size - 1);
    else
        Agent_ReplyError(ctx, "tile %d,%d is not in the loaded scene (tiles %d,%d to %d,%d): open its square m%d_%d "
                              "first",
            x, z, app->world->_base_tile_x, app->world->_base_tile_z,
            app->world->_base_tile_x + app->world->_scene_size - 1,
            app->world->_base_tile_z + app->world->_scene_size - 1, x / 64, z / 64);
}

static enum AgentVerbResult
verb_tile_to_screen(struct AgentCtx* ctx)
{
    /* An editor window's World panel, or a game window's 3D view: a tester
     * driving the play client needs the point of a loc's tile as much as
     * the editor's driver does. */
    struct EditorUi* eui = App_MapEditor(ctx->app) ? Agent_NeedEditor(ctx) : NULL;
    struct AgentJsonWriter* out;
    enum AgentTileSight sight;
    int x = 0;
    int z = 0;
    int level = 0;
    int height = 0;
    int px;
    int py;

    if( (App_MapEditor(ctx->app) && !eui) || !agent_arg_tile(ctx, eui, &x, &z, &level) )
        return AGENT_VERB_DONE;
    if( Agent_ArgInt(ctx, "height", &height) < 0 )
        return AGENT_VERB_DONE;
    if( height < 0 || height > 4096 )
    {
        Agent_ReplyError(ctx, "\"height\" is 0..4096 fine units above the tile's ground (128 a tile), not %d", height);
        return AGENT_VERB_DONE;
    }
    sight = agent_tile_project(ctx, eui, x, z, level, height, &px, &py);
    if( sight == AGENT_TILE_NOT_LOADED )
    {
        agent_reply_not_loaded(ctx, x, z);
        return AGENT_VERB_DONE;
    }
    out = Agent_ReplyBegin(ctx);
    /* No point for a tile the projection cannot place: it has none. */
    if( sight != AGENT_TILE_BEHIND && sight != AGENT_TILE_SCENE_EDGE )
    {
        AgentJsonW_KInt(out, "x", px);
        AgentJsonW_KInt(out, "y", py);
    }
    AgentJsonW_KBool(out, "visible", sight == AGENT_TILE_VISIBLE);
    if( sight != AGENT_TILE_VISIBLE )
        AgentJsonW_KStr(out, "why", agent_tile_sight_name(sight));
    AgentJsonW_KInt(out, "level", level);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/** 1 when (x, y) is a point of the World the pointer can rest on; else 0 with
 *  the error written. */
static int
agent_need_world_point(
    struct AgentCtx* ctx,
    struct EditorUi* eui,
    int x,
    int y)
{
    struct EditorUiRect const world = Editor_UiWorldRect(eui);

    if( !Agent_NeedOnSurface(ctx, x, y) )
        return 0;
    if( !Editor_UiWorldShown(eui) || world.w <= 0 )
    {
        Agent_ReplyError(ctx, "the World panel is closed, so no point of the surface is a tile: open it (action "
                              "view.world)");
        return 0;
    }
    if( x < world.x || y < world.y || x >= world.x + world.w || y >= world.y + world.h )
    {
        Agent_ReplyError(ctx, "(%d, %d) is outside the World view, which is [%d, %d, %d, %d]", x, y, world.x, world.y,
            world.w, world.h);
        return 0;
    }
    if( App_ChromePointerOwned(ctx->app, x, y) )
    {
        Agent_ReplyError(ctx, "(%d, %d) is under a panel drawn over the World, so the pointer there is on the panel",
            x, y);
        return 0;
    }
    return 1;
}

/** Frames between parking the pointer and reading the hover: the frame that
 *  takes the move, the frame that renders the pick at it, and one to spare. */
#define AGENT_HOVER_FRAMES 3
/** More frames world_click gives the hover to become the tile it aimed at
 *  before it refuses the click. */
#define AGENT_HOVER_WAIT_FRAMES 8

static void
screen_to_tile_finish(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    struct AgentJsonWriter* out;
    int tile[3];

    if( !eui || !eui->app_services.hover_tile
        || !eui->app_services.hover_tile(eui->app_services.user_data, &tile[0], &tile[1], &tile[2]) )
    {
        Agent_ReplyError(ctx, "no tile is under (%d, %d): the view shows nothing there (the sky, or ground no open "
                              "square holds)",
            op->ints[0], op->ints[1]);
        return;
    }
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KInt(out, "x", tile[0]);
    AgentJsonW_KInt(out, "z", tile[1]);
    /* The level the next edit there goes to. */
    AgentJsonW_KInt(out, "level", tile[2]);
    Agent_ReplyEnd(ctx);
}

static enum AgentVerbResult
verb_screen_to_tile(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentOp* op;
    int x = 0;
    int y = 0;

    if( !eui || !Agent_NeedInt(ctx, "x", &x) || !Agent_NeedInt(ctx, "y", &y) )
        return AGENT_VERB_DONE;
    if( !agent_need_world_point(ctx, eui, x, y) )
        return AGENT_VERB_DONE;
    /* The editor's own hover is the answer: the pick the frame stamps at the
     * pointer, on the pinned plane when a level is pinned. So the pointer
     * goes there, as a person's would to read the status bar. */
    op = Agent_ScriptArm(ctx, NULL, screen_to_tile_finish);
    op->ints[0] = x;
    op->ints[1] = y;
    Agent_ScriptMove(op, x, y);
    Agent_ScriptFrames(op, AGENT_HOVER_FRAMES);
    return AGENT_VERB_PENDING;
}

/** Slots of AgentOp.ints for world_click. */
enum
{
    WC_X = 0,
    WC_Z,
    WC_LEVEL,
    WC_PX,
    WC_PY,
    WC_FORCE,
    WC_SERIAL,
};

static int
world_click_check(
    struct AgentCtx* ctx,
    struct AgentOp* op,
    int value)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    int tile[3];

    (void)value;
    if( !eui )
    {
        Agent_ReplyError(ctx, "the editor closed before the click");
        return 0;
    }
    if( op->ints[WC_FORCE] )
        return 1;
    if( eui->app_services.hover_tile
        && eui->app_services.hover_tile(eui->app_services.user_data, &tile[0], &tile[1], &tile[2])
        && tile[0] == op->ints[WC_X] && tile[1] == op->ints[WC_Z] && tile[2] == op->ints[WC_LEVEL] )
        return 1;
    /* The hover is the pick of the last frame that RENDERED with the pointer
     * there: a client busy loading may take a few more frames to draw one. */
    if( op->phase < AGENT_HOVER_WAIT_FRAMES )
    {
        op->phase++;
        RedrawRequest_Raise(&ctx->app->redraw_request);
        return 2;
    }
    if( !eui->app_services.hover_tile
        || !eui->app_services.hover_tile(eui->app_services.user_data, &tile[0], &tile[1], &tile[2]) )
    {
        Agent_ReplyError(ctx,
            "tile %d,%d was not clicked: with the pointer on it at (%d, %d) the editor hovers no tile there (a "
            "panel, the menu, or nothing drawn); \"force\": true clicks the point anyway",
            op->ints[WC_X], op->ints[WC_Z], op->ints[WC_PX], op->ints[WC_PY]);
        return 0;
    }
    Agent_ReplyError(ctx,
        "tile %d,%d level %d was not clicked: the pointer at its point (%d, %d) is on tile %d,%d level %d -- "
        "something nearer the camera is in front, or the edit level is another; pin the level (action level.pin%d), "
        "move the camera, or pass \"force\": true to click the point anyway",
        op->ints[WC_X], op->ints[WC_Z], op->ints[WC_LEVEL], op->ints[WC_PX], op->ints[WC_PY], tile[0], tile[1],
        tile[2], op->ints[WC_LEVEL]);
    return 0;
}

static void
world_click_finish(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    struct AgentJsonWriter* out = Agent_ReplyBegin(ctx);
    int const tile[3] = { op->ints[WC_X], op->ints[WC_Z], op->ints[WC_LEVEL] };

    AgentJsonW_KInts(out, "tile", tile, 3);
    AgentJsonW_KInt(out, "x", op->ints[WC_PX]);
    AgentJsonW_KInt(out, "y", op->ints[WC_PY]);
    if( eui )
    {
        /* What the click did, in the editor's own words. */
        AgentJsonW_KStr(out, "status", Editor_UiStatusText(eui));
        agent_write_console_since(out, eui, op->ints[WC_SERIAL]);
        AgentJsonW_KInt(out, "locs_selected", eui->tools.loc_count);
    }
    /* A right click opens the menu: ui lists its rows, ui_click presses one. */
    if( ctx->app->world_views.frame && ctx->app->world_views.frame->minimenu && ctx->app->world_views.frame->minimenu->visible )
        AgentJsonW_KBool(out, "minimenu", 1);
    Agent_ReplyEnd(ctx);
}

static enum AgentVerbResult
verb_world_click(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentOp* op;
    enum AgentTileSight sight;
    unsigned mods = 0;
    int button = TORIRSM_LEFT;
    int force = 0;
    int x = 0;
    int z = 0;
    int level = 0;
    int px;
    int py;

    if( !eui || !agent_arg_tile(ctx, eui, &x, &z, &level) )
        return AGENT_VERB_DONE;
    if( Agent_ArgButton(ctx, &button) < 0 || Agent_ArgMods(ctx, &mods) < 0 || Agent_ArgBool(ctx, "force", &force) < 0 )
        return AGENT_VERB_DONE;
    sight = agent_tile_project(ctx, eui, x, z, level, 0, &px, &py);
    if( sight == AGENT_TILE_NOT_LOADED )
    {
        agent_reply_not_loaded(ctx, x, z);
        return AGENT_VERB_DONE;
    }
    if( sight != AGENT_TILE_VISIBLE )
    {
        Agent_ReplyError(ctx, "tile %d,%d level %d cannot be clicked: it is %s; move the camera to it first (camera "
                              "x z)",
            x, z, level, agent_tile_sight_words(sight));
        return AGENT_VERB_DONE;
    }

    op = Agent_ScriptArm(ctx, world_click_check, world_click_finish);
    op->ints[WC_X] = x;
    op->ints[WC_Z] = z;
    op->ints[WC_LEVEL] = level;
    op->ints[WC_PX] = px;
    op->ints[WC_PY] = py;
    op->ints[WC_FORCE] = force;
    op->ints[WC_SERIAL] = eui->console_serial;
    Agent_ScriptModsDown(ctx, op, mods);
    Agent_ScriptMove(op, px, py);
    Agent_ScriptFrames(op, AGENT_HOVER_FRAMES);
    /* The press goes down only on the tile that was asked for. */
    Agent_ScriptCall(op, 0);
    Agent_ScriptDown(op, button, px, py);
    Agent_ScriptFrames(op, 1);
    Agent_ScriptUp(op, button, px, py);
    Agent_ScriptModsUp(ctx, op, mods);
    return AGENT_VERB_PENDING;
}

/* ---- camera ------------------------------------------------------------------------------ */

static enum AgentVerbResult
verb_camera(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentJsonWriter* out;
    struct EditorViewCamera camera;
    int x = 0;
    int z = 0;
    int level;
    int yaw = 0;
    int pitch = 0;
    int zoom = 0;
    int has_x;
    int has_z;
    int has_level;
    int has_yaw;
    int has_pitch;
    int has_zoom;
    int have_pose;

    if( !eui )
        return AGENT_VERB_DONE;
    level = agent_edit_level(eui);
    has_x = Agent_ArgInt(ctx, "x", &x);
    if( has_x < 0 )
        return AGENT_VERB_DONE;
    has_z = Agent_ArgInt(ctx, "z", &z);
    if( has_z < 0 )
        return AGENT_VERB_DONE;
    has_level = Agent_ArgInt(ctx, "level", &level);
    if( has_level < 0 )
        return AGENT_VERB_DONE;
    has_yaw = Agent_ArgInt(ctx, "yaw", &yaw);
    if( has_yaw < 0 )
        return AGENT_VERB_DONE;
    has_pitch = Agent_ArgInt(ctx, "pitch", &pitch);
    if( has_pitch < 0 )
        return AGENT_VERB_DONE;
    has_zoom = Agent_ArgInt(ctx, "zoom", &zoom);
    if( has_zoom < 0 )
        return AGENT_VERB_DONE;
    if( level < 0 || level > 3 )
    {
        Agent_ReplyError(ctx, "\"level\" is 0..3, not %d", level);
        return AGENT_VERB_DONE;
    }
    if( has_x != has_z )
    {
        Agent_ReplyError(ctx, "the tile to look at is \"x\" and \"z\" together");
        return AGENT_VERB_DONE;
    }
    if( has_zoom && (zoom < 64 || zoom > 100000) )
    {
        Agent_ReplyError(ctx, "\"zoom\" is the eye's distance in fine units (128 a tile), 64..100000, not %d", zoom);
        return AGENT_VERB_DONE;
    }
    if( !eui->app_services.world_camera || !eui->app_services.world_camera_set )
    {
        Agent_ReplyError(ctx, "this window has no world camera");
        return AGENT_VERB_DONE;
    }

    have_pose = agent_camera_read(eui, level, &camera);
    if( has_x || has_level || has_yaw || has_pitch || has_zoom )
    {
        /* A camera that cannot be read (no eye in the scene yet) still has
         * somewhere to go when the tile is given: the level photograph's
         * defaults (TORIRS_EDITOR_LEVEL, app_map_editor.c). */
        if( !have_pose )
        {
            if( !has_x )
            {
                Agent_ReplyError(ctx, "the camera is not over the loaded scene, so there is no pose to change: give "
                                      "the tile to look at (\"x\" and \"z\")");
                return AGENT_VERB_DONE;
            }
            memset(&camera, 0, sizeof(camera));
            camera.pitch = 400;
            camera.zoom = 1800;
        }
        if( has_x )
        {
            camera.x = x * 128 + 64;
            camera.z = z * 128 + 64;
        }
        camera.level = level;
        if( has_yaw )
            camera.yaw = yaw & 0x7ff;
        if( has_pitch )
            camera.pitch = pitch;
        if( has_zoom )
            camera.zoom = zoom;
        if( !eui->app_services.world_camera_set(eui->app_services.user_data, &camera) )
        {
            agent_reply_not_loaded(ctx, camera.x / 128, camera.z / 128);
            return AGENT_VERB_DONE;
        }
        RedrawRequest_Raise(&ctx->app->redraw_request);
        /* As it landed: the pitch is clamped to what the view allows. */
        have_pose = agent_camera_read(eui, level, &camera);
    }
    if( !have_pose )
    {
        Agent_ReplyError(ctx, "the camera is not over the loaded scene (no square is open, or the eye is outside "
                              "it): open a square, or set \"x\" and \"z\"");
        return AGENT_VERB_DONE;
    }
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_Key(out, "camera");
    agent_write_camera(out, &camera);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/**
 * The Preview panel's model camera, as data: where the well is on the
 * surface (so a drag or a wheel can be aimed at it) and the pose the next
 * render draws -- what a middle-drag, the wheel or a double middle-click
 * changed. Read-only: the pose is moved by the pointer, as a person moves it.
 */
static enum AgentVerbResult
verb_preview_view(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentJsonWriter* out;
    struct EditorPreviewCamera const* camera;
    int view;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !ctx->app->dev_overlay )
    {
        Agent_ReplyError(ctx, "this window draws no chrome, so it has no Preview");
        return AGENT_VERB_DONE;
    }
    camera = &ctx->app->dev_overlay->preview_camera;
    view = Editor_Preview_ModelView(eui);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KBool(out, "open", view >= 0);
    if( view >= 0 )
    {
        struct ToriRSChromeWidget const* w = &eui->chrome->widgets[view];
        int const middle[2] = { w->x + w->w / 2, w->y + w->h / 2 };
        AgentJsonW_KRect(out, "well", w->x, w->y, w->w, w->h);
        AgentJsonW_KInts(out, "middle", middle, 2);
        AgentJsonW_KBool(out, "pictured", w->view_scene_id != 0);
    }
    AgentJsonW_KInt(out, "yaw", camera->yaw);
    /* Signed, as the clamp reads it: + looks down on the model. */
    AgentJsonW_KInt(out, "pitch", camera->pitch >= 1024 ? camera->pitch - 2048 : camera->pitch);
    AgentJsonW_KInt(out, "zoom", camera->zoom);
    {
        int const pan[2] = { camera->pan_x, camera->pan_y };
        AgentJsonW_KInts(out, "pan", pan, 2);
    }
    AgentJsonW_KBool(out, "fit_pending", camera->fit_pending);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- the shared view state and the collision inspector (package V) ------------------------ */

static void
agent_write_view_state(
    struct AgentJsonWriter* out,
    struct App* app,
    const struct EditorViewStateLink* link)
{
    const struct EditorViewState* st = &link->state;
    int footprint[4] = { st->footprint_x0, st->footprint_z0, st->footprint_x1, st->footprint_z1 };
    int focus[2] = { st->focus_x, st->focus_z };

    AgentJsonW_KInts(out, "focus", focus, 2);
    AgentJsonW_KInts(out, "footprint_chunks", footprint, 4);
    AgentJsonW_KInt(out, "active_level", st->active_level);
    AgentJsonW_KStr(out, "level_mode", EditorViewState_LevelModeName(st->level_mode));
    AgentJsonW_KStr(out, "roof_mode", EditorViewState_RoofModeName(st->roof_mode));
    AgentJsonW_KInt(out, "layer_bits", (long long)st->layers);
    AgentJsonW_Key(out, "layers");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < EDITOR_VIEW_STATE_LAYER_COUNT; i++ )
        if( st->layers & (1u << i) )
            AgentJsonW_Str(out, EditorViewState_LayerName(i));
    AgentJsonW_ArrEnd(out);
    AgentJsonW_KBool(out, "follow", st->follow);
    AgentJsonW_KBool(out, "grouped", link->grouped);
    AgentJsonW_KInt(out, "serial", link->serial);
    AgentJsonW_KInt(out, "publishes", link->publishes);
    AgentJsonW_KInt(out, "adopted", link->adopted);
    AgentJsonW_KInt(out, "roof_top", App_MapEditorViewRoofTop(app));
    AgentJsonW_KInt(out, "level_mask", App_MapEditorViewMask(app));
}

static enum AgentVerbResult
verb_view(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct EditorViewStateLink* link;
    struct EditorViewState next;
    struct AgentJsonWriter* out;
    const char* text = NULL;
    int value;
    int got;

    if( !eui )
        return AGENT_VERB_DONE;
    link = App_MapEditorViewLink(ctx->app);
    if( !link )
    {
        Agent_ReplyError(ctx, "this window has no editor session");
        return AGENT_VERB_DONE;
    }
    next = link->state;
    if( (got = Agent_ArgString(ctx, "level_mode", &text)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
    {
        value = EditorViewState_LevelModeByName(text);
        if( value < 0 )
        {
            Agent_ReplyError(ctx, "\"level_mode\" is all, active_only, active_and_below or as_in_game, not %s", text);
            return AGENT_VERB_DONE;
        }
        next.level_mode = value;
    }
    if( (got = Agent_ArgString(ctx, "roof_mode", &text)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
    {
        value = EditorViewState_RoofModeByName(text);
        if( value < 0 )
        {
            Agent_ReplyError(ctx, "\"roof_mode\" is shown, hidden_above or as_in_game, not %s", text);
            return AGENT_VERB_DONE;
        }
        next.roof_mode = value;
    }
    if( (got = Agent_ArgInt(ctx, "active_level", &value)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
    {
        if( value < 0 || value > 3 )
        {
            Agent_ReplyError(ctx, "\"active_level\" is 0..3, not %d", value);
            return AGENT_VERB_DONE;
        }
        next.active_level = value;
    }
    if( (got = Agent_ArgString(ctx, "layer", &text)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
    {
        uint32_t const bit = EditorViewState_LayerByName(text);
        int on = -1;
        if( !bit )
        {
            Agent_ReplyError(ctx, "\"layer\" names no layer: %s (terrain, locs, npcs, objs, collision, tile_grid, "
                                  "chunk_grid, coll_walk_walls, coll_walk_locs, coll_walk_floor, coll_proj_walls, "
                                  "coll_proj_locs, coll_sight, coll_tile_flags)",
                text);
            return AGENT_VERB_DONE;
        }
        if( Agent_ArgBool(ctx, "on", &on) < 0 )
            return AGENT_VERB_DONE;
        if( on < 0 )
            next.layers ^= bit;
        else if( on )
            next.layers |= bit;
        else
            next.layers &= ~bit;
    }
    {
        /* A window of squares to open beside what is open (x0,z0,x1,z1,
         * square numbers): the loaded window the footprint and the
         * collision rasters cover. */
        int box[4];
        int const have = Agent_ArgInts(ctx, "open_squares", box, 4);
        if( have < 0 )
            return AGENT_VERB_DONE;
        if( have )
        {
            if( box[2] < box[0] || box[3] < box[1] || box[2] - box[0] > 3 || box[3] - box[1] > 3 )
            {
                Agent_ReplyError(ctx, "\"open_squares\" is x0,z0,x1,z1 spanning at most 4x4 squares");
                return AGENT_VERB_DONE;
            }
            for( int mx = box[0]; mx <= box[2]; mx++ )
                for( int mz = box[1]; mz <= box[3]; mz++ )
                    Editor_UiOpenSquare(eui, mx, mz, "", -1, 1);
        }
    }
    if( (got = Agent_ArgBool(ctx, "grouped", &value)) < 0 )
        return AGENT_VERB_DONE;
    /* Through the one writer, as a menu row would. */
    (void)EditorViewStateLink_Set(link, &next);
    if( got )
        EditorViewStateLink_SetGrouped(link, value);
    out = Agent_ReplyBegin(ctx);
    agent_write_view_state(out, ctx->app, link);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

static enum AgentVerbResult
verb_collision(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct App* app = ctx->app;
    struct EditorCollInspect inspect;
    struct EditorViewStateLink* link;
    struct AgentJsonWriter* out;
    const struct AppCollOverlayStats* stats;
    const char* action = NULL;
    char message[192] = "";
    int done = -1;
    int index = 0;
    int x = 0;
    int z = 0;
    int level = 0;
    int want_candidates = 0;
    int got;

    if( !eui )
        return AGENT_VERB_DONE;
    link = App_MapEditorViewLink(app);
    if( !link )
    {
        Agent_ReplyError(ctx, "this window has no editor session");
        return AGENT_VERB_DONE;
    }
    if( !Agent_NeedInt(ctx, "x", &x) || !Agent_NeedInt(ctx, "z", &z) )
        return AGENT_VERB_DONE;
    level = link->state.active_level;
    if( Agent_ArgInt(ctx, "level", &level) < 0 || Agent_ArgInt(ctx, "index", &index) < 0
        || Agent_ArgBool(ctx, "candidates", &want_candidates) < 0 )
        return AGENT_VERB_DONE;
    if( level < 0 || level > 3 )
    {
        Agent_ReplyError(ctx, "\"level\" is 0..3, not %d", level);
        return AGENT_VERB_DONE;
    }
    if( (got = Agent_ArgString(ctx, "action", &action)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
    {
        int kind = -1;
        if( strcmp(action, "toggle_block") == 0 )
            kind = 0;
        else if( strcmp(action, "select_loc") == 0 )
            kind = 1;
        else if( strcmp(action, "open_record") == 0 )
            kind = 2;
        if( kind < 0 )
        {
            Agent_ReplyError(ctx, "\"action\" is toggle_block, select_loc or open_record, not %s", action);
            return AGENT_VERB_DONE;
        }
        done = App_MapEditorCollisionAction(app, kind, x, z, level, index, message, sizeof(message));
    }
    if( !App_MapEditorCollisionInspect(app, x, z, level, &inspect) )
    {
        agent_reply_not_loaded(ctx, x, z);
        return AGENT_VERB_DONE;
    }
    out = Agent_ReplyBegin(ctx);
    if( done >= 0 )
    {
        AgentJsonW_KBool(out, "done", done);
        AgentJsonW_KStr(out, "message", message);
    }
    {
        int tile[3] = { inspect.x, inspect.z, inspect.level };
        AgentJsonW_KInts(out, "tile", tile, 3);
    }
    AgentJsonW_KInt(out, "flags", inspect.flags);
    AgentJsonW_KInt(out, "explained", inspect.explained);
    AgentJsonW_KInt(out, "unexplained", inspect.unexplained);
    AgentJsonW_KBool(out, "window_edge", inspect.window_edge);
    AgentJsonW_KInt(out, "records_loading", inspect.records_loading);
    AgentJsonW_KBool(out, "link_below", inspect.link_below);
    AgentJsonW_KInts(out, "settings_by_cache_level", inspect.settings, 4);
    AgentJsonW_KInts(out, "drawn_level_by_cache_level", inspect.drawn_level, 4);
    AgentJsonW_KInts(out, "collision_level_by_cache_level", inspect.collision_level, 4);
    AgentJsonW_KInt(out, "cache_level", inspect.cache_level);
    AgentJsonW_KInt(out, "drawn_level", inspect.level);
    AgentJsonW_KInt(out, "collision_level", inspect.level);
    AgentJsonW_KInt(out, "terrain_block_cache_levels", inspect.terrain_block_levels);
    AgentJsonW_KInt(out, "candidates", inspect.candidates);
    AgentJsonW_Key(out, "contributors");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < inspect.contributor_count; i++ )
    {
        const struct EditorCollContributor* c = &inspect.contributors[i];
        int at[3] = { c->loc.x, c->loc.z, c->loc.cache_level };
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "loc_id", c->loc.loc_id);
        AgentJsonW_KInt(out, "resolved_id", c->loc.resolved_id);
        AgentJsonW_KStr(out, "name", c->loc.name);
        AgentJsonW_KInts(out, "at", at, 3);
        AgentJsonW_KInt(out, "shape", c->loc.shape);
        AgentJsonW_KInt(out, "rotation", c->loc.rotation);
        AgentJsonW_KInt(out, "size_x", c->loc.size_x);
        AgentJsonW_KInt(out, "size_z", c->loc.size_z);
        AgentJsonW_KInt(out, "blockwalk", c->loc.blockwalk);
        AgentJsonW_KInt(out, "blockrange", c->loc.blockrange);
        AgentJsonW_KInt(out, "active", c->loc.active);
        AgentJsonW_KInt(out, "breakroutefinding", c->loc.breakroutefinding);
        AgentJsonW_KBool(out, "bridge_shifted", c->loc.link_below);
        AgentJsonW_KInt(out, "collision_level", c->collision_level);
        AgentJsonW_KInt(out, "bits", c->bits);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    if( want_candidates > 0 )
    {
        /* Every loc looked at, with the bits its stamp gives here: why a loc
         * next to the tile is not a contributor. */
        AgentJsonW_Key(out, "looked");
        AgentJsonW_ArrBegin(out);
        for( int i = 0; i < inspect.looked_count; i++ )
        {
            const struct EditorCollContributor* c = &inspect.looked[i];
            int row[9] = { c->loc.loc_id, c->loc.resolved_id, c->loc.x, c->loc.z, c->loc.shape, c->loc.rotation,
                c->loc.size_x * 100 + c->loc.size_z, c->loc.blockwalk, c->bits };
            AgentJsonW_ObjBegin(out);
            /* loc, resolved, x, z, shape, rotation, size (w*100+l), blockwalk, bits */
            AgentJsonW_KInts(out, "l", row, 9);
            AgentJsonW_ObjEnd(out);
        }
        AgentJsonW_ArrEnd(out);
    }
    /* The square's raster against the collision map read directly, tile by
     * tile, through collision_map.h's own masks: the two must agree. */
    if( app->world && app->world->collision_maps[level] )
    {
        struct World* world = app->world;
        struct CollisionMap* cm = world->collision_maps[level];
        int direct[EDITOR_COLL_LAYER_COUNT] = { 0 };
        int raster[EDITOR_COLL_LAYER_COUNT] = { 0 };
        int square[2] = { x >> 6, z >> 6 };
        int loaded = 0;
        for( int tx = 0; tx < 64; tx++ )
        {
            for( int tz = 0; tz < 64; tz++ )
            {
                int const sx = square[0] * 64 + tx - world->_base_tile_x;
                int const sz = square[1] * 64 + tz - world->_base_tile_z;
                int f;
                int settings;
                int link_below;
                if( sx < 0 || sz < 0 || sx >= world->_scene_size || sz >= world->_scene_size )
                    continue;
                loaded++;
                f = collision_map_tile(cm, sx, sz);
                link_below = (World_TileFlagGet(world, sx, sz, 1) & RSCACHE_FLOFLAG_LINK_BELOW) != 0;
                settings = World_TileFlagGet(world, sx, sz, link_below && level < 3 ? level + 1 : level);
                direct[EDITOR_COLL_LAYER_WALK_WALLS] += (f & 0xFF) != 0;
                direct[EDITOR_COLL_LAYER_WALK_LOCS] += (f & COLL_FLAG_LOC) != 0;
                direct[EDITOR_COLL_LAYER_WALK_FLOOR] += (f & COLL_FLAG_FLOOR_BLOCKED) != 0;
                direct[EDITOR_COLL_LAYER_PROJ_WALLS] += (f & (COLL_FLAG_WALL_NORTH_WEST_PROJ | COLL_FLAG_WALL_NORTH_PROJ
                                                                 | COLL_FLAG_WALL_NORTH_EAST_PROJ | COLL_FLAG_WALL_EAST_PROJ
                                                                 | COLL_FLAG_WALL_SOUTH_EAST_PROJ | COLL_FLAG_WALL_SOUTH_PROJ
                                                                 | COLL_FLAG_WALL_SOUTH_WEST_PROJ | COLL_FLAG_WALL_WEST_PROJ))
                                                        != 0;
                direct[EDITOR_COLL_LAYER_PROJ_LOCS] += (f & COLL_FLAG_LOC_PROJ_BLOCKER) != 0;
                direct[EDITOR_COLL_LAYER_SIGHT] += (f & (COLL_FLAG_SIGHT_BLOCKED_NORTH | COLL_FLAG_SIGHT_BLOCKED_EAST
                                                           | COLL_FLAG_SIGHT_BLOCKED_SOUTH | COLL_FLAG_SIGHT_BLOCKED_WEST))
                                                  != 0;
                direct[EDITOR_COLL_LAYER_TILE_FLAGS] += (settings & 0xF) != 0;
                {
                    uint32_t const cell = EditorColl_Cell(f, settings);
                    for( int l = 0; l < EDITOR_COLL_LAYER_COUNT; l++ )
                        raster[l] += EditorColl_CellIn(cell, (enum EditorCollLayer)l);
                }
            }
        }
        AgentJsonW_KInts(out, "square", square, 2);
        AgentJsonW_KInt(out, "square_tiles_loaded", loaded);
        AgentJsonW_KInts(out, "square_counts_raster", raster, EDITOR_COLL_LAYER_COUNT);
        AgentJsonW_KInts(out, "square_counts_direct", direct, EDITOR_COLL_LAYER_COUNT);
    }
    stats = App_MapEditorCollisionStats();
    AgentJsonW_Key(out, "overlay");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KInt(out, "items", stats->items);
    AgentJsonW_KInt(out, "fills", stats->fills);
    AgentJsonW_KInt(out, "strokes", stats->strokes);
    AgentJsonW_KInt(out, "rasters", stats->rasters);
    AgentJsonW_KInt(out, "truncated", stats->truncated);
    AgentJsonW_KInt(out, "culled", stats->culled);
    AgentJsonW_KInt(out, "dots", stats->dots);
    AgentJsonW_KInt(out, "world_vertices", stats->world_vertices);
    AgentJsonW_KInt(out, "simplified_beyond", stats->simplified_beyond);
    AgentJsonW_KInt(out, "frame_us", stats->frame_us);
    AgentJsonW_KInt(out, "raster_builds", stats->builds);
    {
        int at[3] = { stats->inspect_x, stats->inspect_z, stats->inspect_level };
        AgentJsonW_KInts(out, "readout_tile", at, 3);
    }
    AgentJsonW_ObjEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- the Minimap view (package M; editor/editor_minimap.h) -------------------------------- */

/** The Minimap view, or an error reply: NULL. Opens it when `open` asks. */
static int
agent_minimap_info(
    struct AgentCtx* ctx,
    struct EditorUi* eui,
    struct Editor_MinimapInfo* info)
{
    if( !Editor_Minimap_Describe(eui, info) )
    {
        Agent_ReplyError(ctx, "this window has no Minimap view (it needs an App: a viewer or the main window)");
        return 0;
    }
    return 1;
}

static void
agent_write_minimap(
    struct AgentJsonWriter* out,
    struct App* app,
    const struct Editor_MinimapInfo* info,
    const struct EditorViewStateLink* link,
    int hashes)
{
    const struct AppMinimapStats* stats = App_MapEditorMinimapStats(app);
    int const visible[4] = { info->visible_x0, info->visible_z0, info->visible_x1, info->visible_z1 };
    int const window[3] = { info->base_x, info->base_z, info->size };

    AgentJsonW_KBool(out, "open", info->open);
    AgentJsonW_KStr(out, "tool", EditorMinimap_ToolName(info->tool));
    AgentJsonW_KBool(out, "follow", link->state.follow);
    AgentJsonW_KInt(out, "level", link->state.active_level);
    {
        int const focus[2] = { link->state.focus_x, link->state.focus_z };
        int const foot[4] = { link->state.footprint_x0, link->state.footprint_z0, link->state.footprint_x1,
            link->state.footprint_z1 };
        AgentJsonW_KInts(out, "focus", focus, 2);
        AgentJsonW_KInts(out, "footprint_chunks", foot, 4);
        /* Whether the well shows the whole footprint (what Follow keeps). */
        AgentJsonW_KBool(out, "footprint_in_view",
            link->state.footprint_x0 * 8 >= info->visible_x0 && (link->state.footprint_x1 + 1) * 8 - 1 <= info->visible_x1
                && link->state.footprint_z0 * 8 >= info->visible_z0
                && (link->state.footprint_z1 + 1) * 8 - 1 <= info->visible_z1);
    }
    AgentJsonW_KInt(out, "zoom", info->zoom);
    AgentJsonW_KDbl(out, "center_x", info->center_x);
    AgentJsonW_KDbl(out, "center_z", info->center_z);
    AgentJsonW_KInts(out, "visible_tiles", visible, 4);
    AgentJsonW_KInts(out, "window", window, 3);
    AgentJsonW_KInt(out, "blocks", info->block_count);
    AgentJsonW_KInt(out, "icon_count", info->icon_count);
    AgentJsonW_KInt(out, "icons_loading", info->icons_missing);
    AgentJsonW_Key(out, "icons");
    AgentJsonW_ArrBegin(out);
    /* x, z, level, loc, mapelement. */
    for( int i = 0; i < info->icon_count && i < EDITOR_MINIMAP_INFO_ICONS; i++ )
    {
        AgentJsonW_ArrBegin(out);
        for( int k = 0; k < 5; k++ )
            AgentJsonW_Int(out, info->icons[i][k]);
        AgentJsonW_ArrEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_KInt(out, "icon_loc", info->icon_loc);
    AgentJsonW_Key(out, "not_on_world_map");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < info->edited_count && i < EDITOR_MINIMAP_INFO_SQUARES; i++ )
    {
        char name[24];
        snprintf(name, sizeof(name), "m%d_%d", info->edited[i][0], info->edited[i][1]);
        AgentJsonW_Str(out, name);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_KBool(out, "labelled_revision", info->labelled);
    AgentJsonW_KStr(out, "reach", info->reach);
    AgentJsonW_KInt(out, "panel_us", info->draw_us);
    AgentJsonW_KInt(out, "last_frame_us", (long long)App_LastFrameUs(app));
    AgentJsonW_Key(out, "bake");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KBool(out, "valid", stats->valid);
    AgentJsonW_KInt(out, "full_bakes", stats->full_bakes);
    AgentJsonW_KInt(out, "tiles_redrawn", stats->tile_redraws);
    AgentJsonW_KInt(out, "pictures_composed", stats->composes);
    AgentJsonW_KInt(out, "bake_us", stats->bake_us);
    AgentJsonW_KInt(out, "blocks_us", stats->frame_us);
    if( hashes )
    {
        char text[16];
        uint32_t const client = App_MapEditorMinimapClientHash(app, link->state.active_level);
        snprintf(text, sizeof(text), "%08x", stats->bake_hash);
        AgentJsonW_KStr(out, "view_hash", text);
        snprintf(text, sizeof(text), "%08x", client);
        AgentJsonW_KStr(out, "client_bake_hash", text);
        AgentJsonW_KBool(out, "equal", stats->valid && stats->bake_hash == client);
    }
    AgentJsonW_ObjEnd(out);
}

static enum AgentVerbResult
verb_minimap(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct Editor_MinimapInfo info;
    struct EditorViewStateLink* link;
    struct AgentJsonWriter* out;
    const char* text = NULL;
    int value = 0;
    int got;
    int hashes = 0;
    int center[2];
    int ref_w = 0;
    int ref_h = 0;

    if( !eui )
        return AGENT_VERB_DONE;
    link = App_MapEditorViewLink(ctx->app);
    if( !link )
    {
        Agent_ReplyError(ctx, "this window has no editor session");
        return AGENT_VERB_DONE;
    }
    if( !agent_minimap_info(ctx, eui, &info) )
        return AGENT_VERB_DONE;
    if( (got = Agent_ArgBool(ctx, "open", &value)) < 0 )
        return AGENT_VERB_DONE;
    if( got && value != info.open )
        (void)Editor_UiTogglePanel(eui, "minimap");
    if( (got = Agent_ArgBool(ctx, "follow", &value)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
        (void)Editor_Minimap_SetFollow(eui, value);
    if( (got = Agent_ArgString(ctx, "tool", &text)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
    {
        int const tool = EditorMinimap_ToolByName(text);
        if( tool < 0 )
        {
            Agent_ReplyError(ctx, "\"tool\" is look, paint, icon or recolour, not %s", text);
            return AGENT_VERB_DONE;
        }
        (void)Editor_Minimap_SetTool(eui, tool);
    }
    if( (got = Agent_ArgInt(ctx, "zoom", &value)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
        (void)Editor_Minimap_SetView(eui, value, 0, 0, 0);
    if( (got = Agent_ArgInts(ctx, "center", center, 2)) < 0 )
        return AGENT_VERB_DONE;
    if( got )
        (void)Editor_Minimap_SetView(eui, 0, 1, center[0], center[1]);
    if( Agent_ArgBool(ctx, "hashes", &hashes) < 0 )
        return AGENT_VERB_DONE;
    if( (got = Agent_ArgString(ctx, "toolbar", &text)) < 0 )
        return AGENT_VERB_DONE;
    if( got && !Editor_Minimap_Toolbar(eui, text) )
    {
        Agent_ReplyError(ctx, "\"toolbar\" is follow, fit, centre, zoom_out, zoom_in or overlays, not %s", text);
        return AGENT_VERB_DONE;
    }
    if( (got = Agent_ArgString(ctx, "reference", &text)) < 0 )
        return AGENT_VERB_DONE;
    if( got && !App_MapEditorMinimapReferencePng(ctx->app, link->state.active_level, text, &ref_w, &ref_h) )
    {
        Agent_ReplyError(ctx, "the reference could not be written to %s (no world, or the folder)", text);
        return AGENT_VERB_DONE;
    }
    RedrawRequest_Raise(&ctx->app->redraw_request);
    (void)Editor_Minimap_Describe(eui, &info);
    out = Agent_ReplyBegin(ctx);
    agent_write_minimap(out, ctx->app, &info, link, hashes > 0);
    if( got )
    {
        int const size[2] = { ref_w, ref_h };
        AgentJsonW_KInts(out, "reference_size", size, 2);
    }
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/** The edits' shared tail: what the panel said, and the minimap after. */
static enum AgentVerbResult
agent_minimap_reply(
    struct AgentCtx* ctx,
    struct EditorUi* eui,
    int result,
    int dry_run,
    const char* message)
{
    struct Editor_MinimapInfo info;
    struct AgentJsonWriter* out;
    struct EditorViewStateLink* link = App_MapEditorViewLink(ctx->app);

    RedrawRequest_Raise(&ctx->app->redraw_request);
    if( !link || !agent_minimap_info(ctx, eui, &info) )
        return AGENT_VERB_DONE;
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "message", message);
    AgentJsonW_KInt(out, "result", result);
    AgentJsonW_KBool(out, "dry_run", dry_run);
    AgentJsonW_KBool(out, "refused", result < 0);
    AgentJsonW_KInt(out, "unsaved", eui->editor ? Editor_DocHasUnsaved(&eui->editor->doc) : 0);
    AgentJsonW_Key(out, "minimap");
    AgentJsonW_ObjBegin(out);
    agent_write_minimap(out, ctx->app, &info, link, 0);
    AgentJsonW_ObjEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

static enum AgentVerbResult
verb_minimap_click(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    char message[EDITOR_MINIMAP_TEXT_MAX];
    int x = 0;
    int z = 0;
    int dry_run = 0;
    int result;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Agent_NeedInt(ctx, "x", &x) || !Agent_NeedInt(ctx, "z", &z) || Agent_ArgBool(ctx, "dry_run", &dry_run) < 0 )
        return AGENT_VERB_DONE;
    result = Editor_Minimap_ClickTile(eui, x, z, dry_run > 0, message, sizeof(message));
    return agent_minimap_reply(ctx, eui, result, dry_run > 0, message);
}

static enum AgentVerbResult
verb_minimap_paint(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    char message[EDITOR_MINIMAP_TEXT_MAX];
    int tiles[2 * 64];
    int x = 0;
    int z = 0;
    int w = 1;
    int h = 1;
    int dry_run = 0;
    int n = 0;
    int result;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Agent_NeedInt(ctx, "x", &x) || !Agent_NeedInt(ctx, "z", &z) || Agent_ArgInt(ctx, "w", &w) < 0
        || Agent_ArgInt(ctx, "h", &h) < 0 || Agent_ArgBool(ctx, "dry_run", &dry_run) < 0 )
        return AGENT_VERB_DONE;
    if( w < 1 || h < 1 || w * h > 64 )
    {
        /* The limit is on the area, not on a side: 64 x 1 and 8 x 8 both fit. */
        if( w < 1 || h < 1 )
            Agent_ReplyError(ctx, "\"w\" and \"h\" are at least 1 each, not %d x %d", w, h);
        else
            Agent_ReplyError(ctx, "\"w\" x \"h\" is at most 64 tiles in total (this is %d x %d = %d)", w, h, w * h);
        return AGENT_VERB_DONE;
    }
    for( int dz = 0; dz < h; dz++ )
        for( int dx = 0; dx < w; dx++ )
        {
            tiles[n * 2] = x + dx;
            tiles[n * 2 + 1] = z + dz;
            n++;
        }
    result = Editor_Minimap_Paint(eui, tiles, n, dry_run > 0, message, sizeof(message));
    return agent_minimap_reply(ctx, eui, result, dry_run > 0, message);
}

static enum AgentVerbResult
verb_minimap_icon(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    char message[EDITOR_MINIMAP_TEXT_MAX];
    int loc = -1;
    int x = 0;
    int z = 0;
    int dry_run = 0;
    int result;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgInt(ctx, "loc", &loc) < 0 || !Agent_NeedInt(ctx, "x", &x) || !Agent_NeedInt(ctx, "z", &z)
        || Agent_ArgBool(ctx, "dry_run", &dry_run) < 0 )
        return AGENT_VERB_DONE;
    result = Editor_Minimap_PlaceIcon(eui, loc, x, z, dry_run > 0, message, sizeof(message));
    return agent_minimap_reply(ctx, eui, result, dry_run > 0, message);
}

static enum AgentVerbResult
verb_minimap_recolour(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    char message[EDITOR_MINIMAP_TEXT_MAX];
    const char* colour = NULL;
    int rgb = -1;
    int x = 0;
    int z = 0;
    int dry_run = 1;
    int result;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Agent_NeedInt(ctx, "x", &x) || !Agent_NeedInt(ctx, "z", &z) || Agent_ArgBool(ctx, "dry_run", &dry_run) < 0
        || Agent_ArgString(ctx, "colour", &colour) < 0 )
        return AGENT_VERB_DONE;
    if( colour )
    {
        const char* hex = colour[0] == '#' ? colour + 1 : colour;
        char* end = NULL;
        unsigned long value = strtoul(hex, &end, 16);
        if( strlen(hex) != 6 || end != hex + 6 )
        {
            Agent_ReplyError(ctx, "\"colour\" is #rrggbb, not %s", colour);
            return AGENT_VERB_DONE;
        }
        rgb = (int)value;
    }
    result = Editor_Minimap_Recolour(eui, x, z, rgb, dry_run != 0, message, sizeof(message));
    return agent_minimap_reply(ctx, eui, result, dry_run != 0, message);
}

static enum AgentVerbResult
verb_minimap_mapscene(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    char message[EDITOR_MINIMAP_TEXT_MAX];
    int loc = -1;
    int mapscene = 0;
    int dry_run = 1;
    int result;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgInt(ctx, "loc", &loc) < 0 || !Agent_NeedInt(ctx, "mapscene", &mapscene)
        || Agent_ArgBool(ctx, "dry_run", &dry_run) < 0 )
        return AGENT_VERB_DONE;
    result = Editor_Minimap_SetMapscene(eui, loc, mapscene, dry_run != 0, message, sizeof(message));
    return agent_minimap_reply(ctx, eui, result, dry_run != 0, message);
}

static enum AgentVerbResult
verb_minimap_new_icon(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    char message[EDITOR_MINIMAP_TEXT_MAX];
    const char* name = NULL;
    int from = -1;
    int element = -1;
    int result;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgInt(ctx, "from", &from) < 0 || Agent_ArgInt(ctx, "element", &element) < 0
        || !Agent_NeedString(ctx, "name", &name) )
        return AGENT_VERB_DONE;
    result = Editor_Minimap_NewIconType(eui, from, name, element, message, sizeof(message));
    return agent_minimap_reply(ctx, eui, result, 0, message);
}

static enum AgentVerbResult
verb_minimap_icons(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    static struct Editor_MinimapChoice choice;
    struct AgentJsonWriter* out;
    const char* find = NULL;
    int pick = -1;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgString(ctx, "find", &find) < 0 || Agent_ArgInt(ctx, "pick", &pick) < 0 )
        return AGENT_VERB_DONE;
    if( !Editor_Minimap_ChooseIcon(eui, find, pick, &choice) )
    {
        Agent_ReplyError(ctx, "this window has no Minimap view");
        return AGENT_VERB_DONE;
    }
    RedrawRequest_Raise(&ctx->app->redraw_request);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KInt(out, "total", choice.total);
    AgentJsonW_KInt(out, "pending", choice.pending);
    AgentJsonW_KInt(out, "matched", choice.matched);
    AgentJsonW_KInt(out, "picked", choice.picked);
    AgentJsonW_Key(out, "rows");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < choice.row_count; i++ )
    {
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KInt(out, "loc", choice.rows[i].loc_id);
        AgentJsonW_KInt(out, "mapelement", choice.rows[i].element);
        AgentJsonW_KStr(out, "name", choice.rows[i].name);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- the session: revconfigs, open_revconfig --------------------------------------------- */

/** About ten seconds of frames for the server's answer. */
#define AGENT_REVCONFIGS_FRAMES 600

static int
revconfigs_step(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    struct EditorHost_RevconfigList* list;
    struct AgentJsonWriter* out;

    if( !eui || !eui->editor || !Editor_HostIsMapEd(&eui->editor->host) )
    {
        Agent_ReplyError(ctx, "the editor closed while the list was asked");
        return 1;
    }
    list = ToriMem_Alloc(ToriMem_Editor(), sizeof(*list));
    assert(list);
    if( !Editor_HostMapEdRevconfigsTake(&eui->editor->host, list) )
    {
        ToriMem_Free(ToriMem_Editor(), list);
        if( ctx->frame < op->until_frame )
            return 0;
        Agent_ReplyError(ctx, "the editor server did not list its revconfigs in time");
        return 1;
    }
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "open", eui->revconfig.known ? eui->revconfig.name : "");
    AgentJsonW_Key(out, "revconfigs");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < list->count; i++ )
    {
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "name", list->rows[i].name);
        AgentJsonW_KStr(out, "kind", list->rows[i].kind == EDITOR_ALLOC_WORLD_FROZEN ? "frozen" : "own");
        AgentJsonW_KStr(out, "revision", list->rows[i].revision);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    ToriMem_Free(ToriMem_Editor(), list);
    return 1;
}

static enum AgentVerbResult
verb_revconfigs(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentOp* op;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !eui->editor || !eui->editor->host_open || !Editor_HostIsMapEd(&eui->editor->host) )
    {
        Agent_ReplyError(ctx, "this window has no editor server to ask");
        return AGENT_VERB_DONE;
    }
    if( !Editor_HostMapEdRevconfigsAsk(&eui->editor->host) )
    {
        Agent_ReplyError(ctx, "this editor server does not list revconfigs (an older one)");
        return AGENT_VERB_DONE;
    }
    op = Agent_OpArm(ctx, revconfigs_step, 0);
    op->until_frame = ctx->frame + AGENT_REVCONFIGS_FRAMES;
    return AGENT_VERB_PENDING;
}

static enum AgentVerbResult
verb_open_revconfig(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    const char* name = NULL;
    int discard = -1;
    int unsaved;
    struct AgentJsonWriter* out;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgString(ctx, "name", &name) < 0 || Agent_ArgBool(ctx, "discard", &discard) < 0 )
        return AGENT_VERB_DONE;
    if( !name || !name[0] )
    {
        Agent_ReplyError(ctx, "open_revconfig needs name=<revconfig> (revconfigs lists them)");
        return AGENT_VERB_DONE;
    }
    unsaved = eui->editor ? Editor_DocUnsavedCount(&eui->editor->doc) : 0;
    if( unsaved > 0 && discard != 1 )
    {
        Agent_ReplyError(ctx, "%d document(s) have unsaved edits: save them (action file.save_all) or pass "
                              "discard=true to leave them unsaved",
            unsaved);
        return AGENT_VERB_DONE;
    }
    if( unsaved > 0 )
    {
        /* discard=true: the guard's Don't save, without its modal. */
        if( !eui->hooks.open_revconfig || (eui->revconfig.known && strcmp(name, eui->revconfig.name) == 0) )
        {
            (void)Editor_Revconfig_Swap(eui, name);
            Agent_ReplyError(ctx, "%s", Editor_UiStatusText(eui));
            return AGENT_VERB_DONE;
        }
        eui->hooks.open_revconfig(eui->hooks_user, name);
    }
    else if( !Editor_Revconfig_Swap(eui, name) )
    {
        Agent_ReplyError(ctx, "%s", Editor_UiStatusText(eui));
        return AGENT_VERB_DONE;
    }
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "opening", name);
    AgentJsonW_KStr(out, "note", "this session ends: the editor starts again on it as a new process, which opens "
                                 "the camera, squares and documents this one has open; start the agent again on the "
                                 "new window's port file");
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- the table ---------------------------------------------------------------------------- */

const struct AgentVerb g_agent_verbs_editor[] = {
    { "editor", "", AGENT_VERB_EDITOR, verb_editor,
        "The editor's state: tool, level, revconfig, unsaved, open squares, selection, hover tile, World rect, camera, "
        "status sentence, RUN and live state." },
    { "revconfigs", "", AGENT_VERB_EDITOR, verb_revconfigs,
        "The revconfigs the editor server's tree holds: name, kind (own, or frozen: a labelled revision), "
        "revision; and the one open." },
    { "open_revconfig", "name discard", AGENT_VERB_EDITOR, verb_open_revconfig,
        "Swap the session to revconfig `name` (File > Open revconfig): refused with unsaved documents unless "
        "discard=true." },
    { "actions", "text", AGENT_VERB_EDITOR, verb_actions,
        "Every hotkey action: id, group, name, chords, whether its chord would fire now." },
    { "action", "action", AGENT_VERB_EDITOR, verb_action,
        "Run a hotkey action by its id (action: \"file.save_all\") as the command palette runs it; replies with "
        "what the editor said." },
    { "tile_to_screen", "x z level height", 0, verb_tile_to_screen,
        "Where a world tile's centre is on the surface, and whether it can be seen (the editor's World view, or a "
        "game window's)." },
    { "screen_to_tile", "x y", AGENT_VERB_EDITOR | AGENT_VERB_INPUT, verb_screen_to_tile,
        "The tile the editor hovers at a point of the World view (moves the pointer there)." },
    { "world_click", "x z level button mods force", AGENT_VERB_EDITOR | AGENT_VERB_INPUT, verb_world_click,
        "Click a world tile with the armed tool, after checking the editor hovers that tile under the pointer." },
    { "camera", "x z level yaw pitch zoom", AGENT_VERB_EDITOR, verb_camera,
        "The World camera's pose; with any argument, put it there (x, z: the tile to look at)." },
    { "preview_view", "", AGENT_VERB_EDITOR, verb_preview_view,
        "The Preview panel's model camera: the well's box and middle on the surface, yaw, signed pitch, zoom "
        "(distance), pan (well px) -- what middle-drag, Shift+middle-drag, the wheel and a double middle-click move." },
    { "view", "level_mode roof_mode active_level layer on grouped open_squares", AGENT_VERB_EDITOR, verb_view,
        "The shared view state (focus, footprint, active level, level and roof modes, layers, group); with "
        "arguments, change it through its one writer." },
    { "collision", "x z level action index candidates", AGENT_VERB_EDITOR, verb_collision,
        "Why a tile is blocked: map settings per cache level, drawn and collision levels, each contributing loc; "
        "the square's layer counts (raster against direct); action toggle_block / select_loc / open_record." },
    { "minimap", "open follow tool zoom center hashes reference toolbar", AGENT_VERB_EDITOR, verb_minimap,
        "The Minimap view as data: tool, follow, level, focus and footprint (in view or not), zoom and the tiles "
        "shown, icons, squares not on the world map, the reach sentence, the bake's counters (hashes: the view's "
        "bake against a fresh client bake of the level); with arguments, change them." },
    { "minimap_click", "x z dry_run", AGENT_VERB_EDITOR, verb_minimap_click,
        "A minimap press on absolute tile x, z with the armed tool (look: the World camera's focus moves there)." },
    { "minimap_paint", "x z w h dry_run", AGENT_VERB_EDITOR, verb_minimap_paint,
        "Paint the Palette's floor picks on the w x h tiles from x, z at the active level: one undo step; "
        "dry_run states the kind and reach only." },
    { "minimap_icon", "loc x z dry_run", AGENT_VERB_EDITOR, verb_minimap_icon,
        "Place marker loc `loc` (a loc type with mapfunction=) as a map icon at x, z: a shape-22 loc in the .jl2." },
    { "minimap_recolour", "x z colour dry_run", AGENT_VERB_EDITOR, verb_minimap_recolour,
        "The floor under x, z and what recolouring it reaches; dry_run=false writes the minimap colour (colour, "
        "else the panel's field): the underlay's colour= or the overlay's blendcolour=, in the world's file." },
    { "minimap_mapscene", "loc mapscene dry_run", AGENT_VERB_EDITOR, verb_minimap_mapscene,
        "Scenery symbol: mapscene= of loc type `loc` (default the selected loc's), in the world's file for the record; "
        "dry_run (default true) states the reach only." },
    { "minimap_new_icon", "from name element", AGENT_VERB_EDITOR, verb_minimap_new_icon,
        "New icon type: Copy to new of marker loc `from` (default the chosen one) as `name`, mapfunction= "
        "`element` (default the marker's; an existing mapelement only)." },
    { "minimap_icons", "find pick", AGENT_VERB_EDITOR, verb_minimap_icons,
        "The icon chooser: the loc types with mapfunction= (find filters); pick=<row> chooses that marker and "
        "arms Place icon." },
    { NULL, NULL, 0, NULL, NULL },
};

#else /* __EMSCRIPTEN__ */

struct EditorUi*
Agent_EditorUi(const struct AgentCtx* ctx)
{
    (void)ctx;
    return NULL;
}

struct EditorUi*
Agent_NeedEditor(struct AgentCtx* ctx)
{
    (void)ctx;
    return NULL;
}

const struct AgentVerb g_agent_verbs_editor[] = {
    { NULL, NULL, 0, NULL, NULL },
};

#endif
