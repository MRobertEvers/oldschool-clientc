#ifndef SRC_RS_MINIMENU_BUILD_H
#define SRC_RS_MINIMENU_BUILD_H

#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "features/features.h"
#include "inv/inv_manager.h"
#include "revconfig/revconfig.h"
#include "ui/uitree.h"
#include "ui/uitree_host.h"
#include "ui/uitree_minimenu.h"

#include <stdbool.h>

struct World;
struct World_PickSet;

/*
 * Bit 0 of an IF_SETEVENTS mask: the component accepts Continue (menu action
 * 30 / RESUME_PAUSEBUTTON). It is what makes a dialogue's prompt live --
 * @see add_component_rows in rs_minimenu_build.c, which makes the identical
 * test per row via UIIfEventTable_Effective. Exported for
 * App_RoleDeriveFallback's `dialog_continue` fact (src/app/app_role_derive.c),
 * which asks the same question of the whole chat_modal_host subtree rather
 * than one row a click already landed on.
 */
#define RS_MINIMENU_EVENT_CLICK 0x1

/*
 * Minimenu population (reference buildMinimenu, v1 ui_click builders): walks
 * the UI hit stack under the click and turns component ops / inventory-slot
 * obj configs / social client codes into menu rows. Lives in game/ because it
 * reads the cache provider (objtype names + inv_actions) and inventories.
 */

/** Chat-line seam: when non-NULL and the hit stack contains a chat node with
 * a UITreeChatMinimenuConfig, resolves the sender under (x, y). Returns 1 and
 * fills out_sender/out_chat_type on a hit. NULL until chat rendering exists. */
struct RS_MinimenuChatSource
{
    int (*line_at)(void* user, int x, int y, char* out_sender, int sender_cap, int* out_chat_type);
    void* user;
};

/* Active "select-a-target" mode (reference Client.useMode / targetMode). While
 * one is set the whole menu is rebuilt as "<verb> <target>" rows instead of the
 * targets' own ops — a held item picks a use-on target, a spell/prayer button
 * picks a cast target. NONE is the normal menu. */
enum RS_MinimenuSelectMode
{
    RS_MINIMENU_SELECT_NONE = 0,
    RS_MINIMENU_SELECT_USE_ITEM = 1, /* objSelected: "Use <obj> with ..." */
    RS_MINIMENU_SELECT_TARGET = 2,   /* spell on: "<targetOp> ..." */
};

struct RS_MinimenuSelection
{
    enum RS_MinimenuSelectMode mode;
    /* USE_ITEM: the armed inventory item (reference objSelected*). */
    char obj_name[40];
    int obj_slot;
    int obj_com_id;
    /* TARGET: the spell verb ("Cast Wind Strike") + which target kinds it
     * accepts (reference targetOp / targetMask bits: 0x1 obj, 0x2 npc, 0x4 loc,
     * 0x8 player). */
    char target_op[64];
    int target_mask;
    /** Which bit of target_mask means "a held item" — 0x10 classic, 0x20
     *  OldSchool. Carried on the selection rather than read here because it is
     *  a ToriRS_Features slot (`target_mask_held`) and this file has no era.
     *  0 leaves the classic value, per the feature table's own rule. */
    int target_mask_held_bit;
    /** The server's hide-ops (World.hidden_ops): that kind's world rows are
     *  Examine alone -- none at all while a spell is armed (deob class108 /
     *  Statics npc builder: the hidden flag skips the "Use" and target rows and
     *  the op loop, and the target branch adds nothing else). Carried here
     *  because every row builder already takes the selection, and a deck
     *  world's builder must still read the root's flags. */
    bool hide_npc_ops;
    bool hide_loc_ops;
    bool hide_obj_ops;
    /** What the ROOT view's SET_INTERACTION_MODE modes deny, filled by
     *  RS_Minimenu_SetInteractionModes. All false -- a zeroed selection -- is
     *  the reference's default (tile mode 1, entity mode 1): nothing denied.
     *  Deck rows are not filtered: the deob's filter also reads the hull's
     *  WorldEntityConfig flags, which this port does not carry yet. */
    bool root_walk_denied;
    bool root_ops_denied[4];     /* enum RS_MinimenuInteractionKind */
    bool root_examine_denied[4]; /* enum RS_MinimenuInteractionKind */
};

/** The row kinds SET_INTERACTION_MODE filters, in class500's mask order. */
enum RS_MinimenuInteractionKind
{
    RS_MINIMENU_INTERACTION_LOC = 0,
    RS_MINIMENU_INTERACTION_OBJ,
    RS_MINIMENU_INTERACTION_NPC,
    RS_MINIMENU_INTERACTION_PLAYER,
};

/** Fill `sel`'s root denials from the root view's tile mode (class481: 0..2)
 *  and entity mode (class500: 0..3), and whether the local player stands in
 *  the root view (deob class108 / Statics.method6243). */
void
RS_Minimenu_SetInteractionModes(
    struct RS_MinimenuSelection* sel,
    int tile_mode,
    int entity_mode,
    bool local_on_root);

struct Wevs;

struct RS_MinimenuBuildCtx
{
    struct UITree* tree;
    struct UITreeHost const* ui_host;
    struct CacheProvider* provider;
    /* The assets table: a row naming an obj whose config is not resident
     * wants it there (one load in flight however many frames ask). NULL: no
     * table (a standalone test), the menu builds from what is resident. */
    struct Assets* assets;
    struct InvManager* invs;
    struct RS_MinimenuChatSource const* chat; /* NULL = no chat lines yet */

    /* Server-declared component events (IF_SETEVENTS). At rev 230 nothing is
     * clickable by default: a component the server never enabled produces no
     * menu row, however clickable it looks. A callback rather than the App
     * itself keeps this file free of the game layer, like `chat` above.
     * NULL = no server events, which is correct for the classic revisions. */
    /* sub_id is -1 for a component itself, or the dynamic/grid slot when a
     * ranged IF_SETEVENTS entry governs an object cell. */
    int (*events_for_component)(void* user, int com_id, int sub_id);
    void* events_user;

    /* Held-item / spell targeting mode (reference useMode/targetMode). */
    struct RS_MinimenuSelection selection;

    /* SET_PLAYER_OP rows for OPPLAYER1..8 text (NULL = no player ops). Points
     * at RS_PlayerOps text / primary (game/rs_player_ops.h) —
     * RS_PLAYER_OPS_SLOTS (8) slots, index 0 = op 1. */
    char const (*player_ops)[40];
    int const* player_ops_primary;

    /* Controls-settings Attack options (enum RS_AttackOption, rs_attack_option.h).
     * These decide whether an "Attack" row is emitted at all and whether it may
     * be the left-click default. Callers that leave them zero get
     * RS_ATTACK_OPTION_DEPENDS, which is the pre-settings behaviour this file
     * shipped with and what the standalone tests want. */
    int player_attack_option;
    int npc_attack_option;
    /* enum ToriRS_AttackOptionModel (features/features.h). Zero — the classic
     * 2004 client, which has no such setting — is what the standalone tests
     * want, and it is the value that keeps the "Depends on combat levels" bump
     * inside the NPC attack pass instead of spreading it over every op. */
    int attack_option_model;

    /* Clan-channel membership test for RS_ATTACK_OPTION_CLAN (reference
     * ClientPlayer.isClanMember, which scans the four clan channels). NULL —
     * the state of this tree, which has no clan chat — means nobody is a
     * clanmate, so the option behaves as "Left-click where available". */
    bool (*is_clan_member)(void* user, char const* player_name);
    void* clan_user;

    /* World hittest results for this click (NULL/false = no world rows). The
     * pickset must have been refreshed at the click point by the caller. */
    struct World* world;
    struct World_PickSet const* world_pickset;
    bool click_in_world;
    /* Live world entities (sailing hulls), for the config's right-click op
     * rows on a picked hull (SAILING_PLAN C5.2). NULL = no hull rows. */
    struct Wevs const* wevs;
    /** Native heading selector replaces the ground walk action at the helm.
     * - A separate presence flag keeps a due-south heading (0) meaningful. */
    bool sailing_navigating;
    bool sailing_heading_valid;
    int sailing_heading;
    /* Resolve a live world-entity view's own World, for SCENERY picks whose
     * view_id is non-zero (a deck loc classifies through the VIEW world's
     * tables — the root cannot see it). NULL when set, or fn NULL, drops
     * such rows; root picks never consult it. */
    struct World* (*view_world_fn)(void* user, int view_id);
    void* view_world_user;

    /*
     * Destination for "Walk here" when the click hit no terrain at all — the
     * sky, the void outside an instance's floor, a tile the pick refuses.
     * Unset (the zero value) leaves the row inert, which is the reference
     * behaviour: such a click walks nowhere. Tile (0,0) is a legal scene tile,
     * so presence is carried by the flag, never by a sentinel coordinate.
     *
     * A resolved value rather than a callback because only the click paths pay
     * for it: the hover-text build runs this whole builder every frame and has
     * no use for the tile, so it leaves the flag false.
     */
    bool ground_fallback_valid;
    int ground_fallback_x;
    int ground_fallback_z;
    int ground_fallback_level;

    /* The loc editor dev tool (a side-app, app/app_tool_loc_editor.c, which
     * sets this through its menu_flags hook while its panel is open) wants a
     * disambiguated target rather than "first loc found on this tile" --
     * while it is open, every loc that already earns an Examine row also
     * earns a Select row (RS_MINIMENU_ACTION_LOCEDIT_SELECT, and
     * RS_MINIMENU_ACTION_LOCEDIT_SELECT_TERRAIN for the ground,
     * rs_minimenu_world.c), which the side-app takes client-side (its
     * menu_action hook, offered from app_minimenu_run_option) before it can
     * reach the real OPLOC dispatch. False unless the tool set it, so this
     * changes nothing when it is closed. */
    bool locedit_active;

    /* The map editor's SELECT tool (src/editor/editor_panel.h,
     * `App.map_editor->editor_panel`) wants the same disambiguated-target rows
     * locedit_active earns above, but latches into the editor panel's own
     * sel_kind/sel_scene_x/z/sel_element_id rather than the loc editor's
     * selection --
     * the two tools can be open together, on different subjects. Labeled by
     * loc SHAPE category ("Select Wall", "Select Ground Decor", ...) rather
     * than by name, since the map editor's tile tools care which layer they
     * would be affecting, not which loc it is. */
    bool mapedit_select_active;
    /* The map editor's selected loc, as its scene element id plus one (0:
     * no loc selected). That loc's rows carry the editor's link actions
     * (RS_MINIMENU_ACTION_MAPEDIT_LINK): only the selection's, so a tile of
     * ten locs does not grow sixty rows. */
    int mapedit_selected_element_plus1;

    /*
     * The plugin lane's server is unreachable, so no "Manage Plugins" row is
     * offered at all.
     *
     * Every file the plugin system needs after the module itself -- the
     * manifest, each script it names, each shipped asset -- arrives over the
     * same transport as a cache read (TORIRS_IOK_SCRIPT, task_plugin_io.c).
     * With that transport down the panel can list nothing, load nothing and
     * save nothing, so a row that opens it is a row that leads to an empty
     * window and no explanation.
     *
     * Dropped here rather than refused in the dispatcher because the row is
     * AUTHORED: a profile puts `op0_action=PLUGIN_PANEL` on whatever component
     * it likes, so the client does not know which component to grey and cannot
     * reach it even if it did. Suppressing by ACTION covers every one of them,
     * on every gameframe -- and it takes the left-click default with it, since
     * a row that is not there cannot be chosen
     * (RS_Minimenu_ActionIsDefaultable).
     *
     * Sense is deliberately "down", not "available": false is the pre-existing
     * behaviour, so every build path that predates this -- the standalone
     * minimenu tests included -- keeps offering the row exactly as it did.
     */
    bool plugin_io_down;
};

/* Custom, client-only minimenu action id: never sent to a server, and picked
 * well clear of both the real rev-254 action-id band (tops out ~1714, or
 * ~3714 deprioritized, revconfig.h) and the >1000 "deprioritized" bit
 * SortPriorityActions tests for, so a Select row sorts like any ordinary
 * option instead of sinking to the bottom.
 *
 * Derived from the ui/ constant rather than restated, because being at or
 * above it is what exempts the id from the +2000 priority bias — and an id
 * merely "well clear" of the reference band is NOT enough on its own: 500000
 * is >= 2000, so before that exemption existed the dispatcher's normalize step
 * turned this into 498000 and the Select row did nothing at all. */
#define RS_MINIMENU_ACTION_LOCEDIT_SELECT (UITREE_MINIMENU_ACTION_CLIENT_BASE + 0)

/* The same, for the GROUND rather than a loc. A tile is the other half of a
 * placement question — whether a loc looks wrong because it is on the wrong
 * square or because the square itself is a bridge deck is not answerable from
 * the loc alone — and the terrain pick is already in the set, so selecting one
 * costs a row rather than a second mechanism. */
#define RS_MINIMENU_ACTION_LOCEDIT_SELECT_TERRAIN (UITREE_MINIMENU_ACTION_CLIENT_BASE + 1)

/* The map editor SELECT tool's pair of the same two ids -- one action id
 * covers every loc shape category, since the row TEXT is what varies
 * ("Select Wall" vs "Select Ground Decor"), not the handler. */
#define RS_MINIMENU_ACTION_MAPEDIT_SELECT (UITREE_MINIMENU_ACTION_CLIENT_BASE + 2)
#define RS_MINIMENU_ACTION_MAPEDIT_SELECT_TERRAIN (UITREE_MINIMENU_ACTION_CLIENT_BASE + 3)

/* A previewed spawn's row (WorldEntity_NPC / _ObjStack.editor_preview); the
 * pick's id is the entity's scene element. */
#define RS_MINIMENU_ACTION_MAPEDIT_SELECT_SPAWN (UITREE_MINIMENU_ACTION_CLIENT_BASE + 6)

/*
 * The map editor's link actions on a selection (design "Editor links and jump
 * to definition"): Open trigger, Add trigger, Open config, Open spawn row,
 * What is here, Debug this. `action_index` is the RS_MAPEDIT_LINK_*; the pick
 * is the row's subject, which the editor selects before it runs the link
 * action its hotkey runs (so the row and the chord agree on what they act on).
 */
#define RS_MINIMENU_ACTION_MAPEDIT_LINK (UITREE_MINIMENU_ACTION_CLIENT_BASE + 10)

enum RS_MapeditLink
{
    RS_MAPEDIT_LINK_OPEN_TRIGGER = 0,
    RS_MAPEDIT_LINK_ADD_TRIGGER,
    RS_MAPEDIT_LINK_OPEN_CONFIG,
    RS_MAPEDIT_LINK_OPEN_SPAWN,
    RS_MAPEDIT_LINK_WHAT_IS_HERE,
    /** Needs the debugger link (a later step): the row says so. */
    RS_MAPEDIT_LINK_DEBUG_THIS,
    RS_MAPEDIT_LINK_COUNT
};

/** The link rows a selection of pick kind `pick_kind` (UI_MINIMENU_PICK_*)
 *  carries, in menu order, into `out` (RS_MAPEDIT_LINK_COUNT long); the
 *  count. A loc has no spawn row (a .jl2 places it) and no What is here (a
 *  tile's); a tile has no config entry or spawn row of its own. */
static inline int
RS_Minimenu_MapeditLinks(
    int pick_kind,
    int* out)
{
    int n = 0;
    out[n++] = RS_MAPEDIT_LINK_OPEN_TRIGGER;
    out[n++] = RS_MAPEDIT_LINK_ADD_TRIGGER;
    if( pick_kind != UI_MINIMENU_PICK_TERRAIN )
        out[n++] = RS_MAPEDIT_LINK_OPEN_CONFIG;
    if( pick_kind == UI_MINIMENU_PICK_NPC || pick_kind == UI_MINIMENU_PICK_OBJ )
        out[n++] = RS_MAPEDIT_LINK_OPEN_SPAWN;
    if( pick_kind == UI_MINIMENU_PICK_TERRAIN )
        out[n++] = RS_MAPEDIT_LINK_WHAT_IS_HERE;
    out[n++] = RS_MAPEDIT_LINK_DEBUG_THIS;
    return n;
}

/** A link row's words (the subject's name follows them). */
static inline const char*
RS_Minimenu_MapeditLinkLabel(int link)
{
    static const char* const k_labels[RS_MAPEDIT_LINK_COUNT] = { "Open trigger", "Add trigger", "Open config",
        "Open spawn row", "What is here", "Debug this (needs the debugger link)" };
    return link >= 0 && link < RS_MAPEDIT_LINK_COUNT ? k_labels[link] : "";
}

/*
 * A CLIENTOP_* row -- one the cache installed with 6700..6709 ("Mark tile",
 * "Tag"), run client-side and never sent to a server.
 *
 * ONE action id for the whole family, with the kind and slot carried in the
 * option's `action_index`: a per-(kind, slot) id would be thirty of them, and
 * the dispatcher does the same thing for every one -- look the slot up and run
 * its script. See RS_MINIMENU_CLIENTOP_INDEX.
 */
#define RS_MINIMENU_ACTION_CLIENTOP (UITREE_MINIMENU_ACTION_CLIENT_BASE + 4)

/*
 * "Manage Plugins": open the plugin window.
 *
 * Declared in revconfig.h rather than here, because unlike the four above it
 * is AUTHORED -- a profile writes `op0_action=PLUGIN_PANEL` on a component and
 * the parser has to turn that name into this number. The assertion is what
 * keeps the leaf header's literal and this band from drifting apart; without
 * it the id would land among the reference's, pick up the +2000 bias, and the
 * dispatcher's equality test would quietly stop matching.
 */
#define RS_MINIMENU_ACTION_PLUGIN_PANEL (UITREE_MINIMENU_ACTION_CLIENT_BASE + 5)
_Static_assert(
    RS_MINIMENU_ACTION_PLUGIN_PANEL == REVCONFIG_MINIMENU_PLUGIN_PANEL,
    "the profile's PLUGIN_PANEL id is not this client action");

/**
 * Set one chat filter to one named mode.
 *
 * `pick.id` is the button's component id, `secondary_id` the filter and
 * `tertiary_id` the mode. The row exists because the modern frames take the
 * LEFT click off these buttons -- there it opens and closes the chatbox -- and
 * a filter you can no longer cycle has to be reachable some other way. The
 * fixed frames keep the click and get these rows as well, which is no loss:
 * naming a mode beats stepping to it.
 */
#define RS_MINIMENU_ACTION_CHAT_FILTER (UITREE_MINIMENU_ACTION_CLIENT_BASE + 7)

_Static_assert(
    RS_MINIMENU_ACTION_CHAT_FILTER == REVCONFIG_MINIMENU_CHAT_FILTER,
    "the profile's CHAT_FILTER id is not this client action");

#define RS_MINIMENU_ACTION_PLUGIN_WIDGET UITREE_MINIMENU_ACTION_OWNED_WIDGET

/*
 * A script debugger row (app/app_script_debug.h): "Debug-pause zone",
 * "Debug-break Goblin". `action_index` is the TORIRS_CONTROL_DEBUG_* action
 * the row sends; the pick is the row's subject, copied from the row it
 * hangs off.
 */
#define RS_MINIMENU_ACTION_SCRIPT_DEBUG (UITREE_MINIMENU_ACTION_CLIENT_BASE + 9)

/**
 * May this row be the LEFT-click default?
 *
 * The reference's rule is "an ordinary action sorts below 1000", and every
 * client-band id is far above it -- deliberately, so that a developer tool's
 * row can never become what a bare click does in the world. The plugin
 * launcher is the one client row that is not a tool but a BUTTON: it is the
 * only thing on the component it sits on, and a button that needs a
 * right-click to find is a button most people never find.
 *
 * Named rather than folded into the scan so that adding a second one is a
 * decision made here, once, next to the reason.
 */
static inline int
RS_Minimenu_ActionIsDefaultable(int action)
{
    return action < 1000 || action == RS_MINIMENU_ACTION_PLUGIN_PANEL ||
           action == RS_MINIMENU_ACTION_PLUGIN_WIDGET;
}

/** Pack a client op's (kind, slot) into a minimenu option's action_index, and
 *  read it back. `action_index` is otherwise the config op slot 0..4, which a
 *  client-op row does not have. */
#define RS_MINIMENU_CLIENTOP_INDEX(kind, slot) ((kind) * 16 + (slot))
#define RS_MINIMENU_CLIENTOP_KIND(index) ((index) / 16)
#define RS_MINIMENU_CLIENTOP_SLOT(index) ((index) % 16)

/** Build the full menu for a right click at (click_x, click_y): Cancel row,
 * per-hit-node rows (top-most component first), priority-sorted. */
/* Native actions for one live widget, without hit-testing unrelated widgets.
 * Grid inventories and chat lines require a cell/line selection and yield no
 * widget-level rows. Appends current native rows and stamps exact identity. */
uint64_t RS_Minimenu_WidgetActionRevision(struct UIMinimenuOption const*);
int RS_Minimenu_WidgetActionIndex(struct UIMinimenu const*,uint64_t ordinal,uint64_t revision);
int RS_Minimenu_AddWidgetRows(struct RS_MinimenuBuildCtx const*, int32_t node,
                             struct UIMinimenu*);

void
RS_Minimenu_Build(
    struct RS_MinimenuBuildCtx const* ctx,
    int click_x,
    int click_y,
    struct UIMinimenu* out);

/** Default (left-click) entry after sorting: the top-most normal-priority row
 * (excluding Walk here / Examine / Cancel), else the Walk row, else -1
 * (caller falls back to the legacy click-hook path). Reference
 * chooseDefaultMenuEntry. */
int
RS_Minimenu_DefaultOptionIndex(struct UIMinimenu const* menu);

/** Minimenu action for a bare IF1 buttonType (OK/TOGGLE/SELECT/CONTINUE/
 * CLOSE) — the default action when a button is clicked outside a menu. */
int
RS_Minimenu_IfButtonActionForType(int button_type);

#endif
