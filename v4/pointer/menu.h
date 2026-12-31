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

/* What in the world a row is about: enum RS_ClientOpKind. -1: nothing. */
int
Menu_FindScriptKind(struct UIMinimenuPick const* pick);
/* The same as the scripts ask for it: RS_MINIMENU_TYPE_... `is_known`: the thing is there. */
int
Menu_FindScriptEntryType(
    struct UIMinimenuPick const* pick,
    bool is_known);

/* A thing in the world that a row is about and that has no rows of the scripts' yet: one of each
 * kind, and not five times an npc with five operations. */
struct MenuScriptSubjects
{
    int rows; /* those that there were before */
    int at;
    unsigned done; /* a bit for each kind */
};
struct MenuScriptSubjects
Menu_BeginScriptSubjects(struct UIMinimenu const* menu);
/* The next row that is about one. False: no more. */
bool
Menu_NextScriptSubject(
    struct MenuScriptSubjects* subjects,
    struct UIMinimenu const* menu,
    struct UIMinimenuPick* pick);
/* `name` "": it has none. */
void
Menu_AddScriptRows(
    struct MenuScriptSubjects* subjects,
    struct UIMinimenu* menu,
    struct RS_ClientOpState const* ops,
    struct UIMinimenuPick const* pick,
    char const* name);

/* A row goes when a property of it is blocked, or none of them may be added. RS_MINIMENU_MODE_...,
 * by the property (RS_MINIMENU_PROP_...). `shifted`: the key is held, or a script says so. */
void
Menu_FilterRows(
    struct UIMinimenu* menu,
    unsigned char const* block_modes,
    unsigned char const* add_modes,
    bool shifted);

/* In 2004 a click opens the menu if a friend would be added, and wherever there is a choice for
 * those who have a mouse with one button. */
bool
Menu_ShouldOpenOnLeftClick(
    struct UIMinimenu const* menu,
    bool one_button);
/* The heading of a boat that a click there chooses. -1: another row is the default. `menu` NULL:
 * the pointer is on nothing. */
int
Menu_FindDefaultHeading(struct UIMinimenu const* menu);

/* ---- the one that is shown ---- */

/* Its rows are there. `font` NULL: it is not here yet, and v3 has a guess for that. */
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
/* A row of it is about a component or an item that is gone, or may not do that any more. */
bool
Pointer_HasInvalidMenuRow(
    struct Pointer const* p,
    struct Interface* ui,
    struct UITreeHost* asks);
/* One was chosen, and the menu may close. A finger has no hover, and sees for a while which one it
 * took. */
struct UIMinimenuOption
Pointer_SelectMenuRow(
    struct Pointer* p,
    int row,
    bool by_finger);
/* 20 ms of that. False: there is none. */
bool
Pointer_AdvanceSelectedRowFade(struct Pointer* p);

#endif
