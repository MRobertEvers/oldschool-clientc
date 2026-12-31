/* What the interface asks for, and how one is unpacked: its sprites and fonts first, then its nodes
 * are made, then their models. */
#include "engine/torirs_types.h"
#include "engine/uitree_from_component.h"
#include "interface/interface.h"
#include "interface/interface_internal.h"
#include "mem/torirs_mem.h"

#include <assert.h>

void
Interface_AddRequest(
    struct Interface* ui,
    struct InterfaceRequest request)
{
    if( ui->request_count == ui->request_cap )
    {
        ui->request_cap = ui->request_cap ? ui->request_cap * 2 : 64;
        ui->requests = ToriMem_Realloc(
            ToriMem_Ui(), ui->requests, (size_t)ui->request_cap * sizeof(*ui->requests));
        assert(ui->requests);
    }
    ui->requests[ui->request_count++] = request;
}

bool
Interface_TakeRequest(
    struct Interface* ui,
    struct InterfaceRequest* request)
{
    struct UnpackState const* const u = &ui->unpacking;

    assert(ui);
    assert(request);
    if( ui->requests_taken < ui->request_count )
    {
        *request = ui->requests[ui->requests_taken++];
        return true;
    }
    ui->requests_taken = ui->request_count = 0;
    if( !u->group )
        return false;
    if( !u->components )
        *request =
            (struct InterfaceRequest){ .kind = INTERFACE_LOAD_COMPONENTS, .group = u->group };
    else
        *request = (struct InterfaceRequest){ .kind = INTERFACE_LOCK_ASSET,
                                              .group = u->group,
                                              .asset_kind = u->assets[u->answered_count].what,
                                              .name = u->assets[u->answered_count].name };
    return true;
}

/* ---- unpacked ---- */

/* `name` -1: none. */
static void
add_needed_asset(
    struct UnpackState* u,
    enum InterfaceAssetKind what,
    int name)
{
    if( name < 0 )
        return;
    if( u->asset_count == u->wanted_cap )
    {
        u->wanted_cap = u->wanted_cap ? u->wanted_cap * 2 : 64;
        u->assets =
            ToriMem_Realloc(ToriMem_Ui(), u->assets, (size_t)u->wanted_cap * sizeof(*u->assets));
        assert(u->assets);
    }
    u->assets[u->asset_count++] = (struct UnpackAsset){ .what = what, .name = name };
}

/* As v3's bake asks for them (UITree_PushBuildComponent), or take_next_asset() fails. */
static void
list_needed_sprites_and_fonts(struct UnpackState* u)
{
    for( int i = 0; i < u->components->component_count; i++ )
    {
        struct ToriRS_Component const* const c = &u->components->components[i];

        if( c->type == TORIRS_COMPONENT_TEXT || c->type == TORIRS_COMPONENT_INV_TEXT )
            add_needed_asset(u, INTERFACE_FONT, c->font_id);
        else if( c->type == TORIRS_COMPONENT_GRAPHIC )
        {
            add_needed_asset(u, INTERFACE_SPRITE, c->graphic);
            add_needed_asset(u, INTERFACE_SPRITE, c->graphic_active);
        }
        else if( c->type == TORIRS_COMPONENT_INV && c->inv_slots )
            for( int slot = 0; slot < UI_INV_SLOT_OFFSET_MAX && slot < TORIRS_INV_SLOT_MAX; slot++ )
                if( c->inv_slots->graphic_id[slot] > 0 )
                    add_needed_asset(u, INTERFACE_SPRITE, c->inv_slots->graphic_id[slot]);
    }
}

/* The bake writes the cache's numbers of models as they are. */
static void
list_needed_models(
    struct UnpackState* u,
    struct UITree const* tree)
{
    struct UITreeNodeSet const* const nodes = UITree_GroupNodes(tree, u->group);

    for( int i = 0; nodes && i < nodes->count; i++ )
    {
        int32_t const node = nodes->slots[i];

        if( UITree_CompType(tree, node) != UIELEM_RS_MODEL )
            continue;
        add_needed_asset(u, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->gamecache_model_id);
        add_needed_asset(u, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->active_model_id);
        add_needed_asset(u, INTERFACE_ANIMATION, UITree_CompRsModel(tree, node)->anim_seq_id);
    }
}

static struct UnpackAsset
take_next_asset(
    struct UnpackState* u,
    enum InterfaceAssetKind what,
    int name)
{
    assert(u->used_count < u->answered_count);
    assert(u->assets[u->used_count].what == what);
    assert(u->assets[u->used_count].name == name);
    return u->assets[u->used_count++];
}

/* What v3's bake writes for a sprite and for a font. */
static int
resolve_sprite(
    void* u,
    int graphic)
{
    return take_next_asset(u, INTERFACE_SPRITE, graphic).asset;
}

static int
resolve_font(
    void* u,
    int font)
{
    return take_next_asset(u, INTERFACE_FONT, font).name;
}

/* The nodes are made; or it is unpacked, if they are and their models are here too. */
static void
advance_unpacking(struct Interface* ui)
{
    struct UnpackState* const u = &ui->unpacking;

    if( !u->nodes_are_created )
    {
        (void)UITree_BuildFromComponentPack(
            ui->tree, u->components, resolve_sprite, resolve_font, u);
        assert(u->used_count == u->asset_count);
        Interface_AttachGroup(ui, u->group, -1);
        u->nodes_are_created = true;
        u->asset_count = u->answered_count = 0;
        list_needed_models(u, ui->tree);
    }
    if( u->answered_count == u->asset_count )
        u->group = 0;
}

void
Interface_StartUnpacking(
    struct Interface* ui,
    int group)
{
    assert(ui);
    assert(group > 0);
    assert(!ui->unpacking.group);
    assert(!Interface_IsUnpacked(ui, group));
    ui->unpacking.group = group;
    ui->unpacking.components = NULL;
    ui->unpacking.nodes_are_created = false;
    ui->unpacking.asset_count = ui->unpacking.answered_count = ui->unpacking.used_count = 0;
}

void
Interface_SetComponents(
    struct Interface* ui,
    struct InterfaceRequest const* asked,
    struct ToriRS_ComponentPack const* components)
{
    struct UnpackState* const u = &ui->unpacking;

    assert(ui);
    assert(asked->kind == INTERFACE_LOAD_COMPONENTS);
    assert(asked->group == u->group);
    if( !components )
    {
        u->group = 0;
        return;
    }
    u->components = components;
    list_needed_sprites_and_fonts(u);
    if( u->asset_count == 0 )
        advance_unpacking(ui);
}

bool
Interface_SetAsset(
    struct Interface* ui,
    struct InterfaceRequest const* asked,
    int asset,
    bool filled)
{
    struct UnpackState* const u = &ui->unpacking;
    bool is_first;

    assert(ui);
    assert(asked->kind == INTERFACE_LOCK_ASSET);
    assert(asked->group == u->group);
    assert(u->assets[u->answered_count].what == asked->asset_kind);
    assert(u->assets[u->answered_count].name == asked->name);
    u->assets[u->answered_count++].asset = asset;
    is_first = asked->asset_kind == INTERFACE_SPRITE
                   ? Interface_AddSpriteLock(ui, asset, filled)
                   : Interface_SetNamedAsset(ui, asked->asset_kind, asked->name, asset, filled);
    if( u->answered_count == u->asset_count )
        advance_unpacking(ui);
    return is_first;
}
