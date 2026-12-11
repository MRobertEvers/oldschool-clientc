#ifndef RSCACHE_FORMS_MISC_COMPONENT_FORMS_H
#define RSCACHE_FORMS_MISC_COMPONENT_FORMS_H

/*
 * Interface components (`struct RSCache_Dat2Component`, dat2 interfaces
 * archives). A component file is IF1 or IF3 by its own first byte (255 = IF3),
 * so a form carries a body for each, plus the encoder.
 *
 *   form                IF1 / IF3 type-6 model ids   IF3 body          encode
 *   component_osrs_v1   u16, 65535 = -1              OldSchool         yes
 *   component_osrs_v2   i32                          OldSchool         yes
 *   component_osrs_launch_v1
 *                       u16, 65535 = -1              OldSchool launch  yes
 *                                                    (revision 1): no
 *                                                    mode bytes, no
 *                                                    type-0/6/9 extras,
 *                                                    type-5 tiling bool
 *   component_rs2_v1    u16, 65535 = -1 (IF1)        RS2 (634/643):    yes
 *                                                    versioned header,
 *                                                    key bindings, 20
 *                                                    hooks, 5 triggers
 *
 * OldSchool 237 widened the model ids (RuneLite InterfaceLoader, commit
 * c2e1eb3). The revision table names a form (misc.component); without a
 * profile, RSCache_Dat2ComponentDecodeRevOsrs picks v1 or v2 from the
 * interfaces reference table's version, which is data.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include <stdint.h>

struct RSCache_Buffer;
struct RSCache_Dat2Component;

struct RSCache_ComponentForm
{
    const char* name;
    /** IF1 body (the file's first byte is not 255). */
    void (*decode_if1)(
        struct RSCache_Dat2Component* self,
        struct RSCache_Buffer* buf);
    /** IF3 body (first byte 255, or an RS2 version byte). */
    void (*decode_if3)(
        struct RSCache_Dat2Component* self,
        struct RSCache_Buffer* buf);
    /** Writes IF1 or IF3 by `self->if3`; `out_capacity` is at least
     *  RSCache_Dat2ComponentEncodeIf3Bound. Returns 0 for a record the
     *  layout cannot carry. */
    uint32_t (*encode)(
        const struct RSCache_Dat2Component* self,
        uint8_t* out,
        uint32_t out_capacity);
};

extern const struct RSCache_ComponentForm component_osrs_v1;
extern const struct RSCache_ComponentForm component_osrs_v2;
extern const struct RSCache_ComponentForm component_osrs_launch_v1;
extern const struct RSCache_ComponentForm component_rs2_v1;

#endif
