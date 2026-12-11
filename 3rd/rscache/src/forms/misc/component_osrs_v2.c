/*
 * component_osrs_v2: OldSchool interfaces from 237 -- type 6's model ids are
 * i32. See component_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "component_forms.h"

static void
component_osrs_v2_decode_if1(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    component_if1_get(self, buf, component_model_i32_get);
}

static void
component_osrs_v2_decode_if3(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    component_if3_osrs_get(self, buf, component_model_i32_get);
}

static uint32_t
component_osrs_v2_encode(
    const struct RSCache_Dat2Component* self,
    uint8_t* out,
    uint32_t out_capacity)
{
    return component_osrs_put(self, component_model_i32_put, out, out_capacity);
}

const struct RSCache_ComponentForm component_osrs_v2 = {
    .name = "component_osrs_v2",
    .decode_if1 = component_osrs_v2_decode_if1,
    .decode_if3 = component_osrs_v2_decode_if3,
    .encode = component_osrs_v2_encode,
};
