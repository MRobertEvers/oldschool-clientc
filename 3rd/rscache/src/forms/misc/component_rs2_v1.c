/*
 * component_rs2_v1: RS2 (634/643-era) interfaces. IF1 reads as OldSchool's
 * u16-model reading; IF3 is a different shape (component_if3_rs2_get), written
 * back by component_if3_rs2_write. See component_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "component_forms.h"

static void
component_rs2_v1_decode_if1(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    component_if1_get(self, buf, component_model_u16_get);
}

static uint32_t
component_rs2_v1_encode(
    const struct RSCache_Dat2Component* self,
    uint8_t* out,
    uint32_t out_capacity)
{
    return component_rs2_put(self, out, out_capacity);
}

const struct RSCache_ComponentForm component_rs2_v1 = {
    .name = "component_rs2_v1",
    .decode_if1 = component_rs2_v1_decode_if1,
    .decode_if3 = component_if3_rs2_get,
    .encode = component_rs2_v1_encode,
};
