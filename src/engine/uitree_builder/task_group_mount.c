/*
 * Task_GroupMount: an interface group's ComponentPack, what its bake reads, and the
 * bake. @see task_group_mount.h.
 */
#include "task_group_mount.h"

#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/uitree_from_component.h"
#include "engine/uitree_scene_bridge.h"
#include "game/rs_cs2_host.h"
#include "mem/torirs_mem.h"
#include "ui/uitree.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_GroupMount
{
    struct ToriRS_Task task;
    struct pt pt;
    struct RS_CS2Host* host;
    int group;
    int mount_parent_id;
    /* The loads asked of the assets table and not yet ended. */
    int join;
};

static void
group_mount_ask(
    struct Task_GroupMount* self,
    struct AssetKey key)
{
    (void)Assets_Await(self->host->provider->assets, key, &self->join);
}

static void
component_pack_ask(
    struct CacheProvider* provider,
    struct AssetKey key,
    int* join)
{
    (void)Assets_Await(provider->assets, key, join);
}

void
GroupMount_AskComponentPackParts(
    struct CacheProvider* provider,
    int group,
    int* join)
{
    struct ToriRS_ComponentPack* component_pack;

    assert(provider);
    assert(provider->assets);
    assert(join);
    component_pack = CacheProvider_ComponentPackGet(provider, group);
    assert(component_pack);
    for( int i = 0; i < component_pack->component_count; i++ )
    {
        struct ToriRS_Component const* c = &component_pack->components[i];
        if( c->graphic >= 0 )
            component_pack_ask(provider, AssetKey_Make(ASSET_KIND_SPRITE, c->graphic, 0), join);
        if( c->graphic_active >= 0 )
            component_pack_ask(
                provider, AssetKey_Make(ASSET_KIND_SPRITE, c->graphic_active, 0), join);
        for( int slot = 0; c->inv_slots && slot < TORIRS_INV_SLOT_MAX; slot++ )
            if( c->inv_slots->graphic_id[slot] > 0 )
                component_pack_ask(
                    provider,
                    AssetKey_Make(ASSET_KIND_SPRITE, c->inv_slots->graphic_id[slot], 0),
                    join);
        if( c->font_id >= 0 )
            component_pack_ask(
                provider, AssetKey_Make(ASSET_KIND_CONFIG, c->font_id, ASSET_CONFIG_FONT), join);
        if( c->model_type == 2 && c->model_id >= 0 )
            component_pack_ask(
                provider, AssetKey_Make(ASSET_KIND_CONFIG, c->model_id, ASSET_CONFIG_NPC), join);
        if( c->active_model_type == 2 && c->active_model_id >= 0 )
            component_pack_ask(
                provider,
                AssetKey_Make(ASSET_KIND_CONFIG, c->active_model_id, ASSET_CONFIG_NPC),
                join);
    }
}

void
GroupMount_AskComponentPackModels(
    struct CacheProvider* provider,
    int group,
    int* join)
{
    struct ToriRS_ComponentPack* component_pack;

    assert(provider);
    assert(provider->assets);
    assert(join);
    component_pack = CacheProvider_ComponentPackGet(provider, group);
    assert(component_pack);
    for( int i = 0; i < component_pack->component_count; i++ )
    {
        struct ToriRS_Component const* c = &component_pack->components[i];
        if( c->model_type == 1 && c->model_id >= 0 )
            component_pack_ask(provider, AssetKey_Make(ASSET_KIND_MODEL, c->model_id, 0), join);
        if( c->active_model_type == 1 && c->active_model_id >= 0 )
            component_pack_ask(
                provider, AssetKey_Make(ASSET_KIND_MODEL, c->active_model_id, 0), join);
    }
}

static int
group_mount_resolve_sprite(
    void* ud,
    int graphic_id)
{
    struct UITreeSceneBridge* bridge = (struct UITreeSceneBridge*)ud;

    assert(bridge);
    if( graphic_id < 0 )
        return -1;
    /* Bound, not ensured: a sprite whose read came back empty is filled when
     * it lands (UITreeSceneBridge_BindSprite) instead of blank for good. */
    return UITreeSceneBridge_BindSprite(bridge, graphic_id);
}

static int
group_mount_resolve_font(
    void* ud,
    int font_id)
{
    struct UITreeSceneBridge* bridge = (struct UITreeSceneBridge*)ud;

    assert(bridge);
    if( font_id < 0 )
        return -1;
    return UITreeSceneBridge_EnsureFont(bridge, font_id);
}

/*
 * The bake of a group not yet in the tree.
 *
 * A ComponentPack nobody mounted is not on screen yet, so it must not be drawn or
 * measured: unless it went under a parent of another group, its root is
 * hidden until an open clears it. Baked at the tree root and visible, a
 * speculatively baked panel is laid out against the whole canvas, and the
 * fixed-mode canvas is sized from the widest right-docked full-height column
 * in the tree (App_MeasureRightChromeStripWidth): the login arming of XP
 * tracker 729 baked a 264-wide right-docked column, so fixed mode grew the
 * canvas to 765+264 and left a 222px black band beside the frame.
 *
 * mount_hidden, not a native hide: it is the marker the spillover sweep and
 * a replacing mount use, and what an open knows how to undo.
 */
/* The inline mount's font: uploaded when it is resident; otherwise the node
 * keeps the cache id (the scene's id for it) and the host's continuation
 * uploads it when it lands. */
static int
group_mount_inline_resolve_font(
    void* ud,
    int font_id)
{
    struct RS_CS2Host* host = (struct RS_CS2Host*)ud;
    int resolved;

    assert(host);
    if( font_id < 0 )
        return -1;
    resolved = UITreeSceneBridge_EnsureFont(host->bridge, font_id);
    if( resolved < 0 && host->font_fill_continuation )
        host->font_fill_continuation(host->world_user, font_id);
    return resolved;
}

static int
group_mount_inline_resolve_sprite(
    void* ud,
    int graphic_id)
{
    struct RS_CS2Host* host = (struct RS_CS2Host*)ud;

    assert(host);
    return group_mount_resolve_sprite(host->bridge, graphic_id);
}

static void
group_mount_bake_pack(
    struct UITree* tree,
    struct ToriRS_ComponentPack* component_pack,
    int group,
    int mount_parent_id,
    int (*resolve_sprite)(void*, int),
    int (*resolve_font)(void*, int),
    void* ud)
{
    int32_t root_idx;
    int const parent_group = (mount_parent_id >> 16) & 0xffff;

    assert(component_pack);
    (void)UITree_BuildFromComponentPack(tree, component_pack, resolve_sprite, resolve_font, ud);

    root_idx = UITree_FindByComponentId(tree, group << 16);
    if( root_idx >= 0 && mount_parent_id > 0 && parent_group > 0 && parent_group != group )
    {
        int32_t parent_idx = UITree_FindByComponentId(tree, mount_parent_id);
        if( parent_idx >= 0 )
            UITree_Reparent(tree, root_idx, parent_idx);
    }
    if( root_idx >= 0 && UITree_CompParent(tree, root_idx) < 0 &&
        !UITree_InterfaceParentIsMountedGroup(tree, group) )
        (void)UITree_SetMountHiddenAt(tree, root_idx, 1);

    UITree_LayoutResolve(tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
}

static void
group_mount_bake(struct Task_GroupMount* self)
{
    struct ToriRS_ComponentPack* component_pack =
        CacheProvider_ComponentPackGet(self->host->provider, self->group);

    group_mount_bake_pack(
        self->host->tree,
        component_pack,
        self->group,
        self->mount_parent_id,
        group_mount_resolve_sprite,
        group_mount_resolve_font,
        self->host->bridge);
}

bool
GroupMount_Inline(
    struct RS_CS2Host* host,
    int group,
    int mount_parent_id)
{
    struct ToriRS_ComponentPack* component_pack;

    assert(host);
    assert(host->tree);
    assert(host->bridge);
    assert(host->provider);
    assert(group > 0);
    if( UITree_GroupPresent(host->tree, group) )
        return true;
    component_pack = CacheProvider_ComponentPackRequire(host->provider, group);
    if( !component_pack )
        return false;
    group_mount_bake_pack(
        host->tree,
        component_pack,
        group,
        mount_parent_id,
        group_mount_inline_resolve_sprite,
        group_mount_inline_resolve_font,
        host);
    if( host->pack_models_continuation )
        host->pack_models_continuation(host->world_user, group);
    return true;
}

static enum ToriRS_TaskStep
Task_GroupMount_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_GroupMount* self = (struct Task_GroupMount*)task;

    (void)pass;
    PT_BEGIN(&self->pt);
    group_mount_ask(self, AssetKey_Make(ASSET_KIND_IF_GROUP, self->group, 0));
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->join);
    if( !CacheProvider_ComponentPackHas(self->host->provider, self->group) )
    {
        TORIRS_ERR("group mount: ComponentPack %d is not in the cache\n", self->group);
        PT_EXIT(&self->pt);
    }
    GroupMount_AskComponentPackParts(self->host->provider, self->group, &self->join);
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->join);

    /* Whoever asked has gone (its join detached): nobody reaches into the
     * group, so it is not put in the tree. */
    if( !self->task.join )
        PT_EXIT(&self->pt);
    if( UITree_GroupPresent(self->host->tree, self->group) )
        PT_EXIT(&self->pt);
    group_mount_bake(self);
    if( self->host->pack_models_continuation )
        self->host->pack_models_continuation(self->host->world_user, self->group);
    PT_END(&self->pt);
}

static void
Task_GroupMount_Free(struct ToriRS_Task* task)
{
    struct Task_GroupMount* self = (struct Task_GroupMount*)task;

    assert(self);
    /* Freed mid-wait (its queue freed whole): the table stops counting. */
    if( self->join > 0 )
        Assets_Unjoin(self->host->provider->assets, &self->join);
    ToriMem_Free(ToriMem_Ui(), self);
}

static struct ToriRS_TaskVTable Task_GroupMount_VTable = {
    .step = Task_GroupMount_Step,
    .free = Task_GroupMount_Free,
};

struct ToriRS_Task*
CreateTask_GroupMount(
    struct RS_CS2Host* host,
    int group,
    int mount_parent_id)
{
    struct Task_GroupMount* self;

    assert(host);
    assert(host->provider);
    assert(host->provider->assets);
    assert(host->tree);
    assert(group > 0);
    self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &Task_GroupMount_VTable;
    strncpy(self->task.name, "GroupMount", sizeof(self->task.name) - 1);
    self->host = host;
    self->group = group;
    self->mount_parent_id = mount_parent_id;
    PT_INIT(&self->pt);
    return &self->task;
}
