/*
 * The hands of a player at the title screen, and his eyes: mouse and keys come over the command
 * bus, and a button is found by its words. For the tests that play there.
 */
#ifndef V4_TEST_TITLE_HANDS_H
#define V4_TEST_TITLE_HANDS_H

#include "game/core.h"
#include "game/game_core.h"
#include "input/torirs_keymap.h"
#include "recorded_server.h"
#include "title/title.h"
#include "ui/uitree_emit.h"

/* What else goes on in every frame. NULL: nothing. */
static void (*g_each_frame)(void);

static void
frames(
    struct GameCore* core,
    int count)
{
    static uint64_t now = 1000000;

    for( ; count > 0; count-- )
    {
        if( g_each_frame )
            g_each_frame();
        now += 20000;
        GameCore_Step(core, now, now + 20000);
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
            *y = list->cmds[i].y; /* on the line that the letters stand on */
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

static void
wait_for_title(struct GameCore* core)
{
    for( int i = 0; i < 4000 && !(core->title.title && Title_IsBuilt(core->title.title)); i++ )
        frames(core, 1);
    CHECK(core->title.title);
    CHECK(Title_IsBuilt(core->title.title));
    frames(core, 1);
}

#endif
