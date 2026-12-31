/*
 * The title screen, as a player uses it: `make -C v4 test-title`. Mouse and keys come over the
 * command bus, and a made-up server answers (recorded_server.h): the form, a wrong password, the
 * login, the logout.
 */
#include "bootmanifest/bootmanifest.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/rs_login_replies.h"
#include "input/torirs_keymap.h"
#include "interface/interface.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "recorded_server.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "title/title.h"
#include "toridraw.h"
#include "ui/uitree_emit.h"

#include <time.h>

#define NAME "somebody"
#define PASSWORD "secret7"
#define REPLY_WRONG_PASSWORD 3

static struct PlatformX_IO* g_px;

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static void
use_scene(
    void* user,
    struct ToriDraw_Scene* scene)
{}

static void
frames(
    struct GameCore* core,
    int count)
{
    static uint64_t now = 1000000;

    for( ; count > 0; count-- )
    {
        now += 20000;
        GameCore_Turn(core, now, now + 20000);
        GameCore_EndFrame(core, now + 20000);
    }
}

/* ---- the hands ---- */

static void
type(
    struct GameCore* core,
    char const* text)
{
    for( ; *text; text++ )
    {
        (void)CmdBus_PushKeyEvent(GameCore_CommandBus(core), -1, *text, 0);
        frames(core, 1);
    }
}

static void
press(
    struct GameCore* core,
    int key)
{
    (void)CmdBus_PushKeyEvent(GameCore_CommandBus(core), key, 0, 0);
    frames(core, 1);
}

static bool
shows(
    struct GameCore* core,
    char const* text)
{
    struct UITreeEmitBuffer const* const list = core->picture.interface;

    for( int i = 0; list && i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_TEXT && list->cmds[i].text &&
            strstr(list->cmds[i].text, text) )
            return true;
    return false;
}

/* Where the words are, as a player finds a button. */
static void
place_of(
    struct GameCore* core,
    char const* text,
    int* x,
    int* y)
{
    struct UITreeEmitBuffer const* const list = core->picture.interface;

    *x = -1;
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_TEXT && list->cmds[i].text &&
            strcmp(list->cmds[i].text, text) == 0 )
        {
            *x = list->cmds[i].x + list->cmds[i].w / 2;
            *y = list->cmds[i].y + list->cmds[i].h / 2;
        }
    if( *x < 0 )
        printf("     no \"%s\"\n", text);
    CHECK(*x >= 0);
}

static void
button(
    struct GameCore* core,
    enum ToriRS_CmdType down_or_up,
    int x,
    int y)
{
    (void)CmdBus_PushMouseMove(GameCore_CommandBus(core), x, y);
    (void)CmdBus_PushMouseButton(GameCore_CommandBus(core), down_or_up, TORIRSM_LEFT, x, y);
    frames(core, 1);
}

static void
click(
    struct GameCore* core,
    char const* text)
{
    int x;
    int y;

    place_of(core, text, &x, &y);
    button(core, TORIRS_CMD_INPUT_MOUSE_DOWN, x, y);
    button(core, TORIRS_CMD_INPUT_MOUSE_UP, x, y);
}

/* ---- */

static int g_existing_x; /* the button of the front menu */
static int g_existing_y;

static void
wait_for_title(struct GameCore* core)
{
    for( int i = 0; i < 400 && !(core->title.title && Title_IsBuilt(core->title.title)); i++ )
        frames(core, 1);
    CHECK(core->title.title);
    CHECK(Title_IsBuilt(core->title.title));
    frames(core, 1);
}

static void
test_comes(struct GameCore* core)
{
    int pictures = 0;

    wait_for_title(core);
    CHECK(shows(core, "Welcome to RuneScape"));
    place_of(core, "Existing User", &g_existing_x, &g_existing_y);
    for( int i = 0; i < core->picture.interface->count; i++ )
    {
        struct UITreeEmitDesc const* const it = &core->picture.interface->cmds[i];

        if( it->kind != UITREE_EMIT_SPRITE )
            continue;
        CHECK(it->scene_id > 0);
        CHECK(Scene_Get(core->scene, it->scene_id));
        pictures++;
    }
    CHECK(pictures >= 3); /* the wall, the logo, the box */
    CHECK(!Title_HasFocusedField(core->title.title));
    OK("the front menu, with %d pictures, each of them there", pictures);
}

static void
log_in(struct GameCore* core)
{
    type(core, NAME);
    CHECK(shows(core, NAME));
    press(core, TORIRS_OSRSKEY_TAB);
    type(core, PASSWORD);
    CHECK(!shows(core, PASSWORD)); /* stars */
    CHECK(shows(core, "*******"));
    CHECK(Session_Network(core->session)->state == TORIRS_NET_DISCONNECTED);
    press(core, TORIRS_OSRSKEY_ENTER);
    CHECK(Session_Network(core->session)->state == TORIRS_NET_LOGIN);
    CHECK(strcmp(Session_Network(core->session)->username, NAME) == 0);
    CHECK(strcmp(Session_Network(core->session)->password, PASSWORD) == 0);
    CHECK(shows(core, RS_LoginReplies_String(&core->revision->words, "connecting")));
}

static void
test_refused(
    struct GameCore* core,
    struct Server* server)
{
    uint8_t const reply = REPLY_WRONG_PASSWORD;
    struct RS_LoginReply const* const words =
        RS_LoginReplies_Get(&core->revision->words, REPLY_WRONG_PASSWORD);
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    click(core, "Existing User");
    CHECK(Title_HasFocusedField(core->title.title));
    log_in(core);
    serve(server); /* the first word */
    server_give(server, 1000);
    frames(core, 1);
    while( ToriRS_Network_PopOut(Session_Network(core->session), &header, payload) )
        continue; /* the block, to which there is another answer than serve()'s */
    send_bytes(server, &reply, 1);
    server_give(server, 1000);
    frames(core, 2);
    CHECK(words);
    CHECK(words->line[0][0] || words->line[1][0]);
    for( int i = 0; i < 3; i++ )
        CHECK(!words->line[i][0] || shows(core, words->line[i]));
    CHECK(core->title.title);
    CHECK(Session_Network(core->session)->state == TORIRS_NET_DISCONNECTED);
    OK("a wrong password: \"%s\"", words->line[0][0] ? words->line[0] : words->line[1]);
}

static void
test_login_and_logout(
    struct GameCore* core,
    struct Server* server)
{
    /* After that answer the revision may show another page than the form. */
    if( shows(core, "Try again") )
        click(core, "Try again");
    CHECK(Title_HasFocusedField(core->title.title));
    for( int field = 0; field < 2; field++ )
    {
        for( int i = 0; i < 20; i++ )
            press(core, TORIRS_OSRSKEY_BACKSPACE);
        press(core, TORIRS_OSRSKEY_TAB);
    }
    CHECK(!shows(core, NAME));
    press(core, TORIRS_OSRSKEY_TAB); /* from the password, where the caret was, to the name */
    log_in(core);
    for( int i = 0; i < 20 && core->title.title; i++ )
    {
        serve(server);
        server_give(server, 1000);
        frames(core, 1);
    }
    CHECK(!core->title.title); /* it is let go */
    CHECK(Session_IsInGame(core->session));
    OK("a login: the title is let go");

    send_tick(server, 0);
    server_give(server, 1 << 20);
    frames(core, 20);
    CHECK(Interface_TopGroup(core->interface) >= 0);
    CHECK(!shows(core, "Existing User"));
    send_named(server, PKT_NAME_LOGOUT, 0, 0);
    server_give(server, 1000);
    frames(core, 2);
    wait_for_title(core);
    CHECK(shows(core, "Existing User"));
    CHECK(!shows(core, NAME));
    click(core, "Existing User");
    CHECK(Title_HasFocusedField(core->title.title));
    OK("a logout: it is there again, and knows no name");
}

/* As v3: a press that nobody could take yet counts for as long as it is held. */
static void
test_held_while_it_loads(struct GameCore* core)
{
    frames(core, 1);
    CHECK(!core->title.title || !Title_IsBuilt(core->title.title));
    button(core, TORIRS_CMD_INPUT_MOUSE_DOWN, g_existing_x, g_existing_y);
    CHECK(!core->title.title || !Title_IsBuilt(core->title.title));
    wait_for_title(core);
    button(core, TORIRS_CMD_INPUT_MOUSE_UP, g_existing_x, g_existing_y);
    CHECK(Title_HasFocusedField(core->title.title));
    OK("a button held from the loading bar into the title");
}

int
main(void)
{
    static struct GameConfig const config = { .manifest_path = MANIFEST,
                                              .canvas_width = 765,
                                              .canvas_height = 503 };
    static struct SceneRenderer const nobody = { 0 };
    static struct GameHost host = {
        .service_io = service_io, .now_us = now_us, .renderer = &nobody, .use_scene = use_scene
    };
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct Server server;
    struct GameCore* core;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk || !recording_open(0) )
    {
        printf("title: FAIL, there is no cache.osrs243 or no recording: nothing was tested\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    host.store = g_px;
    core = GameCore_New(&config, &host);
    server_start(&server, core->session);
    test_comes(core);
    test_refused(core, &server);
    test_login_and_logout(core, &server);
    GameCore_Free(core);
    server_stop(&server);
    core = GameCore_New(&config, &host);
    test_held_while_it_loads(core);
    GameCore_Free(core);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("title: ok\n");
    return 0;
}
