/*
 * The title by itself: no GameCore, no cache, no revision, no Scene. This test answers what it asks
 * for, as GameCore does, with components of its own, and plays with a mouse and keys. It is linked
 * with title/ alone and what that needs.
 */
#include "mem/torirs_mem.h"
#include "title/title.h"
#include "ui/uitree.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_layout.h"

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
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

enum
{
    PLATE = 101, /* sprites, as this test numbers them */
    LOGO = 102,
    FONT = 496,
    WIDTH = 765,
    HEIGHT = 503,
    BUTTON_WIDTH = 100,
    BUTTON_HEIGHT = 20
};

static struct Title g_title;
static struct LibToriRS_Input* g_input;
static uint64_t g_now_ms = 1000;
static struct UITreeEmitBuffer* g_list;
static bool g_connecting;
static int g_sprites; /* that the title has */
static int g_asked[TITLE_FIND_ACCOUNTS + 1];
static struct TitleRequest g_last;      /* of the player's */
static char g_user[RS_TITLE_FIELD_LEN]; /* that came with it */
static char g_password[RS_TITLE_FIELD_LEN];

/* ---- the components, as a revision may have them ---- */

static int32_t
push(
    struct UITree* tree,
    int32_t parent,
    struct UITreeNodeSpec spec,
    int x,
    int y,
    int width,
    int height)
{
    spec.component_id = -1;
    spec.has_position = 1;
    spec.position = (struct UITreeElemPosition){
        .kind = UIPOS_XY, .x = x, .y = y, .width = width, .height = height
    };
    return UITree_Push(tree, parent, &spec);
}

static int32_t
push_page(struct UITree* tree)
{
    return push(tree, -1, (struct UITreeNodeSpec){ .type = UIELEM_RS_LAYER }, 0, 0, WIDTH, HEIGHT);
}

static void
push_button(
    struct UITree* tree,
    int32_t page,
    enum RS_TitleAction action,
    int index,
    int x,
    int y)
{
    struct UITreeNodeSpec spec = { .type = UIELEM_BUILTIN_LOGIN_BUTTON };

    spec.u.login_button.scene_id = PLATE;
    spec.u.login_button.action = action;
    spec.u.login_button.index = index;
    (void)push(tree, page, spec, x, y, BUTTON_WIDTH, BUTTON_HEIGHT);
}

static int32_t
push_text(
    struct UITree* tree,
    int32_t parent,
    char const* text,
    int y)
{
    struct UITreeNodeSpec spec = { .type = UIELEM_RS_TEXT };

    spec.u.rs_text.font_id = FONT;
    spec.u.rs_text.text = text;
    return push(tree, parent, spec, 0, y, 200, 15);
}

static int32_t
push_field(
    struct UITree* tree,
    int32_t page,
    enum RS_TitleField field,
    int y)
{
    struct UITreeNodeSpec spec = { .type = UIELEM_BUILTIN_LOGIN_INPUT, .always_dirty = 1 };

    spec.u.login_input.field = field;
    spec.u.login_input.font_id = FONT;
    spec.u.login_input.caret_blink = 40;
    strcpy(spec.u.login_input.prefix, field == RS_TITLE_FIELD_PASSWORD ? "Password: " : "Login: ");
    strcpy(spec.u.login_input.caret, "|");
    spec.u.login_input.maxlen = field == RS_TITLE_FIELD_PASSWORD ? 20 : 12;
    strcpy(spec.u.login_input.charset, field == RS_TITLE_FIELD_PASSWORD ? "pw7" : "");
    strcpy(spec.u.login_input.mask, field == RS_TITLE_FIELD_PASSWORD ? "*" : "");
    return push(tree, page, spec, 200, y, 300, 15);
}

/* On every page but the front menu: the three lines. */
static void
push_lines(
    struct UITree* tree,
    int32_t page)
{
    for( int i = 0; i < RS_TITLE_MESSAGE_LINES; i++ )
    {
        struct UITreeNodeSpec spec = { .type = UIELEM_BUILTIN_LOGIN_MESSAGE, .always_dirty = 1 };

        spec.u.login_message.index = i;
        spec.u.login_message.font_id = FONT;
        (void)push(tree, page, spec, 200, 180 + i * 15, 300, 15);
    }
}

static struct TitleComponents
make_components(void)
{
    struct UITree* const tree = UITree_New(16);
    struct UITreeNodeSpec logo = { .type = UIELEM_BUILTIN_SPRITE };
    struct TitleComponents c = { .tree = tree, .sprite_count = 2 };
    int32_t* const nodes = c.nodes;

    logo.u.sprite.scene_id = LOGO;
    (void)push(tree, -1, logo, 100, 0, 50, 50);
    for( int i = 0; i < TITLE_NODE_COUNT; i++ )
        nodes[i] = -1;
    for( int i = TITLE_NODE_MENU_PAGE; i <= TITLE_NODE_LINK_PAGE; i++ )
        nodes[i] = push_page(tree);
    for( int i = TITLE_NODE_FORM_PAGE; i <= TITLE_NODE_LINK_PAGE; i++ )
        push_lines(tree, nodes[i]);
    (void)push_text(tree, nodes[TITLE_NODE_MENU_PAGE], "Welcome", 100);
    push_button(tree, nodes[TITLE_NODE_MENU_PAGE], RS_TITLE_ACTION_EXISTING_USER, 0, 400, 280);

    nodes[TITLE_NODE_FORM_BUTTONS] = push(
        tree,
        nodes[TITLE_NODE_FORM_PAGE],
        (struct UITreeNodeSpec){ .type = UIELEM_RS_LAYER },
        0,
        0,
        WIDTH,
        HEIGHT);
    nodes[TITLE_NODE_FIELD + RS_TITLE_FIELD_USERNAME] =
        push_field(tree, nodes[TITLE_NODE_FORM_PAGE], RS_TITLE_FIELD_USERNAME, 240);
    nodes[TITLE_NODE_FIELD + RS_TITLE_FIELD_PASSWORD] =
        push_field(tree, nodes[TITLE_NODE_FORM_PAGE], RS_TITLE_FIELD_PASSWORD, 260);
    push_button(tree, nodes[TITLE_NODE_FORM_BUTTONS], RS_TITLE_ACTION_LOGIN, 0, 200, 300);
    push_button(tree, nodes[TITLE_NODE_FORM_BUTTONS], RS_TITLE_ACTION_CANCEL, 0, 400, 300);

    nodes[TITLE_NODE_CHOSEN_NAME] = push_text(tree, nodes[TITLE_NODE_ACCOUNTS_PAGE], "", 260);
    push_button(tree, nodes[TITLE_NODE_ACCOUNTS_PAGE], RS_TITLE_ACTION_PLAY_CHOSEN, 0, 300, 230);
    push_button(
        tree, nodes[TITLE_NODE_ACCOUNTS_PAGE], RS_TITLE_ACTION_SWITCH_CHARACTER, 0, 200, 300);
    push_button(tree, nodes[TITLE_NODE_ACCOUNTS_PAGE], RS_TITLE_ACTION_SIGN_OUT, 0, 400, 300);
    for( int i = 0; i < TITLE_ACCOUNTS_MAX; i++ )
    {
        int32_t const card = push(
            tree,
            nodes[TITLE_NODE_CHARACTERS_PAGE],
            (struct UITreeNodeSpec){ .type = UIELEM_RS_LAYER },
            0,
            0,
            150,
            60);

        nodes[TITLE_NODE_ACCOUNT + i] = card;
        nodes[TITLE_NODE_ACCOUNT_NAME + i] = push_text(tree, card, "", 0);
        push_button(tree, card, RS_TITLE_ACTION_CHOOSE_ACCOUNT, i, 0, 20);
    }
    push_button(
        tree, nodes[TITLE_NODE_CHARACTERS_PAGE], RS_TITLE_ACTION_OTHER_ACCOUNT, 0, 200, 340);
    push_button(tree, nodes[TITLE_NODE_LINK_PAGE], RS_TITLE_ACTION_LINK_ACCOUNT, 0, 200, 300);
    push_button(tree, nodes[TITLE_NODE_LINK_PAGE], RS_TITLE_ACTION_PLAIN_LOGIN, 0, 400, 300);

    c.sprites = ToriMem_Calloc(ToriMem_Ui(), 2, sizeof(int));
    c.sprites[0] = PLATE;
    c.sprites[1] = LOGO;
    g_sprites = 2;
    return c;
}

/* ---- what GameCore does ---- */

static void
answer(struct TitleRequest const* asked)
{
    struct TitleComponents made;

    g_asked[asked->kind]++;
    switch( asked->kind )
    {
    case TITLE_FREE_SPRITE:
        CHECK(asked->sprite == PLATE || asked->sprite == LOGO);
        g_sprites--;
        break;
    case TITLE_REPEAT_KEYBOARD:
    case TITLE_CANCEL_LOGIN:
    case TITLE_TOGGLE_MUSIC:
        break;
    case TITLE_LOG_IN:
    case TITLE_LINK_ACCOUNT:
    case TITLE_LOG_IN_UNLINKED:
    case TITLE_PLAY_ACCOUNT:
    case TITLE_SIGN_OUT:
        g_last = *asked;
        strcpy(g_user, asked->user);
        strcpy(g_password, asked->password);
        break;
    case TITLE_FIND_COMPONENTS:
        made = make_components();
        Title_SetComponents(&g_title, &made);
        break;
    case TITLE_FIND_ACCOUNTS:
        Title_SetAccounts(&g_title, NULL, 0, -1);
        break;
    }
}

static void
answer_all(void)
{
    struct TitleRequest asked;

    for( int i = 0; Title_NextRequest(&g_title, &asked); i++ )
    {
        CHECK(i < 20);
        answer(&asked);
    }
}

/* What was pushed is this frame's. */
static bool
frame(void)
{
    bool made;

    LibToriRS_Input_End(g_input);
    Title_HandleInput(&g_title, g_input, g_now_ms);
    answer_all();
    g_list = Title_BuildDrawList(&g_title, WIDTH, HEIGHT, g_connecting, &made);
    g_now_ms += 20;
    LibToriRS_Input_Begin(g_input, g_now_ms);
    return made;
}

/* ---- the hands and the eyes ---- */

static void
click(
    int x,
    int y)
{
    LibToriRS_Input_PushMouseMove(g_input, x, y);
    LibToriRS_Input_PushMouseDown(g_input, TORIRSM_LEFT, x, y);
    frame();
    LibToriRS_Input_PushMouseUp(g_input, TORIRSM_LEFT, x, y);
    frame();
}

static void
press(int key)
{
    LibToriRS_Input_PushKeyEvent(g_input, key, 0, 0);
    frame();
}

static void
type(char const* text)
{
    for( ; *text; text++ )
    {
        LibToriRS_Input_PushKeyEvent(g_input, -1, *text, 0);
        frame();
    }
}

static bool
shows(char const* text)
{
    for( int i = 0; i < g_list->count; i++ )
        if( g_list->cmds[i].kind == UITREE_EMIT_TEXT && g_list->cmds[i].text &&
            strcmp(g_list->cmds[i].text, text) == 0 )
            return true;
    return false;
}

static int
count_sprites(int sprite)
{
    int count = 0;

    for( int i = 0; i < g_list->count; i++ )
        count += g_list->cmds[i].kind == UITREE_EMIT_SPRITE && g_list->cmds[i].scene_id == sprite;
    return count;
}

static bool
player_asked(enum TitleRequestKind kind)
{
    bool const yes = g_asked[kind] == 1 && g_last.kind == kind;

    memset(g_asked, 0, sizeof(g_asked));
    return yes;
}

/* ---- */

static void
test_opens(void)
{
    struct TitleRequest asked;

    CHECK(!Title_NextRequest(&g_title, &asked));
    Title_Open(&g_title, "Enter your name.");
    CHECK(Title_IsOpen(&g_title));
    CHECK(!Title_IsShown(&g_title));
    for( int i = 0; i < 2; i++ )
    {
        CHECK(Title_NextRequest(&g_title, &asked));
        CHECK(asked.kind == TITLE_FIND_COMPONENTS);
    }
    OK("a request stays until it is answered");
    answer(&asked);
    CHECK(Title_IsShown(&g_title));
    CHECK(Title_NextRequest(&g_title, &asked));
    CHECK(asked.kind == TITLE_FIND_ACCOUNTS);
    answer_all();
    CHECK(frame());
    CHECK(shows("Welcome"));
    CHECK(count_sprites(LOGO) == 1);
    CHECK(count_sprites(PLATE) == 1);
    CHECK(!frame());
    CHECK(!Title_HasFocusedField(&g_title));
    OK("the front menu alone, and the same list while nothing changes");
}

static void
test_form(void)
{
    int top;
    int bottom;
    int lists = 0;

    click(420, 290);
    CHECK(g_asked[TITLE_REPEAT_KEYBOARD] == 1);
    CHECK(Title_HasFocusedField(&g_title));
    CHECK(shows("Enter your name."));
    CHECK(!shows("Welcome"));
    type("ann");
    CHECK(shows("Login: ann|") || shows("Login: ann"));
    CHECK(Title_FindFocusedFieldRows(&g_title, &top, &bottom));
    CHECK(top < 240 && bottom == 255);
    press(TORIRS_OSRSKEY_TAB);
    CHECK(Title_FindFocusedFieldRows(&g_title, &top, &bottom));
    CHECK(bottom == 275);
    /* A phone's keyboard is under it. */
    CHECK(UITree_LayoutSetPanY(50));
    Title_InvalidateLayout(&g_title);
    CHECK(frame());
    CHECK(Title_FindFocusedFieldRows(&g_title, &top, &bottom));
    CHECK(bottom == 275);
    CHECK(UITree_LayoutSetPanY(0));
    Title_InvalidateLayout(&g_title);
    type("pw7");
    CHECK(shows("Login: ann"));
    CHECK(shows("Password: ***|") || shows("Password: ***"));
    OK("the form: a name, a password in stars, and the rows of the field that has the keys");
    memset(g_asked, 0, sizeof(g_asked));
    for( int i = 0; i < 80; i++ )
        lists += frame();
    CHECK(lists == 4);
    OK("the caret goes on and off: in 80 frames of 20 ms there are 4 lists");
    press(TORIRS_OSRSKEY_ENTER);
    CHECK(player_asked(TITLE_LOG_IN));
    CHECK(strcmp(g_user, "ann") == 0);
    CHECK(strcmp(g_password, "pw7") == 0);
    frame();
    CHECK(g_asked[TITLE_LOG_IN] == 0);
    OK("Enter: the login is asked for, once, with both");
    for( int i = 0; i < 9; i++ )
        type("7?p"); /* `?` is none of its letters */
    press(TORIRS_OSRSKEY_ENTER);
    CHECK(player_asked(TITLE_LOG_IN));
    CHECK(strcmp(g_password, "pw77p7p7p7p7p7p7p7p7") == 0);
    OK("a field takes as many letters as the RevConfig says, and only those");
    for( int i = 0; i < 17; i++ )
        press(TORIRS_OSRSKEY_BACKSPACE);
}

static void
test_login_on_its_way(void)
{
    Title_ShowMessage(&g_title, -1, NULL, "Connecting...", NULL);
    g_connecting = true;
    CHECK(frame());
    CHECK(shows("Connecting..."));
    CHECK(count_sprites(PLATE) == 0);
    press(TORIRS_OSRSKEY_ESCAPE);
    CHECK(g_asked[TITLE_CANCEL_LOGIN] == 1);
    g_connecting = false;
    frame();
    CHECK(shows("Welcome"));
    OK("while it is on its way the form has no buttons; Escape gives it up");
    Title_ShowMessage(&g_title, RS_TITLE_INFO, "The world is full.", NULL, NULL);
    frame();
    CHECK(shows("The world is full."));
    CHECK(!shows("Welcome"));
    OK("a refusal on a page of its own");
}

static void
test_accounts(void)
{
    char const* const names[] = { "ann", "bob", "carol" };

    Title_ShowMessage(&g_title, RS_TITLE_MAIN_MENU, NULL, NULL, NULL);
    Title_SetAccounts(&g_title, names, 3, 1);
    frame();
    CHECK(shows("bob"));
    CHECK(!shows("ann"));
    memset(g_asked, 0, sizeof(g_asked));
    click(310, 240);
    CHECK(player_asked(TITLE_PLAY_ACCOUNT));
    CHECK(g_last.account == 1);
    click(210, 310);
    CHECK(shows("ann") && shows("bob") && shows("carol"));
    CHECK(count_sprites(PLATE) == 4); /* three cards, and "another account" */
    click(309 + 10, 267 + 30);        /* the third stands alone in the second row */
    CHECK(shows("carol"));
    CHECK(!shows("bob"));
    memset(g_asked, 0, sizeof(g_asked));
    click(310, 240);
    CHECK(player_asked(TITLE_PLAY_ACCOUNT));
    CHECK(g_last.account == 2);
    OK("Play Now for the chosen account, and the choice of another");
    click(410, 310);
    CHECK(player_asked(TITLE_SIGN_OUT));
    Title_SetAccounts(&g_title, NULL, 0, -1);
    frame();
    CHECK(shows("Welcome"));
    OK("signed out: the front menu again");
}

static void
test_link(void)
{
    Title_SetFields(&g_title, "dave", "pw8");
    Title_ShowMessage(&g_title, RS_TITLE_LINK_PROMPT, "Link dave?", NULL, NULL);
    frame();
    CHECK(shows("Link dave?"));
    memset(g_asked, 0, sizeof(g_asked));
    click(210, 310);
    CHECK(player_asked(TITLE_LINK_ACCOUNT));
    CHECK(strcmp(g_user, "dave") == 0);
    CHECK(strcmp(g_password, "pw8") == 0);
    CHECK(Title_HasFocusedField(&g_title));
    Title_ShowMessage(&g_title, RS_TITLE_LINK_PROMPT, "Link dave?", NULL, NULL);
    frame();
    click(410, 310);
    CHECK(player_asked(TITLE_LOG_IN_UNLINKED));
    OK("linked or not: the form's two fields, and back to it");
}

static bool
holds(char const* text)
{
    size_t const length = strlen(text);

    for( size_t i = 0; i + length <= sizeof(g_title); i++ )
        if( memcmp((char const*)&g_title + i, text, length) == 0 )
            return true;
    return false;
}

static void
test_closes(void)
{
    struct TitleRequest asked;

    CHECK(holds("pw8"));
    Title_Close(&g_title);
    CHECK(!holds("pw8"));
    CHECK(!Title_IsOpen(&g_title));
    answer_all();
    CHECK(g_sprites == 0);
    CHECK(!g_title.components.sprites);
    OK("closed: the password is forgotten, and every sprite is to be freed");
    Title_Open(&g_title, NULL);
    CHECK(Title_NextRequest(&g_title, &asked));
    Title_Close(&g_title);
    CHECK(asked.kind == TITLE_FIND_COMPONENTS);
    answer(&asked); /* the Task had it in its hands */
    CHECK(!Title_IsShown(&g_title));
    CHECK(g_sprites == 2);
    answer_all();
    CHECK(g_sprites == 0);
    OK("closed while its components are made: they go too");
}

int
main(void)
{
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    before = (long long)ToriMem_LiveTotal();
    g_input = LibToriRS_Input_New();
    LibToriRS_Input_Init(g_input, g_now_ms);
    LibToriRS_Input_Begin(g_input, g_now_ms);
    test_opens();
    test_form();
    test_login_on_its_way();
    test_accounts();
    test_link();
    test_closes();
    LibToriRS_Input_Free(g_input);
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");
    ToriMem_Shutdown();
    printf("title_alone: PASS\n");
    return 0;
}
