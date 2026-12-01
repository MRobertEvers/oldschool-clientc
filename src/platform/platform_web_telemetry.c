/*
 * The native half of the page's black box. @see platform_web_telemetry.h.
 */
#include "platform_web_telemetry.h"

#include <assert.h>
#include <emscripten.h>
#include <stdarg.h>
#include <stdio.h>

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
#endif
