/*
 * What is typed into the page's hidden field on a phone (v3's torirs_pagecore.js, which calls the
 * first two by their names), and the keys of the clipboard (hands.js): the same commands on the bus
 * as a keyboard's own.
 */
#include "cmd/cmdbus.h"
#include "input/torirs_input.h"
#include "input/torirs_keymap.h"
#include "platform/web/client_bus.h"

#include <assert.h>
#include <emscripten.h>
#include <stdbool.h>

/* UTF-8. The game's fonts have no letter beyond 255. */
EMSCRIPTEN_KEEPALIVE void
torirs_web_text_input(char const* text)
{
    assert(text);
    for( unsigned char const* at = (unsigned char const*)text; *at; at++ )
    {
        int character = *at;

        if( (*at & 0xe0) == 0xc0 && (at[1] & 0xc0) == 0x80 )
        {
            character = (at[0] & 0x1f) << 6 | (at[1] & 0x3f);
            at++;
        }
        else if( *at >= 0x80 )
            continue;
        if( character >= 32 && character <= 255 )
            (void)CmdBus_PushKeyEvent(WebClient_GetCommandBus(), -1, character, 0);
    }
}

/* 1: Enter; 0: Backspace. */
EMSCRIPTEN_KEEPALIVE void
torirs_web_key(int which)
{
    struct ToriRS_CmdBus* const bus = WebClient_GetCommandBus();
    uint8_t const key = which == 1 ? TORIRSK_RETURN : TORIRSK_BACKSPACE;
    int const code = LibToriRS_OsrsKeyFromVk(which == 1 ? TORIRS_VK_ENTER : TORIRS_VK_BACKSPACE);

    assert(which == 0 || which == 1);
    (void)CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, key);
    (void)CmdBus_PushOsrsKey(bus, code, 1, 1);
    (void)CmdBus_PushKeyEvent(bus, code, 0, 0);
    (void)CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_UP, key);
    (void)CmdBus_PushOsrsKey(bus, code, 0, 0);
}

/* 0: Ctrl, or a Mac's Command; else 'a', 'c', 'x' or 'v', which is held with it. */
EMSCRIPTEN_KEEPALIVE void
torirs_web_chord_key(
    int letter,
    bool is_down)
{
    enum LibToriRS_KeyCode const key = letter == 0     ? TORIRSK_CTRL
                                       : letter == 'a' ? TORIRSK_A
                                       : letter == 'c' ? TORIRSK_C
                                       : letter == 'x' ? TORIRSK_X
                                                       : TORIRSK_V;

    (void)CmdBus_PushKey(
        WebClient_GetCommandBus(),
        is_down ? TORIRS_CMD_INPUT_KEY_DOWN : TORIRS_CMD_INPUT_KEY_UP,
        key);
}
