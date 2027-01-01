/* platform/es3/es3_context.h over EGL. */
#include "es3/es3_core.h"
#include "mem/torirs_mem.h"
#include "platform/es3/es3_context.h"
#include "platform/platform_gl_context.h"
#include <EGL/egl.h>

#include <assert.h>

struct Es3Context
{
    struct TRSPK_Renderer_ES3* es3;
    EGLDisplay display;
    EGLContext context;
    EGLSurface pixel_surface; /* of no window; EGL_NO_SURFACE: the driver has none */
    bool lost;
};

/* What the context is bound to while there is no window. */
static EGLSurface
create_pixel_surface(
    EGLDisplay display,
    EGLContext context)
{
    EGLint const size[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
    EGLint wanted[] = { EGL_CONFIG_ID, 0, EGL_NONE };
    EGLConfig config;
    EGLint count = 0;

    eglQueryContext(display, context, EGL_CONFIG_ID, &wanted[1]);
    if( !eglChooseConfig(display, wanted, &config, 1, &count) || count == 0 )
        return EGL_NO_SURFACE;
    return eglCreatePbufferSurface(display, config, size);
}

struct Es3Context*
Es3Context_New(struct TRSPK_Renderer_ES3* es3)
{
    struct Es3Context* const c = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*c));

    assert(c);
    assert(es3);
    c->es3 = es3;
    c->display = eglGetCurrentDisplay();
    c->context = eglGetCurrentContext();
    c->pixel_surface = create_pixel_surface(c->display, c->context);
    return c;
}

void
Es3Context_Free(struct Es3Context* c)
{
    if( !c )
        return;
    if( c->pixel_surface != EGL_NO_SURFACE )
        eglDestroySurface(c->display, c->pixel_surface);
    ToriMem_Free(ToriMem_Renderer(), c);
}

/* v3 keeps the context when the window goes, and its buffers and textures with it. But then it is
 * bound to nothing, and what the renderer is told of meanwhile would be lost. So it is bound to one
 * pixel of its own. */
bool
Es3Context_DetachWindow(struct Es3Context* c)
{
    assert(c);
    return eglMakeCurrent(c->display, c->pixel_surface, c->pixel_surface, c->context);
}

/* v3 binds it to the new window only when it draws. */
void
Es3Context_AttachWindow(struct Es3Context* c)
{
    assert(c);
    c->lost |= ToriPlatform_GLContext_MakeCurrent(c->es3->window, c->es3->gl_context) != 0 &&
               eglGetError() == EGL_CONTEXT_LOST;
}

/* v3 has asked after each of them: here that waits for nobody. */
bool
Es3Context_CheckNewBuffers(struct Es3Context* c)
{
    assert(c);
    return true;
}

bool
Es3Context_IsLost(struct Es3Context* c)
{
    assert(c);
    c->lost |= eglGetError() == EGL_CONTEXT_LOST;
    return c->lost;
}

bool
Es3Context_ReadGpuName(
    char* out,
    size_t size)
{
    return false;
}
