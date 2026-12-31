#include "chat/report.h"

#include "input/torirs_input.h"
#include "input/torirs_keymap.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

void
Report_Open(
    struct Report* report,
    char const* name)
{
    assert(report);
    assert(name);
    report->mute_selected = false;
    snprintf(report->name, sizeof(report->name), "%s", name);
}

bool
Report_HandleKeys(
    struct Report* report,
    struct LibToriRS_Input const* input)
{
    bool changed = false;

    assert(report);
    assert(input);
    for( int i = 0; i < input->key_event_count; i++ )
    {
        struct LibToriRS_KeyEvent const* const key = &input->key_events[i];
        size_t const length = strlen(report->name);
        int const letter = key->key_typed == -1 ? key->key_pressed : 0;

        if( key->key_typed == TORIRS_OSRSKEY_BACKSPACE && length > 0 )
            report->name[length - 1] = '\0';
        else if(
            letter > 0 && letter < 128 && (isalnum(letter) || letter == ' ') &&
            length < REPORT_NAME_MAX )
        {
            report->name[length] = (char)letter;
            report->name[length + 1] = '\0';
        }
        else
            continue;
        changed = true;
    }
    return changed;
}
