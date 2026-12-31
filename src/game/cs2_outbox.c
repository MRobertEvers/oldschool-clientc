#include "game/cs2_outbox.h"

#include <assert.h>
#include <string.h>

static struct
{
    char const* name;
    size_t size;
} const k_kinds[] = {
    [RS_CS2_OUT_SEND] = { "send", sizeof(struct RS_CS2SocialSend) },
    [RS_CS2_OUT_SCRIPT_TRIGGER] = { "script_trigger", sizeof(struct RS_CS2ScriptTrigger) },
    [RS_CS2_OUT_WIDGET_OP] = { "widget_op", sizeof(struct RS_CS2WidgetOp) },
    [RS_CS2_OUT_RESUME_PAUSEBUTTON] = { "resume_pausebutton", sizeof(int) },
    [RS_CS2_OUT_CLOSE_MODAL] = { "close_modal", 0 },
    [RS_CS2_OUT_LOGOUT] = { "logout", 0 },
    [RS_CS2_OUT_KEYBOARD] = { "keyboard", sizeof(int) },
    [RS_CS2_OUT_SETTINGS_VAR] = { "settings_var", sizeof(struct RS_CS2SettingsVar) },
    [RS_CS2_OUT_SOUND] = { "sound", sizeof(struct RS_CS2Sound) },
};
_Static_assert(sizeof(k_kinds) / sizeof(k_kinds[0]) == RS_CS2_OUT_KIND_COUNT, "every kind has a row");
_Static_assert(sizeof(struct RS_CS2Out) == 8, "the payload that follows is 8-byte aligned");

static void*
out_push(
    struct RS_CS2Records* outbox,
    enum RS_CS2OutKind kind,
    void const* payload,
    size_t extra)
{
    size_t const size = k_kinds[kind].size;
    struct RS_CS2Out* record;

    record = (struct RS_CS2Out*)RS_CS2Records_Push(outbox, sizeof(*record) + size + extra);
    record->kind = kind;
    if( size > 0 )
        memcpy(record + 1, payload, size);
    return (uint8_t*)(record + 1) + size;
}

void
RS_CS2_OutPush(
    struct RS_CS2Records* outbox,
    enum RS_CS2OutKind kind,
    void const* payload)
{
    assert(outbox);
    assert(kind >= 0);
    assert(kind < RS_CS2_OUT_KIND_COUNT);
    /* These two have their own: one's strings follow it, the other's value may
     * go to a record that is here already. */
    assert(kind != RS_CS2_OUT_SCRIPT_TRIGGER);
    assert(kind != RS_CS2_OUT_SETTINGS_VAR);
    assert((payload != NULL) == (k_kinds[kind].size > 0));
    (void)out_push(outbox, kind, payload, 0);
}

static int
trigger_argument_is_text(
    struct RS_CS2ScriptTrigger const* trigger,
    int index)
{
    return trigger->signature[index] != 'i';
}

void
RS_CS2_OutPushScriptTrigger(
    struct RS_CS2Records* outbox,
    struct RS_CS2ScriptTrigger const* trigger,
    char const* const strings[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX])
{
    int const count = (int)strlen(trigger->signature);
    size_t extra = 0;
    char* at;

    assert(outbox);
    for( int i = 0; i < count; i++ )
        if( trigger_argument_is_text(trigger, i) )
        {
            assert(strings[i]);
            extra += strlen(strings[i]) + 1;
        }
    at = (char*)out_push(outbox, RS_CS2_OUT_SCRIPT_TRIGGER, trigger, extra);
    for( int i = 0; i < count; i++ )
        if( trigger_argument_is_text(trigger, i) )
        {
            size_t const len = strlen(strings[i]) + 1;
            memcpy(at, strings[i], len);
            at += len;
        }
}

void
RS_CS2_OutTriggerStrings(
    struct RS_CS2Out const* record,
    char const* strings[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX])
{
    struct RS_CS2ScriptTrigger const* trigger =
        (struct RS_CS2ScriptTrigger const*)RS_CS2_OutPayload(record, RS_CS2_OUT_SCRIPT_TRIGGER);
    char const* at = (char const*)(trigger + 1);

    memset(strings, 0, RS_CS2_SCRIPT_TRIGGER_ARGS_MAX * sizeof(strings[0]));
    for( int i = 0; trigger->signature[i]; i++ )
        if( trigger_argument_is_text(trigger, i) )
        {
            strings[i] = at;
            at += strlen(at) + 1;
        }
}

static struct RS_CS2Out*
out_first(struct RS_CS2Records const* outbox)
{
    return outbox->count > 0 ? (struct RS_CS2Out*)RS_CS2Records_Head(outbox) : NULL;
}

static struct RS_CS2Out*
out_next(
    struct RS_CS2Records const* outbox,
    struct RS_CS2Out const* record)
{
    return (struct RS_CS2Out*)RS_CS2Records_Next(outbox, record);
}

void
RS_CS2_OutPushSettingsVar(
    struct RS_CS2Records* outbox,
    struct RS_CS2SettingsVar const* setting)
{
    assert(outbox);
    assert(setting);
    assert(setting->kind == RS_CS2_SETTINGS_MIRROR_VARBIT || setting->kind == RS_CS2_SETTINGS_MIRROR_VARP);
    assert(setting->id >= 0);
    for( struct RS_CS2Out* r = out_first(outbox); r; r = out_next(outbox, r) )
    {
        struct RS_CS2SettingsVar* held = (struct RS_CS2SettingsVar*)(r + 1);

        if( r->kind != RS_CS2_OUT_SETTINGS_VAR || held->kind != setting->kind || held->id != setting->id )
            continue;
        held->value = setting->value;
        return;
    }
    (void)out_push(outbox, RS_CS2_OUT_SETTINGS_VAR, setting, 0);
}

void const*
RS_CS2_OutPayload(
    struct RS_CS2Out const* record,
    enum RS_CS2OutKind kind)
{
    assert(record);
    assert(record->kind == (int)kind);
    return record + 1;
}

int
RS_CS2_OutPending(struct RS_CS2Records const* outbox)
{
    int pending = 0;

    assert(outbox);
    for( struct RS_CS2Out* r = out_first(outbox); r; r = out_next(outbox, r) )
        pending += r->kind != RS_CS2_OUT_SETTINGS_VAR;
    return pending;
}

char const*
RS_CS2_OutKindName(enum RS_CS2OutKind kind)
{
    assert(kind >= 0);
    assert(kind < RS_CS2_OUT_KIND_COUNT);
    return k_kinds[kind].name;
}
