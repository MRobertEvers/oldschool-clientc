/* Linked into the instrumented modules only: gives the page (and the worker)
 * globalThis.__pgo.dump() -> Uint8Array of raw profile, and reset(). */
#include <emscripten.h>
#include <stdint.h>
#include <stdlib.h>
int __llvm_profile_runtime = 0;
uint64_t __llvm_profile_get_size_for_buffer(void);
int __llvm_profile_write_buffer(char*);
void __llvm_profile_reset_counters(void);
#include <string.h>
#include "InstrProfiling.h"
#include "InstrProfilingInternal.h"
static char* g_buf;
static size_t g_len, g_cap;
static uint32_t grow_write(ProfDataWriter* w, ProfDataIOVec* v, uint32_t n)
{
    (void)w;
    for( uint32_t i = 0; i < n; i++ )
    {
        size_t len = v[i].ElmSize * v[i].NumElm;
        if( g_len + len > g_cap )
        {
            g_cap = (g_len + len) * 2;
            g_buf = realloc(g_buf, g_cap);
            if( !g_buf ) abort();
        }
        if( v[i].Data ) memcpy(g_buf + g_len, v[i].Data, len);
        else memset(g_buf + g_len, 0, len);
        g_len += len;
    }
    return 0;
}
EMSCRIPTEN_KEEPALIVE int pgo_fill(void)
{
    ProfDataWriter w = { grow_write, 0 };
    g_len = 0;
    if( lprofWriteData(&w, lprofGetVPDataReader(), 0) ) return 0;
    return (int)g_len;
}
EMSCRIPTEN_KEEPALIVE char* pgo_ptr(void) { return g_buf; }
EMSCRIPTEN_KEEPALIVE void pgo_reset(void) { __llvm_profile_reset_counters(); }
__attribute__((constructor)) static void pgo_ctor(void)
{
    EM_ASM({
        globalThis.__pgo = ({
            dump: function() { var n = _pgo_fill(); if( !n ) return null; var p = _pgo_ptr() >>> 0;
                return HEAPU8.slice(p, p + n); },
            reset: function() { _pgo_reset(); }
        });
    });
}
