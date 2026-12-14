#include "trspk_prep.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
trspk_prep_budget_init(
    struct TRSPK_PrepBudget* budget,
    const char* prep_target_us,
    const char* prep_slice_us,
    uint64_t default_target_us,
    uint64_t default_slice_us)
{
    assert(budget);
    assert(default_target_us > 0u);
    assert(default_slice_us > 0u);
    memset(budget, 0, sizeof(*budget));
    budget->prep_target_us =
        prep_target_us && prep_target_us[0] ? strtoull(prep_target_us, NULL, 0) : default_target_us;
    budget->prep_slice_us = prep_slice_us && prep_slice_us[0] ? strtoull(prep_slice_us, NULL, 0) : default_slice_us;
    budget->prep_floor_us = 2000u;
    budget->prep_inplace_us = 10000u;
    budget->prep_stage_wait_us = 25000u;
}

uint64_t
trspk_prep_slice_us(
    const struct TRSPK_PrepBudget* budget,
    uint64_t render_us)
{
    uint64_t spent_us;
    uint64_t slice_us;
    assert(budget);
    spent_us = budget->frame_elapsed_us + render_us;
    slice_us = spent_us < budget->prep_target_us ? budget->prep_target_us - spent_us : 0u;
    if( slice_us < budget->prep_floor_us )
        slice_us = budget->prep_floor_us;
    if( slice_us > budget->prep_slice_us )
        slice_us = budget->prep_slice_us;
    return slice_us;
}

uint64_t
trspk_prep_stage_wait_slice_us(
    const struct TRSPK_PrepBudget* budget,
    uint64_t render_us)
{
    uint64_t slice_us;
    assert(budget);
    slice_us = trspk_prep_slice_us(budget, render_us);
    if( budget->frame_elapsed_us + render_us < 2u * budget->prep_target_us )
        return slice_us;
    return slice_us > budget->prep_stage_wait_us ? slice_us : budget->prep_stage_wait_us;
}
