/* Reads an interface of a cache of 2004 (dat1) for Configs, and loads its sprites again for Scene.
 *
 * Such an interface names a sprite in words, "miscgraphics,3", and v3 numbers the sprite when it
 * first decodes it, with the interface. Scene asks for a sprite by its number, also after the
 * provider has evicted it: so the names are kept here. */
#include "configs/configs.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/torirs_sprite_from_rscache.h"
#include "engine/torirs_types.h"
#include "game/cache_reader.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    SPRITE_NAME_SIZE = 64
};

/* By a sprite's number - DAT1_SPRITE_ID_BASE. "": no interface has named that number. */
struct Dat1SpriteName
{
    char text[SPRITE_NAME_SIZE];
};

static void
remember_sprite_name(
    struct Dat1Loaders* all,
    int number,
    char const* name)
{
    int const at = number - DAT1_SPRITE_ID_BASE;

    if( at < 0 )
        return;
    if( at >= all->cap )
    {
        int const cap = at + 256;

        all->names =
            ToriMem_Realloc(ToriMem_Assets(), all->names, (size_t)cap * sizeof(*all->names));
        assert(all->names);
        memset(all->names + all->cap, 0, (size_t)(cap - all->cap) * sizeof(*all->names));
        all->cap = cap;
    }
    snprintf(all->names[at].text, sizeof(all->names[at].text), "%s", name);
}

static void
remember_sprite_names(
    struct Dat1Loaders* all,
    struct ToriRS_Component const* component)
{
    if( component->sprite_ref[0] )
        remember_sprite_name(all, component->graphic, component->sprite_ref);
    if( component->sprite_active_ref[0] )
        remember_sprite_name(all, component->graphic_active, component->sprite_active_ref);
    for( int i = 0; component->inv_slots && i < TORIRS_INV_SLOT_MAX; i++ )
        if( component->inv_slots->sprite_ref[i][0] )
            remember_sprite_name(
                all, component->inv_slots->graphic_id[i], component->inv_slots->sprite_ref[i]);
}

struct ToriRS_ComponentPack*
CacheReader_ReadDat1Interface(
    struct CacheReader* reader,
    int group)
{
    struct ToriRS_ComponentPack* const read =
        Dat1_ComponentPackDecodeResident(reader->provider, group);

    assert(read && "Configs says which there are");
    for( int i = 0; i < read->component_count; i++ )
        remember_sprite_names(&reader->dat1_loaders, &read->components[i]);
    return read;
}

/* ---- a sprite is loaded again ---- */

struct Task_LoadDat1Sprite
{
    struct ToriRS_Task task;
    struct CacheProvider* provider;
    int number;
    char name[SPRITE_NAME_SIZE];
};

/* All in memory: it is unpacked in one go, as when it was read with its interface. */
static enum ToriRS_TaskStep
load_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_LoadDat1Sprite* const self = (struct Task_LoadDat1Sprite*)task;
    struct ToriRS_Sprite* const sprite = ToriRS_SpriteFromDat1Ref(
        dat1_buildcache_get_media_2d_graphics_jagfile((struct Dat1BuildCache*)self->provider),
        self->name);

    (void)pass;
    if( sprite )
        CacheProvider_SpriteAdd(self->provider, self->number, sprite);
    return PT_ENDED;
}

static void
load_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Assets(), task);
}

/* CacheProviderVTable.Task_SpriteLoad. NULL: it is in memory, or no interface has named it. */
static struct ToriRS_Task*
create_sprite_load(
    struct CacheProvider* provider,
    int number)
{
    static struct ToriRS_TaskVTable const k_load = { .step = load_step, .free = load_free };
    struct Dat1Loaders const* const all = (struct Dat1Loaders const*)provider->vtable;
    int const at = number - DAT1_SPRITE_ID_BASE;
    struct Task_LoadDat1Sprite* self;

    if( CacheProvider_SpriteHas(provider, number) || at < 0 || at >= all->cap ||
        !all->names[at].text[0] )
        return NULL;
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_load;
    strcpy(self->task.name, "LoadDat1Sprite");
    self->provider = provider;
    self->number = number;
    snprintf(self->name, sizeof(self->name), "%s", all->names[at].text);
    return &self->task;
}

void
CacheReader_InstallDat1Loaders(struct CacheReader* reader)
{
    struct Dat1Loaders* const loader = &reader->dat1_loaders;

    loader->vtable = *reader->provider->vtable;
    loader->vtable.Task_SpriteLoad = create_sprite_load;
    loader->vtable.Task_SequenceLoad = CreateTask_LoadDat1Animation;
    reader->provider->vtable = &loader->vtable;
}
