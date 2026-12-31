/*
 * A colour and a number of "All settings" are chosen: `make -C v4 test-settings_pickers`. The real
 * client on a recording, drawn and read back. A row is pressed by its own script of the cache,
 * which gets the row's struct; the script before it reads the row's value, and by that its varp is
 * known.
 */
#include "game/rs_cs2_host.h"
#include "game/settings_changes.h"
#include "input/torirs_keymap.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "playerdata/variables.h"
#include "settingspickers/settings_pickers.h"
#include "test/client_run.h"
#include "ui/uitree_debug_overlay.h"

enum
{
    TILE_COLOUR = 113, /* "Tile highlight colour": the setting, and its struct */
    TILE_COLOUR_ROW = 3005,
    GREEN = 0x00ff00, /* as the cache has it, which no palette has */
    TIER_PRICE = 329, /* "Ground Items Overlay - Tier 4 price" */
    TIER_PRICE_ROW = 4512,
};

static void
frames(
    struct Run* r,
    int count)
{
    for( ; count > 0; count-- )
        (void)frame(r);
}

static void
run_script(
    struct Run* r,
    int script,
    int count,
    int first,
    int second,
    int component)
{
    int const arguments[] = { first, second };
    struct RS_CS2Call call = RS_CS2_CallMake(script, component);

    call.count = count;
    call.ints = arguments;
    GameCore_RunScript(r->core, &call);
}

/* Where a window says `words`. */
static bool
find_words(
    struct Run const* r,
    char const* words,
    int* x,
    int* y)
{
    struct ToriRSChromePrim const* prims;
    int const count = SettingsPickers_GetDrawList(r->core->settings_pickers, &prims);

    for( int i = 0; i < count; i++ )
        if( prims[i].kind == TORIRS_CHROME_PRIM_TEXT && strcmp(prims[i].text, words) == 0 )
        {
            *x = prims[i].x + 3;
            *y = prims[i].y - 3;
            return true;
        }
    return false;
}

static void
click(
    struct Run* r,
    int x,
    int y)
{
    struct ToriRS_CmdBus* const bus = GameCore_CommandBus(r->core);

    (void)CmdBus_PushMouseMove(bus, (int16_t)x, (int16_t)y);
    frames(r, 1);
    (void)CmdBus_PushMouseButton(
        bus, TORIRS_CMD_INPUT_MOUSE_DOWN, TORIRSM_LEFT, (int16_t)x, (int16_t)y);
    frames(r, 1);
    CHECK(
        !UICross_IsActive(&r->core->pointer.click_mark),
        "the click at %d,%d is not the world's",
        x,
        y);
    (void)CmdBus_PushMouseButton(
        bus, TORIRS_CMD_INPUT_MOUSE_UP, TORIRSM_LEFT, (int16_t)x, (int16_t)y);
    frames(r, 1);
}

static void
click_words(
    struct Run* r,
    char const* words)
{
    int x = 0;
    int y = 0;

    CHECK(find_words(r, words, &x, &y), "the window says \"%s\"", words);
    click(r, x, y);
}

/* In the box round the window's words: how many pixels are another colour. */
static int
changed_pixels(
    int const* before,
    int const* after,
    int x,
    int y)
{
    int count = 0;

    for( int row = y - 40; row < y + 40; row++ )
        for( int column = x - 40; column < x + 80; column++ )
            if( row >= 0 && row < HEIGHT && column >= 0 && column < WIDTH )
                count += before[row * WIDTH + column] != after[row * WIDTH + column];
    return count;
}

static void
test_with(struct Renderer const* renderer)
{
    struct Run run;
    struct RS_CS2Host* host;
    int component;
    int varp;
    int* before;
    int* after;
    int x = 0;
    int y = 0;

    printf("%s:\n", renderer->name);
    open_client(&run, "idx4684.bin", renderer);
    begin_client(&run);
    to_tick(&run, 3);
    host = run.core->cs2;
    component = Interface_TopGroup(run.core->interface) << 16;
    CHECK(!run.core->settings_pickers, "nothing is there until a row's button is pressed");
    before = photograph(&run, renderer);

    /* A colour. */
    run_script(&run, host->script_settings_colour_get, 1, TILE_COLOUR, 0, -1);
    varp = RS_CS2Host_SettingsColourVarp(host, TILE_COLOUR);
    CHECK(varp > 0, "varp %d is the row's", varp);
    run_script(&run, host->script_settings_colour_click, 2, TILE_COLOUR_ROW, 1, component);
    frames(&run, 30);
    CHECK(SettingsPickers_IsOpen(run.core->settings_pickers), "the window for a colour is open");
    CHECK(find_words(&run, "Tile highlight colour", &x, &y), "it has the row's name");
    after = photograph(&run, renderer);
    CHECK(changed_pixels(before, after, x, y) > 3000, "it is seen");
    click_words(&run, "Default");
    CHECK(
        PlayerData_GetVarp(run.core->player_data, varp) == GREEN + 1,
        "\"Default\" is the row's own colour, and one more");
    click_words(&run, "Done");
    CHECK(!SettingsPickers_IsOpen(run.core->settings_pickers), "\"Done\" closes it");
    frames(&run, 2);
    click(&run, -1, -1);

    /* A number. */
    run_script(&run, host->script_settings_number_get, 1, TIER_PRICE, 0, -1);
    varp = RS_CS2Host_SettingsNumberVarp(host, TIER_PRICE);
    CHECK(varp > 0, "varp %d is the row's", varp);
    GameCore_SetVarpOptimistic(run.core, varp, 7);
    run_script(&run, host->script_settings_number_click, 2, TIER_PRICE_ROW, 1, component);
    frames(&run, 2);
    click_words(&run, "7");
    (void)CmdBus_PushKeyEvent(GameCore_CommandBus(run.core), TORIRS_OSRSKEY_BACKSPACE, 0, 0);
    (void)CmdBus_PushKeyEvent(GameCore_CommandBus(run.core), -1, '4', 0);
    (void)CmdBus_PushKeyEvent(GameCore_CommandBus(run.core), -1, '2', 0);
    frames(&run, 1);
    CHECK(find_words(&run, "42", &x, &y), "it is typed into");
    CHECK(PlayerData_GetVarp(run.core->player_data, varp) != 42, "but not taken yet");
    (void)CmdBus_PushKeyEvent(GameCore_CommandBus(run.core), TORIRS_OSRSKEY_ENTER, 0, 0);
    frames(&run, 1);
    CHECK(PlayerData_GetVarp(run.core->player_data, varp) == 42, "Enter takes it as it is");
    CHECK(SettingsPickers_IsOpen(run.core->settings_pickers), "and the window stays");

    /* Its panel is closed: no such interface is open. */
    run_script(&run, host->script_settings_number_click, 2, TIER_PRICE_ROW, 1, -1);
    frames(&run, 2);
    CHECK(
        SettingsPickers_IsOpen(run.core->settings_pickers),
        "of a row that is nowhere it stays open");
    host->settings_number_request.component_id = 1 << 16;
    host->settings_number_pending = true;
    frames(&run, 2);
    CHECK(!SettingsPickers_IsOpen(run.core->settings_pickers), "it goes with its interface");

    ToriMem_Free(ToriMem_Process(), before);
    ToriMem_Free(ToriMem_Process(), after);
    close_client(&run);
}

int
main(void)
{
    begin_client_test();
    test_with(&Renderer_Soft);
    test_with(&Renderer_GL3);
    end_client_test();
    printf("settings_pickers_test: PASS\n");
    return 0;
}
