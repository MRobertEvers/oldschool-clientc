/*
 * platform/es3/es3_context.h in a browser, which may take the context away at any moment,
 * and says so by an event. v3's window has no surface from then on (PlatformWindow_CanPresent;
 * screen.js), until the browser gives a new one: that is another canvas, and a renderer that begins
 * anew.
 */
#include "mem/torirs_mem.h"
#include "platform/es3/es3_context.h"
#include "platform/web/browser_page.h"

#include <assert.h>

struct Es3Context
{
    bool lost;
};

struct Es3Context*
Es3Context_New(struct TRSPK_Renderer_ES3* es3)
{
    struct Es3Context* const c = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*c));

    assert(c);
    assert(es3);
    return c;
}

void
Es3Context_Free(struct Es3Context* c)
{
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
