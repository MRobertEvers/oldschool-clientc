/*
 * THE HELD WORLD PICTURE, for the GL renderers that can blit (GL3, WebGL2,
 * GLES3): TORIRSRC_WORLD_HOLD's mechanism. The policy -- when to keep, when to
 * draw, when to let go -- is the app's (app_world_hold_op, app_viewport.c);
 * this only copies a rectangle of the frame's render target into a
 * renderbuffer of its own and back.
 *
 * Included (a unity part, not a translation unit) by each lane after its GL
 * headers; the lane owns one struct PlatformGLWorldHold and calls these with
 * the world pass's rectangle in its target's GL pixels (origin bottom left).
 *
 *   keep     the rectangle of the bound draw framebuffer -> the hold (made or
 *            re-made at that size); a multisampled target is not kept (a blit
 *            into one is an error in ES 3.0), and the hold stays empty.
 *   draw     the hold -> the rectangle (stretched if the viewport changed size
 *            since); with nothing kept, the rectangle is cleared black.
 *   release  the hold's GL objects go; also at the lane's teardown, and
 *            forgotten (not deleted) with a lost context.
 *
 * Both blits run with the scissor test off (it clips a blit) and leave the
 * framebuffer bindings, the scissor test and the clear colour as they found
 * them, so a lane's cached GL state stays true.
 */
#ifndef PLATFORM_GL_WORLD_HOLD_U_H
#define PLATFORM_GL_WORLD_HOLD_U_H

#include "platform/platform_gl_world_hold.h"

#include <assert.h>

static inline void
platform_gl_world_hold_release(struct PlatformGLWorldHold* hold)
{
    assert(hold);
    if( hold->fbo )
        glDeleteFramebuffers(1, &hold->fbo);
    if( hold->color )
        glDeleteRenderbuffers(1, &hold->color);
    hold->fbo = 0u;
    hold->color = 0u;
    hold->w = 0;
    hold->h = 0;
    hold->valid = false;
    hold->samples_known = false;
}

/* The context went with its objects: nothing to delete. */
static inline void
platform_gl_world_hold_forget(struct PlatformGLWorldHold* hold)
{
    assert(hold);
    hold->fbo = 0u;
    hold->color = 0u;
    hold->w = 0;
    hold->h = 0;
    hold->valid = false;
    hold->samples_known = false;
}

static inline void
platform_gl_world_hold_ensure(
    struct PlatformGLWorldHold* hold,
    int w,
    int h,
    GLint target)
{
    GLenum status;

    if( hold->fbo && hold->w == w && hold->h == h )
        return;
    platform_gl_world_hold_release(hold);
    glGenRenderbuffers(1, &hold->color);
    assert(hold->color);
    glBindRenderbuffer(GL_RENDERBUFFER, hold->color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glGenFramebuffers(1, &hold->fbo);
    assert(hold->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, hold->fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, hold->color);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    assert(status == GL_FRAMEBUFFER_COMPLETE);
    (void)status;
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)target);
    hold->w = w;
    hold->h = h;
}

static inline void
platform_gl_world_hold_keep(
    struct PlatformGLWorldHold* hold,
    int x,
    int y,
    int w,
    int h)
{
    GLint target = 0;
    GLint samples = 0;
    GLboolean const scissor = glIsEnabled(GL_SCISSOR_TEST);

    assert(hold);
    if( w <= 0 || h <= 0 )
        return;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    if( !hold->samples_known || hold->samples_target != (int)target || hold->samples_w != w || hold->samples_h != h )
    {
        glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
        hold->samples_target = (int)target;
        hold->samples_w = w;
        hold->samples_h = h;
        hold->samples = (int)samples;
        hold->samples_known = true;
    }
    samples = (GLint)hold->samples;
    if( samples > 0 )
    {
        hold->valid = false;
        return;
    }
    platform_gl_world_hold_ensure(hold, w, h, target);
    if( scissor )
        glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)target);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, hold->fbo);
    glBlitFramebuffer(x, y, x + w, y + h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)target);
    if( scissor )
        glEnable(GL_SCISSOR_TEST);
    hold->valid = true;
}

static inline void
platform_gl_world_hold_draw(
    struct PlatformGLWorldHold* hold,
    int x,
    int y,
    int w,
    int h)
{
    GLint target = 0;
    GLboolean const scissor = glIsEnabled(GL_SCISSOR_TEST);

    assert(hold);
    if( w <= 0 || h <= 0 )
        return;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    if( !hold->valid )
    {
        GLfloat clear[4];
        GLint box[4];
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
        glGetIntegerv(GL_SCISSOR_BOX, box);
        glEnable(GL_SCISSOR_TEST);
        glScissor(x, y, w, h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glClearColor(clear[0], clear[1], clear[2], clear[3]);
        glScissor(box[0], box[1], box[2], box[3]);
        if( !scissor )
            glDisable(GL_SCISSOR_TEST);
        return;
    }
    if( scissor )
        glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, hold->fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)target);
    glBlitFramebuffer(
        0, 0, hold->w, hold->h, x, y, x + w, y + h, GL_COLOR_BUFFER_BIT,
        hold->w == w && hold->h == h ? GL_NEAREST : GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)target);
    if( scissor )
        glEnable(GL_SCISSOR_TEST);
}

#endif
