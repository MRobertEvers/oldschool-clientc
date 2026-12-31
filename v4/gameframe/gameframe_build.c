#include "gameframe/gameframe_build.h"

#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "input/torirs_keymap.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_skin.h"
#include "ui/uitree.h"
#include "ui/uitree_role.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    NONE = -1,
    /* From the top of a line of p12 to the line that its letters stand on. The reference gives the
     * second, and the tree takes the first. */
    ASCENT = 12
};

/* What is being built. */
struct Build
{
    struct UITree* tree;
    int32_t parent;
    struct GameframeBuildInput const* from;
    int next_id;    /* given to components that RevConfig gives none */
    int32_t* nodes; /* by the operation. NONE: not made yet, or not to be made */
};

/* A picture of the tree, and which of several in one. */
struct SpriteFrameRef
{
    int id;
    int frame;
};

/* These are in every tree of v4 already. */
static bool
is_built_in_component(char const* type)
{
    static char const* const k_there[] = {
        "minimenu", "cross", "inkwell", "entity_overlay", "debug_overlay"
    };

    for( size_t i = 0; i < sizeof(k_there) / sizeof(k_there[0]); i++ )
        if( strcmp(type, k_there[i]) == 0 )
            return true;
    return false;
}

/* The client's own art and font, which it has beside the cache's. */
static bool
is_chrome(char const* name)
{
    return strncmp(name, "chrome:", strlen("chrome:")) == 0;
}

int
Gameframe_FindChromeSlot(char const* sprite)
{
    static struct
    {
        char const* name;
        enum ToriRSChromeSkinSlot slot;
    } const k_slots[] = {
        { "chrome:button_left",  TORIRS_CHROME_SKIN_BUTTON_LEFT  },
        { "chrome:button_mid",   TORIRS_CHROME_SKIN_BUTTON_MID   },
        { "chrome:button_right", TORIRS_CHROME_SKIN_BUTTON_RIGHT },
    };

    assert(sprite);
    if( !is_chrome(sprite) )
        return NONE;
    for( size_t i = 0; i < sizeof(k_slots) / sizeof(k_slots[0]); i++ )
        if( strcmp(sprite, k_slots[i].name) == 0 )
            return (int)k_slots[i].slot;
    TORIRS_ERR("frame: the client has no sprite '%s'\n", sprite);
    assert(!"a component names a sprite that is not there");
    return NONE;
}

/* `text`: a picture by its name, or "name[3]", one of several in it. */
static struct SpriteFrameRef
find_sprite(
    struct Build const* b,
    char const* text)
{
    struct UIBuilderManifest const* const says = b->from->manifest;
    char const* const bracket = strchr(text, '[');
    size_t const length = bracket ? (size_t)(bracket - text) : strlen(text);
    struct SpriteFrameRef art = { NONE, 0 };

    if( !text[0] )
        return art;
    if( is_chrome(text) )
    {
        art.id = b->from->chrome_sprites[Gameframe_FindChromeSlot(text)];
        return art;
    }
    for( int i = 0; i < says->sprite_count; i++ )
    {
        struct UIBuilderSpriteReq const* const it = &says->sprites[i];

        if( strlen(it->name) != length || strncmp(it->name, text, length) != 0 )
            continue;
        if( b->from->sprites[i] <= 0 ) /* the cache has it not */
            return art;
        art.id = b->from->sprites[i];
        art.frame = bracket ? (int)strtol(bracket + 1, NULL, 0) : it->atlas_index;
        return art;
    }
    TORIRS_ERR("frame: no [sprite:] is named '%s'\n", text);
    assert(!"a component names a picture that is not there");
    return art;
}

/* The letters of v3's own are the same as the cache's bold ones. */
static int
find_font(
    struct Build const* b,
    struct UIBuilderTreeOp const* op)
{
    struct UIBuilderManifest const* const says = b->from->manifest;
    char const* const name = is_chrome(op->font_ref) ? "b12" : op->font_ref;

    for( int i = 0; i < says->font_count; i++ )
        if( strcmp(says->fonts[i].name, name) == 0 )
            return b->from->fonts[i];
    TORIRS_ERR("frame: no [font:] is named '%s', for '%s'\n", name, op->component_name);
    assert(!"a component names a font that is not there");
    return NONE;
}

static enum UITreeSlotTag
find_slot(char const* name)
{
    static struct
    {
        char const* name;
        enum UITreeSlotTag slot;
    } const k_slots[] = {
        { "",             UITREE_SLOT_NONE         },
        { "main_modal",   UITREE_SLOT_MAIN_MODAL   },
        { "main_overlay", UITREE_SLOT_MAIN_OVERLAY },
        { "side_modal",   UITREE_SLOT_SIDE_MODAL   },
        { "chat",         UITREE_SLOT_CHAT         },
        { "tut",          UITREE_SLOT_TUT          },
    };

    for( size_t i = 0; i < sizeof(k_slots) / sizeof(k_slots[0]); i++ )
        if( strcmp(name, k_slots[i].name) == 0 )
            return k_slots[i].slot;
    TORIRS_ERR("frame: there is no slot '%s'\n", name);
    assert(!"a component names a slot that is not there");
    return UITREE_SLOT_NONE;
}

/* ---- what a node is: by RevConfig's `type=` ---- */

static bool
fill_sprite(
    struct Build const* b,
    struct UIBuilderTreeOp const* op,
    struct UITreeNodeSpec* out)
{
    char const* const type = op->type;
    struct SpriteFrameRef const art = find_sprite(b, op->sprite_ref);
    struct SpriteFrameRef const active = find_sprite(b, op->sprite_active_ref);

    if( strcmp(type, "sprite") == 0 || strcmp(type, "compass") == 0 ||
        strcmp(type, "multiway") == 0 )
    {
        out->type = type[0] == 's'   ? UIELEM_BUILTIN_SPRITE
                    : type[0] == 'c' ? UIELEM_BUILTIN_COMPASS
                                     : UIELEM_BUILTIN_MULTIWAY;
        out->always_dirty |= out->type == UIELEM_BUILTIN_MULTIWAY;
        out->u.sprite.scene_id = art.id;
        out->u.sprite.atlas_index = art.frame;
    }
    else if( strcmp(type, "minimap") == 0 )
    {
        out->type = UIELEM_BUILTIN_MINIMAP;
        out->always_dirty = 1;
        out->u.minimap.scene_id = art.id;
    }
    else if( strcmp(type, "tab_icon") == 0 )
    {
        out->type = UIELEM_BUILTIN_TAB_ICONS;
        out->u.tab_icon.tabno = op->tabno;
        out->u.tab_icon.scene_id = art.id;
        out->u.tab_icon.atlas_index = art.frame;
    }
    else if( strcmp(type, "redstone_tab") == 0 )
    {
        out->type = UIELEM_BUILTIN_REDSTONE_TAB;
        out->u.redstone_tab.tabno = op->tabno;
        out->u.redstone_tab.scene_id = art.id;
        out->u.redstone_tab.atlas_index = art.frame;
        out->u.redstone_tab.scene_id_active = active.id;
        out->u.redstone_tab.atlas_index_active = active.frame;
    }
    else if( strcmp(type, "rs_graphic") == 0 )
    {
        out->type = UIELEM_RS_GRAPHIC;
        out->u.rs_graphic.scene_id = art.id;
        out->u.rs_graphic.atlas_index = art.frame;
        out->u.rs_graphic.scene_id_active = active.id;
        out->u.rs_graphic.atlas_index_active = active.frame;
        out->u.rs_graphic.tiled = op->tiled != 0;
    }
    else
        return false;
    return true;
}

#define COPY(to, of) snprintf(to, sizeof(to), "%s", of)

static void
fill_chat(
    struct Build const* b,
    struct UIBuilderTreeOp const* op,
    struct UITreeNodeSpec* out)
{
    struct UITreeChatMinimenuConfig* const menu = &out->u.chat.minimenu;

    out->type = UIELEM_BUILTIN_CHAT;
    out->u.chat.font_id = find_font(b, op);
    COPY(out->u.chat.prompt, op->chat_prompt);
    COPY(menu->op_report_abuse, op->chat_op_report_abuse);
    COPY(menu->op_add_ignore, op->chat_op_add_ignore);
    COPY(menu->op_add_friend, op->chat_op_add_friend);
    COPY(menu->op_accept_trade, op->chat_op_accept_trade);
    COPY(menu->op_accept_duel, op->chat_op_accept_duel);
    menu->op_report_abuse_action = op->chat_op_report_abuse_action;
    menu->op_add_ignore_action = op->chat_op_add_ignore_action;
    menu->op_add_friend_action = op->chat_op_add_friend_action;
    menu->op_accept_trade_action = op->chat_op_accept_trade_action;
    menu->op_accept_duel_action = op->chat_op_accept_duel_action;
}

static void
fill_chat_button(
    struct Build const* b,
    struct UIBuilderTreeOp const* op,
    struct UITreeNodeSpec* out)
{
    struct UITreeChatButtonConfig* const to = &out->u.chat_button;
    bool const has_mode = op->chat_button_filter != UITREE_CHAT_BUTTON_REPORT;

    assert(op->chat_button_filter >= UITREE_CHAT_BUTTON_PUBLIC);
    assert(op->chat_button_filter <= UITREE_CHAT_BUTTON_REPORT);
    out->type = UIELEM_BUILTIN_CHAT_BUTTON;
    to->filter = (enum UITreeChatButtonFilter)op->chat_button_filter;
    to->font_id = find_font(b, op);
    to->center = op->center;
    to->shadowed = op->shadowed;
    COPY(to->label, op->chat_button_label);
    /* If RevConfig says none, the reference's numbers (redrawPrivacySettings). */
    to->label_y = op->chat_button_label_y ? op->chat_button_label_y : (has_mode ? 14 : 19) - ASCENT;
    to->mode_y = op->chat_button_mode_y ? op->chat_button_mode_y : 27 - ASCENT;
    for( int i = 0; i < 4; i++ )
    {
        COPY(to->mode_label[i], op->chat_button_mode_label[i]);
        to->mode_color[i] = op->chat_button_mode_color[i];
    }
}

/* Text, and what shows some. */
static bool
fill_text(
    struct Build const* b,
    struct UIBuilderTreeOp const* op,
    struct UITreeNodeSpec* out)
{
    if( strcmp(op->type, "chat") == 0 )
        fill_chat(b, op, out);
    else if( strcmp(op->type, "chat_button") == 0 )
        fill_chat_button(b, op, out);
    else if( strcmp(op->type, "hovertext") == 0 )
    {
        out->type = UIELEM_BUILTIN_HOVERTEXT;
        out->always_dirty = 1;
        out->u.hovertext.font_id = find_font(b, op);
    }
    else if( strcmp(op->type, "reboot_timer") == 0 )
    {
        out->type = UIELEM_BUILTIN_REBOOT_TIMER;
        out->always_dirty = 1;
        out->u.reboot_timer.font_id = find_font(b, op);
        out->u.reboot_timer.color = op->color;
    }
    else if( strcmp(op->type, "rs_text") == 0 )
    {
        out->type = UIELEM_RS_TEXT;
        out->u.rs_text.font_id = find_font(b, op);
        out->u.rs_text.color = op->color;
        out->u.rs_text.center = op->center != 0;
        out->u.rs_text.y_align = op->valign;
        out->u.rs_text.shadowed = op->shadowed != 0;
        out->u.rs_text.baseline = op->text_baseline;
        out->u.rs_text.text = op->text[0] ? op->text : NULL;
    }
    else
        return false;
    return true;
}

/* Places for something else. */
static bool
fill_place(
    struct UIBuilderTreeOp const* op,
    struct UITreeNodeSpec* out)
{
    if( strcmp(op->type, "world") == 0 )
    {
        out->type = UIELEM_BUILTIN_WORLD;
        out->u.world.level_mask = (uint8_t)op->level_mask;
    }
    else if( strcmp(op->type, "sidebar") == 0 )
    {
        out->type = UIELEM_BUILTIN_SIDEBAR;
        out->u.sidebar.tabno = op->tabno;
        out->u.sidebar.componentno = op->componentno;
        out->u.sidebar.inv_source_id = UITREE_INV_SOURCE_INVALID; /* the server fills it */
        out->u.sidebar.selected = op->selected != 0;
    }
    else if( strcmp(op->type, "rs_layer") == 0 )
        out->type = UIELEM_RS_LAYER;
    else
        return false;
    return true;
}

/* ---- one node ---- */

static void
set_position(
    struct UIBuilderTreeOp const* op,
    struct UITreeNodeSpec* out)
{
    /* The frame has one size. The title has rows that hang on an edge, and is not built here. */
    assert(!op->xalign_center);
    assert(!op->left && !op->right && !op->top && !op->bottom);
    assert(!op->safe_area_source && !op->safe_area_flags);
    out->has_position = 1;
    out->position.kind = UIPOS_XY;
    out->position.x = op->x;
    out->position.y = op->y;
    out->position.width = op->width;
    out->position.height = op->height;
    out->anchor_x = op->anchor_x;
    out->anchor_y = op->anchor_y;
}

static void
fill_menu(
    struct UIBuilderTreeOp const* op,
    struct UITreeMenuOptions* out)
{
    _Static_assert(REVCONFIG_MENU_OPTION_SLOTS <= UITREE_MENU_OPTION_SLOTS, "each has a place");
    UITree_StringSetC(&out->option, op->option);
    out->option_action = op->option_action;
    for( int i = 0; i < REVCONFIG_MENU_OPTION_SLOTS; i++ )
    {
        UITree_StringSetC(&out->ops[i], op->ops[i]);
        out->op_actions[i] = op->op_actions[i];
    }
}

static int32_t
make_node(
    struct Build* b,
    struct UIBuilderTreeOp const* op,
    int32_t parent)
{
    struct UITreeNodeSpec spec = { .component_id = op->componentno,
                                   .always_dirty = op->dirty != 0 };
    struct UITreeBehavior const does = { .button_type = op->button_type,
                                         .client_code = op->client_code,
                                         .over_color = op->over_color,
                                         .over_layer_id = NONE }; /* 0 is a component */
    int32_t node;

    if( !fill_sprite(b, op, &spec) && !fill_text(b, op, &spec) && !fill_place(op, &spec) )
    {
        TORIRS_ERR("frame: '%s' is of type=%s, which a frame has not\n", op->name, op->type);
        assert(!"a component of a type that a frame has not");
        return b->parent; /* it is not made, and what is under it is under the frame */
    }
    set_position(op, &spec);
    fill_menu(op, &spec.menu_options);
    /* A click, and the pointer over it, name a component. */
    if( spec.component_id < 0 && (op->option[0] || op->over_color) )
        spec.component_id = TORIRS_REVCONFIG_ID_BASE + b->next_id++;
    if( op->button_type || op->client_code || op->over_color )
        spec.behavior = &does;
    spec.slot_tag = (uint8_t)find_slot(op->slot);
    if( op->role[0] )
    {
        spec.role_id = UITree_RoleFind(b->from->role_names, op->role);
        assert(spec.role_id);
    }
    for( int i = 0; i < op->hotkey_count; i++ )
        spec.hotkey_effects |= UITree_HotkeyEffectFromName(op->hotkeys[i]);
    assert(op->hotkey_count == 0 || spec.hotkey_effects);
    node = UITree_Push(b->tree, parent, &spec);
    assert(node >= 0);
    return node;
}

/* NONE: it is not made yet. */
static int32_t
find_parent(
    struct Build const* b,
    char const* name)
{
    struct UIBuilderManifest const* const says = b->from->manifest;

    if( !name[0] )
        return b->parent;
    for( int i = 0; i < says->op_count; i++ )
        if( strcmp(says->ops[i].name, name) == 0 )
            return b->nodes[i];
    return NONE;
}

/* RevConfig may name a parent before it describes it: again, until nothing more can be made. */
static void
make_nodes(struct Build* b)
{
    struct UIBuilderManifest const* const says = b->from->manifest;
    int waiting = 0;

    for( int before = NONE; waiting != before; )
    {
        before = waiting;
        waiting = 0;
        for( int i = 0; i < says->op_count; i++ )
        {
            struct UIBuilderTreeOp const* const op = &says->ops[i];
            int32_t parent;

            if( b->nodes[i] != NONE || is_built_in_component(op->type) )
                continue;
            parent = find_parent(b, op->parent_name);
            if( parent == NONE )
                waiting++;
            else
                b->nodes[i] = make_node(b, op, parent);
        }
    }
    assert(waiting == 0); /* else a parent is not there, or is under its own child */
}

/* A key does what a component says that a key may do (`hotkey=`), wherever that component is. */
static void
bind_keys(struct Build const* b)
{
    struct UIBuilderManifest const* const says = b->from->manifest;
    struct UITree* const tree = b->tree;

    tree->hotkey_count = 0;
    for( int k = 0; k < says->hotkey_count; k++ )
    {
        struct UIBuilderHotkey const* const it = &says->hotkeys[k];
        int const key = LibToriRS_OsrsKeyFromName(it->key_name);
        uint32_t const effect = UITree_HotkeyEffectFromName(it->effect);

        for( int i = 0; key >= 0 && i < says->op_count; i++ )
        {
            if( strcmp(says->ops[i].component_name, it->component_name) != 0 ||
                b->nodes[i] == NONE || !(UITree_CompHotkeyEffects(tree, b->nodes[i]) & effect) )
                continue;
            assert(tree->hotkey_count < UITREE_HOTKEY_MAX);
            tree->hotkeys[tree->hotkey_count].osrs_key = key;
            tree->hotkeys[tree->hotkey_count].node_index = b->nodes[i];
            tree->hotkeys[tree->hotkey_count].effect = effect;
            tree->hotkey_count++;
        }
    }
}

void
Gameframe_BuildTree(
    struct UITree* tree,
    int parent,
    struct GameframeBuildInput const* from)
{
    struct Build b = { .tree = tree, .parent = parent, .from = from };

    assert(tree);
    assert(parent >= 0);
    assert(from);
    assert(from->manifest);
    assert(from->role_names);
    assert(from->sprites);
    assert(from->fonts);
    b.nodes = ToriMem_Calloc(ToriMem_Ui(), (size_t)from->manifest->op_count + 1, sizeof(*b.nodes));
    assert(b.nodes);
    for( int i = 0; i < from->manifest->op_count; i++ )
        b.nodes[i] = NONE;
    make_nodes(&b);
    bind_keys(&b);
    ToriMem_Free(ToriMem_Ui(), b.nodes);
}
