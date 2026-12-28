/*
 * The world viewport: the wedge scale, the retained world rectangle, and the
 * messages drawn over it.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include <assert.h>
#include "mem/torirs_mem.h"

/* Private to this unit, declared up front so definition order is free. */
static int
app_world_fov_override(void);
static int
app_wedge_scale_mode(void);
static void
app_apply_wedge_scale(struct App* app);
static void
app_draw_viewport_message(
    struct App* app,
    int* pixels,
    int width,
    int height,
    char const* line1,
    char const* line2_nullable,
    int fill_black);

/*
 * World projection scale — recomputed per layout, the reference behaviour.
 * It is computed from the viewport WIDGET's box (world_box_*), as
 * class159.method5357 is; world_views.emit_desc's own rect is already the
 * letterboxed one it settles on.
 * (docs/ORANGE_WEDGE.md §4/§11/§12, promoted to the default per §11.7; that
 * doc is deleted, see git history).
 *
 * The reference client recomputes the world projection scale from the world
 * viewport HEIGHT on every layout (class159.method5357:
 * scale = viewportHeight * zoom / 334, zoom interpolated between the two
 * VIEWPORT_SETFOV endpoints over height-334 in [0,100]). Leaving it at the
 * compile-time projection_scale = 512 is what drew the Inferno 2.68x magnified —
 * at a 503-high world viewport the reference lands on 191/192.
 *
 * ON by default. TORIRS_WEDGE_SCALE values:
 *   (unset) | 1 | auto        recompute per class159.method5357 (default)
 *   0 | off                   legacy constant scale 512, for A/B comparison
 *   <n>                       force the linear scale to n (n >= 8), for bisection
 *   TORIRS_WEDGE_ZOOM=<n>,<f>   override the decoded SETFOV endpoints (auto mode)
 *   TORIRS_WEDGE_FOV_DEBUG=1    log the SETFOV decode and the resulting scale
 *
 * The scale reaches the kernels exactly, through ToriDraw_Camera.projection_scale.
 *
 * TORIRS_WORLD_FOV=<n> drives the camera's OTHER knob instead: it switches the
 * world camera to TORIDRAW_PROJECTION_MODE_FOV and sets fov_rpi2048 to n (units of
 * 2*pi/2048, 512 = the default). Both spellings are configurable; the angle
 * cannot express most integer scales, so it is the wrong tool for matching a
 * reference projection and the right one for a free camera. It wins over
 * TORIRS_WEDGE_SCALE when both are set, since it is the more explicit request.
 */
static int
app_world_fov_override(void)
{
    static int cached = -2;
    if( cached == -2 )
        cached = ToriRS_EnvFovOverride(
            getenv("TORIRS_WORLD_FOV"),
            TORIDRAW_PROJECTION_FOV_MIN,
            TORIDRAW_PROJECTION_FOV_MAX);
    return cached;
}

/* 0 = auto (recompute — the default), -1 = forced off (legacy constant 512),
 * >0 = forced linear scale. */
static int
app_wedge_scale_mode(void)
{
    static int cached = -2;
    if( cached == -2 )
        cached = ToriRS_EnvScaleMode(getenv("TORIRS_WEDGE_SCALE"));
    return cached;
}

static void
app_apply_wedge_scale(struct App* app)
{
    int near_zoom = app->host.viewport_zoom_near;
    int far_zoom = app->host.viewport_zoom_far;
    struct ToriRS_ViewportClamp const clamp = {
        app->host.viewport_fov_min,
        app->host.viewport_fov_max_clamp,
        app->host.viewport_aspect_min,
        app->host.viewport_aspect_max,
    };
    struct ToriRS_ViewportProjection projection;

    /* TORIRS_WEDGE_ZOOM=<near>,<far> overrides the cache's SETFOV endpoints,
     * which is how the band itself gets bisected. */
    {
        char const* zoom_spec = torirs_env_wedge_zoom();
        int spec_near;
        int spec_far;

        if( zoom_spec && sscanf(zoom_spec, "%d,%d", &spec_near, &spec_far) == 2 )
        {
            near_zoom = spec_near;
            far_zoom = spec_far;
        }
    }

    projection = ToriRS_ProjectionForViewport(
        app_wedge_scale_mode(),
        app_world_fov_override(),
        app->revconfig_profile.camera.viewport_zoom,
        app->world_views.emit_valid,
        app->world_views.emit_desc.world_box_w,
        app->world_views.emit_desc.world_box_h,
        near_zoom,
        far_zoom,
        &clamp);

    switch( projection.action )
    {
    case TORIRS_VIEWPORT_PROJECTION_KEEP:
        return;

    case TORIRS_VIEWPORT_PROJECTION_FOV:
        /* The viewport is shared: every attached view projects through it. */
        for( int view = 0; view < app->world_views.split.view_count; view++ )
        {
            app->world_views.views[view].world_camera.projection_mode = TORIDRAW_PROJECTION_MODE_FOV;
            app->world_views.views[view].world_camera.fov_rpi2048 = projection.fov_rpi2048;
        }
        if( torirs_env_wedge_fov_debug() )
        {
            static int logged = 0;
            if( !logged )
            {
                logged = 1;
                TORIRS_LOG(
                    "wedge: fov mode fov_rpi2048=%d -> realised scale %d\n",
                    projection.fov_rpi2048,
                    toridraw_projection_scale_from_cot16(
                        toridraw_projection_cot16_from_fov(projection.fov_rpi2048)));
            }
        }
        return;

    case TORIRS_VIEWPORT_PROJECTION_SCALE:
        /* Exact: the kernels multiply by projection_scale directly. */
        for( int view = 0; view < app->world_views.split.view_count; view++ )
        {
            app->world_views.views[view].world_camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
            app->world_views.views[view].world_camera.projection_scale = projection.scale;
        }
        if( torirs_env_wedge_fov_debug() )
        {
            static int last = -1;
            if( projection.scale != last )
            {
                last = projection.scale;
                TORIRS_ERR(
                    "wedge: vp_h=%d zoom(near=%d far=%d)=%d -> scale=%d realised=%d\n",
                    app->world_views.emit_desc.h,
                    projection.near_zoom,
                    projection.far_zoom,
                    projection.zoom,
                    projection.scale,
                    toridraw_projection_scale_from_cot16(toridraw_projection_cot16(
                        app->world_views.frame->world_camera.projection_mode,
                        app->world_views.frame->world_camera.projection_scale,
                        app->world_views.frame->world_camera.fov_rpi2048)));
            }
        }
        return;
    }
}

void
app_update_world_viewport(struct App* app)
{
    app_debug_log_position(app);
    app_debug_log_bridges(app);
    app_debug_height_profile(app);
    app_debug_tile_project(app);
    app_debug_tile_flags(app);
    app->world_views.emit_valid = 0;
    MinimapView_Invalidate(&app->minimap);
    if( torirs_env_world_view_debug() )
    {
        int kinds[24] = { 0 };
        for( int i = 0; i < app->emit.count; i++ )
            if( app->emit.cmds[i].kind >= 0 && app->emit.cmds[i].kind < 24 )
                kinds[app->emit.cmds[i].kind]++;
        TORIRS_LOG(
            "worldview: node_index=%d emit_count=%d kinds:",
            App_WorldNodeIndex(app),
            app->emit.count);
        for( int k = 0; k < 24; k++ )
            if( kinds[k] )
                TORIRS_LOG(" %d:%d", k, kinds[k]);
        int wx = 0, wy = 0, ww = 0, wh = 0, widx = -1;
        for( int i = 0; i < app->emit.count; i++ )
            if( app->emit.cmds[i].kind == UITREE_EMIT_WORLD )
            {
                wx = app->emit.cmds[i].x;
                wy = app->emit.cmds[i].y;
                ww = app->emit.cmds[i].w;
                wh = app->emit.cmds[i].h;
                widx = i;
            }
        TORIRS_LOG(" WORLDRECT=%d,%d %dx%d idx=%d\n", wx, wy, ww, wh, widx);
        /* Anything drawn after the world that covers a meaningful slice of it. */
        for( int i = widx + 1; i < app->emit.count; i++ )
        {
            struct UITreeEmitDesc* d = &app->emit.cmds[i];
            int ox = d->x > wx ? d->x : wx, oy = d->y > wy ? d->y : wy;
            int ex = (d->x + d->w) < (wx + ww) ? (d->x + d->w) : (wx + ww);
            int ey = (d->y + d->h) < (wy + wh) ? (d->y + d->h) : (wy + wh);
            int area = (ex - ox) > 0 && (ey - oy) > 0 ? (ex - ox) * (ey - oy) : 0;
            if( area > (ww * wh) / 20 )
                TORIRS_LOG(
                    "  occluder idx=%d kind=%d comp=%d node=%d rect=%d,%d %dx%d trans=%d "
                    "overlap=%d%%\n",
                    i,
                    d->kind,
                    d->component_id,
                    d->node_index,
                    d->x,
                    d->y,
                    d->w,
                    d->h,
                    d->trans,
                    area * 100 / (ww * wh));
        }
    }
    for( int i = 0; i < app->emit.count; i++ )
    {
        if( app->emit.cmds[i].kind == UITREE_EMIT_WORLD )
        {
            app->world_views.emit_desc = app->emit.cmds[i];
            app->world_views.emit_valid = 1;
        }
        else if( app->emit.cmds[i].kind == UITREE_EMIT_MINIMAP )
        {
            MinimapView_Publish(
                &app->minimap,
                app->emit.cmds[i].x,
                app->emit.cmds[i].y,
                app->emit.cmds[i].w,
                app->emit.cmds[i].h,
                app->emit.cmds[i].rotation_r2pi2048);
        }
    }
    /* The map editor's World panel owns the world rect while its panels show
     * (app_map_editor.c); before the projection scale reads it. */
    App_MapEditorWorldView(app);
    /* Recomputes the projection scale from the world viewport height, the
     * reference behaviour (TORIRS_WEDGE_SCALE=off reverts to constant 512). */
    app_apply_wedge_scale(app);
}

int32_t
App_WorldNodeIndex(struct App const* app)
{
    assert(app);
    assert(app->tree);
    return app->tree->world_index;
}

/*
 * The game area is blanked -- no world is picked or clicked, and after a
 * moment the "Loading - please wait." box shows: a server-driven rebuild in
 * flight (deob gameState 25), or a retained renderer whose world build is on
 * the replace path (built in place, and not whole yet), or a rebuild whose
 * nearest zones are not there yet: nothing of it is drawn
 * (ToriDraw_SceneWorldAwaited).
 */
static int
app_world_replacing(struct App* app);

int
app_world_blanking(struct App* app)
{
    assert(app);
    return WorldLoadState_ServerLoadBlanking(&app->world_load) || app_world_replacing(app);
}

/* The world build is on the replace path: there is no world to draw. */
static int
app_world_replacing(struct App* app)
{
    assert(app);
    return app->scene && ToriDraw_SceneWorldAwaited(app->scene);
}

/*
 * The world is DRAWN this frame. While a background rebuild has blanked the
 * game area for a rebuild in flight (a teleport out of the old scene,
 * app_world_job_window_frame; a gather waiting on reads) the old scene is
 * still whole -- nothing of it is touched before the swap -- so it is drawn,
 * not picked, under the box, as the reference's last frame stays under its
 * box (deob Statics.method6189: a small box drawn over the canvas as it is).
 * The blocking flow's blank (no job) and the replace path draw no world.
 */
int
app_world_visible(struct App* app)
{
    assert(app);
    if( !(app->world_views.emit_valid && app->world && app->world->load_complete && app->world_builder->paint->painter &&
          app->painter_buffer) )
        return 0;
    if( app_world_replacing(app) )
        return 0;
    if( WorldLoadState_ServerLoadBlanking(&app->world_load) )
        return WorldRebuildJob_Pending(&app->world_job);
    return 1;
}

int
app_world_drawable(struct App* app)
{
    /* world_views.emit_valid == a WORLD desc survived the last emit walk, so a hidden
     * or absent viewport component costs nothing: no paint, no 3D, no pick.
     * During a server-driven rebuild (deob gameState 25 / Client-TS sceneState
     * 1) the world is not picked or clicked: it is not where the player is. */
    return app_world_visible(app) && !app_world_blanking(app);
}

/*
 * THE HELD WORLD PICTURE (2026-12-02, logs/taskq/rebuild_black/NOTES.md).
 *
 * A world on the replace path is drawn by nothing until it is whole: 40-180 ms
 * after an in-place build, a forced swap, or every swap of a renderer that
 * cannot prebake a stage (low memory: every rebuild on a phone). The box used
 * to fill the whole game area black for those frames -- the black frame or two
 * the player saw. The reference draws its "Loading - please wait." box over the
 * last frame it drew, which stays on screen (deob Statics.method6189). So here:
 *
 *   KEEP  the renderer keeps the viewport's pixels after the world pass (one
 *         GPU copy of the viewport) on every frame that draws the world while
 *         a rebuild is in flight (a background job pending, or the blank of a
 *         teleport it draws through), and on every APP_WORLD_HOLD_KEEP_EVERY'th
 *         frame otherwise -- for the replace that begins in the very frame its
 *         REBUILD arrived (a window filled by that frame's packets) or a
 *         blocking rebuild, which give no frame in between;
 *   DRAW  while the viewport is blanked with no world to draw (the replace
 *         path; the blocking flow's load), for at most APP_WORLD_HOLD_MAX_US,
 *         the kept pixels are drawn where the world would be, and the
 *         interface is drawn live over them as on any frame.
 *
 * Nothing kept (the renderer's context came back, a first world) or past the
 * deadline: the black viewport, as before. The box itself waits
 * APP_WORLD_HOLD_BOX_AFTER_US, so a replace that is whole within a few frames
 * shows nothing but the last frame a little longer. The copy is one
 * viewport-sized buffer per renderer, made at its first keep.
 */
#define APP_WORLD_HOLD_BOX_AFTER_US (150u * 1000u)
#define APP_WORLD_HOLD_MAX_US (10u * 1000u * 1000u)
#define APP_WORLD_HOLD_KEEP_EVERY 8u

/* The blank's age, the hold's state moved on to this frame. */
static uint64_t
app_world_hold_age_us(struct App* app)
{
    uint64_t const now = App_WorldHoldClockUs(app);
    if( !app_world_blanking(app) )
    {
        app->world_hold.blank = 0;
        return 0u;
    }
    if( !app->world_hold.blank )
    {
        app->world_hold.blank = 1;
        app->world_hold.blank_since_us = now;
    }
    return now - app->world_hold.blank_since_us;
}

/* The blanked viewport shows the kept picture: no world is drawn there. */
static int
app_world_hold_shown(
    struct App* app,
    uint64_t age_us)
{
    return app_world_blanking(app) && !app_world_visible(app) && app->world_hold.kept &&
           age_us < APP_WORLD_HOLD_MAX_US;
}

enum ToriRS_WorldHoldOp
app_world_hold_op(struct App* app)
{
    uint64_t age_us;

    assert(app);
    age_us = app_world_hold_age_us(app);
    app->world_hold.frames++;
    /* No viewport (the title, the lobby): what was kept is of a world that
     * may not come back -- a later login is not shown a picture of it. */
    if( !app->world_views.emit_valid )
    {
        app->world_hold.kept = 0;
        return TORIRS_WORLD_HOLD_NONE;
    }
    if( app_world_hold_shown(app, age_us) )
        return TORIRS_WORLD_HOLD_DRAW;
    if( !app_world_visible(app) )
        return TORIRS_WORLD_HOLD_NONE;
    if( WorldRebuildJob_Pending(&app->world_job) || app_world_blanking(app) ||
        app->world_hold.frames % APP_WORLD_HOLD_KEEP_EVERY == 0u || !app->world_hold.kept )
    {
        app->world_hold.kept = 1;
        return TORIRS_WORLD_HOLD_KEEP;
    }
    return TORIRS_WORLD_HOLD_NONE;
}

/* The scene font a viewport message is written in: p12, or the minimenu's
 * while p12 loads. -1: none yet. Asks for the load, so it is the frame's
 * (app_viewport_prepare_draw), never the draw's. */
static int
app_viewport_message_font(struct App* app)
{
    int const font_cache_id = app_font_cache_id(app, APP_FONT_P12);
    int scene_id = font_cache_id >= 0 ? UITreeSceneBridge_EnsureFont(&app->bridge, font_cache_id) : -1;
    if( scene_id < 0 )
    {
        if( font_cache_id >= 0 )
            (void)Assets_Want(app->assets, AssetKey_Make(ASSET_KIND_CONFIG, font_cache_id, ASSET_CONFIG_FONT));
        scene_id = app_minimenu_font_scene_id(app);
    }
    return scene_id;
}

void
app_viewport_prepare_draw(struct App* app)
{
    assert(app);
    app->world_hold.message_font =
        app_world_blanking(app) || NetLinkWatch_Lost(&app->net_link) ? app_viewport_message_font(app) : -1;
    /* The model a new skybox waits for may have landed: built here, its
     * textures' loads in the scene's queue before the draw. */
    if( app_world_visible(app) )
        (void)app_skybox_handle(app);
    app_wev_prepare_draw(app);
}

/* The reference's box (deob Statics.method6189): the text wrapped at 250 px in
 * 13 px lines, a black fill and a white outline 4 px around it, its corner at
 * (6, 6) of the canvas -- the viewport's top left in both of its layouts. Here
 * at the viewport's top left, never left of or above (6, 6). */
static void
app_loading_box_rect(
    struct App* app,
    struct ToriDraw_Font* font,
    int vx,
    int vy,
    int out[4])
{
    char const* const text = "Loading - please wait.";
    int const pad = 4;
    int w = ToriDraw2D_WrapMaxLineWidth(font, text, 250);
    int lines = ToriDraw2D_WrapLineCount(font, text, 250);

    (void)app;
    if( lines < 1 )
        lines = 1;
    out[0] = vx + 2 > 6 ? vx + 2 : 6;
    out[1] = vy + 2 > 6 ? vy + 2 : 6;
    out[2] = w + 2 * pad;
    out[3] = lines * 13 + 2 * pad;
}

/*
 * The viewport's commands for a blanked frame, for the renderers that draw the
 * UI from the emit list (Soft3D draws the same in app_draw_viewport_message): a
 * copy of the emit list with, right after the WORLD command, a black fill of
 * the viewport when it has nothing to show (the replace path with no kept
 * picture), then the box once the blank is APP_WORLD_HOLD_BOX_AFTER_US old. The
 * app's own list (and its retention) is not touched; the copy is the App's
 * (loading_box_emit, its commands on ToriMem_Ui) and lives until the next one
 * or app_loading_box_free. NULL: draw the list as it is.
 */
struct UITreeEmitBuffer const*
app_emit_with_loading_box(struct App* app)
{
    struct UITreeEmitDesc* cmds;
    struct UITreeEmitDesc const* world = NULL;
    struct ToriDraw_Font* font_obj;
    int at = -1;
    int font;
    int fill;
    int box;
    int add = 0;
    int k;
    uint64_t age_us;

    assert(app);
    if( !app->world_views.emit_valid || !app_world_blanking(app) )
        return NULL;
    age_us = App_WorldHoldClockUs(app) - app->world_hold.blank_since_us;
    fill = !app_world_visible(app) && !app_world_hold_shown(app, age_us);
    box = age_us >= APP_WORLD_HOLD_BOX_AFTER_US;
    if( !fill && !box )
        return NULL;
    for( int i = 0; i < app->emit.count; i++ )
        if( app->emit.cmds[i].kind == UITREE_EMIT_WORLD )
        {
            world = &app->emit.cmds[i];
            at = i;
            break;
        }
    font = app->world_hold.message_font;
    font_obj = font >= 0 ? ToriDraw_SceneFontGet(app->scene, font) : NULL;
    if( !world )
        return NULL;
    if( !font_obj )
        box = 0;
    add = (fill ? 1 : 0) + (box ? 3 : 0);
    if( add == 0 )
        return NULL;
    if( app->loading_box.cap < app->emit.count + add )
    {
        int const cap = app->emit.count + 64;
        struct UITreeEmitDesc* const grown = (struct UITreeEmitDesc*)ToriMem_Realloc(
            ToriMem_Ui(), app->loading_box.cmds, (size_t)cap * sizeof(*grown));
        assert(grown);
        app->loading_box.cmds = grown;
        app->loading_box.cap = cap;
    }
    cmds = app->loading_box.cmds;
    memcpy(cmds, app->emit.cmds, (size_t)(at + 1) * sizeof(*cmds));
    k = at + 1;
    memset(&cmds[k], 0, (size_t)add * sizeof(*cmds));
    if( fill )
    {
        cmds[k].kind = UITREE_EMIT_RECT;
        cmds[k].node_index = world->node_index;
        cmds[k].component_id = world->component_id;
        cmds[k].x = world->x;
        cmds[k].y = world->y;
        cmds[k].w = world->w;
        cmds[k].h = world->h;
        cmds[k].clip = world->clip;
        cmds[k].color = 0x000000;
        cmds[k].filled = 1;
        k++;
    }
    if( box )
    {
        int r[4];
        app_loading_box_rect(app, font_obj, world->x, world->y, r);
        cmds[k].kind = UITREE_EMIT_RECT;
        cmds[k].node_index = world->node_index;
        cmds[k].component_id = world->component_id;
        cmds[k].x = r[0];
        cmds[k].y = r[1];
        cmds[k].w = r[2];
        cmds[k].h = r[3];
        cmds[k].clip = world->clip;
        cmds[k].color = 0x000000;
        cmds[k].filled = 1;
        cmds[k + 1] = cmds[k];
        cmds[k + 1].color = 0xffffff;
        cmds[k + 1].filled = 0;
        cmds[k + 2] = cmds[k];
        cmds[k + 2].kind = UITREE_EMIT_TEXT;
        cmds[k + 2].filled = 0;
        cmds[k + 2].font_id = font;
        cmds[k + 2].color = 0xffffff;
        cmds[k + 2].text = "Loading - please wait.";
        cmds[k + 2].text_center = 1;
        cmds[k + 2].text_y_align = 1;
        k += 3;
    }
    memcpy(&cmds[k], &app->emit.cmds[at + 1], (size_t)(app->emit.count - at - 1) * sizeof(*cmds));
    app->loading_box.emit = app->emit;
    app->loading_box.emit.cmds = cmds;
    app->loading_box.emit.count = app->emit.count + add;
    app->loading_box.emit.cap = app->loading_box.cap;
    return &app->loading_box.emit;
}

void
app_loading_box_free(struct App* app)
{
    assert(app);
    ToriMem_Free(ToriMem_Ui(), app->loading_box.cmds);
    app->loading_box.cmds = NULL;
    app->loading_box.cap = 0;
    memset(&app->loading_box.emit, 0, sizeof(app->loading_box.emit));
}

/* Centred lines over the game area, optionally filled black first: the lost
 * connection's notice, and the black viewport of a rebuild with no world under
 * its box (app_draw_rebuild_loading_overlay). */
static void
app_draw_viewport_message(
    struct App* app,
    int* pixels,
    int width,
    int height,
    char const* line1,
    char const* line2_nullable,
    int fill_black)
{
    struct ToriDraw_Font* font;
    struct ToriDraw_ViewPort vp;
    int scene_id;
    int vx, vy, vw, vh;
    int cx, cy;

    assert(app);
    assert(pixels);
    if( width <= 0 || height <= 0 )
        return;
    assert(line1);

    if( app->world_views.emit_valid )
    {
        vx = app->world_views.emit_desc.x;
        vy = app->world_views.emit_desc.y;
        vw = app->world_views.emit_desc.w;
        vh = app->world_views.emit_desc.h;
    }
    else
    {
        vx = 0;
        vy = 0;
        vw = width;
        vh = height;
    }
    if( vw <= 0 || vh <= 0 )
        return;

    /*
     * Whether the world underneath survives is the caller's call, and the two
     * callers differ. A scene rebuild blacks it out only when no world is drawn
     * under its box (the reference's box is drawn over the last frame, deob
     * Statics.method6189). A lost connection does not: the
     * reference paints its two lines straight onto the retained viewport, and
     * the last frame the session produced is exactly what a player wants to
     * still be looking at while it comes back.
     */
    if( fill_black )
    {
        for( int y = vy; y < vy + vh; y++ )
        {
            if( y < 0 || y >= height )
                continue;
            for( int x = vx; x < vx + vw; x++ )
            {
                if( x < 0 || x >= width )
                    continue;
                pixels[y * width + x] = 0x000000;
            }
        }
    }

    scene_id = app->world_hold.message_font;
    if( scene_id < 0 )
        return;
    font = ToriDraw_SceneFontGet(app->scene, scene_id);
    if( !font )
        return;

    vp.width = width;
    vp.height = height;
    vp.stride = width;
    vp.x_center = width / 2;
    vp.y_center = height / 2;
    vp.clip_left = vx < 0 ? 0 : vx;
    vp.clip_top = vy < 0 ? 0 : vy;
    vp.clip_right = (vx + vw > width) ? width : (vx + vw);
    vp.clip_bottom = (vy + vh > height) ? height : (vy + vh);

    cx = vx + vw / 2;
    cy = vy + vh / 2;
    /* Two lines straddle the centre by the reference's own 15px step
     * (143/158 against a 503-tall viewport); one line sits on it. */
    if( line2_nullable )
        cy -= 8;
    /* Shadow then white — matches deob black+white centreString pair. */
    (void)ToriDraw2D_DrawString(font, &vp, cx + 1, cy + 1, line1, 0x000000, true, false, pixels);
    (void)ToriDraw2D_DrawString(font, &vp, cx, cy, line1, 0xffffff, true, false, pixels);
    if( line2_nullable )
    {
        (void)ToriDraw2D_DrawString(
            font, &vp, cx + 1, cy + 16, line2_nullable, 0x000000, true, false, pixels);
        (void)ToriDraw2D_DrawString(
            font, &vp, cx, cy + 15, line2_nullable, 0xffffff, true, false, pixels);
    }
}

/* deob gameState 25: while the scene rebuilds, the reference's box over the
 * game area (Statics.method6189), as app_emit_with_loading_box gives the GPU
 * renderers: the viewport black only when no world is drawn under it, the box
 * once the blank is APP_WORLD_HOLD_BOX_AFTER_US old. */
void
app_draw_rebuild_loading_overlay(
    struct App* app,
    int* pixels,
    int width,
    int height)
{
    struct ToriDraw_Font* font;
    struct ToriDraw_ViewPort vp;
    int scene_id;
    int r[4];
    uint64_t age_us;

    assert(app);
    assert(pixels);
    if( !app_world_visible(app) )
        app_draw_viewport_message(app, pixels, width, height, "", NULL, /* fill_black */ 1);
    age_us = App_WorldHoldClockUs(app) - app->world_hold.blank_since_us;
    if( !app->world_views.emit_valid || age_us < APP_WORLD_HOLD_BOX_AFTER_US )
        return;
    scene_id = app->world_hold.message_font;
    font = scene_id >= 0 ? ToriDraw_SceneFontGet(app->scene, scene_id) : NULL;
    if( !font )
        return;
    app_loading_box_rect(app, font, app->world_views.emit_desc.x, app->world_views.emit_desc.y, r);
    for( int y = r[1]; y < r[1] + r[3]; y++ )
        for( int x = r[0]; x < r[0] + r[2]; x++ )
        {
            int const edge = y == r[1] || y == r[1] + r[3] - 1 || x == r[0] || x == r[0] + r[2] - 1;
            if( x >= 0 && x < width && y >= 0 && y < height )
                pixels[y * width + x] = edge ? 0xffffff : 0x000000;
        }
    vp.width = width;
    vp.height = height;
    vp.stride = width;
    vp.x_center = width / 2;
    vp.y_center = height / 2;
    vp.clip_left = 0;
    vp.clip_top = 0;
    vp.clip_right = width;
    vp.clip_bottom = height;
    (void)ToriDraw2D_DrawString(
        font, &vp, r[0] + 4, r[1] + 4 + font->line_height, "Loading - please wait.", 0xffffff, false, 0, pixels);
}

/*
 * The reference's lost-connection notice (Client-TS `lostCon`, Client.ts:2739;
 * deob gameState 40, client.java:8542), over the retained viewport.
 *
 * Two lines, because they answer two different questions: what happened, and
 * whether the player has to do anything about it. Once the attempts are spent
 * the second line stops promising a reconnect that is no longer coming.
 */
void
app_draw_connection_lost_overlay(
    struct App* app,
    int* pixels,
    int width,
    int height)
{
    app_draw_viewport_message(
        app,
        pixels,
        width,
        height,
        "Connection lost",
        NetLinkWatch_GaveUp(&app->net_link) ? "Unable to reestablish - please reload"
                                  : "Please wait - attempting to reestablish",
        /* fill_black */ 0);
}
