/*
 * platform/es3/es3_context.h in a browser, which may take the context away at any moment,
 * and says so by an event. v3's window has no surface from then on (PlatformWindow_CanPresent;
 * screen.js), until the browser gives a new one: that is another canvas, and a renderer that begins
 * anew.
 */
#include "es3/es3_core.h"
#include "mem/torirs_mem.h"
#include "platform/es3/es3_context.h"
#include "platform/platform_web_telemetry.h"
#include "platform/web/browser_page.h"
#include "torirs_env.h"

#include <assert.h>

struct Es3Context
{
    bool lost;
    struct TRSPK_Renderer_ES3* es3;
    uint32_t (*make_checked_buffer)(
        void* es3,
        uint32_t vertices,
        bool zone); /* v3's */
    bool has_unchecked_buffers;
};

/* v3 names its own renderer alone when it wants a buffer. */
static struct Es3Context* g_running;

/* ---- buffers ----
 * v3 asks after each one whether the GPU had room for it (glGetError). In a browser that question
 * waits until the GPU's process has done all that it was sent before: 0.2 ms as a rule, 5 at times,
 * and a map has some 400 buffers. So it is asked once for all that a frame has made, before the
 * next picture. By then the process is idle, and nothing was drawn of them yet. */

static uint32_t
make_unchecked_buffer(
    void* user,
    uint32_t vertices,
    bool zone)
{
    struct TRSPK_Renderer_ES3* const es3 = user;
    GLuint buffer = 0;

    assert(g_running);
    assert(g_running->es3 == es3);
    if( !zone || torirs_env_gpu_pool_test_mb() )
        return g_running->make_checked_buffer(es3, vertices, zone);
    if( !es3->gl_context )
        return 0;
    glGenBuffers(1, &buffer);
    if( !buffer )
        return 0;
    es3_bind_array_buffer(es3, buffer);
    glBufferData(
        GL_ARRAY_BUFFER, (GLsizeiptr)((uint64_t)vertices * es3->vertex_size), NULL, GL_STATIC_DRAW);
    g_running->has_unchecked_buffers = true;
    return buffer;
}

bool
Es3Context_CheckNewBuffers(struct Es3Context* c)
{
    assert(c);
    if( !c->has_unchecked_buffers )
        return true;
    c->has_unchecked_buffers = false;
    if( es3_check_error("pool buffers") )
        return true;
    /* The page takes this renderer down, as v3's does (screen.js). */
    ToriPlatformWeb_Telemetry("gpu_world_alloc", "%s", "{\"renderer\":\"webgl2\",\"ok\":0}");
    return false;
}

/* ---- */

struct Es3Context*
Es3Context_New(struct TRSPK_Renderer_ES3* es3)
{
    struct Es3Context* const c = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*c));

    assert(c);
    assert(es3);
    c->es3 = es3;
    c->make_checked_buffer = es3->bake.backend.buffer_create;
    es3->bake.backend.buffer_create = make_unchecked_buffer;
    g_running = c;
    return c;
}

void
Es3Context_Free(struct Es3Context* c)
{
    if( g_running == c )
        g_running = NULL;
    ToriMem_Free(ToriMem_Renderer(), c);
}

/* There is no other reason here to be without a surface. */
bool
Es3Context_DetachWindow(struct Es3Context* c)
{
    assert(c);
    c->lost = true;
    return false;
}

void
Es3Context_AttachWindow(struct Es3Context* c)
{
    assert(c);
}

bool
Es3Context_IsLost(struct Es3Context* c)
{
    assert(c);
    return c->lost;
}

bool
Es3Context_ReadGpuName(
    char* out,
    size_t size)
{
    return BrowserPage_ReadGpuName(out, (int)size) != 0;
}
