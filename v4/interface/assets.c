/* The sprites, fonts, models and animations of what is shown: which of them it has a lock on, which
 * no node shows any more, and which are not filled yet. */
#include "interface/interface.h"
#include "interface/interface_own.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

enum HeldAs
{
    HELD_NOT,
    HELD,
    HELD_SEEN, /* by the look that is under way */
    HELD_LENT  /* by its owner, until he takes it back */
};

enum
{
    /* So many new ones, and a look over the tree is worth it even if nothing was closed: a bank is
     * scrolled. */
    LOOK_AFTER = 1024
};

void
ShownAssets_Free(struct ShownAssets* assets)
{
    ToriMem_Free(ToriMem_Ui(), assets->by_number);
    ToriMem_Free(ToriMem_Ui(), assets->named);
    ToriMem_Free(ToriMem_Ui(), assets->on_nodes);
    ToriMem_Free(ToriMem_Ui(), assets->late);
}

/* ---- taken ---- */

/* Its row, `filled` or not. */
static struct ShownAsset*
note_asset(
    struct ShownAssets* assets,
    int asset,
    bool filled)
{
    struct ShownAsset* row;

    assert(asset > 0);
    if( asset >= assets->by_number_cap )
    {
        int const cap = asset * 2 > 4096 ? asset * 2 : 4096;

        assets->by_number = ToriMem_Realloc(
            ToriMem_Ui(), assets->by_number, (size_t)cap * sizeof(*assets->by_number));
        assert(assets->by_number);
        memset(
            assets->by_number + assets->by_number_cap,
            0,
            (size_t)(cap - assets->by_number_cap) * sizeof(*assets->by_number));
        assets->by_number_cap = cap;
    }
    assets->by_number_end = asset < assets->by_number_end ? assets->by_number_end : asset + 1;
    row = &assets->by_number[asset];
    assets->some_filled |= filled && !row->filled;
    row->filled = filled;
    return row;
}

bool
Interface_TakeSprite(
    struct Interface* ui,
    int asset,
    bool filled)
{
    struct ShownAsset* row;

    assert(ui);
    row = note_asset(&ui->assets, asset, filled);
    if( row->held )
        return false;
    row->held = HELD;
    ui->assets.held_count++;
    return true;
}

void
Interface_LendSprite(
    struct Interface* ui,
    int asset,
    bool filled)
{
    struct ShownAsset* row;

    assert(ui);
    row = note_asset(&ui->assets, asset, filled);
    ui->assets.held_count += !row->held;
    row->held = HELD_LENT;
}

void
Interface_TakeBackSprite(
    struct Interface* ui,
    int asset)
{
    assert(ui);
    assert(asset > 0);
    if( asset >= ui->assets.by_number_end || ui->assets.by_number[asset].held != HELD_LENT )
        return; /* it was on no node */
    ui->assets.by_number[asset].held = HELD_NOT;
    ui->assets.held_count--;
}

static struct ShownByName*
by_name(
    struct ShownAssets* assets,
    enum InterfaceAssetKind what,
    int name)
{
    for( int i = 0; i < assets->named_count; i++ )
        if( assets->named[i].name == name && assets->named[i].what == what )
            return &assets->named[i];
    return NULL;
}

bool
Interface_TakeNamed(
    struct Interface* ui,
    enum InterfaceAssetKind what,
    int name,
    int asset,
    bool filled)
{
    bool const is_first = Interface_TakeSprite(ui, asset, filled);
    struct ShownAssets* const assets = &ui->assets;
    struct ShownByName* named = by_name(assets, what, name);

    assert(what != INTERFACE_SPRITE);
    if( !named )
    {
        if( assets->named_count == assets->named_cap )
        {
            assets->named_cap = assets->named_cap ? assets->named_cap * 2 : 64;
            assets->named = ToriMem_Realloc(
                ToriMem_Ui(), assets->named, (size_t)assets->named_cap * sizeof(*assets->named));
            assert(assets->named);
        }
        named = &assets->named[assets->named_count++];
        *named = (struct ShownByName){ .what = what, .name = name };
    }
    named->asset = asset;
    assets->some_filled |= what == INTERFACE_MODEL && filled && named->there != asset;
    return is_first;
}

void
Interface_SetFilled(
    struct Interface* ui,
    int asset,
    bool filled)
{
    assert(ui);
    assert(asset > 0);
    if( asset < ui->assets.by_number_end && ui->assets.by_number[asset].held )
        (void)note_asset(&ui->assets, asset, filled);
}

int
Interface_NextAsset(
    struct Interface const* ui,
    int asset)
{
    assert(ui);
    assert(asset >= 0);
    while( ++asset < ui->assets.by_number_end )
        if( ui->assets.by_number[asset].held )
            return asset;
    return 0;
}

/* ---- let go ---- */

static void
seen(
    struct ShownAssets* assets,
    int asset)
{
    if( asset > 0 && asset < assets->by_number_end && assets->by_number[asset].held == HELD )
        assets->by_number[asset].held = HELD_SEEN;
}

static void
seen_by_name(
    struct ShownAssets* assets,
    enum InterfaceAssetKind what,
    int name)
{
    struct ShownByName const* const named = name < 0 ? NULL : by_name(assets, what, name);

    if( !named )
        return;
    seen(assets, named->asset);
    seen(assets, named->there);
}

/* All of a node that can be an asset: what v3's bake (ui/uitree_build.c) and the scripts' ops
 * write. */
static void
look_at(
    struct ShownAssets* assets,
    struct UITree const* tree,
    int32_t node)
{
    seen(assets, UITree_CompItemSceneId(tree, node));
    switch( UITree_CompType(tree, node) )
    {
    case UIELEM_RS_GRAPHIC:
        seen(assets, UITree_CompRsGraphic(tree, node)->scene_id);
        seen(assets, UITree_CompRsGraphic(tree, node)->scene_id_active);
        break;
    case UIELEM_RS_MODEL:
        seen_by_name(assets, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->gamecache_model_id);
        seen_by_name(assets, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->active_model_id);
        seen_by_name(assets, INTERFACE_ANIMATION, UITree_CompRsModel(tree, node)->anim_seq_id);
        seen_by_name(
            assets, INTERFACE_ANIMATION, UITree_CompRsModel(tree, node)->active_anim_seq_id);
        break;
    case UIELEM_RS_INV:
        for( int i = 0; i < UI_INV_SLOT_OFFSET_MAX; i++ )
            seen(assets, UITree_InvSlots(tree, node)->bg_scene_id[i]);
        break;
    case UIELEM_BUILTIN_MINIMAP:
        seen(assets, UITree_CompMinimap(tree, node)->mask_scene_id);
        break;
    case UIELEM_BUILTIN_COMPASS:
        seen(assets, UITree_CompSprite(tree, node)->mask_scene_id);
        break;
    default:
        break;
    }
}

/* Those that no node has, nor hides under a plugin's. The fonts stay: there are few. The last list,
 * which may be drawn again, has icons that the tree asked `host` for as it was made. */
static void
let_go_unseen(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;
    struct UITree const* const tree = ui->tree;
    int named = 0;

    if( !assets->closed && assets->held_count < assets->looked_at + LOOK_AFTER )
        return;
    if( ui->unpacking.group )
        return; /* no node has those yet */
    UITREE_SCAN_METER(tree);
    for( int32_t node = UITree_LiveFirst(tree); node >= 0; node = UITree_LiveNext(tree, node) )
        look_at(assets, tree, node);
    ItemCovers_DropGone(ui);
    for( int i = 0; i < ui->covers.count; i++ )
        if( ui->covers.rows[i].node.incarnation )
        {
            seen(assets, ui->covers.rows[i].icon);
            seen(assets, ui->covers.rows[i].game_icon);
        }
    for( int i = 0; assets->listed && i < ui->list.count; i++ )
        seen(assets, ui->list.cmds[i].scene_id);
    for( int i = 0; assets->listed && i < assets->late_count; i++ )
        seen(assets, assets->late[i].asset);
    for( int i = 0; i < assets->named_count; i++ )
    {
        if( assets->named[i].what == INTERFACE_FONT )
            seen(assets, assets->named[i].asset);
        if( assets->by_number[assets->named[i].asset].held == HELD_SEEN )
            assets->named[named++] = assets->named[i];
        else if( assets->named[i].there )
            Interface_Ask(
                ui,
                (struct InterfaceRequest){ .kind = INTERFACE_HIDE_MODEL,
                                           .name = assets->named[i].name });
    }
    assets->named_count = named;
    for( int asset = 1; asset < assets->by_number_end; asset++ )
        if( assets->by_number[asset].held == HELD_SEEN )
            assets->by_number[asset].held = HELD;
        else if( assets->by_number[asset].held == HELD )
        {
            assets->by_number[asset].held = HELD_NOT;
            assets->held_count--;
            Interface_Ask(
                ui, (struct InterfaceRequest){ .kind = INTERFACE_UNLOCK, .asset = asset });
        }
    assets->looked_at = assets->held_count;
    assets->closed = false;
}

void
Interface_LetGoOfAll(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;

    assert(ui);
    for( int i = 0; i < assets->named_count; i++ )
        if( assets->named[i].there )
            Interface_Ask(
                ui,
                (struct InterfaceRequest){ .kind = INTERFACE_HIDE_MODEL,
                                           .name = assets->named[i].name });
    for( int asset = 1; asset < assets->by_number_end; asset++ )
    {
        if( assets->by_number[asset].held == HELD )
            Interface_Ask(
                ui, (struct InterfaceRequest){ .kind = INTERFACE_UNLOCK, .asset = asset });
        assets->by_number[asset].held = HELD_NOT;
    }
    assets->named_count = 0;
    assets->late_count = 0;
    assets->held_count = 0;
}

void
Interface_BeginList(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;

    assert(ui);
    let_go_unseen(ui);
    for( int i = 0; assets->some_filled && i < assets->named_count; i++ )
    {
        struct ShownByName* const named = &assets->named[i];

        if( named->what != INTERFACE_MODEL || named->there == named->asset ||
            !assets->by_number[named->asset].filled )
            continue;
        named->there = named->asset;
        Interface_Ask(
            ui,
            (struct InterfaceRequest){
                .kind = INTERFACE_SHOW_MODEL, .name = named->name, .asset = named->asset });
    }
}

/* ---- a picture that is not there yet ---- */

static void
wait_for_picture(
    struct ShownAssets* assets,
    struct ShownLate late)
{
    if( assets->late_count == assets->late_cap )
    {
        assets->late_cap = assets->late_cap ? assets->late_cap * 2 : 32;
        assets->late = ToriMem_Realloc(
            ToriMem_Ui(), assets->late, (size_t)assets->late_cap * sizeof(*assets->late));
        assert(assets->late);
    }
    assets->late[assets->late_count++] = late;
}

/* NULL: it is one of many on its node, as in the inventories of old caches: that has nothing until
 * it is filled. */
static struct ShownOnNode*
on_node(
    struct ShownAssets* assets,
    struct UITree const* tree,
    int32_t node)
{
    if( node < 0 || UITree_CompType(tree, node) == UIELEM_RS_INV )
        return NULL;
    if( node >= assets->on_nodes_cap )
    {
        int const cap = (int)tree->component_capacity;

        assets->on_nodes = ToriMem_Realloc(
            ToriMem_Ui(), assets->on_nodes, (size_t)cap * sizeof(*assets->on_nodes));
        assert(assets->on_nodes);
        memset(
            assets->on_nodes + assets->on_nodes_cap,
            0,
            (size_t)(cap - assets->on_nodes_cap) * sizeof(*assets->on_nodes));
        assets->on_nodes_cap = cap;
    }
    return assets->on_nodes[node].list == assets->lists ? NULL : &assets->on_nodes[node];
}

/* What its node wants if that is filled, else what it had in the list before. That one is locked
 * still, for let_go_unseen() has looked at that list. */
static void
fill_sprite(
    struct Interface* ui,
    int at)
{
    struct ShownAssets* const assets = &ui->assets;
    struct UITreeEmitDesc* const entry = &ui->list.cmds[at];
    struct ShownOnNode* const had = on_node(assets, ui->tree, entry->node_index);

    /* One that was let go is another picture by now: look_at() does not know this kind of node. */
    assert(entry->scene_id < assets->by_number_end);
    assert(assets->by_number[entry->scene_id].held);
    if( !assets->by_number[entry->scene_id].filled )
    {
        wait_for_picture(
            assets, (struct ShownLate){ at, had ? entry->node_index : -1, entry->scene_id });
        if( had && had->list == assets->lists - 1 &&
            had->incarnation == UITree_CompIncarnation(ui->tree, entry->node_index) )
            entry->scene_id = had->asset;
    }
    if( had )
        *had = (struct ShownOnNode){ UITree_CompIncarnation(ui->tree, entry->node_index),
                                     assets->lists,
                                     entry->scene_id };
}

/* The mark of a click is the client's own, and stays locked. */
static bool
is_click_mark(
    struct UITree const* tree,
    int32_t node)
{
    int const type = UITree_CompType(tree, node);

    return type == UIELEM_BUILTIN_CROSS || type == UIELEM_BUILTIN_INKWELL;
}

void
ShownAssets_FillList(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;
    struct ShownByName const* font = NULL;

    assets->lists++;
    assets->listed = true;
    assets->late_count = 0;
    assets->some_filled = false;
    ui->world_entry = -1;
    for( int i = 0; i < ui->list.count; i++ )
    {
        struct UITreeEmitDesc* const entry = &ui->list.cmds[i];

        if( entry->kind == UITREE_EMIT_WORLD )
            ui->world_entry = i;
        else if( entry->kind == UITREE_EMIT_TEXT )
        {
            if( !font || font->name != entry->font_id )
                font = by_name(assets, INTERFACE_FONT, entry->font_id);
            entry->font_id = font ? font->asset : -1;
        }
        else if(
            entry->kind == UITREE_EMIT_SPRITE && entry->scene_id > 0 &&
            !is_click_mark(ui->tree, entry->node_index) )
            fill_sprite(ui, i);
    }
}

bool
ShownAssets_FillLate(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;
    int left = 0;

    assets->listed = true;
    if( !assets->some_filled )
        return false;
    assets->some_filled = false;
    for( int i = 0; i < assets->late_count; i++ )
    {
        struct ShownLate const late = assets->late[i];

        if( !assets->by_number[late.asset].filled )
        {
            assets->late[left++] = late;
            continue;
        }
        ui->list.cmds[late.at].scene_id = late.asset;
        if( late.node >= 0 )
            assets->on_nodes[late.node].asset = late.asset;
    }
    if( left == assets->late_count )
        return false;
    assets->late_count = left;
    return true;
}

void
Interface_ListNothing(struct Interface* ui)
{
    assert(ui);
    ui->assets.lists += 2; /* what was in the last one may be let go */
    ui->assets.listed = false;
    ui->assets.late_count = 0;
}
