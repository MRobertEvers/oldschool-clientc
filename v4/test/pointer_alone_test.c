/*
 * The pointer without a game: `make -C v4 test-pointer_alone`. When the middle button turns the
 * camera, how the mark of a click goes, what is written of what the pointer is on, and which clicks
 * are left out once their row has run. An item that is held needs an interface with cells, and is
 * in click_test.c, on a real one.
 */
#include "game/rs_cs2_host.h"
#include "game/rs_minimenu_build.h"
#include "input/torirs_input.h"
#include "mem/torirs_mem.h"
#include "pointer/menu.h"
#include "pointer/pointer.h"
#include "revconfig/revconfig.h"
#include "ui/uitree_emit.h"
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

static struct Pointer g_pointer;
static struct LibToriRS_Input g_input;

/* A frame: the pointer is there, and the middle button is held or not. */
static struct CameraDrag
drag(
    int x,
    int y,
    bool held,
    bool over_world,
    bool may_turn)
{
    bool const was_held = LibToriRS_Input_IsMouseHeld(&g_input, TORIRSM_MIDDLE);
    struct CameraDrag hand;

    g_input.prev.mouse_x = g_input.curr.mouse_x;
    g_input.prev.mouse_y = g_input.curr.mouse_y;
    g_input.curr.mouse_x = x;
    g_input.curr.mouse_y = y;
    g_input.curr.mouse_button_down[TORIRSM_MIDDLE] = held && !was_held;
    g_input.curr.mouse_button_up[TORIRSM_MIDDLE] = !held && was_held;
    g_input.mouse_button_held[TORIRSM_MIDDLE] = held;
    hand = Pointer_ReadCameraDrag(&g_pointer, &g_input, over_world, may_turn, true);
    g_input.curr.mouse_wheel_y = 0;
    return hand;
}

static void
test_camera(void)
{
    struct CameraDrag hand;

    CHECK(!drag(10, 10, false, true, true).turns);
    CHECK(!drag(10, 10, true, true, true).turns); /* the press */
    hand = drag(13, 5, true, false, true);        /* it may leave the world */
    CHECK(hand.turns);
    CHECK(hand.yaw == 12);
    CHECK(hand.pitch == -10);
    CHECK(drag(14, 5, false, false, true).turns); /* so far it had moved when it was let go */
    CHECK(!drag(20, 5, false, true, true).turns);

    CHECK(!drag(20, 5, true, false, true).turns); /* a press on the interface */
    CHECK(!drag(30, 5, true, true, true).turns);
    (void)drag(30, 5, false, true, true);

    CHECK(!drag(30, 5, true, true, true).turns);
    CHECK(!drag(40, 5, true, true, false).turns); /* a script has taken the camera */
    CHECK(!drag(50, 5, true, true, true).turns);  /* and gives it back: another press is wanted */
    (void)drag(50, 5, false, true, true);

    g_input.curr.mouse_wheel_y = 2;
    CHECK(drag(50, 5, false, true, false).wheel == 2);
    g_input.curr.mouse_wheel_y = 2;
    CHECK(drag(50, 5, false, false, true).wheel == 0);
}

static int
ask(
    enum UITreeHostRequestKind what,
    int* answer)
{
    struct UITreeHostRequest request = { .kind = what };

    return Pointer_AnswerTree(&g_pointer, &request, answer);
}

static void
test_mark(void)
{
    int answer = -1;
    int steps = 0;

    CHECK(!Pointer_AdvanceClickMark(&g_pointer));
    CHECK(ask(UITREE_HOST_GET_CROSS_ACTIVE, &answer));
    CHECK(answer == 0);
    UICross_Show(&g_pointer.click_mark, UI_CROSS_INTERACT, 7, 8);
    CHECK(ask(UITREE_HOST_GET_CROSS_ATLAS_FRAME, &answer));
    CHECK(answer == 4);
    for( ; Pointer_AdvanceClickMark(&g_pointer); steps++ )
        ;
    CHECK(steps == 20);
    CHECK(ask(UITREE_HOST_GET_CROSS_ACTIVE, &answer));
    CHECK(answer == 0);
    CHECK(ask(UITREE_HOST_GET_MINIMENU_VISIBLE, &answer));
    CHECK(answer == 0);
    CHECK(!ask(UITREE_HOST_GET_OBJ_NAME, &answer)); /* another's */
}

static void
test_hover_text(void)
{
    struct UITreeEmitClip const world = { .x = 100, .y = 50, .w = 400, .h = 300 };
    struct UIMinimenuPick const none = { .kind = UI_MINIMENU_PICK_NONE };
    static struct UIMinimenu menu;

    UIMinimenu_Reset(&menu);
    CHECK(!Pointer_WriteHoverText(&g_pointer, NULL, &world));
    (void)UIMinimenu_AddOption(&menu, "Cancel", REVCONFIG_MINIMENU_CANCEL, 0, none);
    (void)UIMinimenu_AddOption(&menu, "Talk-to Cook", REVCONFIG_MINIMENU_OPNPC1, 0, none);
    CHECK(Pointer_WriteHoverText(&g_pointer, &menu, &world));
    CHECK(g_pointer.hover_text.visible);
    CHECK(strstr(g_pointer.hover_text.text, "Talk-to Cook"));
    CHECK(g_pointer.hover_text.x == 104);
    CHECK(g_pointer.hover_text.y == 52);
    CHECK(g_pointer.hover_text.w == 396);
    CHECK(!Pointer_WriteHoverText(&g_pointer, &menu, &world)); /* the same once more */
    CHECK(Pointer_WriteHoverText(&g_pointer, NULL, &world));
    CHECK(!g_pointer.hover_text.visible);
}

/* A press beside it on another component, and one that is no click, stay. */
static void
test_leave_out(void)
{
    static struct UIInteractOut out;

    for( int i = 0; i < 2; i++ )
    {
        out.intent_count = 4;
        out.intents[0] = (struct UIIntent){ .component_id = 5, .is_click = 1 };
        out.intents[1] = (struct UIIntent){ .component_id = 6, .is_click = 1 };
        out.intents[2] = (struct UIIntent){ .component_id = 5 };
        out.intents[3] = (struct UIIntent){ .component_id = -1, .is_click = 1 };
        Pointer_RemoveClickIntents(&out, i ? -1 : 5);
        CHECK(out.intent_count == 2 - i);
        CHECK(!out.intents[1 - i].is_click);
    }
}

/* ---- the menu ---- */

static void
add_row(
    struct UIMinimenu* menu,
    char const* text,
    int action,
    enum UIMinimenuPickKind kind,
    int id)
{
    (void)UIMinimenu_AddOption(
        menu, text, action, 0, (struct UIMinimenuPick){ .kind = kind, .id = id });
}

/* Two rows about one npc and one about the tile: the scripts' rows come once for each. */
static void
test_script_rows(void)
{
    static struct UIMinimenu menu;
    static struct RS_ClientOpState ops;
    struct MenuScriptSubjects subjects;
    struct UIMinimenuPick pick;
    int found = 0;

    ops.slot[RS_CLIENTOP_NPC][2] = (struct RS_ClientOpSlot){ .set = true, .label = "Tag" };
    ops.slot[RS_CLIENTOP_TILE][0] = (struct RS_ClientOpSlot){ .set = true, .label = "Mark tile" };
    UIMinimenu_Reset(&menu);
    add_row(&menu, "Cancel", REVCONFIG_MINIMENU_CANCEL, UI_MINIMENU_PICK_NONE, 0);
    add_row(&menu, "Walk here", REVCONFIG_MINIMENU_WALK, UI_MINIMENU_PICK_TERRAIN, 0);
    add_row(&menu, "Talk-to Cook", REVCONFIG_MINIMENU_OPNPC1, UI_MINIMENU_PICK_NPC, 70);
    add_row(&menu, "Attack Cook", REVCONFIG_MINIMENU_OPNPC1, UI_MINIMENU_PICK_NPC, 71);
    add_row(&menu, "Trade Cook", REVCONFIG_MINIMENU_OPNPC1, UI_MINIMENU_PICK_NPC, 71);
    subjects = Menu_BeginScriptSubjects(&menu);
    for( ; Menu_NextScriptSubject(&subjects, &menu, &pick); found++ )
        if( pick.id != 70 ) /* that one has gone since: the next of its kind is asked for */
            Menu_AddScriptRows(
                &subjects, &menu, &ops, &pick, pick.kind == UI_MINIMENU_PICK_NPC ? "Cook" : "");
    CHECK(found == 3);
    CHECK(menu.option_count == 7);
    CHECK(strcmp(menu.options[5].text, "Mark tile") == 0);
    CHECK(strcmp(menu.options[6].text, "Tag @whi@Cook") == 0);
    CHECK(menu.options[6].pick.id == 71);
    CHECK(menu.options[6].action_index == RS_MINIMENU_CLIENTOP_INDEX(RS_CLIENTOP_NPC, 2));
}

/* How many of the rows "Walk here", an operation, "Examine" and a script's own stay. */
static int
filtered(
    int property,
    int block,
    int add,
    bool shifted)
{
    static struct UIMinimenu menu;
    unsigned char blocks[RS_MINIMENU_PROP_COUNT];
    unsigned char adds[RS_MINIMENU_PROP_COUNT];

    memset(blocks, RS_MINIMENU_MODE_NEVER, sizeof(blocks));
    memset(adds, RS_MINIMENU_MODE_ALWAYS, sizeof(adds));
    blocks[property] = (unsigned char)block;
    adds[property] = (unsigned char)add;
    UIMinimenu_Reset(&menu);
    add_row(&menu, "Cancel", REVCONFIG_MINIMENU_CANCEL, UI_MINIMENU_PICK_NONE, 0);
    add_row(&menu, "Walk here", REVCONFIG_MINIMENU_WALK, UI_MINIMENU_PICK_TERRAIN, 0);
    add_row(&menu, "Talk-to Cook", REVCONFIG_MINIMENU_OPNPC1, UI_MINIMENU_PICK_NPC, 1);
    add_row(&menu, "Examine Cook", REVCONFIG_MINIMENU_OPNPC6, UI_MINIMENU_PICK_NPC, 1);
    add_row(&menu, "Tag Cook", RS_MINIMENU_ACTION_CLIENTOP, UI_MINIMENU_PICK_NPC, 1);
    Menu_FilterRows(&menu, blocks, adds, shifted);
    CHECK(menu.options[0].action == REVCONFIG_MINIMENU_CANCEL);
    return menu.option_count - 1;
}

static void
test_filter(void)
{
    int const never = RS_MINIMENU_MODE_NEVER;
    int const always = RS_MINIMENU_MODE_ALWAYS;
    int const shift = RS_MINIMENU_MODE_SHIFT;

    CHECK(filtered(RS_MINIMENU_PROP_WALK, never, always, false) == 4);
    CHECK(filtered(RS_MINIMENU_PROP_WALK, always, always, false) == 3);
    CHECK(filtered(RS_MINIMENU_PROP_WALK, shift, always, false) == 4);
    CHECK(filtered(RS_MINIMENU_PROP_WALK, shift, always, true) == 3);
    CHECK(filtered(RS_MINIMENU_PROP_WALK, never, never, false) == 3);
    CHECK(filtered(RS_MINIMENU_PROP_WALK, never, shift, true) == 4);
    CHECK(filtered(RS_MINIMENU_PROP_ENTITY, always, always, false) == 1); /* all of the npc */
    CHECK(filtered(RS_MINIMENU_PROP_EXAMINE, always, always, false) == 3);
    /* "Examine" may stay for being of an npc, though nobody adds it for being that. */
    CHECK(filtered(RS_MINIMENU_PROP_EXAMINE, never, never, false) == 4);
}

static void
test_menu(void)
{
    struct UIMinimenu* const menu = &g_pointer.interaction.minimenu;
    struct UIMinimenuOption chosen;
    int steps = 0;

    add_row(menu, "Cancel", REVCONFIG_MINIMENU_CANCEL, UI_MINIMENU_PICK_NONE, 0);
    CHECK(Menu_FindDefaultHeading(NULL) == -1);
    CHECK(Menu_FindDefaultHeading(menu) == -1);
    add_row(menu, "Set heading", REVCONFIG_MINIMENU_WALK, UI_MINIMENU_PICK_HEADING, 12);
    CHECK(Menu_FindDefaultHeading(menu) == 12);
    CHECK(!Menu_ShouldOpenOnLeftClick(menu, true)); /* one row is no choice */
    add_row(menu, "Add friend", REVCONFIG_MINIMENU_FRIENDLIST_ADD, UI_MINIMENU_PICK_NONE, 0);
    CHECK(Menu_ShouldOpenOnLeftClick(menu, false));
    add_row(menu, "Talk-to", REVCONFIG_MINIMENU_OPNPC1, UI_MINIMENU_PICK_NPC, 5);
    CHECK(!Menu_ShouldOpenOnLeftClick(menu, false));
    CHECK(Menu_ShouldOpenOnLeftClick(menu, true));

    CHECK(!Pointer_CloseMenu(&g_pointer));
    Pointer_OpenMenu(&g_pointer, NULL, true, 790, 590, 800, 600);
    CHECK(menu->visible);
    CHECK(menu->x + menu->width <= 800);
    CHECK(menu->y + menu->height <= 600);
    CHECK(!Pointer_AdvanceSelectedRowFade(&g_pointer));
    chosen = Pointer_SelectMenuRow(&g_pointer, 3, true);
    CHECK(chosen.pick.id == 5);
    CHECK(Pointer_CloseMenu(&g_pointer));
    while( Pointer_AdvanceSelectedRowFade(
        &g_pointer) ) /* the finger sees it, though the menu is gone */
        steps++;
    CHECK(steps > 0);
}

int
main(void)
{
    ToriMem_Init();
    Pointer_Reset(&g_pointer, 3);
    CHECK(g_pointer.interaction.minimenu.font_id == 3);
    CHECK(g_pointer.left_click.font_id == 3);
    test_camera();
    test_mark();
    test_hover_text();
    test_leave_out();
    test_script_rows();
    test_filter();
    test_menu();
    printf("pointer_alone: PASS\n");
    return 0;
}
