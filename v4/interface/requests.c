/* What the interface asks for, and how one is unpacked: its sprites and fonts first, then its nodes
 * are made, then their models. */
#include "engine/torirs_types.h"
#include "engine/uitree_from_component.h"
#include "interface/interface.h"
#include "interface/interface_own.h"
#include "mem/torirs_mem.h"

#include <assert.h>

void
Interface_Ask(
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
Interface_NextRequest(
    struct Interface* ui,
    struct InterfaceRequest* request)
{
    struct Unpacking const* const u = &ui->unpacking;

    assert(ui);
    assert(request);
    if( ui->requests_given < ui->request_count )
    {
        *request = ui->requests[ui->requests_given++];
        return true;
    }
    ui->requests_given = ui->request_count = 0;
    if( !u->group )
        return false;
    if( !u->components )
        *request =
            (struct InterfaceRequest){ .kind = INTERFACE_FIND_COMPONENTS, .group = u->group };
    else
        *request = (struct InterfaceRequest){ .kind = INTERFACE_LOCK,
                                              .group = u->group,
                                              .what = u->wanted[u->answered].what,
                                              .name = u->wanted[u->answered].name };
    return true;
}

/* ---- unpacked ---- */

/* `name` -1: none. */
static void
want(
    struct Unpacking* u,
    enum InterfaceAssetKind what,
    int name)
{
    if( name < 0 )
        return;
    if( u->wanted_count == u->wanted_cap )
    {
        u->wanted_cap = u->wanted_cap ? u->wanted_cap * 2 : 64;
        u->wanted =
            ToriMem_Realloc(ToriMem_Ui(), u->wanted, (size_t)u->wanted_cap * sizeof(*u->wanted));
        assert(u->wanted);
    }
    u->wanted[u->wanted_count++] = (struct WantedAsset){ .what = what, .name = name };
}

/* As v3's bake asks for them (UITree_PushBuildComponent), or used_next() fails. */
static void
want_sprites_and_fonts(struct Unpacking* u)
{
    for( int i = 0; i < u->components->component_count; i++ )
    {
        struct ToriRS_Component const* const c = &u->components->components[i];

        if( c->type == TORIRS_COMPONENT_TEXT || c->type == TORIRS_COMPONENT_INV_TEXT )
            want(u, INTERFACE_FONT, c->font_id);
        else if( c->type == TORIRS_COMPONENT_GRAPHIC )
        {
            want(u, INTERFACE_SPRITE, c->graphic);
            want(u, INTERFACE_SPRITE, c->graphic_active);
        }
        else if( c->type == TORIRS_COMPONENT_INV && c->inv_slots )
            for( int slot = 0; slot < UI_INV_SLOT_OFFSET_MAX && slot < TORIRS_INV_SLOT_MAX; slot++ )
                if( c->inv_slots->graphic_id[slot] > 0 )
                    want(u, INTERFACE_SPRITE, c->inv_slots->graphic_id[slot]);
    }
}

/* The bake writes the cache's numbers of models as they are. */
static void
want_models(
    struct Unpacking* u,
    struct UITree const* tree)
{
    struct UITreeNodeSet const* const nodes = UITree_GroupNodes(tree, u->group);

    for( int i = 0; nodes && i < nodes->count; i++ )
    {
        int32_t const node = nodes->slots[i];

        if( UITree_CompType(tree, node) != UIELEM_RS_MODEL )
            continue;
        want(u, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->gamecache_model_id);
        want(u, INTERFACE_MODEL, UITree_CompRsModel(tree, node)->active_model_id);
        want(u, INTERFACE_ANIMATION, UITree_CompRsModel(tree, node)->anim_seq_id);
    }
}

static struct WantedAsset
used_next(
    struct Unpacking* u,
    enum InterfaceAssetKind what,
    int name)
{
    assert(u->used < u->answered);
    assert(u->wanted[u->used].what == what);
    assert(u->wanted[u->used].name == name);
    return u->wanted[u->used++];
}

/* What v3's bake writes for a sprite and for a font. */
static int
number_of_sprite(
    void* u,
    int graphic)
{
    return used_next(u, INTERFACE_SPRITE, graphic).asset;
}

static int
name_of_font(
    void* u,
    int font)
{
    return used_next(u, INTERFACE_FONT, font).name;
}

/* The nodes are made; or it is unpacked, if they are and their models are here too. */
static void
handle_all_answered(struct Interface* ui)
{
    struct Unpacking* const u = &ui->unpacking;

    if( !u->made )
    {
        (void)UITree_BuildFromComponentPack(
            ui->tree, u->components, number_of_sprite, name_of_font, u);
        assert(u->used == u->wanted_count);
        Interface_Hang(ui, u->group, -1);
        u->made = true;
        u->wanted_count = u->answered = 0;
        want_models(u, ui->tree);
    }
    if( u->answered == u->wanted_count )
        u->group = 0;
}

void
Interface_Unpack(
    struct Interface* ui,
    int group)
{
    assert(ui);
    assert(group > 0);
    assert(!ui->unpacking.group);
    assert(!Interface_IsUnpacked(ui, group));
    ui->unpacking.group = group;
    ui->unpacking.components = NULL;
    ui->unpacking.made = false;
    ui->unpacking.wanted_count = ui->unpacking.answered = ui->unpacking.used = 0;
}

void
Interface_SetComponents(
    struct Interface* ui,
    struct InterfaceRequest const* asked,
    struct ToriRS_ComponentPack const* components)
{
    struct Unpacking* const u = &ui->unpacking;

    assert(ui);
    assert(asked->kind == INTERFACE_FIND_COMPONENTS);
    assert(asked->group == u->group);
    if( !components )
    {
        u->group = 0;
        return;
    }
    u->components = components;
    want_sprites_and_fonts(u);
    if( u->wanted_count == 0 )
        handle_all_answered(ui);
}

bool
Interface_SetAsset(
    struct Interface* ui,
    struct InterfaceRequest const* asked,
    int asset,
    bool filled)
{
    struct Unpacking* const u = &ui->unpacking;
    bool is_first;

    assert(ui);
    assert(asked->kind == INTERFACE_LOCK);
    assert(asked->group == u->group);
    assert(u->wanted[u->answered].what == asked->what);
    assert(u->wanted[u->answered].name == asked->name);
    u->wanted[u->answered++].asset = asset;
    is_first = asked->what == INTERFACE_SPRITE
                   ? Interface_TakeSprite(ui, asset, filled)
                   : Interface_TakeNamed(ui, asked->what, asked->name, asset, filled);
    if( u->answered == u->wanted_count )
        handle_all_answered(ui);
    return is_first;
}
