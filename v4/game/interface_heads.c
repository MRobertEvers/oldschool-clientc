/*
 * The head of an npc that is there, on a component (IF_SETNPCHEAD_ACTIVE): as the server has it,
 * who may have given it another head than its type's (NPC_INFO's HEAD_CUSTOM). And it follows him:
 * the component shows his next head when that changes, until something else is put there.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h" /* v3's names of what is no model of the cache */
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/recipes.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "interface/values.h"
#include "mem/torirs_mem.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>

struct FollowedHead
{
    struct UITreeNodeRef node;
    int npc; /* the server's number */
    uint32_t spawn_serial;
    int name; /* of the head that it has from here */
};

/* -1: he has none. */
static int
lock_head(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    static struct SceneRecipe recipe;
    struct WorldNpcOverride const* const custom = GameWorld_GetNpcHeadOverride(core->world, npc);

    if( custom->active && custom->mirror )
        return GameCore_LockPlayerHead(core);
    if( !custom->active || npc->npc_id < 0 )
        return GameCore_LockNpcHead(core, npc->npc_id);
    Recipe_NpcHead(&recipe, Configs_Npc(core->configs, npc->npc_id), custom);
    if( recipe.count == 0 )
        return -1; /* the server took it */
    return GameCore_BodyForComponent(
        core,
        UITREE_SCENE_NPC_HEAD_CUSTOM_BASE |
            (int)(custom->serial & UITREE_SCENE_NPC_HEAD_CUSTOM_MASK),
        &recipe);
}

void
GameCore_ShowActiveNpcHead(
    struct GameCore* core,
    int32_t node,
    int slot)
{
    struct FollowedHeads* const heads = &core->heads;
    struct WorldEntity_NPC const* const npc = GameWorld_FindNpc(core->world, slot);
    struct FollowedHead head;

    assert(node >= 0);
    if( !npc )
        return;
    head = (struct FollowedHead){ .node = Interface_NodeRef(core->interface, node),
                                  .npc = slot,
                                  .spawn_serial = npc->spawn_serial,
                                  .name = lock_head(core, npc) };
    if( head.name < 0 && !GameWorld_GetNpcHeadOverride(core->world, npc)->active )
        return; /* his type has none */
    Interface_SetModel(core->interface, node, head.name);
    for( int i = heads->count - 1; i >= 0; i-- )
        if( Interface_ResolveNode(core->interface, heads->items[i].node) == node )
            heads->items[i] = heads->items[--heads->count];
    if( heads->count == heads->cap )
    {
        heads->cap = heads->cap ? heads->cap * 2 : 8;
        heads->items =
            ToriMem_Realloc(ToriMem_Ui(), heads->items, (size_t)heads->cap * sizeof(*heads->items));
        assert(heads->items);
    }
    heads->items[heads->count++] = head;
}

void
GameCore_UpdateActiveNpcHeads(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    struct FollowedHeads* const heads = &core->heads;

    for( int i = heads->count - 1; i >= 0; i-- )
    {
        struct FollowedHead* const head = &heads->items[i];
        int32_t const node = Interface_ResolveNode(core->interface, head->node);

        if( node < 0 || Interface_ShownModel(core->interface, node) != head->name )
            *head = heads->items[--heads->count]; /* closed, or something else is there */
        else if( head->npc == npc->server_slot && head->spawn_serial == npc->spawn_serial )
        {
            head->name = lock_head(core, npc);
            Interface_SetModel(core->interface, node, head->name);
        }
    }
}
