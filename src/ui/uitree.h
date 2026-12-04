#ifndef SRC_UITREE_H
#define SRC_UITREE_H

#include <string.h>
#include "ui/uitree_pool.h"
#include "ui/uitree_string.h"
#include "ui/uitree_component_options.h"
#include "ui/uitree_debug_overlay.h"
#include "ui/uitree_hook.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UI_INV_SLOT_OFFSET_MAX 20
/* UITreeComponent::child_key_max sentinels (below any real sub-id key). */
#define UITREE_CHILD_KEY_UNKNOWN INT32_MIN
/**
 * Component ids for controls a PROFILE authored, one group below the chrome's.
 *
 * A revconfig `[component:]` has no cache id -- there is no interface behind
 * it -- so the builder used to leave its component_id at -1, and that is the
 * whole reason such a control could be hovered but never clicked: the click
 * path carries a component ID, and `-1` reads as "the click landed on
 * nothing". The mouseover line worked, the right-click menu worked, and the
 * left click silently did nothing, which is the least debuggable shape a bug
 * can take.
 *
 * A synthetic id fixes that for every authored control at once, and a RANGE is
 * what makes it safe: it cannot collide with a cache uid (no interface is
 * numbered 0x7FFD) and it is one bounds test away from being recognised.
 */
#define TORIRS_REVCONFIG_GROUP 0x7FFD
#define TORIRS_REVCONFIG_ID_BASE (TORIRS_REVCONFIG_GROUP << 16)

#define UITREE_CHILD_KEY_NONE (INT32_MIN + 1)
#define UITREE_MENU_OPTION_SLOTS 10
/* 64: option labels carry <col=...>name</col> tags well past 32 chars. */
#define UITREE_MENU_OPTION_LEN 64
#define UITREE_SUBMENU_OP_SLOTS 10
#define UITREE_SUBMENU_ENTRY_SLOTS 32
#define UITREE_CHAT_OP_TEMPLATE_LEN 64
#define UITREE_CHAT_PROMPT_LEN 64
#define UITREE_WALK_STACK_MAX 64
#define UITREE_INV_SOURCE_INVALID (-1)

#define UITREE_RELATIVE_FLAG_LEFT 1
#define UITREE_RELATIVE_FLAG_TOP 2
#define UITREE_RELATIVE_FLAG_RIGHT 4
#define UITREE_RELATIVE_FLAG_BOTTOM 8

/*
 * WHICH safe area a node keeps clear of, and which of its edges.
 *
 * There is more than one box that deserves the name, and they answer to
 * different occluders; plugins read the OS one through the draw context's
 * bounds and the gameframe event's safe rect.
 * The OS one is the canvas minus what the PLATFORM put on top of the whole
 * window (today a soft keyboard, a band off the bottom while it is up); the
 * game-chrome one, when the layout learns to resolve it, is the canvas minus
 * what the CLIENT put there -- frame regions, edges plugins reserved. A row
 * that wants to clear a keyboard and a row that wants to clear the chat box
 * are asking different questions, so the profile names the area rather than
 * saying "the safe one" and leaving the client to guess which.
 *
 * Only the bottom edge exists because only the bottom edge is ever eaten. A
 * notch would add UITREE_SAFE_AREA_FLAG_TOP and an inset for it in
 * uitree_layout; nothing else about the rule would change.
 */
#define UITREE_SAFE_AREA_SOURCE_NONE 0
#define UITREE_SAFE_AREA_SOURCE_OS 1

#define UITREE_SAFE_AREA_FLAG_BOTTOM 1

/** Client.ts overMainComId / overSideComId / overChatComId. -1 = none. */
struct UITreeHoverIds
{
    int main_com_id;
    int side_com_id;
    int chat_com_id;
};

/**
 * "builtin" components are historically components that would've been
 * hardcoded into the client. RS_* map to cache IF1/IF3 widget types
 * (see ToriRS_ComponentType). CC_OBJ is a CS2-created dynamic child.
 */
/** UITreeComponent.item_id when the node holds no obj (obj id 0 is a real
 *  item). */
#define UITREE_NO_OBJ (-1)

enum UITreeComponentType
{
    /* Historically things that were hardcoded into the client. */
    UIELEM_BUILTIN_COMPASS = 1,
    UIELEM_BUILTIN_MINIMAP = 2,
    UIELEM_BUILTIN_SIDEBAR = 3,
    UIELEM_BUILTIN_CHAT = 4,
    UIELEM_BUILTIN_HOVERTEXT = 5,
    UIELEM_BUILTIN_WORLD = 6,
    UIELEM_BUILTIN_SPRITE = 7,
    UIELEM_BUILTIN_REDSTONE_TAB = 8,
    UIELEM_BUILTIN_TAB_ICONS = 9,
    UIELEM_BUILTIN_CROSS = 10,
    UIELEM_BUILTIN_MINIMENU = 11,
    UIELEM_BUILTIN_CHAT_BUTTON = 12,
    UIELEM_BUILTIN_PLAYERMODEL = 13,
    /** Screen-space pass over the world viewport: health bars + hitsplats
     *  (reference drawEntities). Positions come from the host. */
    UIELEM_BUILTIN_ENTITY_OVERLAY = 24,
    /** World map surface (clientCode 1400): the baked map regions, panned and
     *  zoomed by the CS2 world map state. */
    UIELEM_BUILTIN_WORLDMAP = 25,
    /** World map overview pane (clientCode 1401): scale-blit of the area's
     *  compositetexture PNG. The red viewport rects are CS2 on overview_overlay. */
    UIELEM_BUILTIN_WORLDMAP_OVERVIEW = 26,
    /** Developer debug overlay (src/ui/uitree_debug_overlay.h). Not content and
     *  not part of any gameframe: the app pushes it as the last root sibling and
     *  it gets its own emit pass, after the drag pass, so it draws over
     *  everything. Skipped entirely when the host has no overlay. */
    UIELEM_BUILTIN_DEBUG_OVERLAY = 27,
    /**
     * Multi-combat indicator (SET_MULTIWAY): one sprite frame, drawn only
     * while the server says the player is in a multi-combat zone. A builtin
     * because no interface owns it -- the reference plots it straight onto the
     * viewport -- but its sprite and its place are revconfig's, not C's.
     */
    UIELEM_BUILTIN_MULTIWAY = 29,
    /**
     * System-update countdown (UPDATE_REBOOT_TIMER): one line of text over the
     * viewport while an update is pending. Same deal as MULTIWAY -- font,
     * colour and position come from revconfig, the host supplies the string
     * and whether there is one.
     */
    UIELEM_BUILTIN_REBOOT_TIMER = 30,
    /*
     * Title-screen widgets, 31-35.
     *
     * Builtins for the same reason MULTIWAY and REBOOT_TIMER are: no revision
     * ships the login screen as interface data, so there is no cache pack to
     * mount and the client has to own the widgets. What it does NOT own is how
     * they look -- position, font, colour, the caret string, the mask, the
     * length caps and the charset all arrive from revconfig, which is what lets
     * one set of widgets draw both a 2004 login box and a modern one.
     */
    /** One credential line: prefix, value (masked if asked), blinking caret. */
    UIELEM_BUILTIN_LOGIN_INPUT = 31,
    /** A clickable sprite carrying a resolved RS_TitleAction. Its hit box is
     *  its own layout box, which is what keeps click and draw from drifting --
     *  the references compute the two from different origins and only agree by
     *  arithmetic coincidence. */
    UIELEM_BUILTIN_LOGIN_BUTTON = 32,
    /** One of the three server-supplied login message lines. */
    UIELEM_BUILTIN_LOGIN_MESSAGE = 33,
    /** The loading bar's filled part; the track and border are rs_rect. */
    UIELEM_BUILTIN_TITLE_PROGRESS = 34,
    /** The loading bar's status line. */
    UIELEM_BUILTIN_TITLE_PROGRESS_TEXT = 35,
    /** One of the two burning braziers. The fire is simulated host-side and
     *  arrives as a scene sprite reuploaded per frame; the widget says which
     *  side it is and where it goes. */
    UIELEM_BUILTIN_TITLE_FLAMES = 36,
    /** A login-form checkbox ("Remember username", "Hide username"). Draws one
     *  of two sprites depending on the host's answer for its toggle, and its
     *  click flips that answer -- the same TITLE_ACTION path a login_button
     *  takes. The LABEL beside it is a child rs_text, as with a button. */
    UIELEM_BUILTIN_LOGIN_TOGGLE = 37,
    /**
     * Touch marker -- the "inkwell": Jagex's mobile client draws an expanding
     * disc where the cross would be, on the cross's arming (a walk or a world
     * op, never an interface tap) and for the cross's 400 ms.
     *
     * A builtin for the same reason CROSS is: no interface owns it, the
     * reference plots it straight onto the canvas. Its artwork is revconfig's:
     * `sprite=` names the cache pack (OSRS: clickcircle_filled, 20 yellow then
     * 20 red frames), and a profile with no such pack falls back to the
     * generated `style=`. A profile switches it on with a
     * `[component:<name>@mobile]` section over the cross.
     *
     * @see ui/torirs_chrome_inkwell.h, ui/uitree_ink.h.
     */
    UIELEM_BUILTIN_INKWELL = 38,
    UIELEM_RS_TEXT = 14,     /* TYPE_TEXT */
    UIELEM_RS_GRAPHIC = 15,  /* TYPE_GRAPHIC */
    UIELEM_RS_MODEL = 16,    /* TYPE_MODEL */
    UIELEM_RS_INV = 17,      /* TYPE_INV — multi-slot inventory grid */
    UIELEM_RS_LAYER = 18,    /* TYPE_LAYER */
    UIELEM_RS_RECT = 19,     /* TYPE_RECT */
    UIELEM_RS_LINE = 20,     /* TYPE_LINE */
    UIELEM_RS_INV_TEXT = 21, /* TYPE_INV_TEXT */
    /** TYPE_ARC — a circular sector, shaped by CC/IF_SETARC's two angles.
     *  The only user in the cache is clientscript 5480's countdown pie, which
     *  stacks three of them: a full translucent disc, the swept wedge over it,
     *  and the wedge's 1px arc outline. */
    UIELEM_RS_ARC = 28,
    // Dynamic object created by CS2.
    UIELEM_CC_OBJ = 23, /* CS2 cc_create / if_setobject objbox */
};

/**
 * Content-slot clientCodes: cache components that mark where a builtin surface
 * belongs, because the pack format has no widget type for it. The gameframes
 * (16, 80, 161, 164, 548, 601) place them as empty layers/graphics.
 *
 *   1336 CONTENT_CHAT              layer     161, 164, 548, 601
 *   1337 CONTENT_WORLD (viewport)  layer     16, 80, 161, 164, 548, 601
 *   1338 CONTENT_MINIMAP           graphic   161, 164, 548, 601
 *   1339 CONTENT_COMPASS           graphic   161, 164, 548, 601, 898
 *   1354 CONTENT_XP_DROPS          layer     80, 161, 164, 548, 601
 *   1400 CONTENT_WORLDMAP          layer     595
 *   1401 CONTENT_WORLDMAP_OVERVIEW layer     595
 *
 * The four that have a builtin behind them are mapped in uitree_build.c; the
 * rest stay plain cache components until their builtin has somewhere to draw.
 */
enum
{
    /** Character-design preview (dat1 3559:3650). The reference poses the
     *  composite once at readyanim frame 0 and only spins modelYAn after —
     *  a still by design, and rebuilt by the design screen's own edits. */
    UITREE_CLIENT_CODE_DESIGN_PREVIEW = 327,
    /** The LIVE local player (dat2 84:4, the equipment-stats figure). Not the
     *  design preview's static composite: it is the player's real PLAYER_INFO
     *  appearance, worn equipment included, rebuilt whenever that changes, and
     *  posed from the entity's own movement track. Shares 327's viewing angles
     *  (xAn 150, yAn = sin(cycle/40)*256) — 84:4 ships (0,0,0) and the client
     *  overrides. Bound in app.c (app_player_model_poll) because only the app
     *  can reach the world entity; 327 gets its angles from RS_ClientCode_Tick,
     *  which is CS1-only and so cannot serve this one. */
    UITREE_CLIENT_CODE_LOCAL_PLAYER_MODEL = 328,
    UITREE_CLIENT_CODE_CONTENT_WORLD = 1337,
    UITREE_CLIENT_CODE_CONTENT_MINIMAP = 1338,
    UITREE_CLIENT_CODE_CONTENT_COMPASS = 1339,
    UITREE_CLIENT_CODE_CONTENT_WORLDMAP = 1400,
    UITREE_CLIENT_CODE_CONTENT_WORLDMAP_OVERVIEW = 1401,
};

/**
 * Interface-slot tag (INI slot=): marks a chrome node as the mount region for
 * a runtime-openable interface (reference mainModalId / sideModalId /
 * chatComId surfaces). The slot manager finds mount nodes by this tag, never
 * by coordinates, so the geometry stays entirely in RevConfig.
 */
enum UITreeSlotTag
{
    UITREE_SLOT_NONE = 0,
    UITREE_SLOT_MAIN_MODAL,
    UITREE_SLOT_MAIN_OVERLAY,
    UITREE_SLOT_SIDE_MODAL,
    UITREE_SLOT_CHAT,
    UITREE_SLOT_TUT,
    /**
     * The minimap's HUD block: the orb column a cache gameframe mounts beside
     * the map (interface 160 on OldSchool). Never authored by a revconfig
     * profile -- a 2004 frame has no such thing -- it is stamped at runtime
     * by the frame binder, @see UITree_FrameSetBinder.
     */
    UITREE_SLOT_ORBS,
    /** One chat filter button of a cache chatbox, bound by the binder the
     *  same way; a 2004 frame's are builtins and carry no tag. */
    UITREE_SLOT_CHAT_BUTTON,
    /**
     * The lane's own HIT REGION for the compass, bound by the binder from the
     * profile's `frame_compass_click` rung.
     *
     * A cache toplevel authors the compass as two components: the graphic
     * carrying `clientcode=1339`, which is the rose that paints and turns, and
     * a bare sibling layer that `~torirs_compass_bind` hangs the four
     * "Look <dir>" ops on (`cc_create` children, so the layer itself carries
     * no op and no click mask of its own and looks like a plain container to
     * everything that reads the tree). Neither half is the compass on its own.
     */
    UITREE_SLOT_COMPASS_CLICK,
};

enum UITreeElemPositionKind
{
    UIPOS_XY = 1,
    UIPOS_RELATIVE = 2,
};

struct UITreeElemPosition
{
    /* The resolved box and the authored one, in full ints: a scroll layer's
     * content runs past 32,767 px on the longest lists (a league's task list),
     * and these are what every walk and script reads back. UITree_LayoutGetBounds
     * reads the first four and nothing else, on every node of every walk. */
    int32_t abs_x;
    int32_t abs_y;
    int32_t abs_w;
    int32_t abs_h;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;

    uint8_t layout_resolved;
    /** enum UITreeElemPositionKind. */
    uint8_t kind;
    int8_t x_mode;
    int8_t y_mode;
    int8_t width_mode;
    int8_t height_mode;
    /** UITREE_RELATIVE_FLAG_*. */
    uint8_t relative_flags;
    /*
     * Which safe area this node keeps itself clear of, which of its edges, and
     * how much room it wants beyond the overlap (UITREE_SAFE_AREA_SOURCE_*,
     * UITREE_SAFE_AREA_FLAG_*, and canvas rows). All three come from the
     * profile's layout row -- `safe_area=os:bottom`, `safe_area_margin=` -- so
     * WHICH panel moves out from under a soft keyboard is a statement the
     * revision makes about its own interface, not a role name compiled into
     * the client.
     *
     * Applied to the RESOLVED box, never to x/y: the authored coordinates stay
     * the authored coordinates, so a keyboard going away restores the row by
     * re-resolving rather than by remembering what it displaced.
     *
     * SOURCE_NONE -- the overwhelmingly common case -- means the node sits
     * exactly where its coordinates put it, whatever is covering the canvas.
     */
    uint8_t safe_area_source;
    uint8_t safe_area_flags;
    int16_t safe_area_margin;
    /* A revconfig relative row's margins and an IF3 aspect pair: profile
     * numbers in canvas pixels. */
    int16_t left;
    int16_t top;
    int16_t right;
    int16_t bottom;
    int16_t aspect_w;
    int16_t aspect_h;
};

/* Runtime script hooks live in their own file: the slot type, its accessors and
 * its lifetime (the argument tails are owned allocations now, so a slot cannot
 * be memset or struct-copied by hand). See ui/uitree_hook.h. */

/** %1..%5 are the placeholders the reference client substitutes in text. */
#define UITREE_CS1_VALUE_MAX 5
/** CS1 "infinity" (inv-contains sentinel); rendered as "*" in text. */
#define UITREE_CS1_VALUE_INFINITY 999999999

/** click_mask / events bits (OSRS WidgetFlags / IF_SETEVENTS). */
#define UITREE_FLAG_DRAG_DEPTH_SHIFT 17
#define UITREE_FLAG_DRAG_DEPTH_MASK 0x7
#define UITREE_FLAG_DRAG_ON (1 << 20)
/** Bit 21: cell may be targeted by "Use X with Y" (deob method2195). */
#define UITREE_FLAG_USEABLE_ON (1 << 21)

#define UITREE_INTERFACE_PARENT_MAX 32
/** parent_index for UITree_Push: allocate node without linking into the tree. */
#define UITREE_PARENT_UNLINKED (-2)
struct UITreeInterfaceParent
{
    int container_uid;
    int group_id;
    int type; /* 0 modal, 1 overlay, 3 tab/sidemodal */
};

/**
 * A node's behaviour as UITree_SetBehavior takes it. The tree stores it split:
 * what the walks and hit tests read on the main record, the CS1 scripts and
 * the target mask on the ext record (see struct UITreeComponentExt).
 */
struct UITreeBehavior
{
    uint8_t hide;
    uint8_t script_kind;
    /** CS1 (IF1) value scripts: scripts[i] is compared against script_operand[i]
     *  using script_comparator[i] to decide the component's active state. */
    int scripts_count;
    int** scripts;
    int* scripts_lengths;
    /** Sized independently of scripts_count in the cache format. */
    int comparator_count;
    int* script_comparator;
    int* script_operand;
    int button_type;
    int client_code;
    int32_t click_mask;
    /** `IfType.targetMask`, normalised across cache generations by the
     *  component decoders — what a spell/prayer button may be aimed at once its
     *  target verb is armed, and 0 for everything that is not targetable.
     *  See ToriRS_Component.target_mask and TORIRS_TARGET_MASK_*. */
    int32_t target_mask;
    int over_layer_id;
    int over_color;
    int active_color;
    int active_over_color;
};

/* Every text below is a UITree_String (ui/uitree_string.h): it carries its
 * length, so a write copies what it was given and a read does not measure.
 * UITREE_STRING_CAP is UITREE_MENU_OPTION_LEN less the NUL. */
_Static_assert(UITREE_STRING_CAP + 1 == UITREE_MENU_OPTION_LEN, "menu option text capacity");
struct UITreeMenuSubmenuOptions
{
    struct UITree_String ops[UITREE_SUBMENU_OP_SLOTS][UITREE_SUBMENU_ENTRY_SLOTS];
};

struct UITreeMenuOptions
{
    struct UITree_String option;
    struct UITree_String ops[UITREE_MENU_OPTION_SLOTS];
    /** BUTTON_TARGET spell strings (reference IfType.targetVerb/targetBase):
     * "Cast" + "Wind Strike" → the "Cast Wind Strike ..." target-mode verb.
     * Empty for non-spell components. */
    struct UITree_String target_verb;
    struct UITree_String target_base;
    int option_action;
    int op_actions[UITREE_MENU_OPTION_SLOTS];
};

/** A node's menu options as read from its run (UITree_MenuOptionsView): every
 *  text points into the tree's arena and is valid until the next write to the
 *  tree's runs. "" with length 0 for a text the node does not have. */
struct UITreeMenuView
{
    struct UITreeMenuText option;
    struct UITreeMenuText ops[UITREE_MENU_OPTION_SLOTS];
    struct UITreeMenuText target_verb;
    struct UITreeMenuText target_base;
    int option_action;
    int op_actions[UITREE_MENU_OPTION_SLOTS];
    /** UITreeRuns::moves when the view was taken; UITree_MenuViewCheck
     *  asserts the texts have not moved since. */
    uint32_t runs_moves;
};

/* Op slots 1..10; index 9 is the "typed key" slot the OPT opcode variants use. */
#define UITREE_OPKEY_SLOTS 10

/* UITree.key_input_mode, the deob's decoded field6270 values. */
#define UITREE_KEY_INPUT_ALL 0
#define UITREE_KEY_INPUT_NONE 1
#define UITREE_KEY_INPUT_INTERFACE 2
#define UITREE_KEY_INPUT_COMPONENT 3
#define UITREE_OPKEY_PAIR_MAX 5

/**
 * Keyboard shortcut bound to one of a component's ops, set by CC/IF_SETOPKEY.
 *
 * A binding matches when a key event carries the bound OSRS key code
 * (key_codes[i]) with the modifier flags (key_mods[i]) satisfied: 0 any; 0x8
 * none of alt/ctrl/shift held; 0x2 alt held; 0x1 ctrl held; 0x4 shift held
 * (rev-239 deob class415.java op-key block). Up to five alternatives per slot.
 */
struct UITreeOpKeyBinding
{
    uint8_t bound;
    uint8_t pair_count;
    uint8_t ignore_held;
    uint8_t rate_enabled;
    int rate;
    int key_mods[UITREE_OPKEY_PAIR_MAX];
    int key_codes[UITREE_OPKEY_PAIR_MAX];
};

struct UITreeOpKeys
{
    struct UITreeOpKeyBinding slots[UITREE_OPKEY_SLOTS];
    /** Mirrors the reference hasKeyBindings: lets the match pass skip nodes. */
    uint8_t has_bindings;
};

struct UITreeChatMinimenuConfig
{
    char op_report_abuse[UITREE_CHAT_OP_TEMPLATE_LEN];
    int op_report_abuse_action;
    char op_add_ignore[UITREE_CHAT_OP_TEMPLATE_LEN];
    int op_add_ignore_action;
    char op_add_friend[UITREE_CHAT_OP_TEMPLATE_LEN];
    int op_add_friend_action;
    char op_accept_trade[UITREE_CHAT_OP_TEMPLATE_LEN];
    int op_accept_trade_action;
    char op_accept_duel[UITREE_CHAT_OP_TEMPLATE_LEN];
    int op_accept_duel_action;
};

enum UITreeChatButtonFilter
{
    UITREE_CHAT_BUTTON_PUBLIC = 0,
    UITREE_CHAT_BUTTON_PRIVATE,
    UITREE_CHAT_BUTTON_TRADE,
    UITREE_CHAT_BUTTON_REPORT,
};

struct UITreeChatButtonConfig
{
    enum UITreeChatButtonFilter filter;
    char label[64];
    int label_y;
    int mode_y;
    int font_id;
    int center;
    int shadowed;
    char mode_label[4][16];
    int mode_color[4];
};

/**
 * Everything a login_input needs to draw and to bound one credential field.
 *
 * Heap-allocated and reached through a pointer, like the chat and debug-overlay
 * configs beside it: a login screen has two of these, the component union is
 * shared by every one of ~7000 nodes, and a 220-byte inline member would cost
 * more than a megabyte to serve two widgets.
 *
 * The charset and maxlen live here rather than in the title model because they
 * are per-revision facts the INI states; the app copies them onto the model
 * once the tree is baked. @see RS_TitleFieldCfg.
 */
/*
 * What a login_button's click asks the host to do.
 *
 * A restatement of game/rs_title.h's RS_TitleAction, not an include of it: ui/
 * is a leaf of game/, the same reason revconfig.h restates the minimenu action
 * ids. game/rs_title.c carries the static assertions that hold the two in step,
 * so a value added to one and forgotten in the other fails to build.
 */
enum UITreeTitleAction
{
    UITREE_TITLE_ACTION_NONE = 0,
    UITREE_TITLE_ACTION_EXISTING_USER = 1,
    UITREE_TITLE_ACTION_NEW_USER = 2,
    UITREE_TITLE_ACTION_LOGIN = 3,
    UITREE_TITLE_ACTION_CANCEL = 4,
    UITREE_TITLE_ACTION_FOCUS_USERNAME = 5,
    UITREE_TITLE_ACTION_FOCUS_PASSWORD = 6,
    UITREE_TITLE_ACTION_TOGGLE_REMEMBER = 7,
    UITREE_TITLE_ACTION_TOGGLE_HIDE = 8,
    UITREE_TITLE_ACTION_TOGGLE_MUSIC = 9,
    UITREE_TITLE_ACTION_PLAY_ACCOUNT = 10,
    UITREE_TITLE_ACTION_OTHER_ACCOUNT = 11,
    UITREE_TITLE_ACTION_SHOW_ACCOUNTS = 12,
    UITREE_TITLE_ACTION_LINK_ACCOUNT = 13,
    UITREE_TITLE_ACTION_PLAIN_LOGIN = 14,
    UITREE_TITLE_ACTION_PLAY_CHOSEN = 15,
    UITREE_TITLE_ACTION_SWITCH_CHARACTER = 16,
    UITREE_TITLE_ACTION_CHOOSE_ACCOUNT = 17,
    UITREE_TITLE_ACTION_SIGN_OUT = 18,
};

struct UITreeLoginInputConfig
{
    /** Which credential: 0 username, 1 password. Mirrors RS_TitleField, kept
     *  as an int so ui/ stays a leaf of game/. */
    int field;
    int font_id;
    int color;
    int center;
    int shadowed;
    /** Blink period in client cycles; the caret shows for the first half.
     *  0 = never blink. */
    int caret_blink;
    /** Drawn before the value, on the same line and in the same string --
     *  which is how the references measure and centre it. */
    char prefix[32];
    /** Appended while the caret is visible, in the era's own font markup
     *  ("@yel@|" on dat1, "<col=ffff00>|" on dat2). */
    char caret[24];
    /** Shown instead of the value; empty shows the value. */
    char mask[8];
    int maxlen;
    char charset[160];
};

/**
 * One entry of a component's runtime param table (CS2 CC_SETCOMPONENTPARAM /
 * CC_GETCOMPONENTPARAM, OldSchool wire 1704/1703).
 *
 * Runtime-only by nature, not by omission: an OldSchool IF3 file has no param
 * section, so a component is born with an empty table and only a script can put
 * anything in it. The gameframe scripts use it to label the widgets they build —
 * "this row is kind 600, index 4" — and read the labels back after a cc_find to
 * decide what a click landed on.
 */
struct UITreeComponentParam
{
    int32_t id;
    int32_t value;
    /** Non-NULL for a string param (CC_SETCOMPONENTPARAM kind 2), in which case
     *  `value` is unset. Owned by the component. */
    char* str;
};

/*
 * The per-slot overrides an RS_INV component may carry.
 *
 * Held off the component because inventories are a handful of nodes while the
 * union that carried these four arrays sized all of them: at 20 slots they are
 * 320 of the union's 352 bytes, and the union is the widest arm of a struct
 * that a loaded tree holds 8192 of. Every non-inv component paid for them.
 *
 * Absent is a real answer, so reads go through UITree_InvSlots, which hands
 * back uitree_inv_slots_none rather than NULL -- the callers assign .offset_x
 * straight into a layout and must not have to branch.
 */
struct UITreeInvSlots
{
    int offset_x[UI_INV_SLOT_OFFSET_MAX];
    int offset_y[UI_INV_SLOT_OFFSET_MAX];
    /** -1 = this slot draws no background, which is why "none" cannot be the
     *  zeroed block. */
    int bg_scene_id[UI_INV_SLOT_OFFSET_MAX];
    int bg_atlas_index[UI_INV_SLOT_OFFSET_MAX];
};

/*
 * The chrome arms held off the component.
 *
 * A tree carries one chat panel, one debug overlay and a handful of chat
 * buttons, and each of those arms was sizing the union for all 8192
 * components: chat at 344 bytes was the widest outright, then chat_button at
 * 168 and debug_overlay at 136 were the widest of what remained. Behind
 * pointers the union falls to rs_model's 60, so a component sheds 284 bytes
 * it only ever needed on a few nodes.
 *
 * Reads go through the accessors, which hand back a zeroed "none" block rather
 * than NULL. Absent is a real state -- a chat node whose spec has not run yet
 * -- and it has always read as all-zero, because a fresh component slot is
 * memset before its type is set.
 */
struct UITreeChatConfig
{
    struct UITreeChatMinimenuConfig minimenu;
    int font_id; /* INI font= (message + input line font, e.g. p12) */
    /** INI prompt= — the unfocused input line's invitation. Empty (the
     * "none" state included) means the renderer's own default wording. */
    char prompt[UITREE_CHAT_PROMPT_LEN];
};

/** The overlay node carries the UI faces' font ids as well as the game
 *  faces' (font_id_ui below, UITree_DebugOverlaySetUiFontIds): a chrome theme
 *  that draws in them has a face behind every text prim. app/app_debug_ui.c
 *  installs the editor's theme only where this is defined. */
#define UITREE_DEBUG_OVERLAY_UI_FONTS 1

struct UITreeDebugOverlayConfig
{
    /** Scene font ids the host registered the baked debug faces
     * under, indexed by enum ToriRSChromeFontSlot. ui/ stays leaf, so they
     * travel as plain ints the same way minimenu.font_id does. */
    int font_id_small;
    int font_id_menu;
    int font_id_body;
    /** Scene font ids of the chrome's UI faces (TORIRS_CHROME_FONT_UI and
     * up), indexed by slot - TORIRS_CHROME_FONT_GAME_COUNT; -1 for a face the
     * host did not register (a theme that names none of them). */
    int font_id_ui[TORIRS_CHROME_FONT_SLOT_COUNT - TORIRS_CHROME_FONT_GAME_COUNT];
    /** Scene id the host uploaded the baked chrome skin under, and the
     * atlas index per enum ToriRSChromeSkinSlot. -1 = no skin. */
    int skin_scene_id;
    int skin_atlas[TORIRS_CHROME_SKIN_SLOT_COUNT];
};

/** Derived rendering data; never copied as native widget state. */
struct UITreeModelRenderCache
{
    void* data;
    void (*release)(void* data);
};

/**
 * The cold half of a node: what only events and rare paths read.
 *
 * A node's main record (struct UITreeComponent) carries every field the
 * per-frame paths touch -- the emit, layout, hover and hit walks, the IF_SET*
 * packet writes and CS2's per-frame reads -- and a 16-bit `ext` index into
 * UITree::exts, a dense array of these. The frame walks never follow it.
 *
 * Record 0 of the array is a permanent record holding every field's DEFAULT
 * (-1 hints, NONE keys, target priority 4, ...), and a node that has never
 * been given a non-default cold value points at it. So a read never asks
 * "does this node have one?": it reads exts[node.ext], which for most nodes
 * is the one line every such read shares. A write of a non-default value to a
 * node still on record 0 gives it a record of its own first
 * (UITree_ExtMut). A node's record is released in the same step as the node
 * (uitree_reclaim_subtree), so no record outlives its node, and a free record
 * is reused before the array grows.
 *
 * Every field is reached through ui/uitree_comp.h, never directly.
 */
struct UITreeComponentExt
{
    /** The node this record belongs to; -1 on record 0 and on a free record. */
    int32_t node;
    /** Intrusive links: a record that belongs to a node is on the tree's use
     *  list (UITree::ext_use_head), a released one on its free list
     *  (UITree::ext_free_head). 0 ends a list: record 0 is on neither. */
    uint16_t list_prev;
    uint16_t list_next;

    uint8_t child_key_index_bad;
    uint8_t draggable;
    /** Hint at the tail of the node's child list, so appending a child is O(1)
     *  instead of walking the list (cc_create fills a container one child at
     *  a time, which is quadratic in the child count). Never trusted blindly --
     *  only used when it still looks like this node's last child, exactly like
     *  UITree::last_root_index; any mutation may leave it stale. */
    int32_t last_child_hint;
    /** Largest sub-id key among this node's children (see UITree_FindChildBySubid),
     *  UITREE_CHILD_KEY_NONE when none carry one, UITREE_CHILD_KEY_UNKNOWN when a
     *  mutation invalidated it and it has to be recomputed. Lets the by-sub-id
     *  lookup answer "no such child" without walking the sibling list. Only ever
     *  too high, never too low: a stale-high value costs a scan, it cannot miss a
     *  child. */
    int32_t child_key_max;
    /** Lazily built key->child map for this node's children, so a by-sub-id
     *  lookup that *hits* is O(1) too. Two halves of `child_key_index_cap`
     *  entries each: [0,cap) holds the dynamic child for a key, [cap,2*cap) the
     *  cache-baked one, matching the walk's "dynamic wins, static is the
     *  fallback" precedence. NULL when not built; `child_key_index_bad` marks a
     *  parent whose children carry duplicate keys, where only the walk can
     *  reproduce sibling order. */
    int32_t* child_key_index;
    int32_t child_key_index_cap;

    /* Script-visible Component.fillColour / .text. */
    int32_t fill_colour;
    char* data_text;

    /* The drag a CC/IF_SETDRAGGABLE node takes part in. `drag_active` on the
     * main record says whether one is running; these are read only then. */
    uint8_t drag_behavior;
    uint8_t drag_dead_zone;
    uint8_t drag_dead_time;
    uint8_t model_transparent;
    /** CC/IF_SETDRAGGABLE render-area parent uid (-1 = none). */
    int32_t drag_render_area_uid;
    int32_t drag_render_area_child_index;
    /** Visual-only overrides while dragging (do not mutate position.abs_*). */
    int32_t drag_visual_x;
    int32_t drag_visual_y;
    int32_t drag_visual_trans; /* -1 = use component trans; else forced (e.g. 128) */

    /** Last CS1 evaluation's %1..%5 values, written by the CS1 eval task. The
     *  emit reads them only for an IF1 text whose string has a placeholder
     *  (main `scripts_count` > 0 and a '%'). */
    int32_t cs1_values[UITREE_CS1_VALUE_MAX];

    /** The CS1 (IF1) value scripts and comparators; `scripts_count` itself is
     *  on the main record, because the emit gates on it. scripts[i] is compared
     *  against script_operand[i] using script_comparator[i] to decide the
     *  component's active state. */
    int** scripts;
    int* scripts_lengths;
    int* script_comparator;
    int* script_operand;
    /** Sized independently of scripts_count in the cache format. */
    uint8_t comparator_count;
    uint8_t script_kind;
    /** CC/IF_SETOPFORCELEFTCLICK: left-click executes the op without opening the menu. */
    uint8_t force_left_click;
    uint8_t target_priority;
    /** `IfType.targetMask`, normalised across cache generations by the
     *  component decoders -- what a spell/prayer button may be aimed at once
     *  its target verb is armed, and 0 for everything that is not targetable.
     *  See ToriRS_Component.target_mask and TORIRS_TARGET_MASK_*. */
    int32_t target_mask;

    /* Host-owned live-widget geometry edits. Native layout inputs stay in
     * position; deleting/copying a native node never transfers these owners.
     * Read through UITree_CompWidgetGeometry, which consults the main record's
     * `has_widget_geometry` first. */
    struct UITreeWidgetGeometry* widget_geometry;
    uint64_t plugin_owner;
    uint64_t plugin_op_serial; /* Host listener version; never copied with native content. */
    char* plugin_key;
    /** An owned control's canvas origin while the main record's
     *  `plugin_canvas_pinned` is set. @see UITree_WidgetSetCanvasPosition. */
    int32_t plugin_canvas_x;
    int32_t plugin_canvas_y;

    /** Runtime param table (see struct UITreeComponentParam). Grown on demand and
     *  usually empty. */
    struct UITreeComponentParam* params;
    uint16_t params_count;
    uint16_t params_capacity;
    /**
     * Semantic role this node was AUTHORED with (ui/uitree_role.h), interned
     * against the tree's role table. 0 = none.
     */
    uint16_t role_id;
    /** Written from a spec, never read by layout. */
    int16_t anchor_x;
    int16_t anchor_y;
    /** OR of enum UITreeHotkeyEffect: the effects this node accepts from a
     *  bound key (revconfig `hotkey=` lines). 0 = not a hotkey target. */
    uint32_t hotkey_effects;
    /** CC/IF_SETTRANSBOT and CC_GETBLENDTRANS. Kept separately from `trans`,
     *  matching the reference widget's top/bottom transparency pair. */
    int32_t trans_bot;
    /** CC/IF_SETOPSUBMENU rows, owned by the component, NULL until one is set.
     *  Go through UITree_MenuSubmenu* rather than dereferencing it. */
    struct UITreeMenuSubmenuOptions* menu_submenus;
};

/**
 * One node of the tree: the MAIN record, holding every field a per-frame path
 * reads, in the narrowest width that holds its range, plus `ext`, the node's
 * index into UITree::exts (struct UITreeComponentExt) for the rest.
 *
 * The tree is thousands of these, and the emit walk chases first_child /
 * next_sibling through them in an order unrelated to the array's layout, so
 * each visit is a random stride and every 64-byte line a visit touches is its
 * own miss. The first line holds the links, the identity and every flag a walk
 * tests before it decides to enter a node; the box follows.
 *
 * Every field is reached through ui/uitree_comp.h, never directly.
 */
struct UITreeComponent
{
    int32_t parent;
    int32_t first_child;
    int32_t next_sibling;
    int32_t component_id;
    /** Index of this node's record in UITree::exts; 0 = the shared defaults. */
    uint16_t ext;
    /** enum UITreeComponentType. */
    uint8_t type;
    /** Slot is on the tree free-list (CC_DELETEALL reclaim); skipped by array
     *  walks and reused by the next push. */
    uint8_t freed;
    uint8_t if3;
    /** Visual-only override flag while dragging (does not mutate position.abs_*);
     *  the drag_visual_* values it selects are on the ext record. */
    uint8_t drag_active;
    uint8_t always_dirty;
    uint8_t is_dirty;
    /* The hide bits every walk tests together. `hide` is the cache's and its
     * scripts'; the rest are separate owners, documented at their setters. */
    uint8_t hide;
    /** Group is prepared but not mounted. Independent of cache/script hiding. */
    uint8_t mount_hidden;
    /**
     * Suppressed because this title screen is not the one showing.
     *
     * A flag of its own rather than a use of `hide`: `hide` belongs to the
     * cache and its scripts, and UITree_ComponentVisibleById reads a hidden
     * node with NO component id as visible, which is every revconfig builtin.
     * Only the screen machine writes it.
     */
    uint8_t screen_hidden;
    /** Camera projection temporarily rejected this scripted entity-overlay
     * layer (for example, its subject crossed behind the near plane). Kept
     * separate from `hide`, which remains script-owned. */
    uint8_t projection_hidden;
    /** Effective live-widget presentation hide. Native hide remains separate. */
    uint8_t widget_hidden;
    /** Explicit server/script hiding, separate from an authored IF1 tooltip
     * gate. Only the native hide setter changes it; frame release does not. */
    uint8_t native_hide;
    uint8_t dynamic;
    /** Last CS1 evaluation, written by the CS1 eval task and read by the emit
     *  host: emit stays synchronous while the VM's asset yields are serviced by
     *  the task layer. */
    uint8_t cs1_active;
    uint8_t no_click_through;
    uint8_t widget_text_outline;
    /** Count-text rule from the SETOBJECT variant: 0 stackable-only (also the
     *  zero-init default), 1 always, 2 never. Read by emit_obj_stack_count. */
    uint8_t item_num_mode;
    /** IF1 button type (REVCONFIG_BUTTON_TYPE_*), -1 when a script reset it. */
    int8_t button_type;
    /** How many CS1 value scripts the node has (the scripts are on the ext
     *  record). The emit gates its %n substitution on it. */
    uint8_t scripts_count;
    /** enum UITreeSlotTag -- nonzero marks this node as a mount region. */
    uint8_t slot_tag;
    /**
     * Which MEMBER of its slot's role this node answers to, plus one; 0 is
     * "the whole role" (or no numbering). The runtime twin of
     * `u.sidebar.tabno`, stamped by the frame binder with the slot tag. Read
     * only through UITree_FrameSlotIndex. @see UITree_FrameSetBinder.
     */
    uint8_t frame_member_plus1;
    uint8_t visible_children_valid;
    /** An owned control's box is pinned to a canvas origin (the origin is on
     *  the ext record). @see UITree_WidgetSetCanvasPosition. */
    uint8_t plugin_canvas_pinned;
    /** The ext record's `widget_geometry` is non-NULL. Kept by its setter, so
     *  the emit and layout ask the main record before following `ext`. */
    uint8_t has_widget_geometry;
    int16_t trans;
    int16_t client_code;
    /* Runs in the tree's arena, 0 for none -- see
     * ui/uitree_component_options.h. Read through UITree_MenuOptionsView /
     * UITree_MenuOp / UITree_OpKeySlot, write through UITree_MenuOptionsSet /
     * UITree_OpKeysSet, test with the Has ones. On the main record by
     * measurement, not by reader: four in ten nodes of a rev-289 frame carry
     * menu options and nothing else cold, and two bytes here spare each of
     * them an ext record. */
    uint16_t menu_options;
    uint16_t op_keys;
    struct UITreeElemPosition position;
    /**
     * Process-unique identity of this occupant of the component-array slot.
     *
     * Array indices are storage, not identity: CC_DELETEALL puts an index on
     * the free list and the next CC_CREATE can hand it straight to an
     * unrelated node. Long-lived side tables (notably a plugin gameframe's
     * binding) pair an index with this value before touching it, so a stale
     * binding can never restore state through a recycled index.
     * Zero is reserved for an empty/reclaimed slot.
     *
     * On the main record because every node has one from birth: on the ext
     * record it would give every node an ext record.
     */
    uint64_t incarnation;
    int32_t click_mask;
    int32_t over_layer_id;
    int32_t over_color;
    int32_t active_color;
    int32_t active_over_color;
    /* Script-visible Component.colour. Every Jagex iftype carries it; layers use
     * it as an opaque data bag. TEXT/RECT rendering mirrors it into the arm. */
    int32_t colour;
    int32_t scroll_x;
    int32_t scroll_y;
    /** The obj CC_SETOBJECT / IF_SETOBJECT hung on this node, or UITREE_NO_OBJ.
     *  0 is a real obj (Dwarf remains), so "no obj" is -1 -- the reference's
     *  own Widget.itemId default -- and "has an obj" is `item_id >= 0`. */
    int32_t item_id;
    int32_t item_count;
    int32_t item_scene_id;
    int32_t item_atlas_index;
    int32_t dynamic_child_index;
    /** Intrusive links. A slot that holds a node is on the tree's live list
     *  (UITree::live_head, in push order); a freed slot is on its free list
     *  (UITree::free_head). Never both, so one pair serves either list: a
     *  reclaim unlinks the slot from the live list and pushes it on the free
     *  list, and a push pops the free list before the array grows. -1 ends a
     *  list. Iterate the live nodes with UITree_LiveFirst / UITree_LiveNext. */
    int32_t list_prev;
    int32_t list_next;
    /** The children a paint or input walk can reach, in sibling order: every
     *  child except those that every walk rejects unconditionally (see
     *  UITree_ChildHiddenForWalks). Built lazily by UITree_VisibleChildren,
     *  kept by the flag and topology seams (uitree.c:
     *  uitree_visible_children_*), dropped with the node. `valid` clear means
     *  "rebuild before reading"; the storage is kept so a walk already
     *  iterating it never reads freed memory. */
    int32_t* visible_children;
    uint16_t visible_child_count;
    uint16_t visible_child_capacity;
    /** CS2 event hooks, owned by the component, NULL until one is registered.
     *  On the main record because the hover and hit walks ask each candidate
     *  for its mouse hooks. Go through UITree_Hooks / UITree_HooksMut rather
     *  than dereferencing it. */
    struct UITreeRuntimeHooks* runtime_hooks;
    union
    {
        struct UITreeArmSprite
        {
            int scene_id;
            int atlas_index;
            /* COMPASS only: the pack's placeholder graphic, kept as the
             * circular alpha mask (inverted; content shows where it is
             * transparent). 0 = no mask (dat1 RevConfig path). */
            int mask_scene_id;
            int mask_atlas_index;
        } sprite;
        /*
         * UIELEM_BUILTIN_INKWELL. `scene_id` is the cache pack `sprite=` bound
         * (-1: none, draw the generated `style=` atlas instead). -1 for the
         * other three means "the profile said nothing", and the host
         * substitutes its default. @see ui/torirs_chrome_inkwell.h.
         */
        struct UITreeArmInkwell
        {
            int scene_id;
            int style;
            int walk_color;
            int interact_color;
        } inkwell;
        struct UITreeArmRedstoneTab
        {
            int scene_id;
            int atlas_index;
            int scene_id_active;
            int atlas_index_active;
            int tabno;
        } redstone_tab;
        struct UITreeArmMinimap
        {
            int scene_id;
            /* The pack's placeholder graphic, kept as the inverted alpha mask
             * (map shows where it is transparent). 0 = draw unmasked. */
            int mask_scene_id;
            int mask_atlas_index;
        } minimap;
        struct UITreeArmWorld
        {
            uint8_t level_mask;
        } world;
        struct UITreeArmSidebar
        {
            int tabno;
            int componentno;
            int inv_source_id;
            /** INI selected= — this tab is the boot-time selection (reference
             *  sideTab default 3, kept in RevConfig rather than C). */
            uint8_t selected;
        } sidebar;
        struct UITreeArmRsText
        {
            int font_id;
            int color;
            uint8_t center;
            uint8_t y_align;
            /** revconfig `baseline=`: the layout row's y IS the text baseline,
             *  which is how both references write every text coordinate
             *  (font.drawString(s, x, y)). Without it a row has to carry the
             *  box top instead, and the reference's own numbers stop being
             *  usable as written. */
            uint8_t baseline;
            uint8_t shadowed;
            int16_t line_height;
            char const* text;
            char const* text_active;
            /**
             * IF3 component type 12: this text node is an EDITABLE FIELD.
             *
             * Type 12 is the reference's text-entry widget -- the hiscores
             * search box, the bug-report body, the loot-tracker ignore prompt,
             * every settings dropdown's filter. It draws exactly like a
             * TYPE_TEXT (same font, colour, alignment, same `cc_settext`),
             * which is why it is a flag on this member rather than a UIELEM of
             * its own: a new type would have to be taught to every consumer of
             * rs_text to arrive back where it started.
             *
             * What the flag adds is the caret. `UITree_InputFocusId` may name
             * this node; clicking it takes the caret, typed keys edit `text`
             * through UITree_InputInsert / UITree_InputBackspace, and the emit
             * draws the cursor after `caret` characters.
             */
            uint8_t input;
            /** Caret position in characters, 0..strlen(text). Meaningless
             *  unless `input`. */
            int caret;
            /**
             * CC_INPUT_SETLINEWRAPPINGWIDTH, in pixels; 0 = "the node's own
             * layout width".
             *
             * The typing cap: a keystroke that would push the line past this
             * is dropped. `cc_input_setlinewidthlimit(1)` accompanies it at
             * every type-12 call site in the cache and means one line, which is
             * the only mode implemented -- no field this client reaches is
             * multi-line.
             */
            int16_t input_wrap_width;
        } rs_text;
        struct UITreeArmRsGraphic
        {
            int scene_id;
            int atlas_index;
            int scene_id_active;
            int atlas_index_active;
            uint8_t graphic_hitbox_only;
            uint8_t tiled;
            int8_t outline;
            int graphic_shadow;
            uint8_t flip_h;
            uint8_t flip_v;
            /** IF3 spriteAngle / CC_SET2DANGLE: 65536 = one full turn (not the
             *  2048-per-turn camera-yaw scale the compass/minimap use). */
            int sprite_angle_r2pi65536;
        } rs_graphic;
        struct UITreeArmRsModel
        {
            int gamecache_model_id;
            /* Model drawn instead of gamecache_model_id while the widget is CS1-
             * active (reference getTempModel: model2Type/model2Id). -1 = none,
             * and none means draw nothing at all — the 254 special-attack bar
             * is ten dark cover segments over a green bar, each cover dropping
             * out as spec energy passes its threshold. */
            int active_model_id;
            int zoom;
            int16_t xan;
            int16_t yan;
            int16_t zan;
            int16_t rotate_x_speed;
            int16_t rotate_y_speed;
            int16_t x_offset;
            int16_t y_offset;
            uint8_t orthog;
            uint8_t fixed_zoom;
            /* Model animation sequence set via IF/CC_SETMODELANIM, or -1 = none.
             * anim_frame is advanced by the client tick driver; anim_frame_cycle
             * accumulates elapsed 50hz cycles toward the current frame's length. */
            int anim_seq_id;
            int active_anim_seq_id;
            int16_t anim_frame;
            int16_t anim_frame_cycle;
            /* Hold anim_frame instead of advancing it. The player-design
             * preview poses the composite once (reference: model.animate(
             * SeqType.list[readyanim].frames[0]) inside the idkDesignRedraw
             * rebuild) and never ticks it; only modelYAn spins. */
            uint8_t anim_hold;
            /** Derived rendering data, never copied as native widget state:
             *  NULL until the emit asks (UITree_ModelRenderCacheMut). */
            struct UITreeModelRenderCache* model_render_cache;
        } rs_model;
        struct UITreeArmRsRect
        {
            int color;
            int filled;
        } rs_rect;
        struct UITreeArmRsArc
        {
            int color;
            /** 1 = the whole disc, 0 = a `line_width`-pixel band along the arc
             *  (reference NXTPix2D::DrawCircularArc's inner radius). */
            int filled;
            int line_width;
            /** CC/IF_SETARC, 65536 to a full turn. 0 is straight up and the
             *  sweep runs clockwise, so a drain reads as a clock hand. */
            int arc_start;
            int arc_end;
        } rs_arc;
        struct UITreeArmRsInv
        {
            int inv_source_id;
            int cols;
            int rows;
            int margin_x;
            int margin_y;
            /** Item drag allowed (objSwap || objReplace); 1 = draggable. */
            int can_drag;
            /** Show ObjType-op rows (objOps); 0 hides Drop/wield/op1-5. */
            int obj_ops;
            /** Show the "Use" row (objUse); 0 hides it. */
            int obj_use;
            /** NULL until a spec supplies per-slot data. Read through
             *  UITree_InvSlots, never directly. */
            struct UITreeInvSlots* slots;
        } rs_inv;
        struct UITreeArmRsLayer
        {
            int scroll_height;
            int scroll_width;
        } rs_layer;
        struct UITreeArmTabIcon
        {
            int scene_id;
            int atlas_index;
            int tabno;
        } tab_icon;
        struct UITreeArmMinimenu
        {
            int font_id;
        } minimenu;
        struct UITreeArmHovertext
        {
            int font_id;
        } hovertext;
        struct UITreeArmRebootTimer
        {
            int font_id;
            /** revconfig color=; text colour of the countdown line. */
            int color;
        } reboot_timer;
        /** NULL until a spec configures the field. Read through
         *  UITree_LoginInput, never directly. */
        struct UITreeLoginInputConfig* login_input;
        struct UITreeArmLoginButton
        {
            int scene_id;
            int atlas_index;
            /** Resolved RS_TitleAction; 0 = none, and a button with none is a
             *  typo in an INI announcing itself by doing nothing. */
            int action;
            /** INI index=: which of a row of like buttons this is -- the
             *  account a play_account plate plays. 0 when unstated. */
            int index;
        } login_button;
        struct UITreeArmLoginToggle
        {
            /** Off and on art. `scene_id_on` may be -1: a revision whose
             *  checkbox is one sprite plus a drawn mark says so by declaring
             *  no sprite_active, and both states then draw the same plate. */
            int scene_id;
            int16_t atlas_index;
            int scene_id_on;
            int16_t atlas_index_on;
            /** The same two while the pointer is over the box -- the deob's
             *  options_radio_buttons,4 and ,6. -1 when the profile declares
             *  no sprite_hover / sprite_active_hover: the plate then does not
             *  change under the pointer, and the node is not a hover target. */
            int scene_id_hover;
            int16_t atlas_index_hover;
            int scene_id_on_hover;
            int16_t atlas_index_on_hover;
            /** Resolved RS_TitleAction (one of the toggle members). */
            int16_t action;
            /** Resolved RS_TitleToggle: which checkbox to ask the host about. */
            int16_t toggle;
            /** The track a music toggle stands for (INI song=); -1 otherwise. */
            int16_t song;
        } login_toggle;
        struct UITreeArmLoginMessage
        {
            /** Which of the three login message lines, 0-2. */
            int index;
            int font_id;
            int color;
            int center;
            int shadowed;
        } login_message;
        struct UITreeArmTitleProgress
        {
            int color;
            /** Bar pixels per percent; 0 means fill the box at 100. */
            int px_per_percent;
        } title_progress;
        struct UITreeArmTitleFlames
        {
            /** enum TitleFlameSide; ui/ stays a leaf so it travels as an int. */
            int side;
            /* Where the fire sits inside the column it burns in. The
             * column is blitted over the wall it was cut from, so these
             * lean the FIRE outward rather than the wall with it. */
            int bias;
            int sway;
            int run;
            int row;
            /** enum TitleFlameBlur. */
            int blur;
        } title_flames;
        struct UITreeArmTitleProgressText
        {
            int font_id;
            int color;
            int center;
            int shadowed;
        } title_progress_text;
        /** NULL until a spec configures the overlay. Read through
         *  UITree_DebugOverlay, never directly. */
        struct UITreeDebugOverlayConfig* debug_overlay;
        /** NULL until a spec configures the panel. Read through UITree_Chat. */
        struct UITreeChatConfig* chat;
        /** NULL until a spec configures the button. Read through
         *  UITree_ChatButton. */
        struct UITreeChatButtonConfig* chat_button;
        struct UITreeArmRsLine
        {
            int color;
            int line_width;
            int horizontal;
        } rs_line;
        struct UITreeArmRsInvText
        {
            int inv_source_id;
            int16_t cols;
            int16_t rows;
            int16_t margin_x;
            int16_t margin_y;
            int font_id;
            int color;
            uint8_t center;
            uint8_t shadowed;
        } rs_inv_text;
    } u;
};

/** The all-zero block a component with no hooks reads as. Never written. */
extern struct UITreeRuntimeHooks const uitree_hooks_none;

/** Every slot at offset 0 with no background -- what an inv with no per-slot
 *  overrides behaves as. */
extern struct UITreeInvSlots const uitree_inv_slots_none;

/** The zeroed blocks the accessors hand back for an unconfigured component. */
extern struct UITreeChatConfig const uitree_chat_none;
extern struct UITreeDebugOverlayConfig const uitree_debug_overlay_none;
extern struct UITreeChatButtonConfig const uitree_chat_button_none;
extern struct UITreeLoginInputConfig const uitree_login_input_none;

/** The component's chrome block, or the "none" block. Never NULL. */
struct UITreeChatConfig const*
UITree_Chat(struct UITree const* tree, int c);
struct UITreeDebugOverlayConfig const*
UITree_DebugOverlay(struct UITree const* tree, int c);
struct UITreeChatButtonConfig const*
UITree_ChatButton(struct UITree const* tree, int c);
struct UITreeLoginInputConfig const*
UITree_LoginInput(struct UITree const* tree, int c);

/** The component's chrome block, allocating it on first use. */
struct UITreeChatConfig*
UITree_ChatMut(struct UITree* tree, int c);
struct UITreeDebugOverlayConfig*
UITree_DebugOverlayMut(struct UITree* tree, int c);
struct UITreeChatButtonConfig*
UITree_ChatButtonMut(struct UITree* tree, int c);
struct UITreeLoginInputConfig*
UITree_LoginInputMut(struct UITree* tree, int c);

/** The component's per-slot data, or the "none" block. Never NULL. */
struct UITreeInvSlots const*
UITree_InvSlots(struct UITree const* tree, int c);

/** The component's per-slot data, allocating it on first use. */
struct UITreeInvSlots*
UITree_InvSlotsMut(struct UITree* tree, int c);

/**
 * A component's hook block for writing, allocated zeroed on first use.
 * NULL only if the allocation failed.
 */
struct UITreeRuntimeHooks*
UITree_HooksMut(struct UITree* tree, int c);

/** Release the block (component reclaim / tree free). */
void
UITree_HooksFree(struct UITree* tree, int c);

struct UITree;

/** UITree_HooksMut for a node of `tree`: the block comes from the tree's pool
 *  of released blocks when it holds one. */
struct UITreeRuntimeHooks*
UITree_HooksMutIn(
    struct UITree* tree,
    int c);

/** Release the block into `tree`'s pool; its handlers' arguments are freed. */
void
UITree_HooksReleaseTo(
    struct UITree* tree,
    int c);


/**
 * Chrome actions a configured hotkey can trigger.
 *
 * The set is HARD-CODED: revconfig names an effect, it never defines one. A
 * component advertises the effects it accepts with `hotkey=<effect>` lines
 * (UITreeComponent.hotkey_effects), and a [hotkey:<key>] section binds a key to
 * one component + effect pair. The advertisement is an allow-list — a binding
 * naming an effect its component does not accept is dropped at bake.
 *
 * Values are bits so a component can advertise several in one mask.
 */
enum UITreeHotkeyEffect
{
    /** "select_tab" — make this node's sidebar tab the active one. Requires a
     *  node that carries a tabno (tab_icon, redstone_tab, sidebar). */
    UITREE_HOTKEY_EFFECT_SELECT_TAB = 1u << 0,
};

/** Effect bit for a config spelling, or 0 when the name is not an effect. */
uint32_t
UITree_HotkeyEffectFromName(char const* name);

/** One resolved key binding: press `osrs_key` -> run `effect` on `node_index`.
 *  Node index rather than component_id because gameframe chrome (tab icons,
 *  the viewport) is built from revconfig and usually carries no component id. */
struct UITreeHotkey
{
    int osrs_key; /* OSRS internal code; see LibToriRS_OsrsKeyFromName */
    int32_t node_index;
    uint32_t effect;
};

#define UITREE_HOTKEY_MAX 64

/**
 * Dense live set of component slot indices with O(1) add/remove.
 * `pos[slot]` is the index into `slots[]`, or -1 when absent. `pos` is allocated
 * lazily on first insert and must be regrown whenever component_capacity grows.
 * Written only at the centralized mutation seams (Push, reclaim, SetBehavior,
 * ApplyRuntimeHook, ApplyOpKey, HooksFree) — see docs/UI_RENDERER_ARCHITECTURE.md §9.
 */
struct UITreeNodeSet
{
    int32_t* slots;
    int32_t* pos;
    int32_t count;
    int32_t cap;
    uint32_t pos_cap;
};

/** One open-addressed bucket: group id -> live nodes whose component_id>>16 matches. */
struct UITreeGroupBucket
{
    int group_id; /* -1 = empty */
    struct UITreeNodeSet nodes;
    /** tree->group_close_serial when this group was last closed (reclaimed,
     *  itself or with the group it was mounted in); 0 = never. */
    uint32_t close_serial;
};

/** Internal retained identity. Native component IDs remain script-visible queries. */
struct UITreeNodeRef
{
    uint64_t tree_instance;
    uint64_t incarnation;
    int32_t index;
};

/**
 * Scratch buffers the hit walks borrow for the length of one walk.
 *
 * One slot per walk FAMILY, not per call: input and hover never nest, but they
 * do run in the same frame, and giving each its own buffer keeps the
 * re-entrancy assert on `busy` meaningful (a trip is a real nesting bug, not
 * two unrelated walks sharing a slot). See UITree::walk_scratch.
 */
enum UITreeWalkScratchSlot
{
    UITREE_WALK_SCRATCH_INPUT = 0,
    UITREE_WALK_SCRATCH_HOVER = 1,
    UITREE_WALK_SCRATCH_COUNT = 2
};

/** @see UITree::owned_counts. */
#define UITREE_OWNED_OWNERS_MAX 64

struct UITreeWidgetGeometry;
/** @see UITree::parked_edits. */
#define UITREE_PARKED_EDITS_MAX 16
struct UITreeParkedEdits
{
    int32_t parent_index;
    int parent_component_id;
    int sub_id;
    int type;
    struct UITreeWidgetGeometry* edits;
};
struct UITreeOwnedCount
{
    uint64_t owner;
    int32_t live;
};

/** Slots in UITree::id_cache, and the slot an id lands in. */
#define UITREE_ID_CACHE_SLOTS 16u
#define UITREE_ID_CACHE_SLOT(component_id) (((uint32_t)(component_id) * 2654435761u) >> 28)
struct UITreeIdCacheEntry
{
    int32_t id_plus1;
    int32_t idx;
};

/** How many released blocks a tree keeps of each kind (argument lists:
 *  UITREE_HOOK_ARGV_POOL_MAX, ui/uitree_hook.h). */
#define UITREE_BLOCK_POOL_MAX 1024u

struct UITree
{
    struct UITreeGeometryAudit* geometry_audit;
    struct UITreeComponent* components;
    uint32_t component_count;
    /**
     * The nodes' cold records (struct UITreeComponentExt), indexed by a node's
     * `ext`. Record 0 is the shared defaults and never handed out; `ext_count`
     * is the slots in use, the free ones included, and `ext_live` the records
     * that belong to a node. A released record goes on `ext_free_head` and is
     * reused before the array grows; UITree_Trim moves the live records down
     * over the free ones and shrinks the array. Allocated by UITree_New.
     */
    struct UITreeComponentExt* exts;
    uint32_t ext_count;
    uint32_t ext_capacity;
    uint32_t ext_live;
    uint16_t ext_free_head;
    uint16_t ext_use_head;
    /** The live list (struct UITreeComponent::list_prev/list_next): every slot
     *  that holds a node, in push order. -1 when empty. */
    int32_t live_head;
    int32_t live_tail;
    uint32_t live_count;
    /**
     * Live owned-control count per plugin owner, so the per-owner cap is an
     * O(1) question at create time instead of a sweep of every component. It
     * is maintained at the only two places an owner can appear or leave: the
     * push that stamps `plugin_owner`, and uitree_component_free_owned, which
     * every reclaim goes through before the component is memset.
     *
     * A reconciler creates on a new key and only then, so this is not a hot
     * path today; it is O(1) so that it cannot become one when a description
     * grows. The table cannot run out for the host's plugin budget, and the
     * create path counts by hand if it ever does.
     */
    struct UITreeOwnedCount owned_counts[UITREE_OWNED_OWNERS_MAX];
    int owned_count_entries;
    /**
     * Plugin widget edits (skin, move, hide, anchor) taken off a DYNAMIC child
     * a script deleted, waiting for the script to create it again.
     *
     * A CS2 rebuild is `cc_deleteall` then `cc_create` of the same children,
     * and a plugin edit lives on the node -- so without this, every rebuild
     * freed a plugin's re-skin with the node and the frame was emitted with
     * the lane's own art until the plugin's next fence put it back: the
     * chatbox backing under a 2004 frame flashed OldSchool's parchment for one
     * frame on every chat filter click, because the filter scripts rebuild
     * `toplevel_chatbox_background`.
     *
     * A create adopts the entry with the same parent, sub id and type -- the
     * only identity a script-created node has, and the one a role such as
     * `cc(iface(chat, 37), 0)` names it by. Whatever is still parked when the
     * tree is emitted was deleted and not rebuilt, and is freed then, so a
     * plain delete loses its edits exactly as before. @see
     * UITree_ParkedEditsDrop.
     */
    struct UITreeParkedEdits parked_edits[UITREE_PARKED_EDITS_MAX];
    int parked_edit_count;
    uint32_t component_capacity;
    int32_t root_index;
    /** Tail of root sibling list — O(1) append while baking large packs. */
    int32_t last_root_index;
    uint32_t generation;
    uint64_t instance_id;
    /** Bumped by UITree_FrameStamp whenever a node's `slot_tag` or
     *  `frame_member_plus1` actually changes. The frame binder re-stamps
     *  without a topology change, so `generation` cannot say whether the set
     *  of slot candidates moved; this does. */
    uint32_t frame_stamp_serial;
    /** The text node a script last wrote a caret into (its text ends in '*',
     *  the way every OSRS input draws its caret: the chat line, an amount or
     *  name prompt, a search box). Kept by UITree_SetTextAt, so finding the
     *  field being typed into is a read, never a walk: the soft keyboard pan
     *  keeps it in view (App_KeyboardPanUpdate). Zero: none yet. */
    struct UITreeNodeRef caret_text;
    /* Structural candidates for canvas queries. Geometry and visibility are
     * read live; topology or alignment-mode changes invalidate membership. */
    uint32_t* canvas_candidate_ids;
    uint32_t canvas_candidate_count, canvas_candidate_capacity;
    uint32_t canvas_candidate_generation, canvas_candidate_nodes;
    uint8_t canvas_candidates_valid;
    /** Bumped every time `UITree_LayoutResolve` actually walks, i.e. every time
     *  a resolved box could have moved. `dirty_gen` does not cover this: layout
     *  re-resolves on `layout_stale`, `layout_force_full` and a changed root box,
     *  none of which raise a component's `is_dirty`. That gap is what made the
     *  emit retention gate call a frame quiet while a clip width moved 765 -> 807
     *  underneath it (measured once, at emit #5 of a 2,000-frame run). It is the
     *  third term of the gate, alongside `dirty_gen` and the hover id. */
    uint32_t layout_resolve_seq;
    /** Bumped only when a component_id is assigned or cleared (reclaim) — the id
     *  index depends on ids alone, so topology churn must not invalidate it. */
    uint32_t id_generation;
    /** Bumped wherever a component's `is_dirty` is raised, i.e. by every write
     *  that claims to change what a node draws — the tree half of the emit
     *  retention signal (Opt 11). `generation` is not a substitute: it tracks
     *  topology only, so a cc_settext that rewrites a label leaves it alone.
     *
     *  Deliberately conservative. It over-counts freely (a write of the same
     *  value still bumps), because over-counting only costs a missed skip,
     *  whereas under-counting reuses a stale list and freezes a panel. Anything
     *  that sets `is_dirty` must bump this in the same breath. */
    uint32_t dirty_gen;
    /* Bounded accounting while App moves projected overlay layers. Any other
     * dirty/layout publication makes the emission shortcut ineligible. */
    uint32_t overlay_motion_dirty, overlay_motion_layout;
    uint8_t overlay_motion_tracking;
    /** One byte per node, set by `emit_walk_node` for every node the last emit
     *  walk entered, cleared at the head of each walk. It is the reachability
     *  half of the retention signal: `UITree_MarkNodeDirty` skips the
     *  `dirty_gen` bump for a node this array says the walk never reached, so a
     *  closed interface ticking its 3D model stops defeating the gate.
     *
     *  "Reached" and "hidden" are not the same question, which is why this is a
     *  bitmap and not a `UITree_ComponentOrAncestorHidden` call: inactive
     *  sidebar tabs prune their whole mounted subtree with no hide bit set
     *  anywhere, and a dynamically-created child with no component_id cannot be
     *  looked up by that function at all. Both read as visible; neither is.
     *
     *  Sound because a node the walk did not enter can only become entered if
     *  some ancestor's traversal decision changed, and every write that changes
     *  one goes through a `dirty_gen` bump on that ancestor — which was itself
     *  entered, since it is the node that made the decision. That is why the
     *  bump sites inside uitree.c stay unfiltered: they are the ones that move
     *  hide bits and topology, and filtering them would break the argument.
     *
     *  Written through a `struct UITree const*` on purpose — the walk takes the
     *  tree read-only and this is scratch, not tree state. Allocated on first
     *  walk; `cap` trails `component_count` after a growth, and an index past
     *  it is treated as reached (conservative: a new node has never been
     *  walked, so it must not be skipped). */
    uint8_t* emit_visited;
    uint32_t emit_visited_cap;
    /** The stamp a walk writes into emit_visited: "visited this walk" is
     *  `emit_visited[i] == emit_epoch`. Bumped at the start of every walk
     *  instead of clearing the whole array (which was 92% of the walk on a
     *  phone); the array is cleared for real only when the stamp wraps. */
    uint8_t emit_epoch;
    /** Per-frame scratch for the input and hover hit walks (uitree_input.c,
     *  uitree_hover.c). One buffer per walk family, grown to the largest event
     *  list that family has ever needed and then reused for the life of the
     *  tree.
     *
     *  It exists because the plugin path made the walks allocate: the moment a
     *  single widget anchor exists, UITree_FrameHasDepth switches HitTest,
     *  CollectNodesAt, HitTestInteractive and PointBlocksWorld onto the ordered
     *  event collection, which ran SIX whole-tree walks a frame, each calloc'ing
     *  `component_count * 2 + 1` events and freeing them again in the same frame
     *  (1,037,160 bytes/frame on rev239 root 548, 7,200 nodes).
     *
     *  Written through a `struct UITree const*` on purpose — the walks take the
     *  tree read-only and this is scratch, not tree state, exactly like
     *  `emit_visited` above.
     *
     *  `busy` is the re-entrancy interlock. One buffer can serve only one live
     *  walk, so a nested acquire on the same slot would hand the inner walk the
     *  outer walk's still-live events; that is a bug in the caller and it aborts
     *  here rather than silently corrupting a hit result. */
    struct UITreeWalkScratch
    {
        void* mem;
        size_t bytes;
        /** Growths of this buffer. Zero after warm-up: the tests assert on it
         *  because "no allocation per walk" is the whole point of the buffer. */
        uint32_t allocs;
        uint8_t busy;
    } walk_scratch[UITREE_WALK_SCRATCH_COUNT];
    /** Nodes entered by the hit/hover walks since the tree was created. The
     *  tests read it either side of a walk: the ancestor re-walks that
     *  node_native_available used to do made availability O(n x depth), and a
     *  visit/host-request budget linear in the node count is what proves they
     *  are gone. */
    uint32_t walk_node_visits;
    /** Head of the reclaimed-slot free list (chained through the slots'
     *  list_next / list_prev, doubly so UITree_Trim can take a tail slot off it). */
    int32_t free_head;
    /** Lazy id->index acceleration for UITree_FindByComponentId. Open-addressed,
     *  power-of-two, load factor <= 0.5. Preserves the dynamic-wins /
     *  lowest-index tie-break of the linear scan.
     *
     *  A full rebuild is O(component_count), so it must not run per mutation:
     *  UITree_Push inserts the new id incrementally (keeping `id_index_gen` in
     *  step with `id_generation`) and a reclaim tombstones just its own slot.
     *  Without either, cc_create's uid allocation rebuilt the whole map on every
     *  widget it made, which is quadratic in the tree size (~45% of frame time
     *  on rev230; the reclaim half of it stalled the QBD fight, where each chat
     *  line replaces 500 rows and so reclaims 500 ids).
     *
     *  A reclaim cannot name the replacement winner without rescanning, so it
     *  does not try: the slot keeps its key (probe chains must survive) and the
     *  value becomes a marker, resolved at most once by the next lookup for that
     *  id. See the `id_index_vals` encoding below. */
    int32_t* id_index_keys; /* component_id per slot, -1 = empty */
    /** >= 0 winning component index; -1 "winner reclaimed, rescan once";
     *  -2 "rescanned, no live component holds this id". */
    int32_t* id_index_vals;
    uint32_t id_index_cap;  /* slot count (power of two, 0 = unallocated) */
    uint32_t id_index_gen;  /* generation the map was last built for */
    /** Slots holding a key whose value is a marker. They never free a slot, so
     *  they count against the load factor or probing could never terminate. */
    uint32_t id_index_tombs;
    uint8_t id_index_valid; /* 0 until first successful build */
    /** Recent answers of UITree_FindByComponentId: a small direct-mapped
     *  table in front of the map (the slot is a hash of the id; id + 1 is
     *  stored, so a zeroed slot holds none). A client script names a
     *  component by id in every opcode, and a container rebuild alternates
     *  between the group's root, the container and the row it is filling: one
     *  remembered answer loses two of those three every row, sixteen keep
     *  them all. The map itself is a hundred kilobytes of keys and values, so
     *  a lookup that reaches it is two cache misses on a machine whose cache
     *  is busy with the rebuild; this table is two lines.
     *
     *  Good for `id_cache_gen` only. It is carried across an id assignment
     *  or a reclaim exactly where the map itself is (the in-step paths of
     *  uitree_id_index_note_added / _note_removed), where the one id whose
     *  answer can change is re-seated or dropped; anywhere the map is left
     *  stale, so is this. */
    struct UITreeIdCacheEntry id_cache[UITREE_ID_CACHE_SLOTS];
    uint32_t id_cache_gen;
    /** Two facts the map's build and its in-step updates keep, good only
     *  while the map is in step with id_generation:
     *
     *  `id_dynamic_dups`: how many times a dynamic node was indexed under an
     *  id another dynamic node already held, since the last rebuild. While
     *  it is 0 a dynamic node is THE answer for its id (a dynamic node beats
     *  any static one), which is what lets cc_find hand the lookup the child
     *  it just found (UITree_NoteDynamicChild) without asking the map.
     *
     *  `id_high_counts[c - 0x8000]`: how many live nodes have `c` as the low
     *  sixteen bits of their id, for c >= 0x8000, the range dynamic ids are
     *  allocated from. Zero means that low id is free in every interface, so
     *  cc_create's allocator need not ask the map about an id it is about to
     *  invent, a lookup that always missed and always walked a cold probe
     *  chain. 64 KB, made by the first rebuild. */
    uint32_t id_dynamic_dups;
    uint16_t* id_high_counts;
    /** The tree's own pools (ui/uitree_pool.h): released handler blocks and
     *  handler argument lists, each capped (UITREE_BLOCK_POOL_MAX,
     *  UITREE_HOOK_ARGV_POOL_MAX), the cells its short strings live in, and
     *  the arena its nodes' menu options and op-key bindings are runs in.
     *  Emptied when the tree is torn down. */
    struct UITreeRuns runs;
    struct UITreeBlockPool hooks_pool;
    struct UITreeBlockPool hook_argv_pool;
    struct UITreeStringPool string_pool;
    /** Cached layout scratch (see UITree_LayoutResolve). `order`/`depth` depend
     *  only on tree topology and are recomputed only when `generation` changes;
     *  `changed` carries "this node's box moved in this pass" down to the
     *  children that read it. All three are reused across calls to avoid a
     *  per-frame calloc/free. */
    int* layout_order;
    int* layout_depth;
    uint8_t* layout_changed;
    uint32_t layout_cap;         /* allocated length of each layout buffer */
    uint32_t layout_order_count; /* live (non-freed) entries in layout_order */
    uint32_t layout_order_gen;   /* generation order/depth were computed for */
    uint8_t layout_order_valid;
    /** Nodes whose own layout inputs changed since the last resolve.
     *
     *  A node's box is a pure function of its own fields and its parent's
     *  box, so a resolve only has to visit the nodes that were invalidated
     *  and, transitively, the descendants of those whose box actually moved.
     *  Sweeping all of them to find the handful that moved cost 6,918 node
     *  visits a frame to do ~80 nodes of work.
     *
     *  Only invalidators that can NAME a node contribute here. The ones that
     *  cannot -- a root-box change, a frame-layer rebind, anything reaching
     *  UITree_LayoutInvalidate -- set `layout_dirty_overflow` instead, and
     *  the resolve falls back to the full sweep. So does a run that produces
     *  more seeds than the list holds: past that many distinct nodes the
     *  sweep is the cheaper answer anyway. The fallback is what makes this
     *  safe -- the worst case is exactly the old behaviour. */
    int32_t* layout_dirty;
    uint32_t layout_dirty_count;
    uint32_t layout_dirty_cap;
    uint8_t layout_dirty_overflow;
    /** Forces the next resolve to recompute every node instead of only the ones
     *  whose own box or parent's box changed. Set when a box moved outside the
     *  resolve's own bookkeeping (a JIT chain resolve that could not record into
     *  `layout_changed`), where the per-node flags no longer describe which
     *  descendants went stale. */
    uint8_t layout_force_full;
    /** Live nodes whose behavior carries CS1 scripts (see UITree_HasCS1Scripts).
     *  Maintained by UITree_SetBehavior and slot reclaim, the only two places a
     *  node's `behavior.scripts_count` can change. */
    uint32_t cs1_script_nodes;
    /** Live nodes with `drag_active` set (see UITree_HasActiveDrag). Write it
     *  through UITree_SetComponentDragActive rather than touching `drag_active`
     *  directly, so the count cannot drift. */
    uint32_t drag_active_nodes;
    uint16_t next_dynamic_uid;
    /** Retained focus is checked by tree, slot, and incarnation on every read. */
    struct UITreeNodeRef input_focus;
    /** The component whose pausebutton has been clicked and whose answer the
     *  server still owes (reference class545.field6272). While it is set, that
     *  one component draws "Please wait..." instead of its own text -- see
     *  UITree_PausePendingIndex. Cleared by any interface open or close, and
     *  self-clearing when the node it names is reclaimed. */
    struct UITreeNodeRef pause_pending;
    /** Mounted sub-interfaces (TS WidgetManager.interfaceParents). */
    struct UITreeInterfaceParent interface_parents[UITREE_INTERFACE_PARENT_MAX];
    int interface_parent_count;
    /**
     * Told when an interface GROUP is mounted or unmounted: every
     * UITree_InterfaceParentSet / Clear, the toplevel through
     * UITree_MountNotifyRoot, and the whole table when the tree is cleared.
     * NULL (the default) costs one pointer test per mount. The plugin bridge
     * hangs on_interface off it -- an event from the mount itself, never a
     * scan for groups that appeared. @see UITree_SetMountListener.
     */
    void (*mount_listener)(void* user, int group_id, int open);
    void* mount_listener_user;
    /** The toplevel group UITree_MountNotifyRoot last announced, or -1. */
    int mount_root_group;
    /** SETANTIDRAG — suppress new drag initiation while set. */
    uint8_t anti_drag;
    /** CC/IF_DRAGPICKUP staged for the input loop (reference dragTryPickup).
     *  The CS2 host cannot reach UIInteraction::input_state, so it writes
     *  these and InteractFrame consumes them into a live drag source. */
    uint8_t pending_drag_pickup;
    struct UITreeNodeRef pending_drag_pickup_ref;
    int pending_drag_pickup_x;
    int pending_drag_pickup_y;
    /** Set when any node's layout is invalidated (position/size/topology
     *  mutation); cleared by UITree_LayoutResolve. Lets CS2 geometry getters
     *  lazily re-resolve mid-script (reference WidgetManager.ensureLayout —
     *  scripts read computed dims immediately after if_setsize/if_setposition,
     *  e.g. dropdown scrollbar dragger sizing).
     *
     *  It is also what lets UITree_LayoutResolve return without walking the
     *  tree, so EVERY write to a layout input must set it (position fields,
     *  parent links, and an RS_LAYER's scroll extent — see layout_parent_box).
     *  Use UITree_LayoutInvalidateBoxes rather than writing it directly. A
     *  writer that forgets it leaves the affected boxes a frame stale. */
    uint8_t layout_stale;
    /** State the last full resolve was computed against, so a resolve with the
     *  same topology, the same root box and no invalidation since can be
     *  skipped: idle frames run CS2 (the gameframe clock varc ticks every
     *  frame) without touching a single layout input. */
    uint32_t layout_resolved_gen;
    uint8_t layout_resolved_valid;
    /** Set once the root box below has been resolved against, and — unlike
     *  `layout_resolved_valid` — never cleared by an invalidation. An
     *  invalidation says some node's box changed, not that the canvas resized,
     *  so clearing it would make every root-level node recompute on any
     *  mutation anywhere in the tree. */
    uint8_t layout_resolved_root_valid;
    int layout_resolved_root_x;
    int layout_resolved_root_y;
    int layout_resolved_root_w;
    int layout_resolved_root_h;
    /** Minimap/compass mask polarity: 1 = the mask sprite's *opaque* pixels are
     *  the window, 0 = its transparent ones are (the default).
     *
     *  The widget field holds a different kind of art in the two eras. OldSchool
     *  ships a corner cover — opaque everywhere *outside* the round window, with
     *  a transparent hole (sprite 1178 on interface 161) — which the reference
     *  draws over the finished minimap and we apply as an inverted mask for the
     *  same result in one pass. Rev 634 ships a stencil, opaque *inside* the
     *  window (sprite 1185 on interface 548), and its client keeps the non-zero
     *  span per row (Class46.method425). Same field, opposite sense: reading a
     *  634 mask with the OldSchool rule draws the map everywhere except the
     *  circle and leaves the minimap a dark disc.
     *
     *  Set once from the cache profile, because it is a property of the era's
     *  art rather than of any one widget. */
    uint8_t mask_keep_opaque;
    /** A clipping layer's children are clipped to its box ∩ the clip the
     *  layer was itself drawn under, so every ancestor layer bounds every
     *  descendant (rev 239 class163.method5467), instead of to its box ∩ the
     *  surface (the 2004 client's Pix2D.setBounds). @see UITree_LayerChildClip.
     *
     *  Set once from the cache profile: OldSchool compounds. */
    uint8_t layer_clip_compounds;
    /** Key bindings resolved at bake from the [hotkey:…] sections. Lives on the
     *  tree because the node indices it holds only mean anything for this tree;
     *  a rebuild re-resolves them from the manifest. */
    struct UITreeHotkey hotkeys[UITREE_HOTKEY_MAX];
    int hotkey_count;
    /**
     * Live node sets — maintained incrementally at Push / reclaim / predicate
     * writers. Consumers walk `set.slots[0..count)` (slot indices) instead of
     * scanning component_count. See UITreeNodeSet and §9 of the architecture doc.
     */
    struct UITreeNodeSet models;
    struct UITreeNodeSet timer_hooks;
    /** `timer_hooks` in the reference walk's order -- @see UITree_TimerWalkOrder.
     *  A cache, rebuilt only when `timer_walk_order_stale` says the order can
     *  have moved: a timer armed or cleared, or a node that is a timer or has
     *  children linked, unlinked or moved. Creating or deleting a fresh leaf
     *  (the per-cycle cc_deleteall/cc_create of an overlay) cannot reorder the
     *  timers that remain, so it leaves the cache alone. */
    int32_t* timer_walk_order;
    int32_t timer_walk_order_count;
    int32_t timer_walk_order_cap;
    uint8_t timer_walk_order_stale;
    struct UITreeNodeSet key_hooks;
    struct UITreeNodeSet wheel_hooks;
    struct UITreeNodeSet opkeys;
    /** The key input mode, SETKEYINPUTMODE_* (rev-239 deob: field6270 and
     *  field6265 of the interface manager, read by the update walk's op-key
     *  block as var35): which op-key components may answer a key.
     *  UITREE_KEY_INPUT_ALL (the default, 0), _NONE, _INTERFACE
     *  (`key_input_target` is a group), _COMPONENT (`key_input_target` is a
     *  component address; a dynamic child answers under its parent's). The
     *  world map's search sets _COMPONENT to its own box while it types. */
    int key_input_mode;
    int key_input_target;
    struct UITreeNodeSet client_code;
    struct UITreeNodeSet resize_hooks;
    struct UITreeNodeSet sub_change_hooks;
    struct UITreeNodeSet scroll_layers;
    /** Debug-overlay nodes. Not a singleton: a tree may carry more than one
     *  (see UITree_DebugOverlaySetFontIds), and the emit pass has to reach all
     *  of them. A set rather than a bare count because the count would only let
     *  the pass skip when there are none, and every lane's manifest declares one
     *  — switched off, drawing nothing, and still costing a whole-tree descent
     *  per frame to be found again. */
    struct UITreeNodeSet debug_overlays;
    /** Singleton builtins; -1 when absent. Maintained on Push / reclaim. */
    int32_t world_index;
    int32_t worldmap_index;
    /** The `entity_overlay` builtin, which is both the host-drawn health-bar /
     *  hitsplat layer and the PARENT of every scripted entity overlay
     *  (game/rs_entity_overlay.h). A singleton for the same reason the world is:
     *  the overlay ops reach for it on every create, and a whole-tree scan per
     *  create is what the fishing-spot scripts would pay sixteen times a tick. */
    int32_t entity_overlay_index;
    /** Open-addressed group_id -> nodes with that component_id high half. */
    struct UITreeGroupBucket* group_map;
    uint32_t group_map_cap;
    /** Buckets of group_map holding a group (group_id >= 0). A bucket is
     *  claimed once and released only by uitree_all_sets_clear, which empties
     *  them all, so this is what the load test reads instead of counting the
     *  buckets on every create. */
    uint32_t group_map_live;
    /** Bumped once per interface close; see UITree_GroupCloseSerial. */
    uint32_t group_close_serial;
    /** Retained widget anchor edits alive on this tree; the cheap depth gate. */
    int widget_anchor_edits;
    /** Bumped by every write that can change WHICH nodes are ordering units:
     *  a new or rewritten anchor edit, and every site that drops one (a node
     *  free, an owner reset). The anchor plan (ui/uitree_frame.c) rebuilds its
     *  unit list only when this moves or when topology (`generation`) does, so
     *  a steady frame pays nothing for the tree walk the old pass repeated on
     *  all eight reorder calls. */
    uint32_t anchor_generation;
    /** Nodes that have ever carried an anchor edit -- a SUPERSET of the live
     *  anchor sources, kept so the plan rebuild is O(anchors) instead of a walk
     *  over every node. An entry whose edit has since gone (dropped, reset, or
     *  its target's ref died) reads NATIVE and is compacted out at the next
     *  rebuild; it can never come back without UITree_WidgetSetAnchor putting
     *  it here again. */
    int32_t* anchor_nodes;
    uint32_t anchor_node_count, anchor_node_capacity;
    /** Reusable scratch for the anchor reorder pass; see ui/uitree_frame.c.
     *  Opaque here on purpose: only the reorder owns its shape. */
    struct UITreeAnchorPlan* anchor_plan;
    /**
     * Stamps the frame roles a cache gameframe does not declare for itself,
     * before any binding is collected. NULL on a tree nobody has bound.
     * @see UITree_FrameSetBinder.
     */
    void (*frame_binder)(struct UITree* tree, void* user);
    void* frame_binder_user;
};

/* Node field accessors: UITree_Comp<Field>(tree, node). */
#include "ui/uitree_comp.h"

/**
 * A component's hook block for reading. Never NULL, so a caller may take the
 * address of any slot: an unregistered hook reads as script_id 0, which is what
 * "no hook" means on every dispatch path already.
 */
static inline struct UITreeRuntimeHooks const*
UITree_Hooks(struct UITree const* tree, int c)
{
    assert(c >= 0);
    return UITree_CompRuntimeHooks(tree, c) ? UITree_CompRuntimeHooks(tree, c) : &uitree_hooks_none;
}

struct UITreeNodeSpec
{
    /* Internal initialization boundary for anonymous plugin-owned children. */
    uint64_t plugin_owner;
    enum UITreeComponentType type;
    int component_id;

    int x;
    int y;
    int width;
    int height;
    int anchor_x;
    int anchor_y;

    uint8_t always_dirty;
    uint8_t dynamic;
    int dynamic_child_index;
    uint8_t has_position;
    uint8_t slot_tag; /* enum UITreeSlotTag */
    /** Interned semantic role, or 0. @see UITreeComponent::role_id. */
    uint16_t role_id;
    /** dat2 noClickThrough on a LAYER; CS2 can also raise it later. */
    uint8_t no_click_through;
    struct UITreeElemPosition position;
    struct UITreeBehavior const* behavior;

    union
    {
        struct
        {
            int scene_id;
            int atlas_index;
            /* COMPASS only: inverted circular mask, see UITreeComponent. */
            int mask_scene_id;
            int mask_atlas_index;
        } sprite;
        /* UIELEM_BUILTIN_INKWELL. @see the matching member on UITreeComponent. */
        struct
        {
            int scene_id;
            int style;
            int walk_color;
            int interact_color;
        } inkwell;
        struct
        {
            int scene_id;
            int atlas_index;
            int scene_id_active;
            int atlas_index_active;
            int tabno;
        } redstone_tab;
        struct
        {
            int scene_id;
            /* The pack's placeholder graphic, kept as the inverted alpha mask
             * (map shows where it is transparent). 0 = draw unmasked. */
            int mask_scene_id;
            int mask_atlas_index;
        } minimap;
        struct
        {
            uint8_t level_mask;
        } world;
        struct
        {
            int tabno;
            int componentno;
            int inv_source_id;
            uint8_t selected; /* INI selected= (see UITreeComponent) */
        } sidebar;
        struct
        {
            int font_id;
            int color;
            int center;
            int y_align;
            /** revconfig `baseline=`: the layout row's y IS the text baseline,
             *  which is how both references write every text coordinate
             *  (font.drawString(s, x, y)). Without it a row has to carry the
             *  box top instead, and the reference's own numbers stop being
             *  usable as written. */
            int baseline;
            int line_height;
            int shadowed;
            char const* text;
            char const* text_active;
        } rs_text;
        struct
        {
            int scene_id;
            int atlas_index;
            int scene_id_active;
            int atlas_index_active;
            uint8_t graphic_hitbox_only;
            uint8_t tiled;
            int outline;
            int graphic_shadow;
            uint8_t flip_h;
            uint8_t flip_v;
            /** IF3 spriteAngle / CC_SET2DANGLE: 65536 = one full turn (not the
             *  2048-per-turn camera-yaw scale the compass/minimap use). */
            int sprite_angle_r2pi65536;
        } rs_graphic;
        struct
        {
            int gamecache_model_id;
            /* Model drawn instead of gamecache_model_id while the widget is CS1-
             * active (reference getTempModel: model2Type/model2Id). -1 = none,
             * and none means draw nothing at all — the 254 special-attack bar
             * is ten dark cover segments over a green bar, each cover dropping
             * out as spec energy passes its threshold. */
            int active_model_id;
            int zoom;
            int xan;
            int yan;
            int zan;
            int rotate_x_speed;
            int rotate_y_speed;
            int x_offset;
            int y_offset;
            uint8_t orthog;
            uint8_t fixed_zoom;
            /* Model animation sequence set via IF/CC_SETMODELANIM, or -1 = none.
             * anim_frame is advanced by the client tick driver; anim_frame_cycle
             * accumulates elapsed 50hz cycles toward the current frame's length. */
            int anim_seq_id;
            int active_anim_seq_id;
            int anim_frame;
            int anim_frame_cycle;
            /* Hold anim_frame instead of advancing it. The player-design
             * preview poses the composite once (reference: model.animate(
             * SeqType.list[readyanim].frames[0]) inside the idkDesignRedraw
             * rebuild) and never ticks it; only modelYAn spins. */
            uint8_t anim_hold;
        } rs_model;
        struct
        {
            int color;
            int filled;
        } rs_rect;
        struct
        {
            int color;
            /** 1 = the whole disc, 0 = a `line_width`-pixel band along the arc
             *  (reference NXTPix2D::DrawCircularArc's inner radius). */
            int filled;
            int line_width;
            /** CC/IF_SETARC, 65536 to a full turn. 0 is straight up and the
             *  sweep runs clockwise, so a drain reads as a clock hand. */
            int arc_start;
            int arc_end;
        } rs_arc;
        struct
        {
            int inv_source_id;
            int cols;
            int rows;
            int margin_x;
            int margin_y;
            /** Item drag allowed (objSwap || objReplace); 1 = draggable. */
            int can_drag;
            /** Show ObjType-op rows (objOps); 0 hides Drop/wield/op1-5. */
            int obj_ops;
            /** Show the "Use" row (objUse); 0 hides it. */
            int obj_use;
            int const* inv_slot_offset_x;
            int const* inv_slot_offset_y;
            int const* inv_slot_bg_scene_id;
            int const* inv_slot_bg_atlas_index;
        } rs_inv;
        struct
        {
            int obj_id;
            int obj_count;
            int scene_id;
            int atlas_index;
        } cc_obj;
        struct
        {
            int scroll_height;
            int scroll_width;
        } rs_layer;
        struct
        {
            int scene_id;
            int atlas_index;
            int tabno;
        } tab_icon;
        struct
        {
            int font_id;
        } minimenu;
        struct
        {
            int font_id;
        } hovertext;
        struct
        {
            int font_id;
            /** revconfig color=; text colour of the countdown line. */
            int color;
        } reboot_timer;
        /* By value in the spec, by pointer on the component: the spec is one
         * short-lived stack struct, the component is one of thousands. */
        struct UITreeLoginInputConfig login_input;
        struct
        {
            int scene_id;
            int atlas_index;
            int action;
            int index;
        } login_button;
        struct
        {
            int scene_id;
            int atlas_index;
            int scene_id_on;
            int atlas_index_on;
            int scene_id_hover;
            int atlas_index_hover;
            int scene_id_on_hover;
            int atlas_index_on_hover;
            int action;
            int toggle;
            int song;
        } login_toggle;
        struct
        {
            int index;
            int font_id;
            int color;
            int center;
            int shadowed;
        } login_message;
        struct
        {
            int color;
            int px_per_percent;
        } title_progress;
        struct
        {
            int font_id;
            int color;
            int center;
            int shadowed;
        } title_progress_text;
        struct
        {
            /** enum TitleFlameSide; ui/ stays a leaf so it travels as an int. */
            int side;
            /* Where the fire sits inside the column it burns in. The
             * column is blitted over the wall it was cut from, so these
             * lean the FIRE outward rather than the wall with it. */
            int bias;
            int sway;
            int run;
            int row;
            /** enum TitleFlameBlur. */
            int blur;
        } title_flames;
        struct UITreeDebugOverlayConfig debug_overlay;
        struct UITreeChatConfig chat;
        struct UITreeChatButtonConfig chat_button;
        struct
        {
            int color;
            int line_width;
            int horizontal;
        } rs_line;
        struct
        {
            int inv_source_id;
            int cols;
            int rows;
            int margin_x;
            int margin_y;
            int font_id;
            int color;
            int center;
            int shadowed;
        } rs_inv_text;
    } u;
    /** OR of enum UITreeHotkeyEffect (see UITreeComponent.hotkey_effects). */
    uint32_t hotkey_effects;
    /** Set by a caller that has no menu options to give. `menu_options` is
     *  then never read, so the caller need not even zero it: it is 888 bytes,
     *  most of the spec, and cc_create builds a spec per row with none
     *  (UITree_CcCreate zeroes the spec up to `menu_options` only). */
    uint8_t no_menu_options;
    /** LAST, for the reason above. */
    struct UITreeMenuOptions menu_options;
};

char const*
UITree_ComponentTypeStr(enum UITreeComponentType type);

/**
 * Is this component, or anything above it, hidden or freed?
 *
 * The hide flags are per-node and are NOT propagated: hiding a subtree leaves
 * every descendant's own flag clear and its stale abs_* box intact. So a
 * caller that reads geometry straight off the flat component array sees a
 * hidden subtree's boxes as live ones unless it walks up, which is what this
 * does.
 *
 * The walk is bounded at 256 ancestors. A component tree is nowhere near that
 * deep, so the bound is there to stop a cycle -- which would otherwise hang
 * the frame rather than draw something wrong.
 */
int
UITree_ComponentHiddenOrOrphaned(
    struct UITree const* tree,
    int32_t idx);

struct UITree*
UITree_New(uint32_t hint);

void
UITree_Free(struct UITree* tree);


/*
 * Session checkpoint support (ui/uitree_checkpoint.h holds the checkpoint).
 *
 * UITree_CheckpointFreeContents frees everything the tree OWNS -- every
 * node's heap, the node array, the live sets, the group map, the id index,
 * the layout and anchor tables -- and leaves the struct, its identity, its
 * walk scratch and its emit epoch table, so the struct can take a copy back.
 * The three geometry helpers are the plugin widget-edit lists, whose record
 * is private to uitree.c.
 */
void
UITree_CheckpointFreeContents(struct UITree* tree);

struct UITreeWidgetGeometry*
UITree_CheckpointGeometryDup(struct UITreeWidgetGeometry const* list);

int
UITree_CheckpointGeometryCount(struct UITreeWidgetGeometry const* list);

int
UITree_CheckpointGeometryEqual(
    struct UITreeWidgetGeometry const* a,
    struct UITreeWidgetGeometry const* b);

/**
 * Free every parked plugin edit (@see UITree::parked_edits). Called at the top
 * of UITree_EmitWalk: by then every script this frame has run, so an entry no
 * create adopted belongs to a node that is gone.
 */
void UITree_ParkedEditsDrop(struct UITree* tree);


/**
 * Borrow `bytes` of walk scratch from `slot`, grown (never shrunk) to fit.
 *
 * The buffer's contents are undefined: a walk writes every event it later
 * reads, and zeroing a megabyte per frame is exactly the cost this replaces.
 * Every acquire must be paired with UITree_WalkScratchRelease before the walk
 * returns, including on its early exits — the release is what lets the next
 * walk in, and a nested acquire on a slot that is still held aborts.
 *
 * `tree` is const because the scratch is not tree state; see
 * UITree::walk_scratch.
 */
void*
UITree_WalkScratchAcquire(struct UITree const* tree, int slot, size_t bytes);

void
UITree_WalkScratchRelease(struct UITree const* tree, int slot);

/** Total growths across every scratch slot. Zero-delta across a walk is the
 *  test's proof that the walk allocated nothing. */
uint32_t
UITree_WalkScratchAllocs(struct UITree const* tree);

/** Nodes entered by the hit/hover walks so far; tests read the delta. */
uint32_t
UITree_WalkNodeVisits(struct UITree const* tree);

/** One node entered. Called by the walks themselves. */
void
UITree_WalkCountNodeVisit(struct UITree const* tree);

/**
 * Give back what closed interfaces left behind: drop the freed slots past the
 * last live node, put the rest of the free list lowest index first, compact
 * the ext records once half of them are free, and cut either array to one and
 * a half times its use once it is under half full. Live nodes never move.
 *
 * Called where nothing holds a freed node's index across the call: the end of
 * an interface close (UITree_ReclaimInterfaceGroup, a slot emptied for the
 * next interface by UITree_ClearChildren) and of a clear. A held
 * index past the new count reads as gone to every resolver, which bounds an
 * index by component_count before it reads the slot.
 */
void
UITree_Trim(struct UITree* tree);

/** The first live node in push order, or -1. With UITree_LiveNext, the walk
 *  over every node that exists, without touching a freed slot. Not in index
 *  order: a loop whose answer depends on index order scans the array. */
static inline int32_t
UITree_LiveFirst(struct UITree const* tree)
{
    return tree->live_head;
}

static inline int32_t
UITree_LiveNext(struct UITree const* tree, int32_t node)
{
    assert(node >= 0);
    assert((uint32_t)node < tree->component_count);
    assert(!tree->components[node].freed);
    return tree->components[node].list_next;
}

/** Tear down every live node and mount record, keeping the tree object for a
 *  subsequent root open (IF_OPENTOP remount), and trim (UITree_Trim). */
void
UITree_Clear(struct UITree* tree);

/** UITree_Clear, except an interface group a script loaded and nothing has
 *  opened (a speculative CS2 bake, still hidden at the root list) survives
 *  with whatever the script wrote to it. The reference's IF_OPENTOP
 *  (class415.method9502) sets the root and unloads no other group, so a
 *  script that writes to an IfType before the server opens it -- Jagex's
 *  motw_setmodel posing welcome_screen:model1 before the IF_OPENTOP that
 *  precedes its IF_OPENSUB -- keeps its writes. */
void
UITree_ClearKeepingUnopenedGroups(struct UITree* tree);

void
UITree_MarkAllDirty(struct UITree* tree);

/**
 * Make a detached LAYER under the `entity_overlay` builtin, for one scripted
 * entity overlay (game/rs_entity_overlay.h).
 *
 * `sub_id` is the overlay's index, which is what makes the node findable again
 * and what a rebuild replaces in place. The box is set absolute and at (0,0);
 * the App moves it to the projected anchor each frame, because where it belongs
 * is a fact about the camera and not about the tree.
 *
 * Returns the node index, or -1 when the tree has no `entity_overlay` builtin
 * -- a pack that declares none draws no overlays, which is a manifest decision
 * rather than an error.
 */
int32_t
UITree_EntityOverlayCreateLayer(struct UITree* tree, int sub_id, int width, int height);

/**
 * Move a layer made by `UITree_EntityOverlayCreateLayer` to its projected
 * parent-relative position. This invalidates both incremental layout and the
 * retained emit list; writing `position.x/y` directly does neither completely.
 *
 * Returns false when `idx` is not a live scripted-overlay layer.
 */
bool
UITree_EntityOverlaySetLayerPosition(struct UITree* tree, int32_t idx, int x, int y);

void
UITree_MarkNodeDirty(
    struct UITree* tree,
    int32_t idx);

/**
 * Mark a node whose visibility changed. Unlike UITree_MarkNodeDirty this
 * always advances retained-output identity: a previously pruned node was not
 * visited by the last emit, but revealing it necessarily changes the next one.
 */
void
UITree_MarkNodeVisibilityDirty(
    struct UITree* tree,
    int32_t idx);

/** Clear dirty after a successful emit (always_dirty nodes stay emit-eligible). */
void
UITree_ClearNodeDirty(
    struct UITree* tree,
    int32_t idx);

/** True if node should emit this frame: is_dirty || always_dirty. */
bool
UITree_NodeNeedsEmit(struct UITree const* tree, int component);

/** Force dirty on types that redraw every frame (world/minimap/compass/cross/minimenu). */
void
UITree_MarkFrameAlwaysDirtyTypes(struct UITree* tree);

/** Tell the lookup that node `idx`, a dynamic child a caller has just found
 *  by other means (cc_find, by sub-id), is the answer for its component id,
 *  so the opcodes that follow reach it without the map. Does nothing unless
 *  that is certain. */
void
UITree_NoteDynamicChild(
    struct UITree* tree,
    int32_t idx);

/** The map lookup behind UITree_FindByComponentId; call that. */
int32_t
UITree_FindByComponentIdSlow(
    struct UITree const* tree,
    int component_id);

/** The live node holding `component_id`, or -1. The last answer is checked
 *  here, in the caller, so the run of lookups a client script makes for one
 *  component costs a compare each and not a call. */
static inline int32_t
UITree_FindByComponentId(
    struct UITree const* tree,
    int component_id)
{
    assert(tree);
    /* A negative id is never in the table: -1 + 1 is what an empty slot holds. */
    struct UITreeIdCacheEntry const* const e = &tree->id_cache[UITREE_ID_CACHE_SLOT(component_id)];
    if( component_id >= 0 && e->id_plus1 == component_id + 1 &&
        tree->id_cache_gen == tree->id_generation )
        return e->idx;
    return UITree_FindByComponentIdSlow(tree, component_id);
}

/**
 * Re-point every debug-overlay component at a different set of baked fonts.
 *
 * The chrome's scale can change after the tree is built -- the window moves to
 * a display of a different pixel density, or the editor's scale row is changed
 * -- and the font ids were resolved once, at bake time. Without this the
 * overlay lays out at the new size and draws at the old one, which reads as a
 * broken font rather than as a stale id.
 *
 * @param font_id_* scene font ids from UITreeSceneBridge_EnsureDebugFont.
 */
void
UITree_DebugOverlaySetFontIds(
    struct UITree* tree,
    int font_id_small,
    int font_id_menu,
    int font_id_body);

/**
 * The same for the chrome's UI faces: `font_ids` is every slot's scene font
 * id, TORIRS_CHROME_FONT_SLOT_COUNT of them as
 * UITreeSceneBridge_EnsureDebugFonts fills it; the entries from
 * TORIRS_CHROME_FONT_GAME_COUNT up are taken (-1: not registered).
 */
void
UITree_DebugOverlaySetUiFontIds(
    struct UITree* tree,
    int const* font_ids);

void
UITree_WalkAdvance(
    struct UITree const* tree,
    int32_t* io_current,
    int32_t* stack,
    int* io_stack_top,
    int stack_max,
    bool current_visible);

void
UITree_SetBehavior(
    struct UITree* tree,
    int32_t idx,
    struct UITreeBehavior const* src);

int32_t
UITree_Push(
    struct UITree* tree,
    int32_t parent_index,
    struct UITreeNodeSpec const* spec);

/** Link an existing unlinked component under parent (-1 = root). */
void
UITree_LinkUnderParent(
    struct UITree* tree,
    int32_t parent_index,
    int32_t child_index);

/** Move child under new parent (-1 = root). Invalid/cyclic moves fail atomically. */
bool
UITree_Reparent(
    struct UITree* tree,
    int32_t child_index,
    int32_t new_parent_index);

void
UITree_ClearSidebarChildren(
    struct UITree* tree,
    int32_t sidebar_idx);

/** Detach every child of `owner_idx` (slot mounts: clear before re-bake). */
void
UITree_ClearChildren(
    struct UITree* tree,
    int32_t owner_idx);

int32_t
UITree_FindChildBySubid(
    struct UITree const* tree,
    int32_t parent_index,
    int parent_component_id,
    int sub_id);

/**
 * A component's child slot as every script op addresses it: the cc_create
 * child of `parent_index` in slot `sub_id`, or -1. Only dynamic children
 * answer, as in the reference, whose one child-slot lookup (deob
 * Statics.method7204) reads `component.children[sub]`, the array cc_create
 * fills; a static subcomponent is never there. cc_find, cc_create's and
 * cc_copy's slots, if_query's refine, cc_setdraggable's area, the entity
 * overlay ops and IF_SCRIPT_TRIGGER's child all go through it.
 * UITree_FindChildBySubid's static fallback is wrong for a script: a rebuild
 * that runs before its init has created the rows (chatbox:59, whose static
 * line boxes 162:60..559 share the row slots' numbers) would write a chat line
 * into a static box and unhide it, and the line stays drawn under the real
 * rows from then on.
 */
int32_t
UITree_FindDynamicChildBySubid(
    struct UITree const* tree,
    int32_t parent_index,
    int sub_id);

int32_t
UITree_CcCreate(
    struct UITree* tree,
    int32_t parent_index,
    int parent_component_id,
    int widget_type,
    int sub_id);

/** CC_COPY: clone the dynamic child at src_sub_id into slot dst_sub_id under the
 *  same parent (replace-in-slot, like UITree_CcCreate). Only the widget's own
 *  payload is cloned — the copy starts with no children. Returns the new node
 *  index, or -1 when the source slot is empty. */
int32_t
UITree_CcCopy(
    struct UITree* tree,
    int32_t parent_index,
    int parent_component_id,
    int src_sub_id,
    int dst_sub_id);

/** CC_DELETE: remove one dynamic child (and its subtree), leaving its siblings
 *  and their sub-ids in place. A static component is refused — see the
 *  implementation. */
void
UITree_CcDelete(
    struct UITree* tree,
    int32_t index);

void
UITree_CcDeleteAll(
    struct UITree* tree,
    int32_t parent_index);

int
UITree_CollectDynamicChildIndices(
    struct UITree const* tree,
    int parent_component_id,
    int start_index,
    int* out_indices,
    int out_cap);

/**
 * Typed runtime mutation API for callers that already hold a component-array
 * index.  These setters own all cache invalidation implied by their property:
 * callers must not write the corresponding UITreeComponent fields and then
 * try to reproduce the dirty/layout bookkeeping themselves.
 *
 * A repeated value is a successful no-op.  False means the index is not a live
 * component, or (where applicable) has the wrong component type.  The
 * corresponding component-id UITree_Apply* entry points below are lookup
 * wrappers around these functions.
 */
/** Mount bookkeeping may suppress a group without changing native hide. */
bool UITree_SetMountHiddenAt(struct UITree* tree, int32_t idx, int hidden);

bool
UITree_SetHideAt(struct UITree* tree, int32_t idx, int hide);

/** Publish one cached CS1 active result as a visual mutation. */
bool
UITree_SetCS1ActiveAt(struct UITree* tree, int32_t idx, int active);

/** Publish one cached CS1 placeholder value as a visual mutation. */
bool
UITree_SetCS1ValueAt(struct UITree* tree, int32_t idx, int value_index, int value);

/** As above for `screen_hidden`: hide the subtree of a title screen that is
 *  not the current one. */
bool
UITree_SetScreenHiddenAt(struct UITree* tree, int32_t idx, int hidden);

/** Set camera-owned visibility of a scripted entity-overlay layer. */
bool
UITree_SetProjectionHiddenAt(struct UITree* tree, int32_t idx, int hidden);

bool
UITree_SetTextAt(struct UITree* tree, int32_t idx, char const* text);

/* ------------------------------------------------------------------ */
/* IF3 text-entry fields (component type 12)                           */
/* ------------------------------------------------------------------ */

/* The hit walk lives in uitree_input.h, which includes this header; naming its
 * host type here rather than including it back keeps the two out of a cycle. */
struct UITreeHost;

/** Hit-stack depth for UITree_InputHitTest. The deepest stack a field sits
 *  under in this cache is the settings dropdown's (panel > list > row > field);
 *  32 is the same headroom the minimenu's own walk takes. */
#define UITREE_INPUT_HIT_STACK_MAX 32

/** Longest line an editable field will hold, including the terminator. The
 *  fields are capped by PIXEL width against their own wrapping width long
 *  before this; it is the buffer bound, not the policy. */
#define UITREE_INPUT_TEXT_MAX 256

/** Is this node an editable field? @see `rs_text.input`. */
int
UITree_IsInputNode(struct UITree const* tree, int c);

/** Capture/resolve a live identity. Zero references and references from another
 * tree, deleted slots, or recycled slots resolve to -1. */
bool UITree_StageDragPickup(struct UITree* tree, int32_t index, int x, int y);
/** Development audit: constructor/typed-mutation state versus published native geometry. */
void UITree_GeometryAuditEnable(struct UITree* tree);
bool UITree_GeometryAuditCheck(struct UITree const* tree, char const* where);

struct UIMinimenuPick;
uint64_t UITree_ActionSignatureAt(struct UITree const* tree, int32_t idx);
void UITree_StampMenuPick(struct UITree const* tree, int32_t idx, struct UIMinimenuPick* pick);
bool UITree_MenuPickCurrent(struct UITree const* tree, struct UIMinimenuPick const* pick);

struct UITreeNodeRef UITree_RefAt(struct UITree const* tree, int32_t index);
int32_t UITree_ResolveRef(struct UITree const* tree, struct UITreeNodeRef ref);

/* Client-thread widget setters. Owner is a nonzero plugin-instance identity.
 * Position is native-parent-local, unscrolled. Reset exposes current native
 * inputs or the most recent remaining owner's edit, without saved snapshots. */
bool UITree_WidgetSetPosition(struct UITree*, struct UITreeNodeRef, uint64_t owner, int x, int y);
/* Owned controls only: place the control's layout box at canvas (x, y) under
 * whatever parent it was created in. Retained -- the parent moving does not move
 * it -- until UITree_WidgetSetPosition states a parent-local position instead.
 * The box is in layout space, so a SCROLLING ancestor still scrolls it, exactly
 * as it scrolls every other child. */
bool UITree_WidgetSetCanvasPosition(struct UITree*, struct UITreeNodeRef, uint64_t owner, int x, int y);
/* Owned controls only: move the control to directly after `sibling` among its
 * parent's children, which is where it draws in the tree's order. The sibling
 * must share the control's parent. Structural, not retained: a restatement is
 * free, and a rebuilt child list is answered by stating it again. */
bool UITree_WidgetMoveAfter(struct UITree*, struct UITreeNodeRef, uint64_t owner,
                            struct UITreeNodeRef sibling);
bool UITree_WidgetSetSize(struct UITree*, struct UITreeNodeRef, uint64_t owner, int w, int h);
bool UITree_WidgetSetHidden(struct UITree*, struct UITreeNodeRef, uint64_t owner, bool hidden);

/* Presentation depth of a widget relative to a named target widget: drawn and
 * hit directly OVER it, directly BEHIND it, or in its place (REPLACE, which
 * inherits the target's native visibility). Retained per owner like the
 * geometry edits: the latest writer wins, NATIVE records "no relation", reset
 * drops it. Numeric values match the plugin contract's ToriRS_WidgetRelation
 * (pinned by the static assert in torirs_plugin_bridge.u.c). */
enum UITreeWidgetRelation
{
    UITREE_WIDGET_RELATION_NATIVE = 0,
    UITREE_WIDGET_RELATION_OVER,
    UITREE_WIDGET_RELATION_BEHIND,
    UITREE_WIDGET_RELATION_REPLACE,
};
enum UITreeWidgetAnchorResult
{
    UITREE_WIDGET_ANCHOR_OK = 0,
    UITREE_WIDGET_ANCHOR_STALE,   /* the widget or the target no longer resolves */
    UITREE_WIDGET_ANCHOR_BLOCKED, /* the widget is another plugin's owned control */
    UITREE_WIDGET_ANCHOR_INVALID, /* self, ancestor/descendant, cycle, bad relation */
    UITREE_WIDGET_ANCHOR_BUDGET,  /* the node's per-owner edit budget is spent */
};
enum UITreeWidgetAnchorResult UITree_WidgetSetAnchor(struct UITree*, struct UITreeNodeRef widget, uint64_t owner,
                                                     struct UITreeNodeRef target, enum UITreeWidgetRelation relation);
/* The effective anchor of `idx`: the latest edit whose target still resolves.
 * Writes the live target index (-1 for NATIVE). */
enum UITreeWidgetRelation UITree_WidgetAnchorAt(struct UITree const*, int32_t idx, int32_t* out_target);
int UITree_WidgetAnchorCount(struct UITree const*);

/* The process-wide monotonic clock behind every retained widget edit: each
 * stated position, size, hidden, outline, art, mask, anchor or projection
 * value takes the next tick, and the highest tick for an aspect is the value
 * the readers see. Exposed so a test can pin that a frame which only restated
 * values already in force moved nothing at all. */
uint64_t UITree_WidgetEditSerial(void);

/* Native re-skin, retained per owner like the other edits. Art applies to a
 * native sprite, graphic or compass (scene id > 0) and only while the native
 * widget shows a graphic of its own; a mask applies to a native minimap,
 * compass or sprite (0 = draw unmasked). Plugin masks always cut where they
 * are transparent. Owned controls take their picture through set_image. */
bool UITree_WidgetSetArt(struct UITree*, struct UITreeNodeRef, uint64_t owner, int scene_id);
bool UITree_WidgetSetMask(struct UITree*, struct UITreeNodeRef, uint64_t owner, int scene_id);
/* Effective skin of `idx`: bit 1 art, bit 2 mask; outputs written when set. */
int UITree_WidgetSkinAt(struct UITree const*, int32_t idx, int* out_art_scene_id, int* out_mask_scene_id);
/* Drop every retained art/mask edit naming `scene_id` (a released plugin image). */
int UITree_WidgetClearSkin(struct UITree*, int scene_id);
bool UITree_WidgetSetProjectionHeight(struct UITree*,struct UITreeNodeRef,uint64_t owner,int height);
int UITree_WidgetProjectionHeight(struct UITree const*,int32_t node);
bool UITree_WidgetSetTextOutline(struct UITree*,struct UITreeNodeRef,uint64_t owner,bool outline);
/* Retained edits on a NATIVE text node's string and colour (RuneLite's
 * setText / setTextColor on a game widget), owner-scoped like set_hidden: the
 * newest owner's edit is drawn, the node's own text and colour are untouched,
 * and UITree_WidgetReset / ResetOwner drops the edit so the native value shows
 * again. The game writing a NEW string (UITree_SetTextAt) or colour
 * (UITree_SetColourAt) drops that aspect's edits, as does a dynamic child's
 * delete-and-recreate (RuneLite's order: the script's write wins until the
 * plugin writes again). An owned control takes its text through set_text
 * instead (false).
 * The string is copied; it must not exceed UITREE_WIDGET_NATIVE_TEXT_MAX. */
#define UITREE_WIDGET_NATIVE_TEXT_MAX 4096
bool UITree_WidgetSetNativeText(struct UITree*,struct UITreeNodeRef,uint64_t owner,char const* text);
bool UITree_WidgetSetNativeTextColor(struct UITree*,struct UITreeNodeRef,uint64_t owner,int rgb);
/* The winning native text edits of `idx`: bit 1 text (*out_text set), bit 2
 * colour (*out_rgb set); 0 when no owner edits either. */
int UITree_WidgetNativeTextAt(struct UITree const*,int32_t idx,char const** out_text,int* out_rgb);
/* Retained re-lay of a NATIVE item cell (RuneLite's setItemId /
 * setItemQuantity on a game widget: the bank tab's laid-out slots), and a
 * native node's transparency (setOpacity). Unlike the text edits these are
 * WRITTEN THROUGH -- the node's obj (and scene id, -1 while the icon loads)
 * or transparency becomes the plugin's, so every reader of the cell agrees
 * -- and the game's own value is kept beside the edit: UITree_WidgetReset /
 * ResetOwner put the next newest owner's value back, or the game's once no
 * edit is left. The game writing the cell itself (UITree_SetObjectAt /
 * UITree_SetTransparencyAt: a script's cc_setobject, cc_settrans, an
 * IF_SETOBJECT) or a dynamic child's delete-and-recreate DROPS the edit,
 * RuneLite's order. A cell is a native RS_GRAPHIC or CC_OBJ node (false for
 * any other, or an owned control); an obj below 0 clears it. A restatement
 * already in force writes nothing. `num_mode` is the count rule the cell
 * draws with while the edit holds (item_num_mode: 0 stackable-only, 1 always,
 * 2 never; RuneLite's setItemQuantityMode), -1 the game's own. */
bool UITree_WidgetSetNativeObject(struct UITree*,struct UITreeNodeRef,uint64_t owner,
                                  int obj_id,int obj_count,int scene_id,int num_mode);
bool UITree_WidgetSetNativeTransparency(struct UITree*,struct UITreeNodeRef,uint64_t owner,int transparency);
/* The same for a native node's OWN hide (RuneLite's setHidden on a game
 * widget, which can show a node the game hid -- unlike the presentation hide
 * of UITree_WidgetSetHidden, which only ever adds hiding). The game's own
 * hide write (UITree_SetHideAt) drops it. */
bool UITree_WidgetSetNativeHidden(struct UITree*,struct UITreeNodeRef,uint64_t owner,bool hidden);
bool UITree_WidgetReset(struct UITree*, struct UITreeNodeRef, uint64_t owner);
void UITree_WidgetResetOwner(struct UITree*, uint64_t owner);
int32_t UITree_WidgetCreateText(struct UITree*, struct UITreeNodeRef parent, uint64_t owner,
                               char const* key, int font_id);
/* Arm one of an owned control's menu operations. `op` is 1-based and numbered
 * as the cache numbers a component's, so it indexes UITreeMenuOptions::ops --
 * the same slots a native component's op strings live in, which is what lets a
 * plugin cover offer every row the component it hides offered. An empty label
 * clears that one slot and leaves the others armed; `serial` is the owner's
 * current listener registration and is zero only once no slot is left. */
bool UITree_WidgetSetOperation(struct UITree*,struct UITreeNodeRef,uint64_t owner,uint64_t serial,int op,char const* label);
/* Owned image control: a plugin-owned RS_GRAPHIC child, keyed like owned text.
 * SetGraphic installs a scene sprite and the node's requested size in one
 * step; ClearGraphic blanks every plugin-owned graphic still showing a scene id
 * whose pixels were released, so a freed slot is never drawn again. */
int32_t UITree_WidgetCreateGraphic(struct UITree*, struct UITreeNodeRef parent, uint64_t owner, char const* key);
/* Owned RECTANGLE and MODEL controls, keyed and capped like the graphic. A
 * model control draws nothing until a scene model is bound to it. */
int32_t UITree_WidgetCreateRect(struct UITree*, struct UITreeNodeRef parent, uint64_t owner, char const* key);
int32_t UITree_WidgetCreateModel(struct UITree*, struct UITreeNodeRef parent, uint64_t owner, char const* key);
bool UITree_WidgetSetGraphic(struct UITree*,struct UITreeNodeRef,uint64_t owner,int scene_id,int width,int height);
int UITree_WidgetClearGraphic(struct UITree*, int scene_id);
bool UITree_WidgetSetTransparency(struct UITree*,struct UITreeNodeRef,uint64_t owner,int transparency);
bool UITree_WidgetRemove(struct UITree*, struct UITreeNodeRef, uint64_t owner);

/* The merged geometry override the layout applies: every owner's retained
 * position/size edits, latest serial winning. Bit 1 position, bit 2 size. */
int UITree_WidgetPositionOverride(struct UITree const*, int32_t, struct UITreeElemPosition*);
/* The same, read through ONE owner's retained edits only. What a question
 * about a particular plugin's moves -- did the frame provider place this
 * widget? -- asks, so another plugin's nudge is never mistaken for its own. */
int UITree_WidgetPositionOverrideByOwner(struct UITree const*, int32_t, uint64_t owner,
                                         struct UITreeElemPosition*);

/** Current live focus component ID, or -1. Never transfers across node reuse. */
int
UITree_InputFocusId(struct UITree const* tree);

/*
 * The "Please wait..." latch.
 *
 * Clicking a resume-pausebutton sends the click and then blocks: the reference
 * replaces THAT component's text with "Please wait..." until the server's
 * answer -- the next dialogue page, or the close -- lands. It is a draw-time
 * substitution on one node, not a write to the component's text, so the page
 * the server sent is still there underneath and comes back if the latch is
 * dropped without a remount.
 *
 * Reference: class545.field6272, read by the widget draw (class163) and
 * cleared by if_opentop / if_opensub / if_closesub / close-modal.
 */

/** The node index the latch names, or -1. Stale when its node was reclaimed. */
int32_t
UITree_PausePendingIndex(struct UITree const* tree);

/** Latch `com_id` (-1 clears). Marks the affected nodes for redraw. */
void
UITree_SetPausePending(struct UITree* tree, int com_id);

/** Nonzero while a pausebutton answer is outstanding. */
int
UITree_PausePendingActive(struct UITree const* tree);

/**
 * Give the caret to `com_id`, or drop it with -1. Returns the id that LOST the
 * caret (-1 if none), which is the node whose `on_input_focus_changed` the
 * caller still owes a dispatch to.
 *
 * The caret lands at the end of whatever text the field already holds, which is
 * what clicking a name already in the box has to do to let you correct it.
 */
int
UITree_InputSetFocusId(struct UITree* tree, int com_id);

/** The topmost editable field under (x, y), or -1. */
int
UITree_InputHitTest(
    struct UITree* tree,
    struct UITreeHost const* host,
    int x,
    int y);

bool
UITree_SetGraphicAt(
    struct UITree* tree,
    int32_t idx,
    int scene_id,
    int atlas_index);

bool
UITree_SetColourAt(struct UITree* tree, int32_t idx, int colour);

bool
UITree_SetFillColourAt(struct UITree* tree, int32_t idx, int colour);

/** Set the component's 0..255 transparency value (0 is opaque). */
bool
UITree_SetTransparencyAt(struct UITree* tree, int32_t idx, int transparency);

/** Set the resolved scene-font id used by the builtin minimenu expansion. */
bool
UITree_SetMinimenuFontAt(struct UITree* tree, int32_t idx, int font_id);

/** Set a RS_ARC widget's 65536-per-turn start and end angles. */
bool
UITree_SetArcAnglesAt(struct UITree* tree, int32_t idx, int arc_start, int arc_end);

/** Replace the scene model drawn by a RS_MODEL widget. */
bool
UITree_SetModelAt(struct UITree* tree, int32_t idx, int model_id);

/**
 * Set all fields written by IF/CC_SETMODELANGLE in one paint mutation.  A
 * non-positive zoom preserves the current zoom, matching the opcode contract.
 */
bool
UITree_SetModelPoseAt(
    struct UITree* tree,
    int32_t idx,
    int x_offset,
    int y_offset,
    int x_angle,
    int y_angle,
    int z_angle,
    int zoom);

bool
UITree_SetPositionAt(struct UITree* tree, int32_t idx, int x, int y);

/** Replace a node's complete explicit XY box in one geometry mutation. */
bool
UITree_SetXYBoxAt(
    struct UITree* tree,
    int32_t idx,
    int x,
    int y,
    int width,
    int height);

bool
UITree_SetSizeAt(struct UITree* tree, int32_t idx, int width, int height);

bool
UITree_SetPositionModesAt(
    struct UITree* tree,
    int32_t idx,
    int x,
    int y,
    int x_mode,
    int y_mode);

bool
UITree_SetSizeModesAt(
    struct UITree* tree,
    int32_t idx,
    int width,
    int height,
    int width_mode,
    int height_mode);

bool
UITree_SetScrollSizeAt(
    struct UITree* tree,
    int32_t idx,
    int scroll_width,
    int scroll_height);

bool
UITree_SetScrollPosAt(struct UITree* tree, int32_t idx, int scroll_x, int scroll_y);

bool
UITree_ApplyHide(
    struct UITree* tree,
    int component_id,
    int hide);

/**
 * Write one entry of a component's runtime param table, replacing any entry
 * already under `param_id`. False when the component is not in the tree or the
 * table could not grow. `str` NULL stores `value` as an int param; otherwise the
 * string is copied and `value` is ignored.
 */
bool
UITree_ApplyComponentParam(
    struct UITree* tree,
    int component_id,
    int param_id,
    int value,
    char const* str);

/**
 * Read one int entry back. False when the component is not in the tree, has no
 * entry under `param_id`, or that entry holds a string — the caller answers that
 * with the ParamType default, which is what a script's `= -1` guard is testing
 * for.
 */
bool
UITree_ComponentParamGet(
    struct UITree const* tree,
    int component_id,
    int param_id,
    int* out_value);

/**
 * Read one string entry back, or NULL when there is no string entry under
 * `param_id`. The result is owned by the component and dies with it.
 */
char const*
UITree_ComponentParamGetStr(
    struct UITree const* tree,
    int component_id,
    int param_id);

bool
UITree_ApplyClickMask(
    struct UITree* tree,
    int component_id,
    int32_t click_mask);

bool
UITree_ApplyText(
    struct UITree* tree,
    int component_id,
    char const* text);

bool
UITree_ApplyGraphic(
    struct UITree* tree,
    int component_id,
    int scene_id,
    int atlas_index);

bool
UITree_ApplyColour(
    struct UITree* tree,
    int component_id,
    int colour);

bool
UITree_ApplyFillColour(
    struct UITree* tree,
    int component_id,
    int colour);

bool
UITree_ApplyPosition(
    struct UITree* tree,
    int component_id,
    int x,
    int y);

bool
UITree_ApplySize(
    struct UITree* tree,
    int component_id,
    int width,
    int height);

bool
UITree_ApplyPositionModes(
    struct UITree* tree,
    int component_id,
    int x,
    int y,
    int x_mode,
    int y_mode);

bool
UITree_ApplySizeModes(
    struct UITree* tree,
    int component_id,
    int width,
    int height,
    int width_mode,
    int height_mode);

bool
UITree_ApplyGraphicTiled(
    struct UITree* tree,
    int component_id,
    int tiled);

bool
UITree_ApplyGraphicOutline(
    struct UITree* tree,
    int component_id,
    int outline);

bool
UITree_ApplyGraphicShadow(
    struct UITree* tree,
    int component_id,
    int shadow_colour);

/** IF/CC_SET2DANGLE: rotate a graphic about its own centre, 65536 per turn. */
bool
UITree_ApplyGraphic2DAngle(
    struct UITree* tree,
    int component_id,
    int angle_r2pi65536);

bool
UITree_ApplyScrollSize(
    struct UITree* tree,
    int component_id,
    int scroll_width,
    int scroll_height);

bool
UITree_ApplyScrollPos(
    struct UITree* tree,
    int component_id,
    int scroll_x,
    int scroll_y);

/* num_mode is the SETOBJECT opcode variant's count-text rule: 0 = draw when
 * stackable (plain SETOBJECT, and the zero-init default for cells filled
 * outside CS2), 1 = always (_ALWAYS_NUM), 2 = never (_NONUM). */
bool UITree_SetObjectAt(struct UITree* tree, int32_t idx, int obj_id, int obj_count,
                        int scene_id, int atlas_index, int num_mode);
bool UITree_SwapObjectStateAt(struct UITree* tree, int32_t a, int32_t b);

bool
UITree_ApplyObject(
    struct UITree* tree,
    int component_id,
    int obj_id,
    int obj_count,
    int scene_id,
    int atlas_index,
    int num_mode);

bool
UITree_ApplyModel(
    struct UITree* tree,
    int component_id,
    int model_id);

bool
UITree_ApplyModelTransparent(
    struct UITree* tree,
    int component_id,
    int transparent);

bool
UITree_ApplyModelAngle(
    struct UITree* tree,
    int component_id,
    int xan,
    int yan,
    int zoom);

/** Set a MODEL widget's 2D offsets (reference modelOffsetX/Y). Part of an
 * objtype's own presentation rather than a widget property: an obj icon is
 * composed from zoom2d, the three angles AND xof2d/yof2d, and dropping the
 * offsets leaves off-centre models — `arrow_shaft` carries yof2d -29 and
 * projects clean out of its cell without it. */
bool
UITree_ApplyModelOffset(
    struct UITree* tree,
    int component_id,
    int x_offset,
    int y_offset);

bool
UITree_ApplyModelRotateSpeed(
    struct UITree* tree,
    int component_id,
    int x_speed,
    int y_speed);

/** Set a MODEL widget's animation sequence (reference IF_SETANIM / modelAnim);
 * -1 clears it. Restarts playback only when the sequence actually changes —
 * re-applying the one already running must not reset the frame counters. */
struct UITreeModelRenderCache* UITree_ModelRenderCacheMut(struct UITree* tree, int component);
bool UITree_SetModelAnimationAt(struct UITree* tree, int32_t idx, int sequence,
                                int frame, int cycle, int hold);
bool UITree_SetModelAnimationCursorAt(struct UITree* tree, int32_t idx, int frame, int cycle);
bool UITree_SetButtonTypeAt(struct UITree* tree, int32_t idx, int button_type);

enum UITreeNativeIntField
{
    UITREE_NATIVE_IF3, UITREE_NATIVE_HFLIP, UITREE_NATIVE_VFLIP,
    UITREE_NATIVE_LINE_WIDTH, UITREE_NATIVE_LINE_DIRECTION,
    UITREE_NATIVE_NO_CLICK_THROUGH, UITREE_NATIVE_DRAG_DEAD_ZONE,
    UITREE_NATIVE_DRAG_DEAD_TIME, UITREE_NATIVE_DRAG_BEHAVIOR,
    UITREE_NATIVE_MODEL_ORTHOG, UITREE_NATIVE_TRANS_BOTTOM,
    UITREE_NATIVE_INPUT_WRAP_WIDTH, UITREE_NATIVE_FILL, UITREE_NATIVE_GRAPHIC_ACTIVE
};
bool UITree_SetNativeIntAt(struct UITree* tree, int32_t idx, enum UITreeNativeIntField field, int value);
bool UITree_SetDragAreaAt(struct UITree* tree, int32_t idx, int enabled, int uid, int child);
bool UITree_SetInputCaretAt(struct UITree* tree, int32_t idx, int caret);
bool UITree_SetInventorySourceAt(struct UITree* tree, int32_t idx, int source_id);

bool
UITree_ApplyModelAnim(
    struct UITree* tree,
    int component_id,
    int anim_seq_id);

bool
UITree_ApplyTextFont(
    struct UITree* tree,
    int component_id,
    int font_id);

bool UITree_SetTextAlignAt(struct UITree*, int32_t index, int horizontal, int vertical, int line_height);

bool
UITree_ApplyTextAlign(
    struct UITree* tree,
    int component_id,
    int h_align,
    int v_align,
    int line_height);

bool
UITree_ApplyTextShadow(
    struct UITree* tree,
    int component_id,
    int shadowed);

bool
UITree_ApplyTargetPriority(
    struct UITree* tree,
    int component_id,
    int priority);

bool
UITree_ApplyForceLeftClick(
    struct UITree* tree,
    int component_id,
    int enabled);

bool
UITree_ClearOpSubmenu(
    struct UITree* tree,
    int component_id,
    int op_index);

/** str_mask bit i marks arg position i as a string; strs[0..str_argc) are the
 * string values in position order. Pass 0/NULL/0 for int-only hooks. */
bool
UITree_ApplyRuntimeHook(
    struct UITree* tree,
    int component_id,
    struct UITreeRuntimeScriptHook* slot,
    int script_id,
    int const* argv,
    int argc,
    uint64_t str_mask,
    char const* const* strs,
    int str_argc);

/* CC/IF_SETOPBASE: `len` bytes of `text` (a CS2VM2_Str's text and len). The
 * C-string form measures; a caller that holds a length uses the Len form. */
bool
UITree_ApplyOpBaseLen(
    struct UITree* tree,
    int component_id,
    char const* text,
    size_t len);

bool
UITree_ApplyOpBase(
    struct UITree* tree,
    int component_id,
    char const* text);

bool
UITree_ApplyTargetVerbLen(
    struct UITree* tree,
    int component_id,
    char const* text,
    size_t len);

bool
UITree_ApplyTargetVerb(
    struct UITree* tree,
    int component_id,
    char const* text);

/**
 * CC/IF_SETOPKEY and the SETOPTKEY variants. op_index is 1..10, where 10 is the
 * typed-key slot. pair_count == 0, or a negative first key_char, clears the
 * slot. Returns false when the component or op_index is out of range.
 */
bool
UITree_ApplyOpKey(
    struct UITree* tree,
    int component_id,
    int op_index,
    int const* key_mods,
    int const* key_codes,
    int pair_count);

/** CC/IF_SETOPKEYRATE and the OPT variants. enabled mirrors tick_rate != 0. */
bool
UITree_ApplyOpKeyRate(
    struct UITree* tree,
    int component_id,
    int op_index,
    int rate,
    int enabled);

/** CC/IF_SETOPKEYIGNOREHELD and the OPT variants. */
bool
UITree_ApplyOpKeyIgnoreHeld(
    struct UITree* tree,
    int component_id,
    int op_index);

int
UITree_GetLayoutWidth(
    struct UITree const* tree,
    int component_id);

int
UITree_GetLayoutHeight(
    struct UITree const* tree,
    int component_id);

/** Parent-relative X for CC_GETX / IF_GETX (interfacex UITreeX_GetPosX). */
int
UITree_GetRelativeX(
    struct UITree const* tree,
    int component_id);

/** Parent-relative Y for CC_GETY / IF_GETY (interfacex UITreeX_GetPosY). */
int
UITree_GetRelativeY(
    struct UITree const* tree,
    int component_id);

/** Client.ts hide: only hide nodes are gated on hover id match. */
bool
UITree_ComponentVisibleById(
    struct UITree const* tree,
    int component,
    int hovered_component_id);

/**
 * True when NO paint or input walk can reach this child, whatever the frame's
 * hovered id or host state: freed; screen, projection, widget, frame or mount
 * hidden; a native hide; or an IF3 script hide (an IF1 script hide is
 * hover-gated -- UITree_ComponentVisibleById -- and stays reachable). This is
 * the intersection of the walks' own rejections, so a child it excludes is one
 * every walk would have entered and rejected on these same flags.
 */
static inline bool
UITree_ChildHiddenForWalks(struct UITree const* tree, int c)
{
    return UITree_CompFreed(tree, c) || UITree_CompScreenHidden(tree, c) || UITree_CompProjectionHidden(tree, c) || UITree_CompWidgetHidden(tree, c) ||
           UITree_CompMountHidden(tree, c) || UITree_CompNativeHide(tree, c) ||
           (UITree_CompHide(tree, c) && UITree_CompIf3(tree, c));
}

/**
 * The reachable children of `parent`, in sibling order (UITreeComponent::
 * visible_children), built on first use after a change. Iterate by re-reading
 * the parent's array and count each step rather than holding the pointer: a
 * host callback made from inside a walk may append to the container.
 */
int32_t const*
UITree_VisibleChildren(struct UITree const* tree, int32_t parent, int32_t* out_count);

bool
UITree_ComponentHoveredByIds(
    int component_id,
    struct UITreeHoverIds const* hover_ids);

bool
UITree_ComponentVisibleByHoverIds(
    struct UITree const* tree,
    int component,
    struct UITreeHoverIds const* hover_ids);

bool
UITree_ComponentIsClickable(struct UITree const* tree, int component);

bool
UITree_ComponentHasMenuOptions(
    struct UITree const* tree,
    int component);

bool
UITree_TypeIsAlwaysDirtyFrame(enum UITreeComponentType type);

/** InterfaceParent mount table (TS WidgetManager.interfaceParents). */
int
UITree_InterfaceParentFind(
    struct UITree const* tree,
    int container_uid);

int
UITree_InterfaceParentSet(
    struct UITree* tree,
    int container_uid,
    int group_id,
    int type);

void
UITree_InterfaceParentClear(
    struct UITree* tree,
    int container_uid);

/** Install (or with NULL remove) the mount listener. @see UITree::mount_listener. */
void
UITree_SetMountListener(
    struct UITree* tree,
    void (*listener)(void* user, int group_id, int open),
    void* user);

/** The toplevel group is now `group_id` (IF_OPENTOP): announces the previous
 *  toplevel closed and this one open. Re-announcing the same group is silent. */
void
UITree_MountNotifyRoot(
    struct UITree* tree,
    int group_id);

int
UITree_InterfaceParentIsMountedGroup(
    struct UITree const* tree,
    int group_id);

/**
 * Reclaim every root of interface `group_id` (and its subtree).
 *
 * Used when closing or replacing a mount in `chatbox:chatmodal`: dialogue
 * packs (chat_left / chat_right / chatmenu / …) must not linger as hidden
 * nodes, or the next IF_SETTEXT can update a shadowed copy while a remount
 * reuses the bake and draws a previous conversation's string. Inventory
 * panels keep the hide-and-reuse path; only chatmodal calls this.
 *
 * Same root selection as the hide-on-close loop: a node whose parent is also
 * in `group_id` is pack-internal and is reclaimed with its ancestor.
 *
 * Sub-interfaces mounted inside the group go with it, records and all: their
 * nodes are part of the subtree being freed, and the `interface_parents`
 * entries naming them are dropped in the same cascade the server's
 * ToriRSServer_IfStateCloseSub runs. A record kept past its container still
 * answers UITree_InterfaceParentIsMountedGroup, which is what the spillover
 * sweep asks before it hides an unmounted pack.
 */
void
UITree_ReclaimInterfaceGroup(
    struct UITree* tree,
    int group_id);

/**
 * Mount type of `child` when it is the root of a sub-interface mounted under
 * `container_uid` (0 modal, 1 overlay, 3 tab/sidemodal — IF_OPENSUB's own
 * argument), or -1 when it is an ordinary child.
 *
 * The distinction remains load-bearing for draw/layout behavior and world
 * input: a modal blocks the scene across its clipped mount-host rectangle,
 * while overlay/tab mounts remain transparent unless they declare
 * noClickThrough themselves.
 */
int
UITree_ChildMountType(
    struct UITree const* tree,
    int container_uid,
    int child);

/** 1 if anything is mounted on this container at all.
 *
 * Answers the per-child UITree_ChildMountType question once for the whole
 * child list: the emit walk asks it for every child of every node on both the
 * draw and the drag pass, and all but a handful of containers hold no mount. */
int
UITree_ContainerHasMounts(
    struct UITree const* tree,
    int container_uid);

/** Set or clear a component's `drag_active`, keeping `drag_active_nodes` in step.
 *
 * `idx` must name a live component. Idempotent: setting an already-set flag (or
 * clearing an already-clear one) does not move the count. */
void
UITree_SetComponentDragActive(
    struct UITree* tree,
    int32_t idx,
    int active);

/** 1 if any live node is mid-drag.
 *
 * The emit walk's second pass exists only to redraw deferred drag subtrees on
 * top of everything else, so with nothing being dragged it is a whole-tree
 * descent that emits nothing. */
static inline int
UITree_HasActiveDrag(struct UITree const* tree)
{
    assert(tree);
    return tree->drag_active_nodes > 0;
}

/** 1 if any live node carries CS1 (if1) behavior scripts.
 *
 * The CS1 evaluation pass runs on every 20ms tick and its first act is to scan
 * the whole tree for nodes to evaluate. An if3/CS2 tree has none at all, and at
 * a few thousand nodes of ~1.7 KB each that scan is pure memory traffic. */
static inline int
UITree_HasCS1Scripts(struct UITree const* tree)
{
    assert(tree);
    return tree->cs1_script_nodes > 0;
}

/** 1 if a top-level root should be shown/hovered/clicked; 0 for an unplaced
 *  orphan interface group (auto-mounted for CS2 property access, not displayed). */
int
UITree_RootIsDisplayable(
    struct UITree const* tree,
    int32_t root);

/** click_mask bits 17–19. */
static inline int
UITree_ClickMaskDragDepth(int32_t click_mask)
{
    return (click_mask >> UITREE_FLAG_DRAG_DEPTH_SHIFT) & UITREE_FLAG_DRAG_DEPTH_MASK;
}

/**
 * Node index of src's drag render area (clamp + script coordinate space), or
 * -1 when the widget drags freely. cc_setdraggable(parentUid, childIndex) is
 * resolved eagerly by the CS2 host to the child's component_id (child_index
 * left -1). Lazy form (uid=parent, child_index>=0) still resolves
 * parent.children[childIndex] and falls back to the parent if missing.
 */
int32_t
UITree_ResolveDragRenderArea(
    struct UITree const* tree,
    int src);

/** True if widget can start a drag (TS isWidgetDraggable). */
int
UITree_ComponentIsDraggable(struct UITree const* tree, int c);

/** True if node is a valid drop target (FLAG_DRAG_ON or drag/op handlers). */
int
UITree_ComponentIsDropTarget(struct UITree const* tree, int c);

/**
 * Hit-test for drop under (px,py), excluding exclude_component_id.
 * Visits InterfaceParent mounts after normal children (draw/hit order).
 * Returns component_id or -1.
 */
int
UITree_FindDropTarget(
    struct UITree const* tree,
    int px,
    int py,
    int exclude_component_id);

/** Exact-node form used by retained drag gestures. Returns the node index and
 * optionally its component id, or -1 when no drop target is painted there. */
int32_t
UITree_FindDropTargetNode(
    struct UITree const* tree,
    int px,
    int py,
    int exclude_component_id,
    int* out_component_id);

/* As UITree_FindDropTargetNode, and a node the host's IF_SETEVENTS table arms
 * with the drag-target bit (20) counts as a drop target too -- the server's
 * word, which the tree's own nodes do not carry. */
int32_t
UITree_FindDropTargetNodeHost(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py,
    int exclude_component_id,
    int* out_component_id);

/**
 * Put `nodes` (live slot indices) into the order the reference's interface
 * walk reaches them: depth-first pre-order, a parent before its children,
 * siblings in their `first_child`/`next_sibling` order (static components by
 * index, then cc-created children, then a mounted sub-interface -- the order
 * the walk draws them in too).
 *
 * The reference queues every onTimer from that walk and runs the queue in
 * order (class415.method9488 queues `onTimer` before recursing into the
 * static, cc and sub-interface children), so a timer lower in the walk sees
 * what the earlier ones wrote this cycle. Costs the ancestor chains of the
 * nodes given and one sibling run per comparison -- never the whole tree.
 */
void
UITree_SortNodesPreorder(
    struct UITree const* tree,
    int32_t* nodes,
    int count);

/**
 * The timer set in walk order (UITree_SortNodesPreorder), for the onTimer
 * pass. Sorted only when the set or the links under it changed since the last
 * call; a steady frame pays one flag test. The array is the tree's and is
 * valid until the next mutation.
 */
int
UITree_TimerWalkOrder(
    struct UITree* tree,
    int32_t const** out_nodes);

/** Cache/script hide check, including InterfaceParent mount containers. */
int
UITree_ComponentOrAncestorHidden(
    struct UITree const* tree,
    int component_id);

/** Display/input hide check, also including plugin-frame suppression. */
int
UITree_ComponentOrAncestorDisplayHidden(
    struct UITree const* tree,
    int component_id);

/**
 * The node-index form of ComponentOrAncestorDisplayHidden.
 *
 * Input gestures keep node indices while they are active, and a revconfig
 * builtin may have no component id at all.  Those callers must still observe
 * plugin-frame suppression as a true display:none subtree rather than
 * continuing a press/drag against an element which is no longer painted.
 */
int
UITree_NodeOrAncestorDisplayHidden(
    struct UITree const* tree,
    int32_t node_index);

/**
 * The same query with the PLUGIN LAYER's own suppression excused.
 *
 * `ignore_plugin_hidden` drops the layer's presentation hides from the fence,
 * and exists for the callers that are not a click on pixels: a synthesised
 * button press names a component, not a place on the screen, so a region the
 * arranger is simply not showing right now is not a reason to refuse it --
 * while a hide the cache or a script authored still is. Every other flag
 * (behavior.hide, screen, projection, and an orphaned root) fences as before.
 *
 * The layer's hide is `widget_hidden`, which the widget API's set_hidden
 * writes and which is therefore what Porcelain's `hide` verb reaches: a plugin
 * that COVERS a native control must still be able to ask about the control
 * underneath it.
 */
int
UITree_NodeOrAncestorDisplayHiddenEx(
    struct UITree const* tree,
    int32_t node_index,
    int ignore_plugin_hidden);

/**
 * UITree_NodeOrAncestorDisplayHiddenEx, and the node that hid it with the
 * flag that did (`hide`, `mount_hidden`, `widget_hidden`, `screen_hidden`,
 * `projection_hidden`, `an undisplayed root`); -1 and NULL when nothing did.
 * For a refusal's sentence: "display-hidden" alone does not say which
 * ancestor to look at.
 */
int
UITree_NodeOrAncestorDisplayHiddenWhy(
    struct UITree const* tree,
    int32_t node_index,
    int ignore_plugin_hidden,
    int32_t* out_node,
    char const** out_flag);

/**
 * FNV-1a 64 of a text node's current string, as a CHANGE token.
 *
 * Zero for a node that is not RS_TEXT, so "this node carries no text" and
 * "this node carries the empty string" (the FNV offset basis) are distinct
 * answers. Callers that want to notice a caption being rewritten under them --
 * the plugin state pass, the owned-widget trace -- compare this and never
 * decode it.
 */
uint64_t
UITree_NodeTextHash(
    struct UITree const* tree,
    int32_t node_index);

/** Resync timer/key/wheel/resize/sub_change set membership from current hooks.
 *  Call after writing hook slots outside UITree_ApplyRuntimeHook (tests, etc.). */
void
UITree_SyncHookMembership(
    struct UITree* tree,
    int32_t idx);

/** Free runtime_hooks at idx and drop the node from every hook live set. */
void
UITree_FreeHooksAt(
    struct UITree* tree,
    int32_t idx);

/** Live nodes whose component_id high half equals group_id, or NULL if none. */
struct UITreeNodeSet const*
UITree_GroupNodes(
    struct UITree const* tree,
    int group_id);

/**
 * The tree's close counter when group_id was last closed, 0 if never.
 *
 * A close unloads the group (the reference's closeInterface(.., true) drops
 * its IfType list), so per-component state a packet set before it -- an
 * IF_SETMODEL's model, a chathead -- must not come back when the group is
 * opened again. A store that keeps such state records tree->group_close_serial
 * when it is set and forgets the entry once this is larger.
 */
uint32_t
UITree_GroupCloseSerial(
    struct UITree const* tree,
    int group_id);

/** True when the tree holds at least one live node in group_id. */
int
UITree_GroupPresent(
    struct UITree const* tree,
    int group_id);

/*
 * Whole-tree scan meter.
 *
 * A LOOKUP that walks every node is affordable once; it is not affordable
 * asked again every frame for an answer that did not change. That shape --
 * an uncached miss behind a per-widget question -- ran the Stone Drawer at
 * 68 ms a frame on the Moto X (UITree_FrameSlotMemberNode, 2026-09-21), and
 * nothing measured it: the desktop paid 1 ms and looked fine.
 *
 * So every whole-tree lookup loop reports itself here (UITREE_SCAN_METER at
 * the loop, and tools/tree_walk_audit.py refuses an unreported one), and the
 * frame loop asks at the end of each frame whether STEADY frames -- ones on
 * which the tree's topology, ids and slot stamps did not move -- are walking the
 * tree more than UITREE_SCAN_METER_STEADY_WALKS times each, averaged over the
 * last UITREE_SCAN_METER_WINDOW of them. A steady frame has nothing new to
 * find; a lookup that walks on it is re-deriving an answer it already had,
 * and the cost of that grows with the tree and the number of callers. The
 * average is what separates that from a one-off: the frame after a rebuild
 * re-derives legitimately once, a per-widget miss does it every frame. 128
 * frames is ~2.5 s at the 50 fps pacer; a burst of honest one-off walks
 * (an image release walks twice) averages out, a per-frame repeat cannot.
 */
#define UITREE_SCAN_METER_STEADY_WALKS 2
#define UITREE_SCAN_METER_WINDOW 128
#define UITREE_SCAN_METER_SITES_MAX 32

/* Armed: the meter counts. The frame loop arms it where its verdict is used
 * -- a debug build (the assert), TORIRS_SCAN_METER_STRICT (the abort), or
 * telemetry's scan_meter source (the uitree: line) -- and disarms it
 * otherwise, when a walk costs one load and a branch (MainTrace_ScanMeterCheck).
 * Armed until told: a host without that loop (a test, a tool) meters. */
extern int g_uitree_scan_meter_armed;

#define UITREE_SCAN_METER(tree)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( g_uitree_scan_meter_armed )                                                            \
            UITree_ScanMeterCount((tree), __func__);                                               \
    } while( 0 )

struct UITreeScanMeterSite
{
    char const* site;
    uint32_t scans;
    uint64_t nodes;
};

struct UITreeScanMeterReport
{
    /** Nodes walked by metered scans this frame, and how many scans. */
    uint64_t nodes;
    uint32_t scans;
    uint32_t component_count;
    /** 1 when the tree's topology and stamps did not move since last frame. */
    int steady;
    /** Mean whole-tree walks per steady frame over the window, once it has
     *  filled; 0 before. */
    double window_walks;
    /** The heaviest site over the current window (by nodes), or NULL. */
    struct UITreeScanMeterSite top;
};

/** Record one whole-tree walk of `tree` by `site` (a string literal). */
void
UITree_ScanMeterCount(
    struct UITree const* tree,
    char const* site);

/** Record a walk of `nodes` nodes that is not the whole tree -- a subtree, an
 *  interface pack, an enum -- by `site`. Same verdict, same units. */
void
UITree_ScanMeterCountNodes(
    char const* site,
    uint64_t nodes);

#define UITREE_SCAN_METER_NODES(nodes)                                                             \
    do                                                                                             \
    {                                                                                              \
        if( g_uitree_scan_meter_armed )                                                            \
            UITree_ScanMeterCountNodes(__func__, (uint64_t)(nodes));                               \
    } while( 0 )

/**
 * Close the frame: fill `out`, reset the per-frame counts, and answer 1 when
 * the last UITREE_SCAN_METER_WINDOW steady frames averaged more than
 * UITREE_SCAN_METER_STEADY_WALKS whole-tree walks each -- the failure this
 * meter exists for.
 */
/** This frame's per-site rows so far (valid until UITree_ScanMeterEndFrame). */
struct UITreeScanMeterSite const*
UITree_ScanMeterFrameSites(int* out_count);

int
UITree_ScanMeterEndFrame(
    struct UITree const* tree,
    struct UITreeScanMeterReport* out);

#ifdef UITREE_NODE_SET_VERIFY
/** Brute-force check that every live set matches a full-array scan. */
void UITree_VerifyLiveSets(struct UITree const* tree);
#endif

#endif
