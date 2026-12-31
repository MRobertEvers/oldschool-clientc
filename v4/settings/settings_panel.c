#include "settings/settings_panel.h"

#include "settings/settings_internal.h"

#include <assert.h>
#include <string.h>

bool
Settings_TakePressedRow(
    struct Settings* settings,
    int* row,
    int* value)
{
    struct RS_CS2Host* v3;

    assert(settings);
    assert(settings->v3);
    assert(row);
    assert(value);
    v3 = settings->v3;
    if( v3->settings_action_count == 0 )
        return false;
    *row = v3->settings_action_id[0];
    *value = v3->settings_action_value[0];
    v3->settings_action_count--;
    memmove(
        v3->settings_action_id,
        v3->settings_action_id + 1,
        (size_t)v3->settings_action_count * sizeof(v3->settings_action_id[0]));
    memmove(
        v3->settings_action_value,
        v3->settings_action_value + 1,
        (size_t)v3->settings_action_count * sizeof(v3->settings_action_value[0]));
    return true;
}

struct RS_CS2SettingsColourRequest const*
Settings_TakeColourRequest(struct Settings* settings)
{
    assert(settings);
    assert(settings->v3);
    if( !settings->v3->settings_colour_pending )
        return NULL;
    settings->v3->settings_colour_pending = false;
    return &settings->v3->settings_colour_request;
}

struct RS_CS2SettingsNumberRequest const*
Settings_TakeNumberRequest(struct Settings* settings)
{
    assert(settings);
    assert(settings->v3);
    if( !settings->v3->settings_number_pending )
        return NULL;
    settings->v3->settings_number_pending = false;
    return &settings->v3->settings_number_request;
}
