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
#include "interface/interface.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_credential_form.h"
#include "platform/platform_x_io.h"
#include "recorded_server.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "settings/settings.h"
#include "test/run_frame.h"
#include "title/title.h"
#include "title_input.h"
#include "toridraw.h"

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

static IoServer g_serves = service_io;

static int g_existing_x; /* the button of the front menu */
static int g_existing_y;

static void
test_comes(struct GameCore* core)
{
    int pictures = 0;

    wait_for_title(core);
    CHECK(shows(core, "Welcome to RuneScape"));
    place_of(core, "Existing User", &g_existing_x, &g_existing_y);
    for( int i = 0; i < core->picture.interface_list->count; i++ )
    {
        struct UITreeEmitDesc const* const it = &core->picture.interface_list->cmds[i];

        if( it->kind != UITREE_EMIT_SPRITE )
            continue;
        CHECK(it->scene_id > 0);
        CHECK(Scene_GetAsset(core->scene, it->scene_id));
        pictures++;
    }
    CHECK(pictures >= 3); /* the wall, the logo, the box */
    CHECK(!Title_HasFocusedField(&core->title));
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
    CHECK(GameCore_GetNetwork(core)->state == TORIRS_NET_DISCONNECTED);
    press(core, TORIRS_OSRSKEY_ENTER);
    CHECK(GameCore_GetNetwork(core)->state == TORIRS_NET_LOGIN);
    CHECK(strcmp(GameCore_GetNetwork(core)->username, NAME) == 0);
    CHECK(strcmp(GameCore_GetNetwork(core)->password, PASSWORD) == 0);
    CHECK(shows(core, RS_LoginReplies_String(&core->revision->texts, "connecting")));
}

/* What the platform is told of the form in the frame that has just been. False: nothing. */
static bool
take_form(
    struct GameCore* core,
    struct PlatformCredentialForm* form)
{
    bool const told = GameCore_TakeLoginForm(core, form);
    struct PlatformCredentialForm again;

    CHECK(!GameCore_TakeLoginForm(core, &again)); /* once */
    return told;
}

/* A browser has fields of its own over the form: it is told where the drawn ones are, and what is
 * put into its own comes over the bus. The form is open and empty. */
static void
log_in_with_fields_of_platform(struct GameCore* core)
{
    struct ToriRS_CmdBus* const bus = GameCore_CommandBus(core);
    struct PlatformCredentialForm form;
    int x;
    int y;

    Title_InvalidateLayout(&core->title);
    frames(core, 1);
    CHECK(take_form(core, &form));
    CHECK(form.showing && !form.connecting && !form.in_game);
    CHECK(form.focus == 0 && form.password_len == 0 && !form.username[0]);
    for( int i = 0; i < 80; i++ )
    {
        frames(core, 1);
        CHECK(!take_form(core, &form)); /* the caret goes on and off */
    }
    CmdBus_PushCredentialText(bus, 0, NAME);
    CmdBus_PushCredentialText(bus, 1, PASSWORD);
    CmdBus_PushCredentialFocus(bus, 1);
    frames(core, 1);
    CHECK(take_form(core, &form));
    CHECK(strcmp(form.username, NAME) == 0);
    CHECK(form.password_len == (int)strlen(PASSWORD) && form.focus == 1);
    place_of(core, "Login: " NAME, &x, &y);
    CHECK(x > form.x[0] && x < form.x[0] + form.w[0]);
    CHECK(y > form.y[0] && y <= form.y[0] + form.h[0]); /* the letters stand in the box */
    CHECK(form.y[1] > form.y[0] && form.y[1] < form.y[0] + 2 * form.h[0]);
    CmdBus_PushCredentialSubmit(bus);
    frames(core, 1);
    CHECK(strcmp(GameCore_GetNetwork(core)->username, NAME) == 0);
    CHECK(strcmp(GameCore_GetNetwork(core)->password, PASSWORD) == 0);
    CHECK(take_form(core, &form));
    CHECK(form.showing && form.connecting);
    OK("fields of the platform over the form, at %d,%d and %d,%d: filled in and sent",
       form.x[0],
       form.y[0],
       form.x[1],
       form.y[1]);
}

static void
test_refused(
    struct GameCore* core,
    struct Server* server)
{
    uint8_t const reply = REPLY_WRONG_PASSWORD;
    struct RS_LoginReply const* const words =
        RS_LoginReplies_Get(&core->revision->texts, REPLY_WRONG_PASSWORD);
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    click(core, "Existing User");
    CHECK(Title_HasFocusedField(&core->title));
    log_in(core);
    serve(server); /* the link, and the first word */
    server_give(server, 1000);
    frames(core, 1);
    while( ToriRS_Network_PopOut(GameCore_GetNetwork(core), &header, payload) )
        continue; /* the block, to which there is another answer than serve()'s */
    send_bytes(server, &reply, 1);
    server_give(server, 1000);
    frames(core, 2);
    CHECK(words);
    CHECK(words->line[0][0] || words->line[1][0]);
    for( int i = 0; i < 3; i++ )
        CHECK(!words->line[i][0] || shows(core, words->line[i]));
    CHECK(Title_IsOpen(&core->title));
    CHECK(GameCore_GetNetwork(core)->state == TORIRS_NET_DISCONNECTED);
    OK("a wrong password: \"%s\"", words->line[0][0] ? words->line[0] : words->line[1]);
}

static void
test_login_and_logout(
    struct GameCore* core,
    struct Server* server)
{
    struct PlatformCredentialForm form;
    int waited = 0;

    /* After that answer the revision may show another page than the form. */
    if( shows(core, "Try again") )
        click(core, "Try again");
    CHECK(Title_HasFocusedField(&core->title));
    for( int field = 0; field < 2; field++ )
    {
        for( int i = 0; i < 20; i++ )
            press(core, TORIRS_OSRSKEY_BACKSPACE);
        press(core, TORIRS_OSRSKEY_TAB);
    }
    CHECK(!shows(core, NAME));
    press(core, TORIRS_OSRSKEY_TAB); /* from the password, where the caret was, to the name */
    log_in_with_fields_of_platform(core);
    for( int i = 0; i < 20 && Title_IsOpen(&core->title); i++ )
    {
        serve(server);
        server_give(server, 1000);
        frames(core, 1);
    }
    CHECK(!Title_IsOpen(&core->title)); /* it is let go */
    CHECK(!core->title_music.playing);  /* the title's affair no more, but nobody stops it */
    CHECK(Session_IsInGame(core->session));
    CHECK(take_form(core, &form));
    CHECK(form.in_game && !form.showing && !form.password_len);
    OK("a login: the title is let go");

    send_tick(server, 0);
    server_give(server, 1 << 20);
    frames(core, 20);
    CHECK(Interface_TopGroup(core->interface) >= 0);
    CHECK(!shows(core, "Existing User"));
    send_tick(server, 1); /* the last one, and the logout behind it, in one frame */
    send_named(server, PKT_NAME_LOGOUT, 0, 0);
    server_give(server, 1 << 20);
    while( !Title_IsShown(&core->title) )
    {
        frames(core, 1);
        /* The game's last picture stands. */
        CHECK(Title_IsShown(&core->title) || !GameCore_GetPicture(core));
        waited++;
    }
    CHECK(waited > 1);
    CHECK(take_form(core, &form));
    CHECK(!form.in_game && !form.showing);
    CmdBus_PushCredentialText(GameCore_CommandBus(core), 0, NAME); /* of a form that has gone */
    frames(core, 1);
    CHECK(shows(core, "Existing User"));
    CHECK(!shows(core, NAME));
    click(core, "Existing User");
    CHECK(Title_HasFocusedField(&core->title));
    OK("a logout: it is there again after %d frames without another picture, and knows no name",
       waited);
}

/* The title's song, and the button in its corner. A client that is new has no volume: then the
 * first press gives it one. */
static void
test_song(struct GameCore* core)
{
    enum
    {
        CORNER_X = 745, /* of the revision's 765 x 503: its button is 40 x 40 there */
        CORNER_Y = 483
    };
    frames(core, 1);
    CHECK(Title_IsOpen(&core->title));
    CHECK(Title_GetSong(&core->title) == 0);
    CHECK(core->title_music.playing);
    Settings_SetVolume(core->settings, VOLUME_MASTER, 0);
    frames(core, 1);
    CHECK(!core->title.music_on);
    button(core, TORIRS_CMD_INPUT_MOUSE_DOWN, CORNER_X, CORNER_Y);
    button(core, TORIRS_CMD_INPUT_MOUSE_UP, CORNER_X, CORNER_Y);
    frames(core, 2);
    CHECK(Settings_IsTitleMusicOn(core->settings));
    CHECK(core->title.music_on);
    CHECK(core->title_music.playing);
    CHECK(Settings_GetVolume(core->settings, VOLUME_MASTER) == 100);
    button(core, TORIRS_CMD_INPUT_MOUSE_DOWN, CORNER_X, CORNER_Y);
    button(core, TORIRS_CMD_INPUT_MOUSE_UP, CORNER_X, CORNER_Y);
    frames(core, 2);
    CHECK(!Settings_IsTitleMusicOn(core->settings));
    CHECK(!core->title.music_on);
    CHECK(!core->title_music.playing);
    button(core, TORIRS_CMD_INPUT_MOUSE_DOWN, CORNER_X, CORNER_Y);
    button(core, TORIRS_CMD_INPUT_MOUSE_UP, CORNER_X, CORNER_Y);
    frames(core, 2);
    CHECK(core->title_music.playing);
    OK("the title's song: its button switches it off and on");
}

/* As v3: a press that nobody could take yet counts for as long as it is held. */
static void
test_held_while_it_loads(struct GameCore* core)
{
    frames(core, 1);
    CHECK(!Title_IsShown(&core->title));
    button(core, TORIRS_CMD_INPUT_MOUSE_DOWN, g_existing_x, g_existing_y);
    CHECK(!Title_IsShown(&core->title));
    wait_for_title(core);
    button(core, TORIRS_CMD_INPUT_MOUSE_UP, g_existing_x, g_existing_y);
    CHECK(Title_HasFocusedField(&core->title));
    OK("a button held from the loading bar into the title");
}

int
main(void)
{
    struct GameConfig config = { .canvas_width = 765, .canvas_height = 503 };
    static struct GameHost host = { .now_us = now_us };
    struct Revision* revision;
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
    revision = load_revision(MANIFEST);
    config.revision = revision;
    core = GameCore_New(&config, &host);
    server_start(&server, core);
    test_comes(core);
    test_song(core);
    test_refused(core, &server);
    test_login_and_logout(core, &server);
    free_game(core);
    server_stop(&server);
    core = GameCore_New(&config, &host);
    test_held_while_it_loads(core);
    free_game(core);
    Revision_Free(revision);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("title: ok\n");
    return 0;
}
