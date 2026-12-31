/*
 * dat1 interface components (`struct RSCache_Dat1ComponentView`): the runs the
 * two record variants share (component_jag_forms.h). Moved verbatim from
 * src/datatypes/dat1_config_component.c.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "component_jag_forms.h"

#include "../../datatypes/dat1_config_component.h"
#include "../../rsbuffer.h"

#include <string.h>

static struct RSCache_Dat1ComponentStr
component_jag_str_get(struct RSCache_Buffer* inb)
{
    struct RSCache_Dat1ComponentStr s;
    uint32_t const at = inb->position < inb->size ? inb->position : inb->size;
    uint32_t end = at;

    while( end < inb->size && inb->data[end] != '\n' )
        end++;
    s.p = (const char*)(inb->data + at);
    s.len = (int)(end - at);
    inb->position = end < inb->size ? end + 1 : end;
    return s;
}

/* As component_jag_str_get, with an empty string read as none. */
static struct RSCache_Dat1ComponentStr
component_jag_str_or_none_get(struct RSCache_Buffer* inb)
{
    struct RSCache_Dat1ComponentStr s = component_jag_str_get(inb);
    if( s.len == 0 )
        s.p = NULL;
    return s;
}

/* Overlayer, comparators and scripts: the same in both variants. */
static void
component_jag_scripts_get(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    int overlayer = g1(inb);
    if( overlayer == 0 )
        overlayer = -1;
    else
        overlayer = ((overlayer - 1) << 8) + g1(inb);
    v->overlayer = overlayer;

    v->comparator_count = g1(inb);
    v->comparators = inb->data + inb->position;
    inb->position += (uint32_t)v->comparator_count * 3u;

    v->scripts_count = g1(inb);
    v->scripts = inb->data + inb->position;
    for( int i = 0; i < v->scripts_count; i++ )
    {
        int opcodeCount = g2_12(inb);
        inb->position += (uint32_t)opcodeCount * 2u;
    }
}

/* An inventory's 20 slots and its five ops, after its flags: the same in
 * both variants. */
static void
component_jag_inv_slots_get(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    v->has_inv_slots = true;
    for( int i = 0; i < RSCACHE_DAT1_COMPONENT_INV_SLOTS; i++ )
    {
        if( g1(inb) == 1 )
        {
            v->invSlotOffsetX[i] = (int16_t)g2s_12(inb);
            v->invSlotOffsetY[i] = (int16_t)g2s_12(inb);
            v->invSlotGraphic[i] = component_jag_str_or_none_get(inb);
        }
    }
    v->has_iop = true;
    for( int i = 0; i < RSCACHE_DAT1_COMPONENT_IOPS; i++ )
        v->iop[i] = component_jag_str_or_none_get(inb);
}

/* Graphic, model, inventory text, target and option: the same in both
 * variants. */
static void
component_jag_tail_get(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    int const type = v->type;
    int const buttonType = v->buttonType;

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_GRAPHIC )
    {
        v->graphic = component_jag_str_get(inb);
        v->activeGraphic = component_jag_str_get(inb);
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_MODEL )
    {
        int model = g1(inb);
        if( model != 0 )
        {
            v->modelType = 1;
            v->model = ((model - 1) << 8) + g1(inb);
        }

        int activeModel = g1(inb);
        if( activeModel != 0 )
        {
            v->activeModelType = 1;
            v->activeModel = ((activeModel - 1) << 8) + g1(inb);
        }

        int anim = g1(inb);
        v->anim = anim == 0 ? -1 : ((anim - 1) << 8) + g1(inb);

        int activeAnim = g1(inb);
        v->activeAnim = activeAnim == 0 ? -1 : ((activeAnim - 1) << 8) + g1(inb);

        v->zoom = g2_12(inb);
        v->xan = g2_12(inb);
        v->yan = g2_12(inb);
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_INV_TEXT )
    {
        v->center = g1(inb) == 1;
        v->font = g1(inb);
        v->shadowed = g1(inb) == 1;
        v->colour = g4_1234(inb);
        v->marginX = g2s_12(inb);
        v->marginY = g2s_12(inb);
        v->interactable = g1(inb) == 1;
        v->has_iop = true;
        for( int i = 0; i < RSCACHE_DAT1_COMPONENT_IOPS; i++ )
            v->iop[i] = component_jag_str_or_none_get(inb);
    }

    if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TARGET ||
        type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        v->targetVerb = component_jag_str_get(inb);
        v->targetText = component_jag_str_get(inb);
        v->targetMask = g2_12(inb);
    }

    if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_OK ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TOGGLE ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_SELECT ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CONTINUE )
    {
        v->option = component_jag_str_get(inb);
        if( v->option.len == 0 )
        {
            /* The button's own word when the cache leaves it empty. */
            char const* word = "Select";
            if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_OK )
                word = "Ok";
            else if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CONTINUE )
                word = "Continue";
            v->option.p = word;
            v->option.len = (int)strlen(word);
        }
    }
}

