/*
 * component_rs2_v1: RS2 (634/643-era) interfaces. IF1 reads as OldSchool's
 * u16-model reading; IF3 is a different shape (component_if3_rs2_get). No
 * encoder. See component_forms.h.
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

const struct RSCache_ComponentForm component_rs2_v1 = {
    .name = "component_rs2_v1",
    .decode_if1 = component_rs2_v1_decode_if1,
    .decode_if3 = component_if3_rs2_get,
    .encode = 0,
};
