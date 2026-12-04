#include "render/renderer_launch.h"

#include <assert.h>
#include <stddef.h>

bool
ToriRS_RendererKindIsSoftware(enum ToriRS_RendererKind kind)
{
    return kind == TORIRS_RENDERER_KIND_SOFTWARE || kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ||
           kind == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF;
}

static bool
renderer_launch_has(unsigned mask, enum ToriRS_RendererKind kind)
{
    return (mask & TORIRS_RENDERER_KIND_BIT(kind)) != 0;
}

/* The lane's own default, with no flag and no pick. */
static enum ToriRS_RendererKind
renderer_launch_lane_default(struct ToriRS_RendererLaunchAsk const* ask)
{
    if( ask->lane == TORIRS_RENDERER_LANE_ANDROID )
    {
        /* The GPU painter (owner, 2026-12-03: "GPU Painter"). ES 3 only where
         * the device says it has it: on one that does not, asking for an ES 3
         * context first is a failed start in every launch's log. */
        if( ask->gles3_offered && renderer_launch_has(ask->built, TORIRS_RENDERER_KIND_GLES3) )
            return TORIRS_RENDERER_KIND_GLES3;
        if( renderer_launch_has(ask->built, TORIRS_RENDERER_KIND_GLES2) )
            return TORIRS_RENDERER_KIND_GLES2;
    }
    return TORIRS_RENDERER_KIND_SOFTWARE;
}

enum ToriRS_RendererKind
ToriRS_RendererLaunchDefault(struct ToriRS_RendererLaunchAsk const* ask)
{
    assert(ask);
    assert(renderer_launch_has(ask->built, TORIRS_RENDERER_KIND_SOFTWARE));
    if( ask->flag_kind >= 0 )
    {
        assert(ask->flag_kind < TORIRS_RENDERER_KIND_COUNT);
        /* A flag this build cannot honour was refused at parse time. */
        assert(renderer_launch_has(ask->built, (enum ToriRS_RendererKind)ask->flag_kind));
        return (enum ToriRS_RendererKind)ask->flag_kind;
    }
    return renderer_launch_lane_default(ask);
}

enum ToriRS_RendererKind
ToriRS_RendererLaunchPick(
    struct ToriRS_RendererLaunchAsk const* ask,
    enum ToriRS_RendererLaunchFrom* out_from)
{
    enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_DEFAULT;
    enum ToriRS_RendererKind kind;

    assert(ask);
    kind = ToriRS_RendererLaunchDefault(ask);
    if( ask->flag_kind >= 0 )
        from = TORIRS_RENDERER_LAUNCH_FROM_FLAG;
    /* A stored value past the last kind is a newer build's renderer; the
     * store keeps it, the launch takes the default. */
    else if( ask->saved_pick > 0 && ask->saved_pick - 1 < TORIRS_RENDERER_KIND_COUNT &&
             renderer_launch_has(ask->built, (enum ToriRS_RendererKind)(ask->saved_pick - 1)) &&
             renderer_launch_has(ask->launchable, (enum ToriRS_RendererKind)(ask->saved_pick - 1)) )
    {
        from = TORIRS_RENDERER_LAUNCH_FROM_SAVED;
        kind = (enum ToriRS_RendererKind)(ask->saved_pick - 1);
    }
    if( out_from )
        *out_from = from;
    return kind;
}

enum ToriRS_RendererKind
ToriRS_RendererLaunchFallback(enum ToriRS_RendererKind failed, unsigned built)
{
    assert((int)failed >= 0);
    assert((int)failed < (int)TORIRS_RENDERER_KIND_COUNT);
    assert(!ToriRS_RendererKindIsSoftware(failed));
    if( failed == TORIRS_RENDERER_KIND_GLES3_DEPTH && renderer_launch_has(built, TORIRS_RENDERER_KIND_GLES2_DEPTH) )
        return TORIRS_RENDERER_KIND_GLES2_DEPTH;
    if( (failed == TORIRS_RENDERER_KIND_GLES3 || failed == TORIRS_RENDERER_KIND_GLES3_OS235SAILING ||
         failed == TORIRS_RENDERER_KIND_GLES3_OS241TFA) &&
        renderer_launch_has(built, TORIRS_RENDERER_KIND_GLES2) )
        return TORIRS_RENDERER_KIND_GLES2;
    return TORIRS_RENDERER_KIND_SOFTWARE;
}
