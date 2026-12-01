#include "main/main_internal.h"

/* The software back end: Soft3D draws into the window's buffer and the
 * platform presents it. Always built: it is the fallback every lane has. */

/* The software lane's buffer for this frame: the render size the present will
 * place the layout at. @see ClientScale_Present. */
void
MainRenderer_SoftwareBufferSize(
    struct App* app,
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h)
{
    struct ClientScaleSettings settings;
    struct ClientScalePresent present;
    int area_w = 0;
    int area_h = 0;

    assert(app);
    assert(platform);
    assert(out_w);
    assert(out_h);
    *out_w = UITREE_LAYOUT_ROOT_W;
    *out_h = UITREE_LAYOUT_ROOT_H;
    PlatformWindow_GameAreaPixels(platform, &area_w, &area_h);
    if( area_w <= 0 || area_h <= 0 )
        return;
    App_ClientScaleSettings(app, &settings);
    ClientScale_Present(
        &settings, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H, area_w, area_h, &present);
    *out_w = present.render_w;
    *out_h = present.render_h;
}

/* A layout-pixel damage rect in the render buffer's pixels, rounded outward
 * so a scaled edge is never left stale. */
static void
software_damage_to_buffer(
    struct PlatformWindow* platform,
    int* x,
    int* y,
    int* w,
    int* h)
{
    int const bw = PlatformWindow_Width(platform);
    int const bh = PlatformWindow_Height(platform);
    int const lw = UITREE_LAYOUT_ROOT_W;
    int const lh = UITREE_LAYOUT_ROOT_H;
    long long x0;
    long long y0;
    long long x1;
    long long y1;

    assert(platform);
    if( bw == lw && bh == lh )
        return;
    /* Two layout pixels wider each way: a Linear or Bicubic interface filter
     * reads that far past a changed texel (soft3d_segment_end). */
    x0 = ((long long)*x - 2) * bw / lw;
    y0 = ((long long)*y - 2) * bh / lh;
    x1 = ((long long)(*x + *w + 2) * bw + lw - 1) / lw;
    y1 = ((long long)(*y + *h + 2) * bh + lh - 1) / lh;
    if( x0 < 0 )
        x0 = 0;
    if( y0 < 0 )
        y0 = 0;
    if( x1 > bw )
        x1 = bw;
    if( y1 > bh )
        y1 = bh;
    *x = (int)x0;
    *y = (int)y0;
    *w = (int)(x1 - x0);
    *h = (int)(y1 - y0);
}

/* The canvas IS this lane's framebuffer, so the "readback" is a copy. The size
 * check is not defensive noise: a resize lands between App_Render and here, and
 * copying the wrong number of rows out of the smaller of the two is how a
 * screenshot would become a heap overrun. */
static int
capture_from_software(
    void* user,
    int* pixels,
    int width,
    int height)
{
    struct PlatformWindow* platform = (struct PlatformWindow*)user;
    int const* src = PlatformWindow_Pixels(platform);

    int const src_w = PlatformWindow_Width(platform);
    int const src_h = PlatformWindow_Height(platform);

    if( !src || src_w <= 0 || src_h <= 0 )
        return 0;
    if( width != UITREE_LAYOUT_ROOT_W || height != UITREE_LAYOUT_ROOT_H )
        return 0;
    if( src_w == width && src_h == height )
    {
        memcpy(pixels, src, (size_t)width * (size_t)height * sizeof(int));
        return 1;
    }
    /* A scaled buffer, sampled down to the layout the caller asked for --
     * what the GPU lanes' ReadPixels do with their own targets. */
    for( int y = 0; y < height; y++ )
    {
        int const* row = src + (size_t)((long long)y * src_h / height) * (size_t)src_w;
        for( int x = 0; x < width; x++ )
            pixels[(size_t)y * (size_t)width + (size_t)x] = row[(long long)x * src_w / width];
    }
    return 1;
}

static bool
software_start(
    struct MainHost* host,
    enum ToriRS_RendererKind kind)
{
    assert(host);
    /* Nothing to start. The depth kind is the world mode alone: App_Render
     * reads it and puts Soft3D on its frame-wide z-buffer -- the same
     * contract as every GPU depth renderer. The OSRS z-buffer keeps the
     * painter's world and is Soft3D's own two-pass mode. */
    App_SetWorldRenderMode(
        &host->app,
        kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
    App_SetRendererAnimatesTextures(&host->app, false);
    return true;
}

static void
software_present_frame(
    struct MainHost* host,
    struct MainPresent* p)
{
    assert(host);
    assert(p);
    (void)host; /* the frame is all in p */
    /* The buffer, which interface scaling makes larger than the layout. */
    App_Render(
        p->app, PlatformWindow_Pixels(p->platform), PlatformWindow_Width(p->platform), PlatformWindow_Height(p->platform));
    {
        /* Present only what the render actually wrote. Off unless damage
         * drawing is armed, in which case App_Render already left the rest of
         * the buffer holding last frame's pixels -- so this is not an
         * optimisation layered on top of a full render, it is the other half
         * of one decision. */
        int dx;
        int dy;
        int dw;
        int dh;

        if( App_PresentDamage(p->app, &dx, &dy, &dw, &dh) )
        {
            struct ToriRS_DamageRect const* dr;
            int n;

            /* Damage is measured in layout pixels; the buffer it presents is
             * the render's. */
            software_damage_to_buffer(p->platform, &dx, &dy, &dw, &dh);
            PlatformWindow_SetPresentDamage(p->platform, dx, dy, dw, dh);
            n = App_DamageRects(p->app, &dr);
            if( n > 0 )
            {
                int rects[PLATFORM_PRESENT_DAMAGE_RECT_MAX][4];

                if( n > PLATFORM_PRESENT_DAMAGE_RECT_MAX )
                    n = PLATFORM_PRESENT_DAMAGE_RECT_MAX;
                for( int i = 0; i < n; i++ )
                {
                    rects[i][0] = dr[i].x;
                    rects[i][1] = dr[i].y;
                    rects[i][2] = dr[i].w;
                    rects[i][3] = dr[i].h;
                    software_damage_to_buffer(
                        p->platform, &rects[i][0], &rects[i][1], &rects[i][2], &rects[i][3]);
                }
                PlatformWindow_SetPresentDamageRects(p->platform, (int const(*)[4])rects, n);
            }
        }
    }
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
    {
        PlatformWindow_Present(p->platform);
    }
    /* After the present, matching the GL lanes. This one's buffer is
     * client-side and valid either side of it, so the ordering is chosen to
     * keep one rule rather than because this lane needs it. */
    App_DrawComplete(p->app, capture_from_software, p->platform);
}

/* App_RunOnce returned no frame commit: re-upload the retained pixels (useful
 * after a window expose). The GPU back ends leave their front buffers alone
 * instead -- the window/compositor retains the last committed frame. */
static void
software_present_retained(struct MainHost* host)
{
    assert(host);
    PlatformWindow_Present(host->platform);
}

struct MainRendererBackend const MainRenderer_Software = {
    .name = "software",
    .kinds = TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_SOFTWARE) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_SOFTWARE_DEPTH) |
             /* The client's colour key and blend masks are XRGB8888's. */
             (TORIPIXEL_IS_XRGB8888 ? TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF) : 0u),
    .sizes_own_target = false,
    .live = NULL,
    .start = software_start,
    .stop = NULL,
    .set_viewport = NULL,
    .present_frame = software_present_frame,
    .present_retained = software_present_retained,
    .learn_held_frame = NULL,
};
