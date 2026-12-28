/*
 * The map editor's session: starting or dialling its server at boot, opening
 * the editor on the frame that server answers, and File > Open revconfig --
 * what the window had open carried to the editor that starts again.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "editor/editor_alloc.h"
#include "editor/editor_recent.h"
#include "editor/editor_server_child.h"
#include "editor/editor_sessionrecs.h"
#include "editor/editor_ui.h"
#include "editor/editor_view.h"
#include "editor/live/live_client.h"
#include "editor/live/live_panel.h"
#include "editor/panels/edpanels.h"
#include "mem/torirs_mem.h"
#include "platform/launch_sessions.h"
#include "torirsmaped/torirs_maped_build.h"
#include "torirsmaped/torirs_maped_live.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(TORIRS_PLATFORM_WEB)
#include <emscripten.h>

/*
 * Ask the page to open the command-panel tab (`[editor:boot] panel=tab`).
 *
 * EM_JS rather than EM_ASM, matching main.c: EM_ASM is rejected in `-std=c*`
 * modes and this file is C11. The page owns the channel -- this only asks, and
 * a page that defines no hook (or a browser that blocks the popup) leaves the
 * editor running without its chrome rather than failing the boot.
 */
// clang-format off
EM_JS(
    void,
    web_editor_open_panel_tab,
    (void),
    {
        if( typeof window.torirsOpenPanelTab === 'function' )
            window.torirsOpenPanelTab();
        else
            console.warn('[torirs] panel=tab, but the page defines no torirsOpenPanelTab()');
    });

/*
 * File > Open revconfig on the web: a page cannot start itself again on
 * another revconfig, so the page swaps -- the session service opens (or
 * joins) that revconfig's session and the tab loads its editor
 * (index.html torirsOpenRevconfig, tools/websession). 0 when the page has no
 * service to ask.
 */
EM_JS(
    int,
    web_editor_open_revconfig,
    (const char* world),
    {
        if( typeof window.torirsOpenRevconfig !== 'function' )
            return 0;
        window.torirsOpenRevconfig(UTF8ToString(world));
        return 1;
    });

// clang-format on
#endif

/* ---- the editor server as a child process (editor/editor_server_child.h) ---
 *
 * An editor boot whose server starts as a child returns from App_Init without
 * an editor: the window draws the world while the child opens its tree, and
 * app_editor_child_poll, once a frame, finishes the boot when the child
 * answers HELLO. Nothing here waits. */

enum app_editor_child_state
{
    APP_EDITOR_CHILD_NONE = 0,
    APP_EDITOR_CHILD_STARTING,
    APP_EDITOR_CHILD_CONNECTING,
    APP_EDITOR_CHILD_SERVING,
};

static struct
{
    enum app_editor_child_state state;
    struct EditorServerChild child;
    struct EditorHost host;
    char label[600];
    int64_t started_ms;
    /** 1: the server is a daemon this window dialled (server=tcp, the web
     *  page's session service), not a child it started: `label` is said at
     *  the dial, and nothing of the child's is restored. */
    int daemon;
} g_app_editor_child;

/** A synchronous editor-server request that held the window (editor_host.h
 *  Editor_HostMapEdSetBlockReport): said in the Output console. */
static void
app_editor_block_report(
    void* ctx,
    const char* line)
{
    struct App* app = ctx;
    if( app->map_editor && app->map_editor->editor_panel.ui )
        Editor_UiLog(app->map_editor->editor_panel.ui, "%s", line);
}

/** An editor server in another process (a TCP daemon, the child, the web
 *  page's proxy) says which world it serves (FACT_WORLD); the window takes
 *  its word and reads no content tree of its own -- on the web it has none,
 *  and a daemon on another machine has its own. 0, with the editor to stay
 *  off, when this client's pack revconfig builds a different world than the
 *  server serves, or the server serves a world not made. */
static int
app_editor_world_from_server(
    struct EditorHost* host,
    const char* editor_label)
{
    struct EditorHost_World said;
    const char* mine = Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "";

    assert(host);
    if( !Editor_HostMapEdWorld(host, &said) )
    {
        /* An older torirsmaped says nothing of its world: assume none rather
         * than guess from a tree this window may not have. */
        TORIRS_ERR("app: the editor server at %s does not say which world it serves (an older torirsmaped); this "
                   "window assumes the tree's own files\n",
            editor_label);
        Editor_AllocAdoptWorld(EDITOR_ALLOC_WORLD_TREE, "");
        return 1;
    }
    if( said.kind == EDITOR_ALLOC_WORLD_UNMADE )
    {
        TORIRS_ERR("app: the editor server at %s refuses its world: %s -- the map editor is disabled this session\n",
            editor_label, said.line);
        return 0;
    }
    if( mine[0] && strcmp(mine, said.label) != 0 )
    {
        TORIRS_ERR("app: this editor's client revconfig builds world %s, but the editor server at %s serves %s -- "
                   "refusing to attach (start the server with --pack-revconfig pack_revconfig_%s.ini, or open the "
                   "editor on %s's manifest); the map editor is disabled this session\n",
            mine, editor_label, said.label[0] ? said.label : "no world (the tree's own files)", mine,
            said.label[0] ? said.label : "the tree");
        return 0;
    }
    if( !mine[0] && said.label[0] )
    {
        char pack[128];
        snprintf(pack, sizeof(pack), "pack_revconfig_%s.ini", said.label);
        Editor_AllocSetPackRevconfig(pack);
    }
    Editor_AllocAdoptWorld((enum Editor_AllocWorldKind)said.kind, said.world);
    if( said.tree_rev[0] )
        Editor_AllocAdoptTreeRev(said.tree_rev);
    Editor_AllocAdoptWorlds(said.worlds);
    /* Said always (not developer narration): which world a window edits is
     * what its user needs to know first. */
    TORIRS_REPORT("app: map editor: the server says %s (tree %s at %s)\n", said.line,
        said.tree_rev[0] ? said.tree_rev : "?", said.content_root);
    return 1;
}

/** The rest of an editor boot, once its host answers: the session, its panel
 *  and the view. */
static void
app_editor_boot_finish(
    struct App* app,
    struct EditorHost* editor_host,
    const char* editor_label)
{
    Editor_HostMapEdSetBlockReport(app_editor_block_report, app);
    app_map_editor_app_open(app);
    Editor_OpenHost(
        app->map_editor->session, editor_host, editor_label, CacheProvider_Profile(app->provider));
    /* A loc / npc / obj the revconfig made is not in this cache: the loaders
     * ask the session for it (editor/editor_sessionrecs.h), from the first
     * world load on. */
    Editor_SessionRecords_Attach(app->map_editor->session, app->provider);
    /* The Client id is printed because it is the handle another PROCESS
     * needs to join this session: `torirsmapedctl --client <id>`. */
    TORIRS_LOG(
        "app: map editor over %s (%s, client %u)\n",
        editor_label,
        app->map_editor->session->writable ? "writable" : "read-only, another server holds it",
        Editor_HostMapEdClientId(&app->map_editor->session->host));
    /* Open on boot: this manifest asked for an editor, so the panel is the
     * point of the session rather than a debug aid to go find. */
    Editor_PanelInit(&app->map_editor->editor_panel, &app->dev_overlay->ui, app);
    /* The selection relay, both halves: the panel publishes its latch
     * through the session, and the Client's state facts land back on the
     * panel — which is how a controller connection follows this viewer's
     * clicks, and how this panel will follow a detached viewer's. */
    app->map_editor->editor_panel.editor = app->map_editor->session;
    Editor_SetStateCallback(app->map_editor->session, app_editor_on_state, app);
    Editor_PanelSetVisible(
        &app->map_editor->editor_panel,
        &app->dev_overlay->ui,
        app->cfg.map_editor.panel == BOOTMANIFEST_EDITOR_PANEL_INPROCESS);
    /* A viewer boot builds its view here (app/app_editor_view.c). */
    EditorView_AppBoot(app);

    /*
     * panel=tab: the panel lives in a second browser tab instead of in
     * this window, so the in-process rows stay hidden and the page is
     * asked to open it. The world view keeps the whole canvas.
     *
     * Only the *open* happens here. Whether that tab ever attaches is the
     * channel's business (torirs_channel.js), and the renderer never waits
     * on it -- a blocked popup or a closed tab leaves an editor that still
     * edits, just without its chrome, which is why nothing below this is
     * conditional on the tab appearing.
     */
    if( app->cfg.map_editor.panel == BOOTMANIFEST_EDITOR_PANEL_TAB )
    {
#if defined(TORIRS_PLATFORM_WEB)
        web_editor_open_panel_tab();
#else
        /* Unreachable: bootmanifest refuses panel=tab on a native build.
         * Kept as a loud stop rather than a silent skip, so a future
         * platform that reaches here has to decide what it means. */
        assert(0 && "panel=tab reached a build with no tabs to open");
#endif
    }
}

/** A session that opened after the first world load (its server started as
 *  a child) seeds its squares from a load it sees: load the map again, as the
 *  reload hotkey does. */
static void
app_editor_child_reload_world(struct App* app)
{
    if( app->map_editor && App_WorldNodeIndex(app) >= 0 && !EditorView_AppHoldsNoWorld(app) )
        app_world_load_begin(app, NULL, 0);
}

/** The child did not come up: the editor stays off and says why. Never an
 *  embedded server in its place -- that is not a session (no game server, no
 *  debugger, no session folder), and a revconfig another editor holds must
 *  not be opened a second time this way. */
static void
app_editor_child_fall_back(struct App* app)
{
    char refusal[1400];

    (void)app;
    if( EditorServerChild_Refusal(&g_app_editor_child.child, refusal, sizeof(refusal)) )
        TORIRS_ERR("app: the editor did not open: %s\n", refusal);
    else
        TORIRS_ERR("app: the editor server did not start (its log is in build/maped_server/); the map editor is "
                   "disabled this session (TORIRS_MAPED_SERVER=embed runs one inside the editor, without a "
                   "session)\n");
    EditorServerChild_Stop(&g_app_editor_child.child);
    g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
}

/* ---- File > Open revconfig: the swap ---------------------------------------
 *
 * The editor starts again as a new process on the other revconfig (its
 * client revconfig names its cache, profile and interface, read at boot),
 * and the new window opens what this one had open: the camera and the open
 * squares and documents, where the new revconfig has them
 * (app_editor_restore_*, through TORIRS_EDITOR_SWAP_RESTORE). The layout,
 * hotkeys and preferences come back from the settings files.
 *
 * Not in place, even between revconfigs of one revision (torirs and
 * torirs_extras), which boot the same cache: the editor's panels live in the
 * window's dev-overlay chrome, which can add panels and widgets but not
 * remove them, so a second set registered in one process overruns it
 * (Editor_SquarePicker_Register, found by trying). */

#define APP_EDITOR_RESTORE_DOCS 64
/** Play clients a swap carries (a session runs one today). */
#define APP_EDITOR_RESTORE_PLAYS 4
/** How long a carried camera waits for its square to be in the scene. */
#define APP_EDITOR_RESTORE_CAMERA_MS 60000

static struct
{
    /** 1 from the swap until the new session has been given everything. */
    int pending;
    /** The revconfig the window had open ("" unknown). */
    char from[64];
    int have_camera;
    struct EditorViewCamera camera;
    int square_count;
    struct EditorUiSquareRef squares[EDITOR_UI_OPEN_SET_MAX];
    int doc_count;
    struct
    {
        int kind;
        char key[EDITOR_DOC_KEY_MAX];
    } docs[APP_EDITOR_RESTORE_DOCS];
    /** The play clients the session before ran, by account: started again
     *  on the same accounts once this session's game server is up. */
    int play_count;
    char plays[APP_EDITOR_RESTORE_PLAYS][32];
    /* Applying: the squares and documents asked once, the camera until it
     * lands or the wait is over. */
    int asked;
    int64_t camera_until_ms;
    /** 1 until the play clients are asked for (they wait for the game
     *  server, which may wait for the session's first pair build). */
    int plays_pending;
} g_app_editor_restore;

/** What the window has open now, for the session after the swap. */
static void
app_editor_restore_capture(struct App* app)
{
    struct Editor_Doc const* doc;
    int level = 0;

    assert(app);
    memset(&g_app_editor_restore, 0, sizeof(g_app_editor_restore));
    if( !app->map_editor )
        return;
    if( app->map_editor->editor_panel.ui && app->map_editor->editor_panel.ui->tools.edit_level >= 0 )
        level = app->map_editor->editor_panel.ui->tools.edit_level;
    g_app_editor_restore.have_camera = EditorView_AppWorldCamera(app, level, &g_app_editor_restore.camera);
    snprintf(g_app_editor_restore.from, sizeof(g_app_editor_restore.from), "%s", g_app_editor_child.child.world);
    doc = &app->map_editor->session->doc;
    for( int i = 0; i < doc->square_count && g_app_editor_restore.square_count < EDITOR_UI_OPEN_SET_MAX; i++ )
    {
        struct EditorUiSquareRef* ref = &g_app_editor_restore.squares[g_app_editor_restore.square_count];
        if( !doc->squares[i].loaded )
            continue;
        /* By its coordinates: a world's own folder ("maps/torirs") is not the
         * other revconfig's, which finds its own square there. */
        ref->map_x = doc->squares[i].map_x;
        ref->map_z = doc->squares[i].map_z;
        ref->storage[0] = '\0';
        g_app_editor_restore.square_count++;
    }
    for( int i = 0; i < doc->text_count && g_app_editor_restore.doc_count < APP_EDITOR_RESTORE_DOCS; i++ )
    {
        struct Editor_TextDoc const* text = doc->texts[i];
        /* The areas, palettes and scenes open with every session. */
        if( !text->loaded || text->kind == EDITOR_DOC_AREAS || text->kind == EDITOR_DOC_PALETTES
            || text->kind == EDITOR_DOC_SCENES )
            continue;
        g_app_editor_restore.docs[g_app_editor_restore.doc_count].kind = (int)text->kind;
        snprintf(g_app_editor_restore.docs[g_app_editor_restore.doc_count].key, EDITOR_DOC_KEY_MAX, "%s", text->key);
        g_app_editor_restore.doc_count++;
    }
    for( int i = 0; i < doc->spawn_count && g_app_editor_restore.doc_count < APP_EDITOR_RESTORE_DOCS; i++ )
    {
        if( !doc->spawns[i]->loaded )
            continue;
        g_app_editor_restore.docs[g_app_editor_restore.doc_count].kind = (int)EDITOR_DOC_SPAWN;
        snprintf(g_app_editor_restore.docs[g_app_editor_restore.doc_count].key, EDITOR_DOC_KEY_MAX, "%s",
            doc->spawns[i]->key);
        g_app_editor_restore.doc_count++;
    }
    /* The session's play client, when one runs (a browser tab is the
     * page's, not this session's to start). */
    if( app->map_editor->editor_panel.ui )
    {
        const struct Editor_LiveModel* live = Editor_LivePanelModel(app->map_editor->editor_panel.ui);
        if( live && !live->play_browser && live->play_account[0]
            && (live->play_state == TORIRSMAPED_PLAY_ONLINE || live->play_state == TORIRSMAPED_PLAY_STARTING) )
            snprintf(g_app_editor_restore.plays[g_app_editor_restore.play_count++], sizeof(g_app_editor_restore.plays[0]),
                "%s", live->play_account);
    }
    g_app_editor_restore.pending = 1;
}

/** The capture as a file the editor started again reads
 *  (TORIRS_EDITOR_SWAP_RESTORE): one line per thing. 1 written. */
static int
app_editor_restore_write(const char* path)
{
    FILE* file = fopen(path, "wb");
    int ok;

    assert(path);
    if( !file )
        return 0;
    if( g_app_editor_restore.from[0] )
        fprintf(file, "from %s\n", g_app_editor_restore.from);
    if( g_app_editor_restore.have_camera )
        fprintf(file, "camera %d %d %d %d %d %d\n", (int)g_app_editor_restore.camera.x,
            (int)g_app_editor_restore.camera.z, (int)g_app_editor_restore.camera.level,
            (int)g_app_editor_restore.camera.yaw, (int)g_app_editor_restore.camera.pitch,
            (int)g_app_editor_restore.camera.zoom);
    for( int i = 0; i < g_app_editor_restore.square_count; i++ )
        fprintf(file, "square %d %d\n", g_app_editor_restore.squares[i].map_x, g_app_editor_restore.squares[i].map_z);
    for( int i = 0; i < g_app_editor_restore.doc_count; i++ )
        fprintf(file, "doc %d %s\n", g_app_editor_restore.docs[i].kind, g_app_editor_restore.docs[i].key);
    for( int i = 0; i < g_app_editor_restore.play_count; i++ )
        fprintf(file, "play %s\n", g_app_editor_restore.plays[i]);
    ok = ferror(file) == 0;
    ok = fclose(file) == 0 && ok;
    return ok;
}

/** An editor started again by a swap: what the window before it had open.
 *  Read once, before the editor server starts (a play client's account is
 *  that server's to log in with), and the file removed. */
static void
app_editor_restore_read_once(void)
{
    static int read;
    const char* path = getenv("TORIRS_EDITOR_SWAP_RESTORE");
    char line[EDITOR_DOC_KEY_MAX + 32];
    FILE* file;

    if( read )
        return;
    read = 1;
    if( !path || !path[0] )
        return;
    file = fopen(path, "rb");
    if( !file )
        return;
    memset(&g_app_editor_restore, 0, sizeof(g_app_editor_restore));
    while( fgets(line, sizeof(line), file) )
    {
        int v[6];
        int kind;
        int used = 0;
        line[strcspn(line, "\r\n")] = '\0';
        if( strncmp(line, "from ", 5) == 0 )
            snprintf(g_app_editor_restore.from, sizeof(g_app_editor_restore.from), "%s", line + 5);
        else if( sscanf(line, "camera %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6 && v[2] >= 0
            && v[2] <= 3 )
        {
            g_app_editor_restore.have_camera = 1;
            g_app_editor_restore.camera.x = v[0];
            g_app_editor_restore.camera.z = v[1];
            g_app_editor_restore.camera.level = v[2];
            g_app_editor_restore.camera.yaw = v[3];
            g_app_editor_restore.camera.pitch = v[4];
            g_app_editor_restore.camera.zoom = v[5];
        }
        else if( sscanf(line, "square %d %d", &v[0], &v[1]) == 2
                 && g_app_editor_restore.square_count < EDITOR_UI_OPEN_SET_MAX )
        {
            g_app_editor_restore.squares[g_app_editor_restore.square_count].map_x = v[0];
            g_app_editor_restore.squares[g_app_editor_restore.square_count].map_z = v[1];
            g_app_editor_restore.square_count++;
        }
        else if( sscanf(line, "doc %d %n", &kind, &used) == 1 && used > 0 && kind >= 0
                 && kind < EDITOR_DOC_KIND_COUNT && g_app_editor_restore.doc_count < APP_EDITOR_RESTORE_DOCS )
        {
            g_app_editor_restore.docs[g_app_editor_restore.doc_count].kind = kind;
            snprintf(g_app_editor_restore.docs[g_app_editor_restore.doc_count].key, EDITOR_DOC_KEY_MAX, "%s",
                line + used);
            g_app_editor_restore.doc_count++;
        }
        else if( strncmp(line, "play ", 5) == 0 && line[5] && strlen(line + 5) < sizeof(g_app_editor_restore.plays[0])
                 && g_app_editor_restore.play_count < APP_EDITOR_RESTORE_PLAYS )
            snprintf(g_app_editor_restore.plays[g_app_editor_restore.play_count++], sizeof(g_app_editor_restore.plays[0]),
                "%s", line + 5);
    }
    fclose(file);
    remove(path);
    /* The session's play account is its editor server's (session play_user):
     * the server this process is about to start logs the play client in as
     * the one the session before had, not as a name made from its new game
     * port. One play client per session today: the first account. */
    if( g_app_editor_restore.play_count > 0 )
    {
#if defined(_WIN32)
        _putenv_s("TORIRSMAPED_LIVE_PLAY_USER", g_app_editor_restore.plays[0]);
#else
        setenv("TORIRSMAPED_LIVE_PLAY_USER", g_app_editor_restore.plays[0], 1);
#endif
        g_app_editor_restore.plays_pending = 1;
    }
    /* Read: not for whatever this process starts. */
#if defined(_WIN32)
    _putenv("TORIRS_EDITOR_SWAP_RESTORE=");
#else
    unsetenv("TORIRS_EDITOR_SWAP_RESTORE");
#endif
    g_app_editor_restore.pending = 1;
}

/** The camera put at `want` exactly: a pose put and read back differs by a
 *  few units of zoom (the eye is placed from the distance, then the distance
 *  is measured from where it landed), so the difference is put back until it
 *  reads what it read before the swap. 0 while the tile is not in the scene. */
static int
app_editor_restore_camera(
    struct App* app,
    const struct EditorViewCamera* want)
{
    struct EditorViewCamera put = *want;
    struct EditorViewCamera got;

    assert(app);
    assert(want);
    for( int round = 0; round < 4; round++ )
    {
        if( !EditorView_AppWorldCameraSet(app, &put) )
            return 0;
        if( !EditorView_AppWorldCamera(app, want->level, &got) )
            return 1;
        if( got.zoom == want->zoom && got.pitch == want->pitch )
            return 1;
        put.zoom += want->zoom - got.zoom;
        put.pitch += want->pitch - got.pitch;
    }
    return 1;
}

/** The play clients the session before ran start again, on their accounts,
 *  once this session's game server answers -- which, on a revconfig with no
 *  pair built yet, is after its first pair build. A client already running
 *  (a joined session's) is left alone. */
static void
app_editor_restore_plays(struct App* app)
{
    struct Editor_Panel* panel;
    const struct Editor_LiveModel* live;

    assert(app);
    if( !g_app_editor_restore.plays_pending || !app->map_editor )
        return;
    panel = &app->map_editor->editor_panel;
    if( !panel->built || !panel->ui )
        return;
    live = Editor_LivePanelModel(panel->ui);
    if( !live )
    {
        g_app_editor_restore.plays_pending = 0;
        return;
    }
    if( live->state != TORIRSMAPED_LIVE_ATTACHED )
        return;
    g_app_editor_restore.plays_pending = 0;
    if( live->play_state == TORIRSMAPED_PLAY_ONLINE || live->play_state == TORIRSMAPED_PLAY_STARTING )
        return;
    Editor_UiLog(panel->ui, "editor: the play client the revconfig before had (%.31s) starts again here",
        g_app_editor_restore.plays[0]);
    TORIRS_REPORT("app: the play client the revconfig before had (%s) starts again here\n",
        g_app_editor_restore.plays[0]);
    (void)Editor_Live_Play(panel->ui);
}

/** Once a frame while a swap's capture waits for the new session: the
 *  squares and documents are asked for once (a document the new revconfig
 *  does not have is refused by its server and stays closed), and the camera
 *  is put back as soon as its square is in the scene -- or given up after a
 *  minute, where the new revconfig has no such square. */
static void
app_editor_restore_poll(struct App* app)
{
    struct Editor_Panel* panel;
    int64_t const now = LaunchSessions_MonotonicMs(NULL);

    assert(app);
    app_editor_restore_plays(app);
    if( !g_app_editor_restore.pending || !app->map_editor )
        return;
    panel = &app->map_editor->editor_panel;
    if( !panel->built || !panel->ui )
        return;
    if( !g_app_editor_restore.asked )
    {
        int opened = 0;
        g_app_editor_restore.asked = 1;
        g_app_editor_restore.camera_until_ms = now + APP_EDITOR_RESTORE_CAMERA_MS;
        if( g_app_editor_restore.square_count > 0 && panel->ui->hooks.open_square_set )
            panel->ui->hooks.open_square_set(panel->ui->hooks_user, g_app_editor_restore.squares,
                g_app_editor_restore.square_count);
        for( int i = 0; i < g_app_editor_restore.doc_count; i++ )
            opened += Editor_OpenDocAsync(app->map_editor->session,
                          (enum Editor_DocKind)g_app_editor_restore.docs[i].kind, g_app_editor_restore.docs[i].key)
                      >= 0;
        TORIRS_REPORT("app: the revconfig before this one had %d square(s) and %d document(s) open: opening them "
                      "again where this one has them (%d asked)\n",
            g_app_editor_restore.square_count, g_app_editor_restore.doc_count, opened);
        return;
    }
    /* After the squares' own load has put its camera on the first one. */
    if( panel->sq_set_count > 0 || panel->sq_goto_pending || WorldLoadState_Inflight(&app->world_load) )
        return;
    if( g_app_editor_restore.have_camera && !app_editor_restore_camera(app, &g_app_editor_restore.camera) )
    {
        if( now < g_app_editor_restore.camera_until_ms )
            return;
        TORIRS_REPORT("app: the camera stays where this revconfig opened: tile %d,%d is not in its scene\n",
            (int)g_app_editor_restore.camera.x / 128, (int)g_app_editor_restore.camera.z / 128);
    }
    /* Said where a person looks, last (after the documents' own lines): the
     * window changed under them. */
    if( g_app_editor_restore.from[0] )
    {
        Editor_UiStatus(panel->ui, "Switched to %.48s from %.48s",
            Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "this revconfig",
            g_app_editor_restore.from);
        Editor_UiLog(panel->ui, "editor: switched to %.48s from %.48s",
            Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "this revconfig",
            g_app_editor_restore.from);
    }
    g_app_editor_restore.pending = 0;
}

/* ---- Reopen the last revconfig ---------------------------------------------
 *
 * editor_recent.ini's [revconfig] says which revconfig the editor last opened
 * and whether a start opens it again (reopen, default 1). A start opens it
 * instead of its manifest's when the two client revconfigs differ only in
 * their pack revconfig (the same revision: the boot already read is that
 * one's); another revision is said and left to File > Open revconfig. With
 * none recorded (the first run) or one no longer in the tree, the Open
 * revconfig picker opens once the editor does -- not in a window an agent
 * drives, whose fresh settings would show it every time. */

static struct
{
    /** Open the picker once the editor opens. */
    int picker;
    /** The window is driven through an agent port (decided at boot). */
    int agent;
} g_app_editor_reopen;

/** 1 when the client revconfigs of `from` and `to` differ in nothing but
 *  their [pack] revconfig line (comments and blank lines aside). */
static int
app_editor_same_client_revconfig(
    const char* repo_root,
    const char* from,
    const char* to)
{
    char path[2][1400];
    FILE* file[2];
    char line[2][1024];
    int same = 1;

    assert(repo_root);
    assert(from);
    assert(to);
    snprintf(path[0], sizeof(path[0]), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, from, from);
    snprintf(path[1], sizeof(path[1]), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, to, to);
    file[0] = fopen(path[0], "rb");
    file[1] = fopen(path[1], "rb");
    if( !file[0] || !file[1] )
        same = 0;
    while( same )
    {
        int got[2];
        for( int f = 0; f < 2; f++ )
        {
            got[f] = 0;
            while( fgets(line[f], sizeof(line[f]), file[f]) )
            {
                char* at = line[f] + strspn(line[f], " \t");
                at[strcspn(at, "\r\n")] = '\0';
                for( size_t n = strlen(at); n > 0 && (at[n - 1] == ' ' || at[n - 1] == '\t'); n-- )
                    at[n - 1] = '\0';
                if( !at[0] || at[0] == ';' || at[0] == '#' )
                    continue;
                if( strncmp(at, "revconfig", 9) == 0 && strstr(at, "pack_revconfig_") )
                    continue;
                memmove(line[f], at, strlen(at) + 1);
                got[f] = 1;
                break;
            }
        }
        if( !got[0] && !got[1] )
            break;
        if( got[0] != got[1] || strcmp(line[0], line[1]) != 0 )
            same = 0;
    }
    if( file[0] )
        fclose(file[0]);
    if( file[1] )
        fclose(file[1]);
    return same;
}

/** At boot, before the editor server starts: the revconfig the editor last
 *  opened, in place of the manifest's when the boot already read is its. */
static void
app_editor_reopen_last(struct App* app)
{
    const char* path = Editor_RecentPath();
    const char* repo_root = app->cfg.map_editor.repo_root ? app->cfg.map_editor.repo_root : ".";
    const char* pack = app->revconfig_profile.pack_revconfig;
    char current[64] = "";
    char client[1400];
    struct Editor_Recent recent;
    FILE* file;
    char* data;
    long size = 0;

    assert(app);
    g_app_editor_reopen.agent = EditorServerChild_AgentDriven();
    /* A swap's relaunch opens what it was asked to. */
    if( getenv("TORIRS_EDITOR_SWAP_RESTORE") )
        return;
    if( strncmp(pack, "pack_revconfig_", 15) == 0 && strlen(pack) > 19 && strlen(pack) - 19 < sizeof(current) )
        snprintf(current, sizeof(current), "%.*s", (int)(strlen(pack) - 19), pack + 15);
    Editor_RecentInit(&recent);
    file = path ? fopen(path, "rb") : NULL;
    if( file )
    {
        if( fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) > 0 && size < 1024 * 1024
            && fseek(file, 0, SEEK_SET) == 0 )
        {
            data = ToriMem_Alloc(ToriMem_Process(), (size_t)size);
            assert(data);
            if( fread(data, 1, (size_t)size, file) == (size_t)size )
                (void)Editor_RecentDecode(&recent, data, (int)size);
            ToriMem_Free(ToriMem_Process(), data);
        }
        fclose(file);
    }
    if( !recent.revconfig[0] )
    {
        g_app_editor_reopen.picker = 1;
        return;
    }
    snprintf(client, sizeof(client), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, recent.revconfig,
        recent.revconfig);
    file = fopen(client, "rb");
    if( !file )
    {
        TORIRS_REPORT("app: the revconfig this editor last opened, %s, is not in this repository any more\n",
            recent.revconfig);
        g_app_editor_reopen.picker = 1;
        return;
    }
    fclose(file);
    if( recent.reopen_off || !current[0] || strcmp(current, recent.revconfig) == 0 )
        return;
    if( !app_editor_same_client_revconfig(repo_root, current, recent.revconfig) )
    {
        TORIRS_REPORT("app: this editor last had revconfig %s open, another revision than this manifest's %s: "
                      "File > Open revconfig opens it\n",
            recent.revconfig, current);
        return;
    }
    snprintf(app->revconfig_profile.pack_revconfig, sizeof(app->revconfig_profile.pack_revconfig),
        "pack_revconfig_%s.ini", recent.revconfig);
    Editor_AllocSetPackRevconfig(app->revconfig_profile.pack_revconfig);
    TORIRS_REPORT("app: opening revconfig %s, the one this editor last had open (its manifest says %s; "
                  "[revconfig] reopen = 0 in %s keeps the manifest's)\n",
        recent.revconfig, current, path ? path : "editor_recent.ini");
}

/** Once the editor opens: remember its revconfig for the next start, and
 *  offer the picker when there was none to reopen. */
static void
app_editor_reopen_opened(struct App* app)
{
    struct EditorUi* ui;

    assert(app);
    if( !app->map_editor || !app->map_editor->editor_panel.ui )
        return;
    ui = app->map_editor->editor_panel.ui;
    if( Editor_AllocPackRevconfig()[0] && Editor_AllocPackRevconfigLabel()[0] )
        Editor_RecentSetRevconfig(&ui->recent, Editor_AllocPackRevconfigLabel());
    if( g_app_editor_reopen.picker && !g_app_editor_reopen.agent )
        (void)Editor_Revconfig_Open(ui);
    g_app_editor_reopen.picker = 0;
}

/** File > Open revconfig (EditorServerChild_RequestSwap), after the save
 *  guard: this session ends -- the window closes through its normal
 *  teardown, which leaves the editor server (it stops, and with it the game
 *  server and the play clients it started, unless another window is in its
 *  session) -- and the editor starts again on the chosen revconfig's client
 *  revconfig, opening what this window had open. Once a frame. */
void
app_editor_swap_poll(struct App* app)
{
    char world[64];
    char client_revconfig[1400];
    char restore[1400];
    const char* repo_root;
    FILE* probe;

    assert(app);
    app_editor_restore_poll(app);
    if( !EditorServerChild_TakeSwap(world, sizeof(world)) )
        return;
#if defined(__EMSCRIPTEN__)
    /* No client revconfig to probe here (the page's files are fetched at
     * boot) and no process to relaunch: the page opens the revconfig. */
    (void)client_revconfig;
    (void)restore;
    (void)repo_root;
    (void)probe;
    if( web_editor_open_revconfig(world) )
        TORIRS_REPORT("app: opening revconfig %s through the session service; this tab loads its editor\n", world);
    else
        TORIRS_ERR("app: cannot open revconfig %s: this page has no session service to open it "
                   "(tools/websession/websession.py)\n", world);
    return;
#endif
    repo_root = app->cfg.map_editor.repo_root ? app->cfg.map_editor.repo_root : ".";
    snprintf(client_revconfig, sizeof(client_revconfig), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, world,
        world);
    probe = fopen(client_revconfig, "rb");
    if( !probe )
    {
        TORIRS_ERR("app: cannot open revconfig %s: no client revconfig at %s (New and New from make one)\n", world,
            client_revconfig);
        return;
    }
    fclose(probe);
    app_editor_restore_capture(app);
    if( !EditorServerChild_RelaunchAtExit(client_revconfig) )
    {
        g_app_editor_restore.pending = 0;
        TORIRS_ERR("app: cannot open revconfig %s: this editor cannot start itself again\n", world);
        return;
    }
    /* The new process opens what this one had open (app_editor_restore_read_once). */
    snprintf(restore, sizeof(restore), "%s/build/maped_server/swap_restore_%s_%lld.txt", repo_root, world,
        (long long)LaunchSessions_MonotonicMs(NULL));
    if( app_editor_restore_write(restore) )
    {
#if defined(_WIN32)
        _putenv_s("TORIRS_EDITOR_SWAP_RESTORE", restore);
#else
        setenv("TORIRS_EDITOR_SWAP_RESTORE", restore, 1);
#endif
    }
    g_app_editor_restore.pending = 0;
    TORIRS_REPORT("app: closing this revconfig's session; the editor starts again on revconfig %s (%s) and opens "
                  "what this window has open\n",
        world, client_revconfig);
    EditorView_RequestExit();
}

void
app_editor_child_poll(struct App* app)
{
    assert(app);
#if !defined(__EMSCRIPTEN__)
    /* The web build starts no child (EditorServerChild_Wanted answers 0
     * there) and has no TcpBegin: its link is the page's io_server proxy. */
    if( g_app_editor_child.state == APP_EDITOR_CHILD_STARTING )
    {
        int const port = EditorServerChild_Port(&g_app_editor_child.child);
        if( port < 0 )
        {
            app_editor_child_fall_back(app);
            return;
        }
        if( port == 0 )
            return;
        if( !Editor_HostOpenMapEdTcpBegin(&g_app_editor_child.host, port, TORIRSMAPED_ROLE_GENERIC, 0) )
        {
            TORIRS_ERR("app: the editor server said port %d but does not accept\n", port);
            app_editor_child_fall_back(app);
            return;
        }
        g_app_editor_child.state = APP_EDITOR_CHILD_CONNECTING;
        TORIRS_REPORT("app: starting editor server: listening on 127.0.0.1:%d, opening its tree\n", port);
    }
#endif
    if( g_app_editor_child.state == APP_EDITOR_CHILD_CONNECTING )
    {
        int const ready = Editor_HostMapEdConnectPoll(&g_app_editor_child.host);
        if( ready == 0 )
            return;
        if( ready < 0 )
        {
            Editor_HostClose(&g_app_editor_child.host);
            if( g_app_editor_child.daemon )
            {
                TORIRS_ERR("app: ToriRSMapEd at %s refused or did not answer — the map editor is disabled this "
                           "session\n",
                    g_app_editor_child.label);
                g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
                return;
            }
            app_editor_child_fall_back(app);
            return;
        }
        g_app_editor_child.state = APP_EDITOR_CHILD_SERVING;
        if( !g_app_editor_child.daemon )
            snprintf(g_app_editor_child.label, sizeof(g_app_editor_child.label),
            "%s (ToriRSMapEd %s %d, 127.0.0.1:%d%s%s)", app->cfg.map_editor.content_dir,
            g_app_editor_child.child.joined ? "joined, port" : "pid",
            g_app_editor_child.child.joined ? g_app_editor_child.child.port : g_app_editor_child.child.pid,
            g_app_editor_child.child.port,
            g_app_editor_child.child.world[0] ? ", revconfig " : "", g_app_editor_child.child.world);
        if( !app_editor_world_from_server(&g_app_editor_child.host, g_app_editor_child.label) )
        {
            /* Not a failure to start: serving it embedded would serve the
             * same refusal. The editor stays off. */
            Editor_HostClose(&g_app_editor_child.host);
            EditorServerChild_Stop(&g_app_editor_child.child);
            g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
            return;
        }
        TORIRS_REPORT("app: editor server ready after %d ms\n",
            (int)(LaunchSessions_MonotonicMs(NULL) - g_app_editor_child.started_ms));
        app_editor_boot_finish(app, &g_app_editor_child.host, g_app_editor_child.label);
        memset(&g_app_editor_child.host, 0, sizeof(g_app_editor_child.host));
        app_editor_child_reload_world(app);
        if( g_app_editor_child.daemon )
            return;
        /* Started again by a swap to another revision: what was open. */
        app_editor_restore_read_once();
        app_editor_reopen_opened(app);
    }
}

int
app_editor_child_starting(void)
{
    return g_app_editor_child.state == APP_EDITOR_CHILD_STARTING
           || g_app_editor_child.state == APP_EDITOR_CHILD_CONNECTING;
}

/** After the session closed (App_Shutdown): end the child. */
void
app_editor_child_stop(void)
{
    if( g_app_editor_child.state == APP_EDITOR_CHILD_CONNECTING )
        Editor_HostClose(&g_app_editor_child.host);
    /* A served session may have other windows in it (they joined): leave it
     * to them rather than stopping it under them. */
    if( g_app_editor_child.state == APP_EDITOR_CHILD_SERVING )
        EditorServerChild_Leave(&g_app_editor_child.child);
    else
        EditorServerChild_Stop(&g_app_editor_child.child);
    g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
}

/*
 * An editor boot: the editor session, over the server the manifest picks.
 *
 * The session is a client of ToriRSMapEd, and the manifest picks the
 * deployment the same way [net:boot] picks the game server:
 * `server=embed` (default) hosts the server inside this process over
 * content_dir, `server=tcp` dials the torirsmaped daemon — which is what
 * enables the editor even without a content_dir of its own, since the
 * daemon owns the tree in that deployment.
 */
void
app_editor_session_boot(
    struct App* app,
    struct AppConfig const* cfg)
{
    assert(app);
    assert(cfg);
    if( !MapEditorConfig_IsEditorBoot(&cfg->map_editor) )
        return;

    struct EditorHost editor_host = { NULL, NULL };

    /* The world the editor makes content for (editor_alloc.h): the pack
     * revconfig this client revconfig names, by its own name. A labelled
     * revision's (osrs243, osrs1) client half is its cache; a world's
     * (torirs, torirs_extras) records go to its own folder. */
    Editor_AllocSetPackRevconfig(app->revconfig_profile.pack_revconfig);
    char editor_label[600];
    char editor_child_binary[1024];
    int editor_ok;

    /* Which world is served is the SERVER's to say (FACT_WORLD,
     * app_editor_world_from_server) whenever it is another process: a
     * TCP daemon, the child below, the web page's proxy. Only an
     * embedded server shares this process's tree, and only then is the
     * world found in it here. */
    if( cfg->map_editor.server == BOOTMANIFEST_EDITOR_SERVER_TCP )
    {
        char const* maped_host = cfg->map_editor.server_host && cfg->map_editor.server_host[0]
                                     ? cfg->map_editor.server_host
                                     : "localhost";
        snprintf(
            editor_label,
            sizeof(editor_label),
            "maped://%s:%d",
            maped_host,
            cfg->map_editor.server_port > 0 ? cfg->map_editor.server_port : TORIRSMAPED_DEFAULT_PORT);
        /* A client with a world is a VIEWER; `client=` joins a Client
         * another connection already started, so several processes can
         * share one selection. Dialled without waiting for HELLO (on the
         * web a page cannot wait inside C at all): the editor opens on
         * the frame the server answers (app_editor_child_poll), its
         * world taken from the server there. */
        Editor_HostMapEdSetWindow(1);
        if( !Editor_HostOpenMapEdDialBegin(&g_app_editor_child.host, maped_host, cfg->map_editor.server_port,
                TORIRSMAPED_ROLE_VIEWER, (uint32_t)cfg->map_editor.client_id) )
        {
            TORIRS_ERR("app: cannot reach ToriRSMapEd at %s — the map editor is disabled this session\n",
                editor_label);
            return;
        }
        g_app_editor_child.daemon = 1;
        snprintf(g_app_editor_child.label, sizeof(g_app_editor_child.label), "%s", editor_label);
        g_app_editor_child.state = APP_EDITOR_CHILD_CONNECTING;
        g_app_editor_child.started_ms = LaunchSessions_MonotonicMs(NULL);
        return;
    }
    else if( EditorServerChild_Wanted(editor_child_binary, sizeof(editor_child_binary)) )
    {
        /* The server as its own process (editor/editor_server_child.h):
         * started here, finished by app_editor_child_poll on the frame
         * it answers. The window does not wait for it. */
        if( !editor_child_binary[0] )
        {
            TORIRS_ERR("app: no torirsmaped beside this binary or in its object folder (build it: make -C src "
                       "torirsmaped with this build's PLATFORM_OBJ_BASE, or set TORIRS_MAPED_BINARY); the map "
                       "editor is disabled this session (TORIRS_MAPED_SERVER=embed runs one inside the editor, "
                       "without a session)\n");
            return;
        }
        app_editor_reopen_last(app);
        Editor_HostMapEdSetWindow(1);
        /* Before the server starts: a swap's play account is its. */
        app_editor_restore_read_once();
        if( !EditorServerChild_Start(&g_app_editor_child.child, editor_child_binary,
                cfg->map_editor.content_dir, cfg->map_editor.repo_root, app->revconfig_profile.pack_revconfig,
                cfg->map_editor.read_only) )
        {
            app_editor_child_fall_back(app);
            return;
        }
        g_app_editor_child.state = APP_EDITOR_CHILD_STARTING;
        g_app_editor_child.started_ms = LaunchSessions_MonotonicMs(NULL);
        TORIRS_REPORT("app: starting editor server (pid %d); the editor opens when it answers\n",
            g_app_editor_child.child.pid);
        return;
    }
    else
    {
        char world_line[1400];

        /* Embedded: the tree is this process's. A world not made yet is
         * refused here, not edited into the tree or another world's
         * folders. */
        if( Editor_AllocWorldDescribe(cfg->map_editor.content_dir, world_line, sizeof(world_line))
            == EDITOR_ALLOC_WORLD_UNMADE )
        {
            TORIRS_ERR("app: %s -- the map editor is disabled this session\n", world_line);
            return;
        }
        TORIRS_LOG("app: map editor %s\n", world_line);
        Editor_AllocSetActiveWorld(cfg->map_editor.content_dir);
        snprintf(editor_label, sizeof(editor_label), "%s (embedded ToriRSMapEd, no session)",
            cfg->map_editor.content_dir);
        /* TORIRS_MAPED_SERVER=embed (the unit tests' mode, and the web's):
         * the server in this process over the tree itself -- no session
         * folder, no game server at open. Its builds start through this
         * platform's spawner. */
        ToriRSMapEd_SetSpawner(LaunchSessions_SystemSpawner());
        editor_ok = Editor_HostOpenMapEdEmbed(&editor_host, cfg->map_editor.content_dir, cfg->map_editor.repo_root);
    }

    /* An unreachable daemon is a deployment state, not a build defect:
     * boot the client without the editor and say why, rather than booting
     * an editor whose every operation would fail one at a time. */
    if( !editor_ok )
    {
        TORIRS_ERR(
            "app: cannot reach ToriRSMapEd at %s — the map editor is disabled "
            "this session\n",
            editor_label);
        return;
    }

    app_editor_boot_finish(app, &editor_host, editor_label);
}
