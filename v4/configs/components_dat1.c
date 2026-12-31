/* The interfaces of a cache of 2004 (dat1), numbered as all others here.
 *
 * It has one row of components, up to some 14,000. One of them is the interface itself, and those
 * under it are its own; packets and scripts name each by its place in the row. Everything here
 * names a component by its interface << 16 | its place there. So they are given such a number as
 * they are read: the place of the interface << 16 | their own place in the row. A packet to the
 * server has the lower half alone, which is the number that he knows.
 *
 * A picture is named by a word there, "miscgraphics,3", and v3 gives it a number when it is first
 * decoded. Scene knows it by that number, and may want it again. */
#include "configs/configs_internal.h"
#include "cs1vm/cs1_opcode.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/torirs_sprite_from_rscache.h"
#include "engine/torirs_types.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "revision/text_markup.h"
#include "task/asyncio.h"
#include "ui/ifstore.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    NO_ROOT = 0xffff
};

/* ---- which interface each is of ---- */

static void
stop(
    int component,
    int root,
    int other)
{
    TORIRS_ERR("configs: component %d is in interface %d and in %d\n", component, root, other);
    exit(1);
}

/* The cache says it of each; and what a layer has in it must be of the same one, or a component
 * would have two numbers. */
static void
check_children(
    struct Dat1Components const* all,
    struct IfStore const* store,
    int component)
{
    IfDef def;

    IfStore_Decode(store, component, &def);
    if( def.type != RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
        return;
    for( int i = 0; i < def.children_count; i++ )
    {
        int child;
        int x;
        int y;

        RSCache_Dat1ComponentViewChild(&def, i, &child, &x, &y);
        if( IfStore_Has(store, child) && all->roots[child] != all->roots[component] )
            stop(child, all->roots[child], all->roots[component]);
    }
}

void
Dat1Components_Read(struct Configs* c)
{
    struct IfStore const* const store = dat1_buildcache_get_interfaces_store(c->mounts.dat1_bc);
    struct Dat1Components* const all = &c->dat1.components;
    int first;
    int count;

    all->count = IfStore_Count(store);
    assert(all->count < NO_ROOT);
    all->roots = ToriMem_Alloc(ToriMem_Assets(), (size_t)(all->count + 1) * sizeof(*all->roots));
    assert(all->roots);
    for( int i = 0; i <= all->count; i++ )
        all->roots[i] = NO_ROOT;
    for( int root = 0; root < all->count; root++ )
        if( IfStore_ChildRange(store, root, &first, &count) )
            for( int i = 0; i < count; i++ )
                all->roots[IfStore_Member(store, first + i)] = (uint16_t)root;
    for( int i = 0; i < all->count; i++ )
        if( IfStore_Has(store, i) )
            check_children(all, store, i);
}

int
Dat1Components_NumberOf(
    struct Configs* c,
    int place)
{
    struct Dat1Components const* const all = &c->dat1.components;

    if( place < 0 || place >= all->count || all->roots[place] == NO_ROOT )
        return -1;
    return all->roots[place] << 16 | place;
}

int
Configs_FindInterfaceFor(
    struct Configs const* c,
    int code)
{
    struct Dat1Components const* const all = &c->dat1.components;
    IfDef def;

    assert(code > 0);
    for( int i = 0; i < all->count; i++ )
    {
        struct IfStore const* const store = dat1_buildcache_get_interfaces_store(c->mounts.dat1_bc);

        if( !IfStore_Has(store, i) )
            continue;
        IfStore_Decode(store, i, &def);
        if( def.clientCode == code )
            return all->roots[i];
    }
    return -1;
}

/* ---- an interface ---- */

/* Two of a condition's operations name a component: whose items are counted. */
static void
renumber_script(
    struct Configs* c,
    int* script,
    int length)
{
    static uint8_t const k_operands[CS1_OP_PUSH_CONSTANT + 1] = {
        [CS1_OP_STAT_LEVEL] = 1,       [CS1_OP_STAT_BASE_LEVEL] = 1, [CS1_OP_STAT_XP] = 1,
        [CS1_OP_INV_COUNT] = 2,        [CS1_OP_PUSH_VARP] = 1,       [CS1_OP_STAT_XP_REMAINING] = 1,
        [CS1_OP_PUSH_VARP_SCALED] = 1, [CS1_OP_INV_CONTAINS] = 2,    [CS1_OP_VARP_TESTBIT] = 2,
        [CS1_OP_PUSH_VARBIT] = 1,      [CS1_OP_PUSH_CONSTANT] = 1,
    };
    int at = 0;

    while( at < length && script[at] > CS1_OP_RETURN && script[at] <= CS1_OP_PUSH_CONSTANT )
    {
        int const op = script[at];

        if( (op == CS1_OP_INV_COUNT || op == CS1_OP_INV_CONTAINS) && at + 1 < length )
            script[at + 1] = Dat1Components_NumberOf(c, script[at + 1]);
        at += 1 + k_operands[op];
    }
}

/* So that Scene can have it again. */
static void
note_picture(
    struct Configs* c,
    int number,
    char const* words)
{
    struct Dat1Components* const all = &c->dat1.components;
    int const at = number - DAT1_SPRITE_ID_BASE;

    if( at < 0 )
        return;
    if( at >= all->picture_cap )
    {
        int const cap = at + 256;

        all->pictures =
            ToriMem_Realloc(ToriMem_Assets(), all->pictures, (size_t)cap * sizeof(*all->pictures));
        assert(all->pictures);
        memset(
            all->pictures + all->picture_cap,
            0,
            (size_t)(cap - all->picture_cap) * sizeof(*all->pictures));
        all->picture_cap = cap;
    }
    snprintf(all->pictures[at].words, sizeof(all->pictures[at].words), "%s", words);
}

static void
renumber(
    struct Configs* c,
    struct ToriRS_Component* component)
{
    component->id = Dat1Components_NumberOf(c, component->id);
    component->parent_id = Dat1Components_NumberOf(c, component->parent_id);
    component->over_layer_id = Dat1Components_NumberOf(c, component->over_layer_id);
    for( int i = 0; i < component->scripts_count; i++ )
        if( component->scripts[i] )
            renumber_script(c, component->scripts[i], component->scripts_lengths[i]);
    if( component->sprite_ref[0] )
        note_picture(c, component->graphic, component->sprite_ref);
    if( component->sprite_active_ref[0] )
        note_picture(c, component->graphic_active, component->sprite_active_ref);
    for( int i = 0; component->inv_slots && i < TORIRS_INV_SLOT_MAX; i++ )
        if( component->inv_slots->sprite_ref[i][0] )
            note_picture(
                c, component->inv_slots->graphic_id[i], component->inv_slots->sprite_ref[i]);
}

/* `<` is a letter in 2004 (revision/text_markup.h). */
static void
escape_angle_brackets(struct ToriRS_Component* component)
{
    char texts[2][TORIRS_COMPONENT_TEXT_MAX];
    struct ToriRS_ComponentStringsIn strings;
    struct ToriRS_Component const before = *component;

    if( !strchr(component->text, '<') && !strchr(component->active_text, '<') )
        return;
    TextMarkup_EscapeAngleBrackets(component->text, texts[0], sizeof(texts[0]));
    TextMarkup_EscapeAngleBrackets(component->active_text, texts[1], sizeof(texts[1]));
    strings = (struct ToriRS_ComponentStringsIn){
        .sprite_ref = before.sprite_ref,
        .sprite_active_ref = before.sprite_active_ref,
        .text = texts[0],
        .active_text = texts[1],
        .option = before.option,
        .target_verb = before.target_verb,
        .target_base = before.target_base,
    };
    for( int i = 0; i < TORIRS_MENU_ACTION_SLOTS; i++ )
        strings.ops[i] = before.ops[i];
    /* It frees the block that it is given, and all but the two texts are read from that. */
    component->strings = NULL;
    ToriRS_ComponentSetStrings(component, &strings);
    ToriMem_Free(ToriMem_Assets(), before.strings);
}

struct ToriRS_ComponentPack const*
Dat1Components_Find(
    struct Configs* c,
    int group)
{
    struct ToriRS_ComponentPack* found = CacheProvider_ComponentPackGet(c->provider, group);

    if( found )
        return found;
    /* `group` is one under which others are: a component has no interface of its own. */
    if( group < 0 || group >= c->dat1.components.count || c->dat1.components.roots[group] != group )
        return NULL;
    found = Dat1_ComponentPackDecodeResident(c->provider, group);
    assert(found);
    for( int i = 0; i < found->component_count; i++ )
    {
        renumber(c, &found->components[i]);
        escape_angle_brackets(&found->components[i]);
    }
    CacheProvider_ComponentPackAdd(c->provider, group, found);
    return found;
}

/* ---- a picture again ---- */

struct Task_PictureAgain
{
    struct ToriRS_Task task;
    struct CacheProvider* provider;
    int number;
    char words[DAT1_PICTURE_WORDS];
};

/* All in memory: it is unpacked in one go, as when it was read with its interface. */
static enum ToriRS_TaskStep
again_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_PictureAgain* const self = (struct Task_PictureAgain*)task;
    struct ToriRS_Sprite* const sprite = ToriRS_SpriteFromDat1Ref(
        dat1_buildcache_get_media_2d_graphics_jagfile((struct Dat1BuildCache*)self->provider),
        self->words);

    (void)pass;
    if( sprite )
        CacheProvider_SpriteAdd(self->provider, self->number, sprite);
    return PT_ENDED;
}

static void
again_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Assets(), task);
}

/* The provider's way to load a sprite by its number, of which v3 has none for this cache. */
static struct ToriRS_Task*
load_picture(
    struct CacheProvider* provider,
    int number)
{
    static struct ToriRS_TaskVTable const k_again = { .step = again_step, .free = again_free };
    struct Dat1Provider const* const own = (struct Dat1Provider const*)provider->vtable;
    struct Dat1Components const* const all = &own->configs->dat1.components;
    int const at = number - DAT1_SPRITE_ID_BASE;
    struct Task_PictureAgain* self;

    if( CacheProvider_SpriteHas(provider, number) || at < 0 || at >= all->picture_cap ||
        !all->pictures[at].words[0] )
        return NULL;
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_again;
    strcpy(self->task.name, "PictureAgain");
    self->provider = provider;
    self->number = number;
    snprintf(self->words, sizeof(self->words), "%s", all->pictures[at].words);
    return &self->task;
}

void
Dat1Provider_Take(struct Configs* c)
{
    struct Dat1Provider* const own = &c->dat1.provider;

    own->vtable = *c->provider->vtable;
    own->vtable.Task_SpriteLoad = load_picture;
    own->configs = c;
    c->provider->vtable = &own->vtable;
}

void
Dat1Components_Free(struct Dat1Components* all)
{
    ToriMem_Free(ToriMem_Assets(), all->roots);
    ToriMem_Free(ToriMem_Assets(), all->pictures);
}
