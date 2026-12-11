#ifndef RSCACHE_FORMS_MISC_COMPONENT_JAG_FORMS_H
#define RSCACHE_FORMS_MISC_COMPONENT_JAG_FORMS_H

/*
 * dat1 interface components: the record body after a component's id
 * preamble, read in place into a `struct RSCache_Dat1ComponentView`
 * (src/datatypes/dat1_config_component.h; allocates nothing).
 *
 *   form               client                    differs
 *   component_jag_v1   225 (LostCity_JavaClient   no alpha byte, a one-byte
 *                      branch 225)                child count, an inventory
 *                                                 with no `swappable` flag, a
 *                                                 rect / text with two colours
 *                                                 after its colour, not three
 *   component_jag_v2   245.2, 254, 289
 *
 * The shared runs (strings, scripts, inventory slots, the tail) are
 * component_jag_parts.c.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

struct RSCache_Buffer;
struct RSCache_Dat1ComponentView;

struct RSCache_Dat1ComponentForm
{
    const char* name;
    void (*read)(
        struct RSCache_Buffer* inb,
        struct RSCache_Dat1ComponentView* v);
};

extern const struct RSCache_Dat1ComponentForm component_jag_v1;
extern const struct RSCache_Dat1ComponentForm component_jag_v2;

#endif
