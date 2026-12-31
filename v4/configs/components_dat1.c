/* The interfaces of a cache of 2004 (dat1), numbered as all others here.
 *
 * It has one row of components, up to some 14,000. One of them is the interface itself, and those
 * under it are its own; packets and scripts name each by its place in the row. Everything here
 * names a component by its interface << 16 | its place there. So they are given such a number as
 * they are read: the place of the interface << 16 | their own place in the row. A packet to the
 * server has the lower half alone, which is the number that he knows. */
#include "configs/configs_internal.h"
#include "cs1vm/cs1_opcode.h"
#include "engine/torirs_types.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "revision/text_markup.h"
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
exit_on_shared_component(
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
check_children_interface(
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
            exit_on_shared_component(child, all->roots[child], all->roots[component]);
    }
}

void
Dat1Components_ReadInterfaces(struct Configs* c)
{
    struct IfStore const* const store = c->dat1.files.interfaces;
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
            check_children_interface(all, store, i);
}

int
Dat1Components_FindId(
    struct Configs* c,
    int place)
{
    struct Dat1Components const* const all = &c->dat1.components;

    if( place < 0 || place >= all->count || all->roots[place] == NO_ROOT )
        return -1;
    return all->roots[place] << 16 | place;
}

int
Configs_FindInterfaceWithClientCode(
    struct Configs const* c,
    int code)
{
    struct Dat1Components const* const all = &c->dat1.components;
    IfDef def;

    assert(code > 0);
    for( int i = 0; i < all->count; i++ )
    {
        struct IfStore const* const store = c->dat1.files.interfaces;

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
renumber_condition(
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
            script[at + 1] = Dat1Components_FindId(c, script[at + 1]);
        at += 1 + k_operands[op];
    }
}

static void
renumber_component(
    struct Configs* c,
    struct ToriRS_Component* component)
{
    component->id = Dat1Components_FindId(c, component->id);
    component->parent_id = Dat1Components_FindId(c, component->parent_id);
    component->over_layer_id = Dat1Components_FindId(c, component->over_layer_id);
    for( int i = 0; i < component->scripts_count; i++ )
        if( component->scripts[i] )
            renumber_condition(c, component->scripts[i], component->scripts_lengths[i]);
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

bool
Dat1Components_IsInterface(
    struct Configs const* c,
    int place)
{
    struct Dat1Components const* const all = &c->dat1.components;

    return place >= 0 && place < all->count && all->roots[place] == place;
}

void
Dat1Components_ConvertInterface(
    struct Configs* c,
    struct ToriRS_ComponentPack* read)
{
    for( int i = 0; i < read->component_count; i++ )
    {
        renumber_component(c, &read->components[i]);
        escape_angle_brackets(&read->components[i]);
    }
}

void
Dat1Components_Free(struct Dat1Components* all)
{
    ToriMem_Free(ToriMem_Assets(), all->roots);
}
