/*
 * The chat box of 2004 by itself: `make -C v4 test-chat_alone`. It is linked with chat/ alone and
 * what that needs of v3. This test has the hands, and reads what is to be sent and what is drawn.
 * What is right is the original client's (LostCity_JavaClient, Client.handleInputKey).
 */
#include "chat/chat_box.h"
#include "chat/chat_rules_2004.h"
#include "chat/enter_to_chat.h"
#include "chat/report.h"
#include "game/rs_social.h"
#include "input/torirs_input.h"
#include "input/torirs_keymap.h"
#include "mem/torirs_mem.h"
#include "text/text_markup.h"
#include "ui/uitree_chatview.h"
#include "ui/uitree_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    LEFT = 17,
    TOP = 357,
    LETTER = 6 /* as wide as each is here */
};

static struct ChatBox g_box;
static struct RS_Social g_friends;
static struct RS_ChatFilters g_filters = { .social = &g_friends };
static struct LibToriRS_Input g_input;
static char const* const k_effects[] = { "wave:", "scroll:" };
static struct ChatBoxLayout g_place = { .effects = k_effects,
                                        .effect_count = 2,
                                        .x = LEFT,
                                        .y = TOP,
                                        .width = 479,
                                        .height = 96,
                                        .font = 3,
                                        .prompt = "" };
static uint64_t g_ms;

static int
measure(
    void* user,
    struct UITreeHostRequest* request)
{
    (void)user;
    CHECK(request->kind == UITREE_HOST_MEASURE_TEXT);
    CHECK(request->u.measure_text.font_id == 3);
    return LETTER * (int)strlen(request->u.measure_text.text);
}
static struct UITreeHost const g_measure = { .request = measure };

/* ---- the hands: a frame each ---- */

/* True: the keys were its own. */
static bool
frame(void)
{
    bool own;

    LibToriRS_Input_End(&g_input);
    own = ChatBox_HandleInput(&g_box, &g_filters, &g_place, &g_input, true);
    return own;
}

static void
begin(void)
{
    g_ms += 20;
    LibToriRS_Input_Begin(&g_input, g_ms);
}

static bool
key(int code)
{
    begin();
    LibToriRS_Input_PushKeyEvent(&g_input, code, 0, 0);
    return frame();
}

static bool
type(char const* text)
{
    begin();
    for( ; *text; text++ )
        LibToriRS_Input_PushKeyEvent(&g_input, -1, *text, 0);
    /* A frame takes only so many of them. */
    while( g_input.key_waiting_count > 0 )
    {
        (void)frame();
        begin();
    }
    return frame();
}

static void
click(
    int x,
    int y)
{
    begin();
    LibToriRS_Input_PushMouseMove(&g_input, x, y);
    LibToriRS_Input_PushMouseDown(&g_input, TORIRSM_LEFT, x, y);
    (void)frame();
    begin();
    LibToriRS_Input_PushMouseUp(&g_input, TORIRSM_LEFT, x, y);
    (void)frame();
}

static struct ChatRequest
said(void)
{
    struct ChatRequest is;

    CHECK(ChatBox_TakeRequest(&g_box, &is));
    CHECK(!ChatBox_TakeRequest(&g_box, &(struct ChatRequest){ 0 }));
    return is;
}

static bool
says_nothing(void)
{
    return !ChatBox_TakeRequest(&g_box, &(struct ChatRequest){ 0 });
}

static struct UIChatView const*
view(void)
{
    return ChatBox_BuildView(&g_box, &g_filters, &g_place, &g_measure);
}

/* ---- */

/* A line is typed after Enter, and until Enter. In between the keys are somebody else's. */
static void
test_a_line(void)
{
    struct ChatRequest is;

    CHECK(!type("x"));
    CHECK(says_nothing());
    CHECK(strcmp(view()->input_line.spans[0].text, "Press Enter to chat...") == 0);
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(type("Hello THERE"));
    CHECK(strcmp(view()->input_line.spans[1].text, "Hello THERE*") == 0);
    CHECK(key(TORIRS_OSRSKEY_BACKSPACE));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    is = said();
    CHECK(is.kind == CHAT_PUBLIC);
    CHECK(strcmp(is.text, "Hello THER") == 0);
    CHECK(is.colour == 0 && is.effect == 0);
    CHECK(!type("x"));
    /* An empty one says nothing, Escape neither; what was typed stays. */
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(says_nothing());
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(type("half"));
    CHECK(key(TORIRS_OSRSKEY_ESCAPE));
    CHECK(!type("x"));
    CHECK(says_nothing());
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(strcmp(said().text, "half") == 0);
}

static struct ChatRequest
line(char const* text)
{
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(type(text));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    return said();
}

/* The original's numbers. */
static void
test_colours(void)
{
    static struct
    {
        char const* typed;
        char const* text;
        int colour;
        int effect;
    } const k_lines[] = {
        { "yellow:a",        "a",      0,  0 },
        { "red:a",           "a",      1,  0 },
        { "green:a",         "a",      2,  0 },
        { "cyan:a",          "a",      3,  0 },
        { "purple:a",        "a",      4,  0 },
        { "white:a",         "a",      5,  0 },
        { "flash1:a",        "a",      6,  0 },
        { "flash2:a",        "a",      7,  0 },
        { "flash3:a",        "a",      8,  0 },
        { "glow1:a",         "a",      9,  0 },
        { "glow2:a",         "a",      10, 0 },
        { "glow3:a",         "a",      11, 0 },
        { "wave:a",          "a",      0,  1 },
        { "scroll:a",        "a",      0,  2 },
        { "red:wave:a",      "a",      1,  1 },
        { "Red:WAVE:A",      "A",      1,  1 },
        { "glow2:scroll: a", " a",     10, 2 },
        { "wave:red:a",      "red:a",  0,  1 }, /* in this order alone */
        { "blue:a",          "blue:a", 0,  0 },
    };

    for( size_t i = 0; i < sizeof(k_lines) / sizeof(k_lines[0]); i++ )
    {
        struct ChatRequest const is = line(k_lines[i].typed);

        CHECK(is.kind == CHAT_PUBLIC);
        CHECK(strcmp(is.text, k_lines[i].text) == 0);
        CHECK(is.colour == k_lines[i].colour);
        CHECK(is.effect == k_lines[i].effect);
    }
    CHECK(line("::tele 1").kind == CHAT_COMMAND);
    CHECK(strcmp(line("::~zuk").text, "~zuk") == 0);
}

static void
test_what_is_asked(void)
{
    struct ChatRequest is;

    ChatBox_OpenAmountPrompt(&g_box);
    CHECK(view()->centered);
    CHECK(strcmp(view()->center_lines[0].spans[0].text, "Enter amount:") == 0);
    CHECK(type("1a2k"));
    CHECK(strcmp(view()->center_lines[1].spans[0].text, "12*") == 0);
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    is = said();
    CHECK(is.kind == CHAT_AMOUNT && strcmp(is.text, "12") == 0);
    CHECK(!view()->centered);

    ChatBox_OpenAmountPrompt(&g_box);
    ChatBox_CloseAmountPrompt(&g_box);
    CHECK(!view()->centered);

    ChatBox_OpenNamePrompt(&g_box, RS_CHAT_SOCIAL_DEL_IGNORE, "Who?");
    CHECK(type("bob"));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    is = said();
    CHECK(is.kind == CHAT_NAME && is.name_for == RS_CHAT_SOCIAL_DEL_IGNORE);
    CHECK(strcmp(is.text, "bob") == 0);

    ChatBox_OpenMessagePrompt(&g_box, "Bob Smith");
    CHECK(strcmp(view()->center_lines[0].spans[0].text, "Enter message to send to Bob Smith") == 0);
    CHECK(type("a line that is longer than a name can be, and than v3's field for names is"));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    is = said();
    CHECK(is.kind == CHAT_PRIVATE_MESSAGE);
    CHECK(strcmp(is.to, "Bob Smith") == 0);
    CHECK(
        strcmp(
            is.text,
            "a line that is longer than a name can be, and than v3's field for names is") == 0);
}

/* A dialogue lies over the lines and takes no keys; the tutorial's words lie there and do not. */
static void
test_covered(void)
{
    g_place.is_covered = g_place.input_blocked = true;
    CHECK(!key(TORIRS_OSRSKEY_ENTER));
    CHECK(!type("x"));
    click(LEFT + 20, TOP + 20); /* "Click here to continue" */
    g_place.input_blocked = false;
    CHECK(!type("x"));
    CHECK(line("::home").kind == CHAT_COMMAND);
    g_place.is_covered = false;
    /* A click into it is as good as Enter, and one beside it ends that. */
    click(LEFT + 20, TOP + 90);
    CHECK(type("a"));
    click(LEFT - 5, TOP + 90);
    CHECK(!type("b"));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(key(TORIRS_OSRSKEY_ENTER));
    CHECK(strcmp(said().text, "a") == 0);
}

static void
test_who_said_it(void)
{
    char name[RS_CHAT_SENDER_LEN];
    int type_of;

    ChatBox_AddLine(&g_box, RS_CHAT_TYPE_GAME, NULL, NULL, "a word", 1);
    ChatBox_AddLine(&g_box, RS_CHAT_TYPE_TRADEREQ, "Bob", "Bob", "wishes to trade with you.", 2);
    ChatBox_AddLine(&g_box, RS_CHAT_TYPE_PUBLIC, "Ann", "Ann", "hello", 3);
    ChatBox_MarkChanged(&g_box);
    CHECK(view()->line_count == 3);
    /* The newest is the lowest: at 70, and each older one 14 over it. */
    CHECK(ChatBox_FindSpeaker(&g_box, &g_filters, &g_place, LEFT + 9, TOP + 68, name, &type_of));
    CHECK(strcmp(name, "Ann") == 0 && type_of == RS_CHAT_TYPE_PUBLIC);
    CHECK(ChatBox_FindSpeaker(&g_box, &g_filters, &g_place, LEFT + 9, TOP + 54, name, &type_of));
    CHECK(strcmp(name, "Bob") == 0 && type_of == RS_CHAT_TYPE_TRADEREQ);
    CHECK(!ChatBox_FindSpeaker(&g_box, &g_filters, &g_place, LEFT + 9, TOP + 40, name, &type_of));
    CHECK(!ChatBox_FindSpeaker(&g_box, &g_filters, &g_place, LEFT - 9, TOP + 68, name, &type_of));
}

static void
test_sentences(void)
{
    static char const* const k_lines[][2] = {
        { "hello THERE",      "Hello there"      },
        { "one. two! three?", "One. Two! Three?" },
        { "a? b",             "A? b"             },
        { ". 5 apples",       ". 5 Apples"       },
        { "",                 ""                 },
    };
    char shown[32];

    for( size_t i = 0; i < sizeof(k_lines) / sizeof(k_lines[0]); i++ )
    {
        Chat_FormatSentenceCase(k_lines[i][0], ".!", shown, sizeof(shown));
        CHECK(strcmp(shown, k_lines[i][1]) == 0);
    }
    Chat_FormatSentenceCase("a? b", ".!?", shown, sizeof(shown)); /* 289 */
    CHECK(strcmp(shown, "A? B") == 0);
}

/* What is typed has no markup. The fonts would swallow all from `<` on, and "@red@". */
static void
test_typed_line_is_escaped(void)
{
    (void)key(TORIRS_OSRSKEY_ENTER);
    (void)type("<3 @red@u");
    ChatBox_MarkChanged(&g_box);
    CHECK(strcmp(view()->input_line.spans[1].text, "<lt>3 <at>red<at>u*") == 0);
    (void)key(TORIRS_OSRSKEY_ENTER);
    CHECK(strcmp(said().text, "<3 @red@u") == 0);
}

static void
test_text_markup_escape(void)
{
    char escaped[64];

    TextMarkup_EscapeAll("a <b> @red@c", escaped, sizeof(escaped));
    CHECK(strcmp(escaped, "a <lt>b> <at>red<at>c") == 0);
    TextMarkup_EscapeAngleBrackets("@red@< To Lift", escaped, sizeof(escaped));
    CHECK(strcmp(escaped, "@red@<lt> To Lift") == 0);
    TextMarkup_EscapeAll("abc<", escaped, 7); /* half an escape is none */
    CHECK(strcmp(escaped, "abc") == 0);
}

/* The server's 2 is another effect from 289 on. */
static void
test_rules_by_revision(void)
{
    struct ChatRules2004 const* const old = ChatRules2004_FindByRevision(225);
    struct ChatRules2004 const* const newer = ChatRules2004_FindByRevision(289);

    CHECK(ChatRules2004_FindEffect(old, 0) == CHAT_EFFECT_NONE);
    CHECK(ChatRules2004_FindEffect(old, 2) == CHAT_EFFECT_SCROLL);
    CHECK(ChatRules2004_FindEffect(old, 3) == CHAT_EFFECT_NONE);
    CHECK(ChatRules2004_FindEffect(newer, 2) == CHAT_EFFECT_WAVE2);
    CHECK(ChatRules2004_FindEffect(newer, 5) == CHAT_EFFECT_SLIDE);
    CHECK(old->first_moderator_rank == 2);
    CHECK(ChatRules2004_FindByRevision(254)->first_moderator_rank == 1);
    CHECK(ChatRules2004_FindByRevision(245)->word_filter == WORD_FILTER_REV_245);
}

static void
test_report(void)
{
    struct Report r = { .mute_selected = true };

    Report_Open(&r, "Bob");
    CHECK(!r.mute_selected);
    begin();
    LibToriRS_Input_PushKeyEvent(&g_input, TORIRS_OSRSKEY_BACKSPACE, 0, 0);
    for( char const* c = "b_ 2-345678901234"; *c; c++ )
        LibToriRS_Input_PushKeyEvent(&g_input, -1, *c, 0);
    LibToriRS_Input_End(&g_input);
    CHECK(Report_HandleKeys(&r, &g_input));
    CHECK(strcmp(r.name, "Bob 23456789") == 0); /* twelve, and only what a name can have */
    begin();
    LibToriRS_Input_End(&g_input);
    CHECK(!Report_HandleKeys(&r, &g_input));
}

/* ---- "Press Enter to chat" of a newer revision, in a browser ---- */

static void
test_enter_to_chat(void)
{
    struct EnterToChat chat = { 0 };
    static struct LibToriRS_Input in;

    LibToriRS_Input_PushKeyEvent(&in, -1, '2', 0);
    LibToriRS_Input_PushKeyEvent(&in, -1, '=', 0);
    LibToriRS_Input_PushKeyEvent(&in, -1, '2', 1); /* it is held */
    LibToriRS_Input_PushKeyEvent(&in, -1, 'h', 0);
    LibToriRS_Input_PushKeyEvent(&in, TORIRS_OSRSKEY_BACKSPACE, 0, 0);
    LibToriRS_Input_PushKeyEvent(&in, TORIRS_OSRSKEY_ESCAPE, 0, 0);
    CHECK(!EnterToChat_TranslateKeys(&chat, &in));
    CHECK(in.key_event_count == 3);
    CHECK(in.key_events[0].key_typed == LibToriRS_OsrsKeyFromName("f2"));
    CHECK(in.key_events[0].key_pressed == 0);
    CHECK(in.key_events[1].key_typed == LibToriRS_OsrsKeyFromName("f12"));
    CHECK(in.key_events[2].key_typed == TORIRS_OSRSKEY_ESCAPE);
    CHECK(in.osrs_key_pressed[LibToriRS_OsrsKeyFromName("f2")]);

    /* A whole message in one frame: nobody hears of the first Enter, and the last sends it. */
    memset(&in, 0, sizeof(in));
    LibToriRS_Input_PushKeyEvent(&in, TORIRS_OSRSKEY_ENTER, 0, 0);
    LibToriRS_Input_PushKeyEvent(&in, -1, '2', 0);
    LibToriRS_Input_PushKeyEvent(&in, TORIRS_OSRSKEY_ENTER, 0, 0);
    LibToriRS_Input_PushKeyEvent(&in, -1, '3', 0);
    CHECK(!EnterToChat_TranslateKeys(&chat, &in));
    CHECK(in.key_event_count == 3);
    CHECK(in.key_events[0].key_pressed == '2');
    CHECK(in.key_events[1].key_typed == TORIRS_OSRSKEY_ENTER);
    CHECK(in.key_events[2].key_typed == LibToriRS_OsrsKeyFromName("f3"));

    memset(&in, 0, sizeof(in));
    LibToriRS_Input_PushKeyEvent(&in, TORIRS_OSRSKEY_ENTER, 0, 0);
    CHECK(EnterToChat_TranslateKeys(&chat, &in));
    CHECK(in.key_event_count == 0);
    EnterToChat_SetOpen(&chat, true);
    LibToriRS_Input_PushKeyEvent(&in, -1, '1', 0);
    CHECK(EnterToChat_TranslateKeys(&chat, &in));
    CHECK(in.key_events[0].key_pressed == '1');
    LibToriRS_Input_PushKeyEvent(&in, TORIRS_OSRSKEY_ESCAPE, 0, 0);
    CHECK(!EnterToChat_TranslateKeys(&chat, &in));
    printf("ok   in a browser the digits are F1 to F12 until Enter opens the line\n");
}

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    LibToriRS_Input_Init(&g_input, 0);
    ChatBox_Init(&g_box, "Me");
    test_a_line();
    test_colours();
    test_what_is_asked();
    test_covered();
    test_who_said_it();
    test_sentences();
    test_typed_line_is_escaped();
    test_text_markup_escape();
    test_rules_by_revision();
    test_report();
    test_enter_to_chat();
    printf("chat_alone: PASS\n");
    return 0;
}
