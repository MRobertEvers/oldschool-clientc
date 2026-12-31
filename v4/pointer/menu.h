#ifndef V4_POINTER_MENU_H
#define V4_POINTER_MENU_H

/*
 * A part of Pointer: THE MENU. One is shown (Pointer::interaction.minimenu); the other is never
 * seen, and its default row is what a left click runs (Pointer::left_click). v3's builder makes the
 * rows of both, of what GameCore hands it; here is what is done with them then:
 *
 *     Menu_NextScriptSubject, _AddScriptRows    the rows of the scripts' own ("Tag", "Mark tile")
 *     Menu_FilterRows                         which rows the scripts leave in
 *     Pointer_OpenMenu, _ChooseRow        it opens, and one of it was chosen
 */
#include "game/rs_clientop.h"
#include "ui/uitree_minimenu.h"

#include <stdbool.h>

struct Interface;
struct Pointer;
struct ToriDraw_Font;
struct UITreeHost;

/* Which kind of world entity a menu row is about: enum RS_ClientOpKind. -1: none. */
int
Menu_FindScriptKind(struct UIMinimenuPick const* pick);
/* The number with which scripts ask for the kind of a menu row: RS_MINIMENU_TYPE_... `is_known`:
 * the entity still exists. */
int
Menu_FindScriptEntryType(
    struct UIMinimenuPick const* pick,
    bool is_known);

/* Goes over the entities in a menu for which scripts may add rows: once for each kind, although
 * an npc has several rows. */
struct MenuScriptSubjects
{
    int rows; /* those that there were before */
    int at;
    unsigned done; /* a bit for each kind */
};
struct MenuScriptSubjects
Menu_BeginScriptSubjects(struct UIMinimenu const* menu);
/* The next entity, as one of its rows names it. False: no more. */
bool
Menu_NextScriptSubject(
    struct MenuScriptSubjects* subjects,
    struct UIMinimenu const* menu,
    struct UIMinimenuPick* pick);
/* Adds the rows that scripts have defined for this kind of entity. `name`: the entity's, "" if
 * it has none. */
void
Menu_AddScriptRows(
    struct MenuScriptSubjects* subjects,
    struct UIMinimenu* menu,
    struct RS_ClientOpState const* ops,
    struct UIMinimenuPick const* pick,
    char const* name);

/* Removes rows that scripts have blocked: each row has properties (RS_MINIMENU_PROP_...), and
 * for each property a mode (RS_MINIMENU_MODE_...) says when it blocks or allows. `shifted`: Shift
 * is held, or a script says so. */
void
Menu_FilterRows(
    struct UIMinimenu* menu,
    unsigned char const* block_modes,
    unsigned char const* add_modes,
    bool shifted);

/* In 2004 a left click opens the menu if its default option would add a friend, and with a
 * one-button mouse whenever there is a choice. */
bool
Menu_ShouldOpenOnLeftClick(
    struct UIMinimenu const* menu,
    bool one_button);
/* The boat heading that a left click would choose. -1: the default option is another one. `menu`
 * NULL: nothing is under the pointer. */
int
Menu_FindDefaultHeading(struct UIMinimenu const* menu);

/* ---- the one that is shown ---- */

/* Shows the menu whose rows were built. `font` NULL: not loaded yet; v3 then estimates the
 * width. */
void
Pointer_OpenMenu(
    struct Pointer* p,
    struct ToriDraw_Font* font,
    bool by_finger,
    int x,
    int y,
    int canvas_width,
    int canvas_height);
/* False: it was not open. */
bool
Pointer_CloseMenu(struct Pointer* p);
/* A row of the open menu is about a component or an item that no longer exists or has no such
 * option any more. */
bool
Pointer_HasInvalidMenuRow(
    struct Pointer const* p,
    struct Interface* ui,
    struct UITreeHost* asks);
/* The chosen row; the menu may be closed afterwards. After a tap the row stays visible for a
 * moment, because a finger has no hover. */
struct UIMinimenuOption
Pointer_SelectMenuRow(
    struct Pointer* p,
    int row,
    bool by_finger);
/* One step of 20 ms of that. False: nothing is fading. */
bool
Pointer_AdvanceSelectedRowFade(struct Pointer* p);

#endif
