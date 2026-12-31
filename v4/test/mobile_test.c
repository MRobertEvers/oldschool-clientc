/*
 * v4 as the client of a phone: `make -C v4 test-mobile`. Who it is, by whoever says it; how large
 * its canvas is, by sizes that v3 was seen to choose; and what made-up fingers put on the bus.
 */
#include "cmd/cmdbus.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/revision_rules.h"
#include "input/torirs_input.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/net.h"
#include "platform/platform_window.h"
#include "platform/touch.h"
#include "revision/revision.h"
#include "session/session.h"
#include "test/run_frame.h"
#include "ui/uitree_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
        g_checks++;                                                                                \
    } while( 0 )

enum
{
    WIDTH = 1095, /* the window's and the canvas's: a finger is where it says */
    HEIGHT = 687,
    WORLD_WIDTH = 800
};

static int g_checks;

/* ---- who it is ---- */

struct Who
{
    bool phone;       /* the platform */
    int of_revision;  /* [features] clienttype; -1: not said */
    int of_manifest;  /* 0: not said */
    int of_recording; /* 0: none */
    int type;
    bool mobile;
    bool fingers;
    int in_login; /* the platform's number there */
};

static struct Who const k_who[] = {
    { false, -1, 0,  0, 10, false, false, 0 },
    { true,  -1, 0,  0, 7,  true,  true,  2 },
    /* a recording of a desktop, watched on a phone, and the other way round */
    { true,  -1, 0,  4, 4,  false, true,  0 },
    { false, -1, 0,  7, 7,  true,  true,  2 },
    { false, -1, 0,  8, 8,  true,  true,  3 },
    { false, -1, 7,  0, 7,  true,  true,  2 },
    { true,  -1, 10, 0, 10, false, true,  0 },
    { false, 7,  10, 0, 10, false, false, 0 },
    { false, 7,  0,  0, 7,  true,  true,  2 },
    { true,  7,  7,  4, 4,  false, true,  0 },
};

static bool
is_mobile(int type)
{
    return type == 7 || type == 8;
}

static void
who_it_is(
    struct GameCore* core,
    struct Revision* r)
{
    for( size_t i = 0; i < sizeof(k_who) / sizeof(k_who[0]); i++ )
    {
        struct Who const* const w = &k_who[i];

        core->features.is_phone = core->features.fingers = w->phone;
        r->profile.features.clienttype = w->of_revision;
        r->profile.features.on_mobile = w->of_revision < 0 ? -1 : is_mobile(w->of_revision);
        r->manifest.clienttype = w->of_manifest;
        r->manifest.on_mobile = !w->of_manifest ? 0 : is_mobile(w->of_manifest) ? 1 : -1;
        core->config.recorded_client_type = w->of_recording;
        core->config.recorded_on_mobile = !w->of_recording             ? 0
                                          : is_mobile(w->of_recording) ? 1
                                                                       : -1;
        GameCore_ChooseClientType(core);
        CHECK(core->phone.client_type == w->type);
        CHECK(core->phone.mobile == w->mobile);
        CHECK(core->phone.fingers == w->fingers);
        CHECK(GameCore_Network(core)->client_type == w->type);
        CHECK(GameCore_Network(core)->platform_type == w->in_login);
    }
}

/* ---- the canvas ---- */

/* The first five are of v3's own log, for a recording made on a phone. The last two are phones. */
static struct
{
    int width;
    int height;
    int density;
    int canvas_width;
    int canvas_height;
} const k_canvas[] = {
    { 765,  503,  100, 859,  565 },
    { 1000, 560,  100, 900,  504 },
    { 1280, 720,  100, 1094, 615 },
    { 1024, 768,  100, 1101, 825 },
    { 1512, 949,  100, 1095, 687 },
    { 1280, 720,  200, 895,  503 },
    { 2220, 1080, 300, 1037, 504 },
};

static void
canvas(
    struct GameCore* core,
    struct Revision* r)
{
    r->profile.frame.canvas_w = 765;
    r->profile.frame.canvas_h = 503;
    for( size_t i = 0; i < sizeof(k_canvas) / sizeof(k_canvas[0]); i++ )
    {
        int width = 0;
        int height = 0;

        core->window_width = k_canvas[i].width;
        core->window_height = k_canvas[i].height;
        core->features.density_percent = k_canvas[i].density;
        GameCore_ChoosePhoneCanvasSize(core, &width, &height);
        if( width != k_canvas[i].canvas_width || height != k_canvas[i].canvas_height )
            printf("%dx%d: %dx%d\n", k_canvas[i].width, k_canvas[i].height, width, height);
        CHECK(width == k_canvas[i].canvas_width);
        CHECK(height == k_canvas[i].canvas_height);
    }
}

/* ---- the keyboard ---- */

static void
tell_covered(
    struct GameCore* core,
    int rows)
{
    struct ToriRS_CmdKeyboardInset const covered = { rows };

    CHECK(GameCore_HandlePhoneCommand(core, TORIRS_CMD_KEYBOARD_INSET, &covered, sizeof(covered)));
}

static void
keyboard(struct GameCore* core)
{
    bool shown = false;

    core->features.screen_keyboard = true;
    CHECK(!GameCore_TakeKeyboardRequest(core, &shown)); /* it is down, and nobody wants it */
    GameCore_RequestKeyboard(core, true);
    CHECK(GameCore_TakeKeyboardRequest(core, &shown));
    CHECK(shown);
    tell_covered(core, 220);
    CHECK(UITree_LayoutSafeBottomInset == 220);
    /* The player puts it away himself: the script's wish goes with it. */
    tell_covered(core, 0);
    CHECK(UITree_LayoutSafeBottomInset == 0);
    CHECK(GameCore_TakeKeyboardRequest(core, &shown));
    CHECK(!shown);
    /* The same wish twice: it is asked for twice. */
    GameCore_RequestKeyboard(core, true);
    CHECK(GameCore_TakeKeyboardRequest(core, &shown));
    GameCore_RequestKeyboard(core, true);
    CHECK(GameCore_TakeKeyboardRequest(core, &shown));
    CHECK(shown);
    core->features.screen_keyboard = false;
    GameCore_RequestKeyboard(core, false);
    CHECK(!GameCore_TakeKeyboardRequest(core, &shown)); /* a desktop has none */
}

/* ---- fingers ---- */

struct Said
{
    char text[2048]; /* what a frame put on the bus, a letter and its numbers each */
};

static void
say(
    struct Said* said,
    uint32_t type,
    uint8_t const* payload)
{
    char* const end = said->text + strlen(said->text);
    size_t const room = sizeof(said->text) - (size_t)(end - said->text);
    struct ToriRS_CmdMouseButton button;
    struct ToriRS_CmdMouseMove move;
    struct ToriRS_CmdMouseWheel wheel;

    memcpy(&button, payload, sizeof(button));
    memcpy(&move, payload, sizeof(move));
    memcpy(&wheel, payload, sizeof(wheel));
    if( type == TORIRS_CMD_INPUT_MOUSE_DOWN || type == TORIRS_CMD_INPUT_MOUSE_UP )
        snprintf(
            end,
            room,
            "%c%d@%d,%d ",
            type == TORIRS_CMD_INPUT_MOUSE_DOWN ? 'D' : 'U',
            button.button,
            button.x,
            button.y);
    else if( type == TORIRS_CMD_INPUT_MOUSE_WHEEL )
        snprintf(end, room, "W%d ", wheel.wheel_y);
    else if( type == TORIRS_CMD_INPUT_MOUSE_LEAVE )
        snprintf(end, room, "gone ");
    else if( type == TORIRS_CMD_INPUT_KEY_DOWN || type == TORIRS_CMD_INPUT_KEY_UP )
        snprintf(end, room, "%c%d ", type == TORIRS_CMD_INPUT_KEY_DOWN ? 'K' : 'k', payload[0]);
    /* A move is where the next button goes down, or the way of a drag: its end is in the button. */
}

/* The world is the left part of the window; over a corner of it lies a panel. */
static int
is_on_interface(
    void* user,
    int x,
    int y)
{
    return x < 200 && y < 200;
}

/* The fingers of `lines`, for a second and a half in frames of 50 ms, as on a phone. */
static void
play(
    struct PlatformWindow* window,
    char const* lines,
    char const* wanted)
{
    char path[] = "/tmp/v4_mobile_test_XXXXXX";
    int const file = mkstemp(path);
    FILE* const out = fdopen(file, "w");
    struct ToriRS_CmdBus* const bus = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*bus));
    struct ToriRS_CmdHeader header;
    _Alignas(8) uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    struct Said said = { "" };
    struct Touch* touch;

    CHECK(out != NULL);
    fputs(lines, out);
    fclose(out);
    CmdBus_Init(bus);
    touch = Touch_New(window, false, path);
    remove(path);
    CHECK(touch != NULL);
    Touch_SetHitTest(touch, is_on_interface, NULL);
    Touch_SetWorld(touch, 0, 0, WORLD_WIDTH, HEIGHT);
    /* What the window has of a mouse is not a finger of the file. */
    CHECK(Touch_InputBus(touch, bus) != bus);
    (void)CmdBus_PushMouseButton(
        Touch_InputBus(touch, bus), TORIRS_CMD_INPUT_MOUSE_DOWN, TORIRSM_LEFT, 5, 5);
    for( uint64_t ms = 1000; ms <= 2500; ms += 50 )
    {
        Touch_PushInput(touch, bus, ms, false);
        while( CmdBus_Pop(bus, &header, payload) )
            say(&said, header.type, payload);
    }
    if( strcmp(said.text, wanted) != 0 )
        printf("wanted %s\nis     %s\n", wanted, said.text);
    CHECK(strcmp(said.text, wanted) == 0);
    Touch_Free(touch);
    ToriMem_Free(ToriMem_Process(), bus);
}

static void
fingers(void)
{
    struct PlatformWindow* window;

    setenv("SDL_VIDEODRIVER", "dummy", 1);
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    window = PlatformWindow_New();
    CHECK(PlatformWindow_Init(window, WIDTH, HEIGHT, "mobile_test"));
    PlatformWindow_SetLayoutSize(window, WIDTH, HEIGHT);

    /* A tap is a click in one frame, where the finger landed. Then there is no pointer. */
    play(window, "100 1 down 400 300\n140 1 up 406 303\n", "D1@400,300 U1@400,300 gone ");
    /* One that slips on the world is a tap still; on an interface it is a drag. */
    play(
        window,
        "100 1 down 400 300\n120 1 move 420 308\n140 1 up 420 308\n",
        "D1@400,300 U1@400,300 gone ");
    play(
        window,
        "100 1 down 900 300\n120 1 move 920 308\n200 1 up 920 308\n",
        "D1@900,300 U1@920,308 gone ");
    /* It stands still: the menu, and where it is lifted a click. */
    play(
        window,
        "100 1 down 400 300\n700 1 move 400 340\n800 1 up 400 340\n",
        "D3@400,300 U3@400,300 D1@400,340 U1@400,340 gone ");
    /* Over the world the camera's button; over the panel that lies on it, not. */
    play(
        window,
        "100 1 down 400 300\n150 1 move 500 300\n300 1 up 600 300\n",
        "D2@400,300 U2@600,300 gone ");
    play(
        window,
        "100 1 down 100 100\n150 1 move 200 300\n300 1 up 600 300\n",
        "D1@100,100 U1@600,300 gone ");
    /* Two fingers: apart is nearer, and none of them clicks. */
    play(
        window,
        "100 1 down 400 300\n110 2 down 500 300\n150 2 move 501 300\n200 2 move 520 300\n"
        "250 2 move 540 300\n300 1 up 400 300\n350 2 up 540 300\n",
        "W1 W1 gone ");
    /* The system took it: it was no tap. */
    play(window, "100 1 down 400 300\n140 1 cancel 400 300\n", "gone ");
    PlatformWindow_Free(window);
}

int
main(void)
{
    struct Revision* revision; /* its words are another's from case to case */
    struct SessionServer server;
    struct GameCore* core;

    ToriMem_Init();
    ToriMem_InstallAll();
    core = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*core));
    revision = load_revision(MANIFEST);
    core->revision = revision;
    server = RevisionRules_Server(revision);
    core->session = Session_New(&server);
    who_it_is(core, revision);
    canvas(core, revision);
    keyboard(core);
    fingers();
    Session_Free(core->session);
    Revision_Free(revision);
    ToriMem_Free(ToriMem_Process(), core);
    printf("mobile_test: PASS, %d checks\n", g_checks);
    return g_checks > 60 ? 0 : 1;
}
