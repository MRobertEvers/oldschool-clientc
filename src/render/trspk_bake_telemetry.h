#ifndef RENDER_TRSPK_BAKE_TELEMETRY_H
#define RENDER_TRSPK_BAKE_TELEMETRY_H

/*
 * The bake profile (3rd/trspk/core/trspk_bake_profiling.h) is the telemetry
 * source bake_profile; this is the host's side of it, which 3rd/trspk cannot
 * include: backend.prof_on, asked once a frame, hands the self-meter the
 * hooks and clock reads the profile counted and says whether the source is
 * on. A renderer sets it with one line beside its other bake hooks:
 *
 *     backend.prof_on = TRSPK_BAKE_PROF_HOOK(TrspkBakeTelemetry_On);
 *
 * (NULL outside a BAKE_PROFILING=1 build.) Its backend.report says the
 * profile's lines and events as the source's too (TORI_TELEM_LINE / _EVENT).
 */

#include "core/trspk_bake_profiling.h"
#include "telemetry/telemetry.h"

#include <stdbool.h>
#include <stdint.h>

#if TORIRS_BAKE_PROFILING
static inline bool
TrspkBakeTelemetry_On(
    void* ctx,
    uint32_t hooks,
    uint32_t clock_reads)
{
    (void)ctx;
    ToriTelemetry_Meter(TORI_TELEM_SRC_BAKE_PROFILE, hooks, clock_reads);
    return TORI_TELEM_ON(BAKE_PROFILE) != 0;
}
#endif

#endif
