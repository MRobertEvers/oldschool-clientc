#include "telemetry/telemetry.h"
#include "task_static_sprites_load.h"
#include "mem/torirs_mem.h"

#include "engine/cache_provider.h"
#include "engine/static_sprites.h"
#include "engine/uitree_scene_bridge.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_StaticSpritesLoad
{
    struct ToriRS_Task task;
    struct pt pt;

    struct CacheProvider* provider;
    struct UITreeSceneBridge* bridge;
    int slot;
};

static enum ToriRS_TaskStep
Task_StaticSpritesLoad_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_StaticSpritesLoad* self = (struct Task_StaticSpritesLoad*)base;

    assert(self->provider);
    assert(self->bridge);
    (void)pass;

    PT_BEGIN(&self->pt);

    /*
     * Pure bind pass: Task_UIBuilderAssetsLoad has already decoded every
     * `[sprite:…]` the profile declared and registered it under its section
     * name, so all this does is point the host's slots at the ones it draws
     * itself. Nothing here names an archive — a slot the profile did not
     * declare simply stays unbound, and the overlay that wanted it draws
     * nothing.
     *
     * Locals never survive a yield; there are none to survive here, and the
     * loop body no longer yields at all.
     */
    for( self->slot = 0; self->slot < STATIC_SPRITE_COUNT; self->slot++ )
    {
        char const* name = StaticSprite_SlotName((enum StaticSpriteSlot)self->slot);
        int sprite_id;
        int scene_id;

        if( UITreeSceneBridge_StaticSpriteSceneId(
                self->bridge, (enum StaticSpriteSlot)self->slot) > 0 )
            continue;

        sprite_id = CacheProvider_SpriteIdByName(self->provider, name);
        /* A name that resolved but whose sprite is not resident is bound all
         * the same: its read failed, and the bridge fills the slot when it
         * lands. Skipping it left the compass blank for the session. */
        if( sprite_id < 0 )
        {
            /* Era-absent or undeclared: leave the slot unbound. */
            /* REPORT and not LOG: TORIRS_LOG compiles out under NDEBUG, so
             * behind its own getenv this knob was dead in every optimised
             * build -- which is the only kind anyone runs on a phone. */
            if( ToriTelemetry_DebugEnv("TORIRS_STATIC_SPRITE_DEBUG") )
                TORIRS_REPORT("static_sprite: '%s' unresolved\n", name);
            continue;
        }

        scene_id = UITreeSceneBridge_EnsureStaticSprite(
            self->bridge, (enum StaticSpriteSlot)self->slot, sprite_id);
        if( ToriTelemetry_DebugEnv("TORIRS_STATIC_SPRITE_DEBUG") )
            TORIRS_REPORT(
                "static_sprite: '%s' sprite=%d scene=%d\n", name, sprite_id, scene_id);
    }
    UITreeSceneBridge_PublishFontIcons(self->bridge);

    PT_END(&self->pt);
}

static void
Task_StaticSpritesLoad_Free(struct ToriRS_Task* base)
{
    ToriMem_Free(ToriMem_Ui(), base);
}

static struct ToriRS_TaskVTable Task_StaticSpritesLoad_VTable = {
    .step = Task_StaticSpritesLoad_Step,
    .free = Task_StaticSpritesLoad_Free,
};

struct ToriRS_Task*
CreateTask_StaticSpritesLoad(
    struct CacheProvider* provider,
    struct UITreeSceneBridge* bridge)
{
    struct Task_StaticSpritesLoad* task;

    assert(provider);
    assert(bridge);

    task = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_StaticSpritesLoad_VTable;
    strncpy(task->task.name, "StaticSpritesLoad", sizeof(task->task.name) - 1);
    task->provider = provider;
    task->bridge = bridge;
    PT_INIT(&task->pt);
    return &task->task;
}
