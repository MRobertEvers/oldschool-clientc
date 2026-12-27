/*
 * The outbox alone: raise order across kinds, each record's payload after the
 * block has grown, and a settings write's one place in it. No App, no VM, no
 * tree.
 */

#include "game/test/cs2_outbox_take.h"

#include <stdio.h>

static int g_checks;
static int g_failures;

#define CHECK(cond, ...)                                                       \
    do                                                                         \
    {                                                                          \
        g_checks++;                                                            \
        if( !(cond) )                                                          \
        {                                                                      \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                      \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
            g_failures++;                                                      \
        }                                                                      \
    } while( 0 )

static void
push_send(
    struct RS_CS2Records* outbox,
    int kind,
    char const* text)
{
    struct RS_CS2SocialSend send;

    memset(&send, 0, sizeof(send));
    send.kind = kind;
    snprintf(send.text, sizeof(send.text), "%s", text);
    RS_CS2_OutPush(outbox, RS_CS2_OUT_SEND, &send);
}

static void
test_raise_order_across_kinds(void)
{
    static enum RS_CS2OutKind const k_want[] = {
        RS_CS2_OUT_SEND,         RS_CS2_OUT_RESUME_PAUSEBUTTON, RS_CS2_OUT_SCRIPT_TRIGGER,
        RS_CS2_OUT_CLOSE_MODAL,  RS_CS2_OUT_SEND,               RS_CS2_OUT_LOGOUT,
    };
    struct RS_CS2Records outbox = { 0 };
    struct RS_CS2ScriptTrigger trigger = { .component_id = 7, .signature = "isi", .values = { 11, 0, 13 } };
    char const* texts[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX] = { [1] = "between" };
    char const* read[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX];

    printf("TEST: the order is the order of raising, whatever the kinds\n");
    push_send(&outbox, RS_CS2_SOCIAL_SEND_CHEAT, "first");
    RS_CS2_OutPush(&outbox, RS_CS2_OUT_RESUME_PAUSEBUTTON, &(int){ 42 });
    RS_CS2_OutPushScriptTrigger(&outbox, &trigger, texts);
    RS_CS2_OutPush(&outbox, RS_CS2_OUT_CLOSE_MODAL, NULL);
    push_send(&outbox, RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC, "last");
    RS_CS2_OutPush(&outbox, RS_CS2_OUT_LOGOUT, NULL);

    CHECK(outbox.count == 6, "six records, %d", outbox.count);
    for( int i = 0; i < outbox.count; i++ )
    {
        struct RS_CS2Out const* record = (struct RS_CS2Out const*)RS_CS2Records_At(&outbox, i);

        CHECK(record->kind == (int)k_want[i], "record %d is %s, want %s", i,
              RS_CS2_OutKindName((enum RS_CS2OutKind)record->kind), RS_CS2_OutKindName(k_want[i]));
    }
    RS_CS2_OutTriggerStrings((struct RS_CS2Out const*)RS_CS2Records_At(&outbox, 2), read);
    CHECK(!read[0] && read[1] && strcmp(read[1], "between") == 0 && !read[2], "the trigger's text is in its place");
    RS_CS2Records_Free(&outbox);
}

/* A record is 1.1 KB: these grow the block several times over. */
static void
test_records_survive_growth(void)
{
    struct RS_CS2Records outbox = { 0 };
    struct RS_CS2SocialSend send;
    char text[32];

    printf("TEST: a hundred lines in one turn all arrive, in order\n");
    for( int i = 0; i < 100; i++ )
    {
        snprintf(text, sizeof(text), "line %d", i);
        push_send(&outbox, RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC, text);
    }
    for( int i = 0; i < 100; i++ )
    {
        snprintf(text, sizeof(text), "line %d", i);
        CHECK(Cs2Outbox_TestTakeSend(&outbox, &send) && strcmp(send.text, text) == 0, "%s", text);
    }
    CHECK(outbox.count == 0, "and nothing else");
    RS_CS2Records_Free(&outbox);
}

static void
test_settings_writes(void)
{
    struct RS_CS2Records outbox = { 0 };
    struct RS_CS2SettingsVar setting;

    printf("TEST: a row used twice is one write with the last value\n");
    RS_CS2_OutPushSettingsVar(&outbox, &(struct RS_CS2SettingsVar){ RS_CS2_SETTINGS_MIRROR_VARBIT, 5, 1 });
    RS_CS2_OutPushSettingsVar(&outbox, &(struct RS_CS2SettingsVar){ RS_CS2_SETTINGS_MIRROR_VARP, 5, 8 });
    RS_CS2_OutPushSettingsVar(&outbox, &(struct RS_CS2SettingsVar){ RS_CS2_SETTINGS_MIRROR_VARBIT, 5, 0 });
    CHECK(outbox.count == 2, "a varbit and a varp of one id are two, %d", outbox.count);
    CHECK(RS_CS2_OutPending(&outbox) == 0, "a settings write may wait, so it holds no frame");
    RS_CS2_OutPush(&outbox, RS_CS2_OUT_CLOSE_MODAL, NULL);
    CHECK(RS_CS2_OutPending(&outbox) == 1, "a close does hold it");
    CHECK(Cs2Outbox_TestTake(&outbox, RS_CS2_OUT_SETTINGS_VAR, &setting, sizeof(setting)) && setting.value == 0,
          "the varbit's last value");
    CHECK(Cs2Outbox_TestTake(&outbox, RS_CS2_OUT_SETTINGS_VAR, &setting, sizeof(setting)) && setting.value == 8,
          "the varp's");
    RS_CS2Records_Free(&outbox);
}

static void
test_copy_and_equal(void)
{
    struct RS_CS2Records outbox = { 0 };
    struct RS_CS2Records copy;

    printf("TEST: a copy holds what is left, not what was dropped\n");
    RS_CS2_OutPush(&outbox, RS_CS2_OUT_KEYBOARD, &(int){ 1 });
    RS_CS2_OutPush(&outbox, RS_CS2_OUT_KEYBOARD, &(int){ 0 });
    RS_CS2Records_Drop(&outbox);
    copy = RS_CS2Records_Copy(&outbox);
    CHECK(copy.count == 1 && RS_CS2Records_Equal(&copy, &outbox), "equal after a drop");
    RS_CS2_OutPush(&outbox, RS_CS2_OUT_LOGOUT, NULL);
    CHECK(!RS_CS2Records_Equal(&copy, &outbox), "not after a push");
    RS_CS2Records_Free(&copy);
    RS_CS2Records_Free(&outbox);
}

int
main(void)
{
    test_raise_order_across_kinds();
    test_records_survive_growth();
    test_settings_writes();
    test_copy_and_equal();
    printf("cs2_outbox_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
