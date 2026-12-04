#include "world_entity.h"

#include "entity_scenery.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Loc-inspection gating (entity_scenery.h). Process-wide rather than per-World
 * because both consumers — the pick classifier and the minimenu builder — are
 * handed a World but no tool state, and the tools are a property of the client
 * session, not of a scene. */
static int g_scenery_debug_env = -1;
static bool g_scenery_tools_active = false;

bool
WorldEntity_SceneryDebugEnabled(void)
{
#if !TORIRS_LOC_PROVENANCE
    /* Compiled out (entity_scenery.h): there is no record to show. */
    return false;
#endif
    if( g_scenery_debug_env < 0 )
        g_scenery_debug_env = getenv("TORIRS_LOC_DEBUG") != NULL;
    return g_scenery_debug_env != 0;
}

bool
WorldEntity_SceneryPickInactive(void)
{
    return WorldEntity_SceneryDebugEnabled() || g_scenery_tools_active;
}

void
WorldEntity_SceneryDebugSetTools(bool active)
{
    g_scenery_tools_active = active;
}

uint8_t
WorldEntity_SceneryApplyPlacementOps(
    struct WorldEntity_SceneryInfo* info,
    unsigned op_mask,
    char const* const* replacements,
    bool* out_has_action)
{
    uint8_t overrides = 0;
    bool has_action = false;

    assert(info);
    assert(replacements);
    assert(out_has_action);

    for( int i = 0; i < 5; i++ )
    {
        bool const slot_kept = (op_mask & (1u << i)) != 0;
        char const* replacement = replacements[i];
        char const* label = NULL;

        assert(replacement);
        if( !slot_kept || replacement[0] )
            overrides |= (uint8_t)(1 << i);

        if( !slot_kept )
            label = "";
        else if( replacement[0] != '\0' )
            label = replacement;

        if( label )
        {
            memset(info->actions[i].name, 0, sizeof(info->actions[i].name));
            snprintf(info->actions[i].name, sizeof(info->actions[i].name), "%s", label);
        }
        if( info->actions[i].name[0] != '\0' )
            has_action = true;
    }

    *out_has_action = has_action;
    return overrides;
}

void
World_EntityListInit(struct World_EntityList* list)
{
    assert(list);
    memset(list, 0, sizeof(*list));
    World_EntityPoolInit(&list->scenery, (int)sizeof(struct WorldEntity_Scenery));
    /* The movers: a scene holds tens of them, a crowd a few hundred, and
     * graphics and projectiles come and go in ones. Pages of 8 and 16. */
    World_EntityPoolInitSmall(&list->player, (int)sizeof(struct WorldEntity_Player), 3);
    World_EntityPoolInitSmall(&list->npc, (int)sizeof(struct WorldEntity_NPC), 4);
    World_EntityPoolInitSmall(&list->projectile, (int)sizeof(struct WorldEntity_Projectile), 3);
    World_EntityPoolInitSmall(&list->spotanim, (int)sizeof(struct WorldEntity_Spotanim), 4);
    World_EntityPoolInit(
        &list->plugin_object, (int)sizeof(struct WorldEntity_PluginObject));
    World_EntityPoolInit(&list->obj_stack, (int)sizeof(struct WorldEntity_ObjStack));
}

void
World_EntityListFree(struct World_EntityList* list)
{
    if( !list )
        return;
    World_EntityPoolFree(&list->scenery);
    World_EntityPoolFree(&list->player);
    World_EntityPoolFree(&list->npc);
    World_EntityPoolFree(&list->projectile);
    World_EntityPoolFree(&list->spotanim);
    World_EntityPoolFree(&list->plugin_object);
    World_EntityPoolFree(&list->obj_stack);
}
