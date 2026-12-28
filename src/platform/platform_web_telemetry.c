/*
 * The native half of the page's black box. @see platform_web_telemetry.h.
 */
#include "platform_web_telemetry.h"

#include <assert.h>
#include <emscripten.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * A page without the black box (an older cached index.html against this
 * wasm, or ?telemetry=0) is not an error: the event goes nowhere.
 */
// clang-format off
EM_JS(void, web_telemetry_event, (char const* kind, char const* detail), {
    if( typeof window === 'undefined' || typeof window.__torirs_tel !== 'function' )
        return;
    try
    {
        window.__torirs_tel(UTF8ToString(kind), UTF8ToString(detail));
    }
    catch( e )
    {
    }
});
// clang-format on

void
ToriPlatformWeb_Telemetry(
    char const* kind,
    char const* fmt,
    ...)
{
    char detail[1024];
    va_list ap;

    assert(kind);
    assert(fmt);
    va_start(ap, fmt);
    vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    web_telemetry_event(kind, detail);
}

#if TORIRS_BAKE_PROFILING
#include "core/trspk_bake_profiling.h"

/* BAKE_PROFILING=1: the page's read of the bake profile (every capture's
 * summary; with `with_rows`, the latest capture's rows). malloc'd; the page
 * frees it with _free. core/trspk_bake_profiling.h. */
EMSCRIPTEN_KEEPALIVE char*
torirs_bake_profile_json(int with_rows)
{
    return trspk_bake_prof_json(with_rows);
}

/* The GPU behind the current WebGL context, unmasked where the browser allows
 * (WEBGL_debug_renderer_info): what tells an Arc on ANGLE's D3D11 backend from
 * the same GPU on Vulkan in a bake profile. */
EM_JS_DEPS(torirs_bake_profile_deps, "$stringToNewUTF8");
EM_JS(char*, web_gpu_renderer_js, (void), {
    var s = "";
    try {
        if (typeof GLctx !== 'undefined' && GLctx) {
            var d = GLctx.getExtension("WEBGL_debug_renderer_info");
            s = String(GLctx.getParameter(d ? d.UNMASKED_RENDERER_WEBGL : GLctx.RENDERER) || "");
        }
    } catch (e) { s = ""; }
    return stringToNewUTF8(s);
});

char const*
ToriPlatformWeb_GpuRenderer(void)
{
    static char* name;
    if( !name || !name[0] )
    {
        free(name); /* torimem-bare: stringToNewUTF8's, emscripten _malloc -- libc here */
        name = web_gpu_renderer_js();
        assert(name);
    }
    return name;
}
#endif
