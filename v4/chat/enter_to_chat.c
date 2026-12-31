#include "chat/enter_to_chat.h"

#include "input/torirs_input.h"
#include "input/torirs_keymap.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The key F1 to F12 for which this character stands. -1: for none. */
static int
find_function_key(int character)
{
    static char const k_row[] = "1234567890-=";
    char const* const at = character > 0 && character < 128 ? strchr(k_row, character) : NULL;
    char name[4];

    if( !at )
        return -1;
    snprintf(name, sizeof(name), "f%d", (int)(at - k_row) + 1);
    return LibToriRS_OsrsKeyFromName(name);
}

/* A key that comes while the line is closed. False: nobody is to hear of it. */
static bool
translate_key(
    struct LibToriRS_Input* input,
    struct LibToriRS_KeyEvent* key)
{
    int function;

    /* What was typed before it closed is still in the line. */
    if( key->key_typed == TORIRS_OSRSKEY_BACKSPACE )
        return false;
    if( key->key_typed != -1 )
        return true;
    function = find_function_key(key->key_pressed);
    /* One that is held down would open and close its tab again and again. */
    if( function < 0 || key->is_repeat )
        return false;
    key->key_typed = function;
    key->key_pressed = 0;
    input->osrs_key_pressed[function] = 1;
    return true;
}

bool
EnterToChat_TranslateKeys(
    struct EnterToChat const* chat,
    struct LibToriRS_Input* input)
{
    bool is_open;
    int kept = 0;

    assert(chat);
    assert(input);
    is_open = UIChatLine_Open(&chat->line) != 0;
    for( int i = 0; i < input->key_event_count; i++ )
    {
        struct LibToriRS_KeyEvent key = input->key_events[i];

        if( is_open )
        {
            /* The box hears of it too: Enter sends the line. */
            is_open =
                key.key_typed != TORIRS_OSRSKEY_ENTER && key.key_typed != TORIRS_OSRSKEY_ESCAPE;
            input->key_events[kept++] = key;
        }
        else if( key.key_typed == TORIRS_OSRSKEY_ENTER )
        {
            is_open = true;
            input->osrs_key_pressed[TORIRS_OSRSKEY_ENTER] = 0;
        }
        else if( translate_key(input, &key) )
            input->key_events[kept++] = key;
    }
    input->key_event_count = kept;
    return is_open;
}

void
EnterToChat_SetOpen(
    struct EnterToChat* chat,
    bool is_open)
{
    assert(chat);
    UIChatLine_SetOpen(&chat->line, is_open);
    chat->covered_at_run = 0;
}
