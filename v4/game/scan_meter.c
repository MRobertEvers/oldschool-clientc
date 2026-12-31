/* v3's meter of lookups that walk the whole tree of the interface although nothing in it has
 * changed (UITREE_SCAN_METER): it is closed once a frame, here, and judged as v3 does
 * (main/main_trace.c). In a build with asserts, or a run that asks for it
 * (TORIRS_SCAN_METER_STRICT=1, v3's), a frame that keeps walking stops the client. */
#include "game/core.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "telemetry/telemetry.h"
#include "ui/uitree.h"

#include <assert.h>
#include <stdlib.h>

void
GameCore_CheckScanMeter(struct GameCore* core)
{
#if defined(NDEBUG)
    bool const stops = core->config.strict_lookups;
#else
    bool const stops = true;
#endif
    int const trace = ToriTelemetry_Level(TORI_TELEM_SRC_SCAN_METER);
    struct UITreeScanMeterReport r;
    bool over;

    /* Off, a walk costs one load and a branch. */
    g_uitree_scan_meter_armed = stops || TORI_TELEM_ON(SCAN_METER);
    if( !core->interface || !g_uitree_scan_meter_armed )
        return;
    over = Interface_EndScanMeterFrame(core->interface, &r);
    core->steady_frames += r.steady && core->picture.world_order;
    if( trace && r.scans > 0 )
        TORI_TELEM_LINE(
            SCAN_METER,
            "scan_meter: steady=%d window=%.2f scans=%u nodes=%llu tree=%u top=%s x%u\n",
            r.steady,
            r.window_walks,
            r.scans,
            (unsigned long long)r.nodes,
            r.component_count,
            r.top.site ? r.top.site : "-",
            r.top.scans);
    if( !over || (!stops && r.top.site == core->reported_tree_walk) )
        return;
    core->reported_tree_walk = r.top.site; /* said once */
    TORIRS_ERR(
        "uitree: frames in which nothing changed walk the whole tree %.1f times each; most of all "
        "%s, %u times in %d frames. A lookup asks again for an answer that has not changed: keep "
        "it, also that there is none\n",
        r.window_walks,
        r.top.site ? r.top.site : "(nobody in this one)",
        r.top.scans,
        UITREE_SCAN_METER_WINDOW);
    if( !stops )
        return;
    fflush(stderr);
    abort();
}
