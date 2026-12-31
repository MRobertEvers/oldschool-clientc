#ifndef SRC_UI_TORIRS_CHROME_ITEMS_H
#define SRC_UI_TORIRS_CHROME_ITEMS_H

/*
 * What the client itself puts on the plugin chrome's rail: a system that is
 * not a plugin adds a button, a toggle or a view here, and is called when the
 * person uses it. docs/CHROME_PROTOCOL.md, "Items", has an example.
 *
 *   BUTTON  pressed() on every press.
 *   TOGGLE  the same, and it is drawn lit while it is on. It does not flip by
 *           itself: its owner knows the state, and says it with SetOn, because
 *           the state may also change without the button (Escape leaves
 *           fullscreen).
 *   VIEW    a page of its own in the plugin window. build() declares the page
 *           with the toolkit's widgets (ToriRSChrome_Button and the rest);
 *           event() hears of each control that was given a number.
 *
 * Everything runs on the client's thread, inside the plugin window's tick. A
 * callback may add, change or remove items, its own too; build() may not.
 *
 * App_ChromeItems (app.h) hands out the client's one registry, and
 * NULL where no rail can show an item: plugins off, or an older presentation.
 */

#include "ui/torirs_chrome_rail.h"
#include "ui/uitree_debug_overlay.h"

#include <stdint.h>

struct ToriRSChromeItems;

enum ToriRSChromeItemKind
{
    TORIRS_CHROME_ITEM_BUTTON = 1,
    TORIRS_CHROME_ITEM_TOGGLE,
    TORIRS_CHROME_ITEM_VIEW,
};

/** A view's page while build() runs. */
struct ToriRSChromeItemPage
{
    struct ToriRSChrome* ui;
    /** The panel every widget goes in. */
    int panel;
    /** Set by whoever shows the page; ToriRSChromeItemPage_Control calls it. */
    void (*track)(
        void* owner,
        int widget,
        int control);
    void* owner;
};

/** The person used one of a view's controls. What it holds now is asked of the
 *  toolkit: ToriRSChrome_Checked(ui, widget), _Text, _DropdownSelected ... */
struct ToriRSChromeItemEvent
{
    int item;
    /** The number build() gave it. */
    int control;
    struct ToriRSChrome* ui;
    int widget;
};

struct ToriRSChromeItemDef
{
    /** enum ToriRSChromeItemKind. */
    int kind;
    /** Copied. A view's page is headed by it. */
    char const* title;
    /** A TORIRS_CHROME_ICON_ string. Copied. */
    char const* icon;
    void* user;
    /** BUTTON and TOGGLE: required. */
    void (*pressed)(
        void* user,
        int item);
    /** VIEW: required. */
    void (*build)(
        void* user,
        struct ToriRSChromeItemPage* page);
    /** VIEW: NULL for a page with nothing to press. */
    void (*event)(
        void* user,
        struct ToriRSChromeItemEvent const* event);
    /** VIEW, optional: its page came up (1) or went away (0). */
    void (*shown)(
        void* user,
        int item,
        int shown);
};

struct ToriRSChromeItems*
ToriRSChromeItems_New(void);

/** Calls nobody. NULL is accepted. */
void
ToriRSChromeItems_Free(struct ToriRSChromeItems* items);

/** @return the item's id, never 0 and never used again. At most
 *  TORIRS_CHROME_RAIL_ITEM_MAX stand at once. */
int
ToriRSChromeItems_Add(
    struct ToriRSChromeItems* items,
    struct ToriRSChromeItemDef const* def);

/** The page of a view that is open closes; shown() is not called. */
void
ToriRSChromeItems_Remove(
    struct ToriRSChromeItems* items,
    int item);

/* Each of these costs nothing when it says what is already so. */

/** TOGGLE. */
void
ToriRSChromeItems_SetOn(
    struct ToriRSChromeItems* items,
    int item,
    int on);
/** Off the rail for now, keeping its place and its state. */
void
ToriRSChromeItems_SetHidden(
    struct ToriRSChromeItems* items,
    int item,
    int hidden);
/** The dot that asks to be looked at. */
void
ToriRSChromeItems_SetAttention(
    struct ToriRSChromeItems* items,
    int item,
    int attention);
/** VIEW: what build() shows has changed. It is called again if it is open. */
void
ToriRSChromeItems_Changed(
    struct ToriRSChromeItems* items,
    int item);

/** In build(): events of `widget` arrive as `control`. @return the widget. */
int
ToriRSChromeItemPage_Control(
    struct ToriRSChromeItemPage* page,
    int control,
    int widget);

/* ---- for the plugin window, which shows them ----------------------------- */

/** Moves whenever the rail would look different. */
uint32_t
ToriRSChromeItems_Revision(struct ToriRSChromeItems const* items);

/** Put the ones that are not hidden at the end of the rail. */
void
ToriRSChromeItems_Snapshot(
    struct ToriRSChromeItems const* items,
    struct ToriRSChromeRailSnapshot* snapshot);

/** Is `item` a view that is on the rail? 0 once it is removed or hidden. */
int
ToriRSChromeItems_IsView(
    struct ToriRSChromeItems const* items,
    int item);

/** The view's title, and what its page is built from: never 0, and never the
 *  same for two views. */
char const*
ToriRSChromeItems_ViewTitle(
    struct ToriRSChromeItems const* items,
    int item);
uint32_t
ToriRSChromeItems_ViewRevision(
    struct ToriRSChromeItems const* items,
    int item);

/** A press that arrives after its item is gone is dropped. */
void
ToriRSChromeItems_Press(
    struct ToriRSChromeItems* items,
    int item);
void
ToriRSChromeItems_Build(
    struct ToriRSChromeItems* items,
    int item,
    struct ToriRSChromeItemPage* page);
void
ToriRSChromeItems_Event(
    struct ToriRSChromeItems* items,
    struct ToriRSChromeItemEvent const* event);

/** The view whose page is up now, 0 for none: tells the two it concerns. */
void
ToriRSChromeItems_Show(
    struct ToriRSChromeItems* items,
    int item);

#endif
