/* The sprites, fonts, models and animations of what is shown: which of them it has a lock on, which
 * no node shows any more, and which are not filled yet. */
#include "interface/interface.h"
#include "interface/interface_internal.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

enum LockState
{
    LOCK_NONE,
    LOCK_OWNED,
    LOCK_IN_USE,  /* by the look that is under way */
    LOCK_BORROWED /* by its owner, until he takes it back */
};

enum
{
    /* So many new ones, and a look over the tree is worth it even if nothing was closed: a bank is
     * scrolled. */
    SCAN_AFTER_NEW_LOCKS = 1024
};

void
ShownAssets_Free(struct ShownAssets* assets)
{
    ToriMem_Free(ToriMem_Ui(), assets->by_asset_id);
    ToriMem_Free(ToriMem_Ui(), assets->named);
    ToriMem_Free(ToriMem_Ui(), assets->node_sprites);
    ToriMem_Free(ToriMem_Ui(), assets->pending_sprites);
}

/* ---- taken ---- */

/* Its row, `filled` or not. */
static struct ShownAsset*
set_asset_loaded(
    struct ShownAssets* assets,
    int asset,
    bool filled)
{
    struct ShownAsset* row;

    assert(asset > 0);
    if( asset >= assets->asset_id_capacity )
    {
        int const cap = asset * 2 > 4096 ? asset * 2 : 4096;

        assets->by_asset_id = ToriMem_Realloc(
            ToriMem_Ui(), assets->by_asset_id, (size_t)cap * sizeof(*assets->by_asset_id));
        assert(assets->by_asset_id);
        memset(
            assets->by_asset_id + assets->asset_id_capacity,
            0,
            (size_t)(cap - assets->asset_id_capacity) * sizeof(*assets->by_asset_id));
        assets->asset_id_capacity = cap;
    }
    assets->asset_id_end = asset < assets->asset_id_end ? assets->asset_id_end : asset + 1;
    row = &assets->by_asset_id[asset];
    assets->has_new_loaded |= filled && !row->filled;
    row->filled = filled;
    return row;
}

bool
Interface_AddSpriteLock(
    struct Interface* ui,
    int asset,
    bool filled)
{
    struct ShownAsset* row;

    assert(ui);
    row = set_asset_loaded(&ui->assets, asset, filled);
    if( row->held )
        return false;
    row->held = LOCK_OWNED;
    ui->assets.locked_count++;
    return true;
}

void
Interface_BorrowSprite(
    struct Interface* ui,
    int asset,
    bool filled)
{
    struct ShownAsset* row;

    assert(ui);
    row = set_asset_loaded(&ui->assets, asset, filled);
    ui->assets.locked_count += !row->held;
    row->held = LOCK_BORROWED;
}

void
Interface_ReturnSprite(
    struct Interface* ui,
    int asset)
{
    assert(ui);
    assert(asset > 0);
    if( asset >= ui->assets.asset_id_end || ui->assets.by_asset_id[asset].held != LOCK_BORROWED )
        return; /* it was on no node */
    ui->assets.by_asset_id[asset].held = LOCK_NONE;
    ui->assets.locked_count--;
}

static struct ShownByName*
find_named_asset(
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
Interface_SetNamedAsset(
    struct Interface* ui,
    enum InterfaceAssetKind what,
    int name,
    int asset,
    bool filled)
{
    bool const is_first = Interface_AddSpriteLock(ui, asset, filled);
    struct ShownAssets* const assets = &ui->assets;
    struct ShownByName* named = find_named_asset(assets, what, name);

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
    assets->has_new_loaded |= what == INTERFACE_MODEL && filled && named->shown_model != asset;
    return is_first;
}

void
Interface_SetAssetLoaded(
    struct Interface* ui,
    int asset,
    bool filled)
{
    assert(ui);
    assert(asset > 0);
    if( asset < ui->assets.asset_id_end && ui->assets.by_asset_id[asset].held )
        (void)set_asset_loaded(&ui->assets, asset, filled);
}

int
Interface_NextAsset(
    struct Interface const* ui,
    int asset)
{
    assert(ui);
    assert(asset >= 0);
    while( ++asset < ui->assets.asset_id_end )
        if( ui->assets.by_asset_id[asset].held )
            return asset;
    return 0;
}

/* ---- let go ---- */

static void
mark_used(
    struct ShownAssets* assets,
    int asset)
{
    if( asset > 0 && asset < assets->asset_id_end && assets->by_asset_id[asset].held == LOCK_OWNED )
        assets->by_asset_id[asset].held = LOCK_IN_USE;
}

static void
mark_named_used(
    struct ShownAssets* assets,
    enum InterfaceAssetKind what,
    int name)
{
    struct ShownByName const* const named = name < 0 ? NULL : find_named_asset(assets, what, name);

    if( !named )
        return;
    mark_used(assets, named->asset);
    mark_used(assets, named->shown_model);
}

/* All of a node that can be an asset: what v3's bake (ui/uitree_build.c) and the scripts' ops
 * write. */
static void
mark_node_assets(
    struct ShownAssets* assets,
    struct UITree const* tree,
    int32_t node)
{
    mark_used(assets, UITree_CompItemSceneId(tree, node));
    switch( UITree_CompType(tree, node) )
    {
    case UIELEM_RS_GRAPHIC:
        mark_used(assets, UITree_CompRsGraphic(tree, node)->scene_id);
        mark_used(assets, UITree_CompRsGraphic(tree, node)->scene_id_active);
        break;
    case UIELEM_RS_MODEL:
        mark_named_used(
            assets, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->gamecache_model_id);
        mark_named_used(assets, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->active_model_id);
        mark_named_used(assets, INTERFACE_ANIMATION, UITree_CompRsModel(tree, node)->anim_seq_id);
        mark_named_used(
            assets, INTERFACE_ANIMATION, UITree_CompRsModel(tree, node)->active_anim_seq_id);
        break;
    case UIELEM_RS_INV:
        for( int i = 0; i < UI_INV_SLOT_OFFSET_MAX; i++ )
            mark_used(assets, UITree_InvSlots(tree, node)->bg_scene_id[i]);
        break;
    case UIELEM_BUILTIN_MINIMAP:
        mark_used(assets, UITree_CompMinimap(tree, node)->mask_scene_id);
        break;
    case UIELEM_BUILTIN_COMPASS:
        mark_used(assets, UITree_CompSprite(tree, node)->mask_scene_id);
        break;
    default:
        break;
    }
}

/* Those that no node has, nor hides under a plugin's. The fonts stay: there are few. The last list,
 * which may be drawn again, has icons that the tree asked `host` for as it was made. */
static void
release_unused_assets(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;
    struct UITree const* const tree = ui->tree;
    int named = 0;

    if( !assets->scan_is_due &&
        assets->locked_count < assets->locked_after_scan + SCAN_AFTER_NEW_LOCKS )
        return;
    if( ui->unpacking.group )
        return; /* no node has those yet */
    UITREE_SCAN_METER(tree);
    for( int32_t node = UITree_LiveFirst(tree); node >= 0; node = UITree_LiveNext(tree, node) )
        mark_node_assets(assets, tree, node);
    ItemCovers_RemoveStale(ui);
    for( int i = 0; i < ui->item_covers.count; i++ )
        if( ui->item_covers.rows[i].node.incarnation )
        {
            mark_used(assets, ui->item_covers.rows[i].icon);
            mark_used(assets, ui->item_covers.rows[i].game_icon);
        }
    for( int i = 0; assets->listed && i < ui->list.count; i++ )
        mark_used(assets, ui->list.cmds[i].scene_id);
    for( int i = 0; assets->listed && i < assets->pending_count; i++ )
        mark_used(assets, assets->pending_sprites[i].asset);
    for( int i = 0; i < assets->named_count; i++ )
    {
        if( assets->named[i].what == INTERFACE_FONT )
            mark_used(assets, assets->named[i].asset);
        if( assets->by_asset_id[assets->named[i].asset].held == LOCK_IN_USE )
            assets->named[named++] = assets->named[i];
        else if( assets->named[i].shown_model )
            Interface_AddRequest(
                ui,
                (struct InterfaceRequest){ .kind = INTERFACE_HIDE_MODEL,
                                           .name = assets->named[i].name });
    }
    assets->named_count = named;
    for( int asset = 1; asset < assets->asset_id_end; asset++ )
        if( assets->by_asset_id[asset].held == LOCK_IN_USE )
            assets->by_asset_id[asset].held = LOCK_OWNED;
        else if( assets->by_asset_id[asset].held == LOCK_OWNED )
        {
            assets->by_asset_id[asset].held = LOCK_NONE;
            assets->locked_count--;
            Interface_AddRequest(
                ui, (struct InterfaceRequest){ .kind = INTERFACE_UNLOCK_ASSET, .asset = asset });
        }
    assets->locked_after_scan = assets->locked_count;
    assets->scan_is_due = false;
}

void
Interface_ReleaseAllAssets(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;

    assert(ui);
    for( int i = 0; i < assets->named_count; i++ )
        if( assets->named[i].shown_model )
            Interface_AddRequest(
                ui,
                (struct InterfaceRequest){ .kind = INTERFACE_HIDE_MODEL,
                                           .name = assets->named[i].name });
    for( int asset = 1; asset < assets->asset_id_end; asset++ )
    {
        if( assets->by_asset_id[asset].held == LOCK_OWNED )
            Interface_AddRequest(
                ui, (struct InterfaceRequest){ .kind = INTERFACE_UNLOCK_ASSET, .asset = asset });
        assets->by_asset_id[asset].held = LOCK_NONE;
    }
    assets->named_count = 0;
    assets->pending_count = 0;
    assets->locked_count = 0;
}

void
Interface_PrepareList(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;

    assert(ui);
    release_unused_assets(ui);
    for( int i = 0; assets->has_new_loaded && i < assets->named_count; i++ )
    {
        struct ShownByName* const named = &assets->named[i];

        if( named->what != INTERFACE_MODEL || named->shown_model == named->asset ||
            !assets->by_asset_id[named->asset].filled )
            continue;
        named->shown_model = named->asset;
        Interface_AddRequest(
            ui,
            (struct InterfaceRequest){
                .kind = INTERFACE_SHOW_MODEL, .name = named->name, .asset = named->asset });
    }
}

/* ---- a picture that is not there yet ---- */

static void
add_pending_sprite(
    struct ShownAssets* assets,
    struct ShownLate late)
{
    if( assets->pending_count == assets->late_cap )
    {
        assets->late_cap = assets->late_cap ? assets->late_cap * 2 : 32;
        assets->pending_sprites = ToriMem_Realloc(
            ToriMem_Ui(),
            assets->pending_sprites,
            (size_t)assets->late_cap * sizeof(*assets->pending_sprites));
        assert(assets->pending_sprites);
    }
    assets->pending_sprites[assets->pending_count++] = late;
}

/* NULL: it is one of many on its node, as in the inventories of old caches: that has nothing until
 * it is filled. */
static struct ShownOnNode*
find_node_sprite(
    struct ShownAssets* assets,
    struct UITree const* tree,
    int32_t node)
{
    if( node < 0 || UITree_CompType(tree, node) == UIELEM_RS_INV )
        return NULL;
    if( node >= assets->on_nodes_cap )
    {
        int const cap = (int)tree->component_capacity;

        assets->node_sprites = ToriMem_Realloc(
            ToriMem_Ui(), assets->node_sprites, (size_t)cap * sizeof(*assets->node_sprites));
        assert(assets->node_sprites);
        memset(
            assets->node_sprites + assets->on_nodes_cap,
            0,
            (size_t)(cap - assets->on_nodes_cap) * sizeof(*assets->node_sprites));
        assets->on_nodes_cap = cap;
    }
    return assets->node_sprites[node].list == assets->list_count ? NULL
                                                                 : &assets->node_sprites[node];
}

/* What its node wants if that is filled, else what it had in the list before. That one is locked
 * still, for release_unused_assets() has looked at that list. */
static void
resolve_entry_sprite(
    struct Interface* ui,
    int at)
{
    struct ShownAssets* const assets = &ui->assets;
    struct UITreeEmitDesc* const entry = &ui->list.cmds[at];
    struct ShownOnNode* const had = find_node_sprite(assets, ui->tree, entry->node_index);

    /* One that was let go is another picture by now: mark_node_assets() does not know this kind of
     * node. */
    assert(entry->scene_id < assets->asset_id_end);
    assert(assets->by_asset_id[entry->scene_id].held);
    if( !assets->by_asset_id[entry->scene_id].filled )
    {
        add_pending_sprite(
            assets, (struct ShownLate){ at, had ? entry->node_index : -1, entry->scene_id });
        if( had && had->list == assets->list_count - 1 &&
            had->incarnation == UITree_CompIncarnation(ui->tree, entry->node_index) )
            entry->scene_id = had->asset;
    }
    if( had )
        *had = (struct ShownOnNode){ UITree_CompIncarnation(ui->tree, entry->node_index),
                                     assets->list_count,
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
ShownAssets_ResolveList(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;
    struct ShownByName const* font = NULL;

    assets->list_count++;
    assets->listed = true;
    assets->pending_count = 0;
    assets->has_new_loaded = false;
    ui->world_entry = -1;
    for( int i = 0; i < ui->list.count; i++ )
    {
        struct UITreeEmitDesc* const entry = &ui->list.cmds[i];

        if( entry->kind == UITREE_EMIT_WORLD )
            ui->world_entry = i;
        else if( entry->kind == UITREE_EMIT_TEXT )
        {
            if( !font || font->name != entry->font_id )
                font = find_named_asset(assets, INTERFACE_FONT, entry->font_id);
            entry->font_id = font ? font->asset : -1;
        }
        else if(
            entry->kind == UITREE_EMIT_SPRITE && entry->scene_id > 0 &&
            !is_click_mark(ui->tree, entry->node_index) )
            resolve_entry_sprite(ui, i);
    }
}

bool
ShownAssets_ResolvePending(struct Interface* ui)
{
    struct ShownAssets* const assets = &ui->assets;
    int left = 0;

    assets->listed = true;
    if( !assets->has_new_loaded )
        return false;
    assets->has_new_loaded = false;
    for( int i = 0; i < assets->pending_count; i++ )
    {
        struct ShownLate const late = assets->pending_sprites[i];

        if( !assets->by_asset_id[late.asset].filled )
        {
            assets->pending_sprites[left++] = late;
            continue;
        }
        ui->list.cmds[late.at].scene_id = late.asset;
        if( late.node >= 0 )
            assets->node_sprites[late.node].asset = late.asset;
    }
    if( left == assets->pending_count )
        return false;
    assets->pending_count = left;
    return true;
}

void
Interface_SkipList(struct Interface* ui)
{
    assert(ui);
    ui->assets.list_count += 2; /* what was in the last one may be let go */
    ui->assets.listed = false;
    ui->assets.pending_count = 0;
}
