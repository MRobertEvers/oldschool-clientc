#include "render/renderer_launch.h"

#include <assert.h>
#include <stddef.h>

bool
ToriRS_RendererKindIsSoftware(enum ToriRS_RendererKind kind)
{
    return kind == TORIRS_RENDERER_KIND_SOFTWARE || kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ||
           kind == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF;
}

bool
ToriRS_RendererKindAllowed(enum ToriRS_RendererKind kind, bool low_memory)
{
    return !low_memory || ToriRS_RendererKindIsSoftware(kind);
}

bool
ToriRS_RendererKindDrawsWorldOverlay(enum ToriRS_RendererKind kind)
{
    /* WebGL 1 z-buffer is the web's start-up fallback (no WebGL 2 here), so
     * it draws it too. Android's ES kinds have no pass for it (the editor is
     * not an Android program); the OSRS kinds key depth the client's way,
     * which the overlay's bias is not. */
    return kind == TORIRS_RENDERER_KIND_D3D9_DEPTH || kind == TORIRS_RENDERER_KIND_OPENGL3_DEPTH ||
           kind == TORIRS_RENDERER_KIND_WEBGL2_DEPTH || kind == TORIRS_RENDERER_KIND_WEBGL1_DEPTH;
}

bool
ToriRS_RendererKindTestsDepth(enum ToriRS_RendererKind kind)
{
    switch( kind )
    {
    case TORIRS_RENDERER_KIND_SOFTWARE:
    case TORIRS_RENDERER_KIND_OPENGL3:
    case TORIRS_RENDERER_KIND_GLES2:
    case TORIRS_RENDERER_KIND_D3D9:
    case TORIRS_RENDERER_KIND_WEBGL2:
    case TORIRS_RENDERER_KIND_WEBGL1:
    case TORIRS_RENDERER_KIND_GLES3:
        return false;
    default:
        assert(kind >= 0);
        assert(kind < TORIRS_RENDERER_KIND_COUNT);
        return true;
    }
}

static bool
renderer_launch_has(unsigned mask, enum ToriRS_RendererKind kind)
{
    return (mask & TORIRS_RENDERER_KIND_BIT(kind)) != 0;
}

char const*
ToriRS_RendererKindFlag(enum ToriRS_RendererKind kind)
{
    static char const* const flags[TORIRS_RENDERER_KIND_COUNT] = {
        [TORIRS_RENDERER_KIND_SOFTWARE] = "--soft3d",
        [TORIRS_RENDERER_KIND_OPENGL3] = "--opengl3",
        [TORIRS_RENDERER_KIND_OPENGL3_DEPTH] = "--opengl3-zbuffer",
        [TORIRS_RENDERER_KIND_GLES2] = "--gles2",
        [TORIRS_RENDERER_KIND_GLES2_DEPTH] = "--gles2-zbuffer",
        [TORIRS_RENDERER_KIND_D3D9] = "--d3d9",
        [TORIRS_RENDERER_KIND_D3D9_DEPTH] = "--d3d9-zbuffer",
        [TORIRS_RENDERER_KIND_WEBGL2] = "--webgl2",
        [TORIRS_RENDERER_KIND_WEBGL2_DEPTH] = "--webgl2-zbuffer",
        [TORIRS_RENDERER_KIND_WEBGL1] = "--webgl1",
        [TORIRS_RENDERER_KIND_WEBGL1_DEPTH] = "--webgl1-zbuffer",
        [TORIRS_RENDERER_KIND_GLES3] = "--gles3",
        [TORIRS_RENDERER_KIND_GLES3_DEPTH] = "--gles3-zbuffer",
        [TORIRS_RENDERER_KIND_SOFTWARE_DEPTH] = "--soft3d-zbuffer",
        [TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF] = "--soft3d-rszbuffer",
        [TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING] = "--webgl2-os235sailing",
        [TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING] = "--opengl3-os235sailing",
        [TORIRS_RENDERER_KIND_WEBGL2_OS241TFA] = "--webgl2-os241tfa",
        [TORIRS_RENDERER_KIND_OPENGL3_OS241TFA] = "--opengl3-os241tfa",
        [TORIRS_RENDERER_KIND_GLES3_OS235SAILING] = "--gles3-os235sailing",
        [TORIRS_RENDERER_KIND_GLES3_OS241TFA] = "--gles3-os241tfa",
        [TORIRS_RENDERER_KIND_D3D9_OS235SAILING] = "--d3d9-os235sailing",
        [TORIRS_RENDERER_KIND_D3D9_OS241TFA] = "--d3d9-os241tfa",
    };

    assert((int)kind >= 0);
    assert((int)kind < (int)TORIRS_RENDERER_KIND_COUNT);
    /* A kind appended without a flag here is caught by the test. */
    assert(flags[kind]);
    return flags[kind];
}

/* The lane's own default, with no flag and no pick. */
static enum ToriRS_RendererKind
renderer_launch_lane_default(struct ToriRS_RendererLaunchAsk const* ask)
{
    enum ToriRS_RendererKind depth = TORIRS_RENDERER_KIND_SOFTWARE;

    if( ask->lane == TORIRS_RENDERER_LANE_ANDROID )
    {
        /* The z-buffer (owner, 2026-12-29), as on the other lanes: the painter
         * goes from zone to zone in the order of depth, a vertex buffer each,
         * 660 times a frame from far away against the z-buffer's 98. ES 3 only
         * where the device says it has it: on one that does not, asking for an
         * ES 3 context first is a failed start in every launch's log. */
        if( ask->gles3_offered && renderer_launch_has(ask->built, TORIRS_RENDERER_KIND_GLES3_DEPTH) )
            return TORIRS_RENDERER_KIND_GLES3_DEPTH;
        if( renderer_launch_has(ask->built, TORIRS_RENDERER_KIND_GLES2) )
            return TORIRS_RENDERER_KIND_GLES2;
        return TORIRS_RENDERER_KIND_SOFTWARE;
    }
    /* Nothing is presented: a GPU context there is at best a hidden window
     * and at worst a failed start, and every headless golden is Soft3D's. */
    if( ask->headless )
        return TORIRS_RENDERER_KIND_SOFTWARE;
    /* The lane's depth-buffer renderer (owner, 2026-12-13): the world drawn
     * through a z-buffer, without the painter's per-frame ordering, which is
     * what made it the fastest kind on each lane it was measured on. */
    if( ask->lane == TORIRS_RENDERER_LANE_WEB )
        depth = TORIRS_RENDERER_KIND_WEBGL2_DEPTH;
    else if( ask->lane == TORIRS_RENDERER_LANE_DESKTOP )
        depth = TORIRS_RENDERER_KIND_OPENGL3_DEPTH;
    else if( ask->lane == TORIRS_RENDERER_LANE_WINDOWS )
        depth = TORIRS_RENDERER_KIND_D3D9_DEPTH;
    if( renderer_launch_has(ask->built, depth) )
        return depth;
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
        if( ToriRS_RendererKindAllowed((enum ToriRS_RendererKind)ask->flag_kind, ask->low_memory) )
            return (enum ToriRS_RendererKind)ask->flag_kind;
    }
    if( ask->low_memory )
        return TORIRS_RENDERER_KIND_SOFTWARE;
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
             renderer_launch_has(ask->launchable, (enum ToriRS_RendererKind)(ask->saved_pick - 1)) &&
             ToriRS_RendererKindAllowed((enum ToriRS_RendererKind)(ask->saved_pick - 1), ask->low_memory) )
    {
        from = TORIRS_RENDERER_LAUNCH_FROM_SAVED;
        kind = (enum ToriRS_RendererKind)(ask->saved_pick - 1);
    }
    if( ask->low_memory && from != TORIRS_RENDERER_LAUNCH_FROM_SAVED && (int)kind != ask->flag_kind )
        from = TORIRS_RENDERER_LAUNCH_FROM_LOW_MEMORY;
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
    /* The browser the same way: a page refused WebGL 2 (an old GPU, a
     * blocklisted driver, --disable-webgl2) is often given WebGL 1, and the
     * WebGL 1 renderer still beats Soft3D there. */
    if( failed == TORIRS_RENDERER_KIND_WEBGL2_DEPTH && renderer_launch_has(built, TORIRS_RENDERER_KIND_WEBGL1_DEPTH) )
        return TORIRS_RENDERER_KIND_WEBGL1_DEPTH;
    if( (failed == TORIRS_RENDERER_KIND_WEBGL2 || failed == TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING ||
         failed == TORIRS_RENDERER_KIND_WEBGL2_OS241TFA) &&
        renderer_launch_has(built, TORIRS_RENDERER_KIND_WEBGL1) )
        return TORIRS_RENDERER_KIND_WEBGL1;
    return TORIRS_RENDERER_KIND_SOFTWARE;
}
