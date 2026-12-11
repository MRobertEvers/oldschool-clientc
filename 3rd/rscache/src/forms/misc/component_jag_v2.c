/*
 * component_jag_v2: the 245.2 / 254 / 289 clients' component record. See
 * component_jag_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "component_jag_forms.h"

#include "../../datatypes/dat1_config_component.h"
#include "../../rsbuffer.h"

#include <string.h>

/* v2: 245.2, 254, 289. */
static void
component_jag_v2_read(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    v->type = g1(inb);
    v->buttonType = g1(inb);
    v->clientCode = g2_12(inb);
    v->width = g2_12(inb);
    v->height = g2_12(inb);
    v->alpha = g1(inb);

    component_jag_scripts_get(inb, v);

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
    {
        v->scroll = g2_12(inb);
        v->hide = g1(inb) == 1;
        v->children_count = g2_12(inb);
        v->children = inb->data + inb->position;
        inb->position += (uint32_t)v->children_count * 6u;
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
        inb->position += 3;

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        v->draggable = g1(inb) == 1;
        v->interactable = g1(inb) == 1;
        v->usable = g1(inb) == 1;
        v->swappable = g1(inb) == 1;
        v->marginX = g1(inb);
        v->marginY = g1(inb);
        component_jag_inv_slots_get(inb, v);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT )
        v->fill = g1(inb) == 1;

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT || v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
    {
        v->center = g1(inb) == 1;
        v->font = g1(inb);
        v->shadowed = g1(inb) == 1;
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        v->text = component_jag_str_get(inb);
        v->activeText = component_jag_str_get(inb);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED || v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT ||
        v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
        v->colour = g4_1234(inb);

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT || v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        v->activeColour = g4_1234(inb);
        v->overColour = g4_1234(inb);
        v->activeOverColour = g4_1234(inb);
    }

    component_jag_tail_get(inb, v);
}

const struct RSCache_Dat1ComponentForm component_jag_v2 = {
    .name = "component_jag_v2",
    .read = component_jag_v2_read,
};
