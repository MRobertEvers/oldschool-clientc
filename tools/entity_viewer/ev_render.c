/*
 * ev_render — the viewer's render core.
 *
 * Links toridraw and nothing else: it takes a built model and a built animation
 * in ev_wire format (the server did the cache work), applies a frame,
 * rasterises with the software renderer, and leaves the image in a buffer.
 *
 * It lives apart from ev_wasm.c so the same code can run natively. That is not
 * tidiness — when the browser first showed an empty canvas there was no way to
 * tell a wasm problem from a projection problem, and `ev_server --rendertest`
 * answers that in one line by running this exact path outside the browser.
 */

#include "ev_render.h"
#include <assert.h>
#include <math.h>

#include "ev_wire.h"

#include "toridraw.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EV_MAX_DIM 2048

static struct ToriDraw_Scene* g_scene = NULL;
static struct ToriDraw_Model* g_model = NULL;

/*
 * The HD model, when one has been adopted through ev_set_model_hd.
 *
 * Kept separate from g_model rather than replacing it: an HD model is a
 * different handle kind, it is not animated here (a file picked off disk has no
 * sequence), and the whole npc/player flow above must keep working untouched
 * while an HD model is on screen. When this is set it is what draws.
 */
static struct ToriDraw_ModelHD* g_model_hd = NULL;
static struct ToriDraw_HDRenderStats g_hd_stats;

/*
 * A placeholder material, off by default.
 *
 * A bare model file describes no textures, so the faithful answer is to draw
 * every textured face as flat colour — which is what happens with no material
 * table. But then the mapped kernels never run, and the routing readout the
 * whole view exists for reads texcube=0 no matter what the file contains.
 *
 * So this supplies a synthetic checkerboard for every texture id the model
 * names. It is a lie about the ASSET and it is labelled as one in the page; it
 * is the truth about the ROUTING, which is the question being asked.
 */
/*
 * Draw as if the model carried no face priorities.
 *
 * The painter's sort puts a face's priority ahead of its depth, which is what
 * makes an RS model's overlapping parts stack correctly. Modern HD models carry
 * priorities too, and the working theory is that they either mean something
 * else at this revision or are simply wrong — either way the symptom is faces
 * drawn in front of things they sit behind, which is indistinguishable from a
 * depth bug until the priorities are taken out of the picture.
 *
 * Applied around the render and undone immediately after, rather than by
 * dropping the arrays: the toggle has to be reversible without reloading the
 * subject, and a model whose priorities were freed cannot get them back.
 */
static int g_ignore_priorities = 0;

static int g_hd_placeholder = 0;
static int g_hd_tex[128 * 128];
static struct ToriDraw_HDMaterial* g_hd_mats = NULL;
static int g_hd_mat_count = 0;

/*
 * Real textures, as shipped by the server (ev_textures.c bakes them out of the
 * active cache; the wasm half has no cache of its own).
 *
 * Kept here as well as in the scene's texture map because the two render paths
 * read from different places: the classic raster looks textures up on the
 * scene, and ToriDraw_RenderHD takes a material table by argument. Both are
 * built from the same texel buffers, and this array owns them.
 */
struct EV_LoadedTexture
{
    int id;
    int* texels; /* owned */
    int size;
    int gate;
    int clamp_s;
    int clamp_t;
    int modulate;
    int mean_luma;
};
static struct EV_LoadedTexture* g_textures = NULL;
static int g_texture_count = 0;

static void
hd_materials_build(void);

static void
hd_placeholder_build(void)
{
    free(g_hd_mats);
    g_hd_mats = NULL;
    g_hd_mat_count = 0;

    /* Real textures win. The placeholder answers "which kernel did this face
     * reach"; once the actual texels are here that question is answered by the
     * thing itself. */
    if( g_texture_count > 0 )
    {
        hd_materials_build();
        return;
    }
    if( !g_model_hd || !g_hd_placeholder )
        return;

    for( int v = 0; v < 128; v++ )
        for( int u = 0; u < 128; u++ )
            g_hd_tex[u + v * 128] =
                (int)(0xFF000000u |
                      ((((u >> 4) ^ (v >> 4)) & 1) ? 0x00C08040u : 0x004080C0u));

    int maxid = 0;
    for( int f = 0; f < g_model_hd->base.face_count; f++ )
    {
        int id = g_model_hd->base.face_textures ? g_model_hd->base.face_textures[f] : -1;
        if( id > maxid )
            maxid = id;
    }
    if( maxid < 0 )
        return;

    g_hd_mats = (struct ToriDraw_HDMaterial*)calloc((size_t)maxid + 1, sizeof(*g_hd_mats));
    assert(g_hd_mats);
    for( int i = 0; i <= maxid; i++ )
    {
        g_hd_mats[i].texels = g_hd_tex;
        g_hd_mats[i].width = 128;
        g_hd_mats[i].gate = TORIDRAW_HD_GATE_OPAQUE;
    }
    g_hd_mat_count = maxid + 1;
}

/*
 * Build the HD material table from the loaded textures.
 *
 * Indexed by texture id directly, because that is what ToriDraw_HDMaterials is
 * — a flat array the raster indexes with the face's id. Ids the cache did not
 * have stay zeroed, and a zero `texels` is what makes the kernel fall back to
 * flat shading rather than sample garbage.
 */
static void
hd_materials_build(void)
{
    int maxid = -1;

    free(g_hd_mats);
    g_hd_mats = NULL;
    g_hd_mat_count = 0;

    for( int i = 0; i < g_texture_count; i++ )
        if( g_textures[i].id > maxid )
            maxid = g_textures[i].id;
    if( maxid < 0 )
        return;

    g_hd_mats = (struct ToriDraw_HDMaterial*)calloc((size_t)maxid + 1, sizeof(*g_hd_mats));
    assert(g_hd_mats);

    for( int i = 0; i < g_texture_count; i++ )
    {
        struct EV_LoadedTexture* t = &g_textures[i];
        struct ToriDraw_HDMaterial* m = &g_hd_mats[t->id];
        m->texels = t->texels;
        m->width = t->size;
        /*
         * The gate is the material's, decided server-side. It used to be
         * derived here from "does any texel have alpha < 255", which is a
         * property of the pixels and not a statement about the surface: a
         * procedural texture carries partial alpha as an ordinary intermediate,
         * so that rule put nearly every face on the blend path and every solid
         * rock face composited against the background as a dark smear.
         */
        m->gate = t->gate;
        m->clamp_s = t->clamp_s;
        m->clamp_t = t->clamp_t;
        m->modulate = t->modulate;
        m->texture_neutral = t->mean_luma;
    }
    g_hd_mat_count = maxid + 1;
}

/*
 * Put a wrapper in the scene's texture map — or take one out, with NULL.
 *
 * The map OWNS every entry it holds: ToriDraw_TextureMapSet frees the outgoing
 * wrapper through ToriDraw_TextureFree, which frees `texels` as well as the
 * struct. Ours never own their pixels — they are a second view of a
 * g_textures[] buffer that the HD material table points at too, and that this
 * file frees — so the outgoing wrapper's pointer has to come out BEFORE the map
 * is allowed to drop it, leaving the map an empty shell to free.
 *
 * Without that detach every texture set change frees each texel buffer twice
 * (once here, once under ToriDraw_TextureFree). In wasm that does not fault
 * where it happens: it corrupts dlmalloc's free lists and the next unrelated
 * allocation — a model adopted several npcs later — walks off the end of linear
 * memory instead. It is a single call site either way, so both directions go
 * through here rather than being spelled out twice.
 */
static void
ev_texture_map_put(int id, struct ToriDraw_Texture* tex)
{
    struct ToriDraw_TextureMap* map;
    struct ToriDraw_Texture* old;

    assert(g_scene);
    assert(id >= 0);
    assert(id < TORIDRAW_TEXTURE_ID_CAPACITY);

    map = &ToriDraw_SceneTexState(g_scene)->texture_map;
    old = ToriDraw_TextureMapGet(map, id);
    if( old )
        old->texels = NULL;
    ToriDraw_TextureMapSet(map, id, tex);
}

static void
ev_clear_textures(void)
{
    for( int i = 0; i < g_texture_count; i++ )
    {
        if( g_scene && g_textures[i].id >= 0 &&
            g_textures[i].id < TORIDRAW_TEXTURE_ID_CAPACITY )
            ev_texture_map_put(g_textures[i].id, NULL);
        free(g_textures[i].texels);
    }
    free(g_textures);
    g_textures = NULL;
    g_texture_count = 0;
}

/**
 * Install a texture set (an EVT1 blob) for both render paths.
 *
 * Replaces whatever was loaded: a texture set belongs to a cache, and mixing
 * two caches' ids would put one era's stone on another era's wall.
 */
int
ev_set_textures(const uint8_t* data, int len)
{
    int count = ev_wire_texture_count(data, (size_t)(len > 0 ? len : 0));

    ev_clear_textures();
    if( count <= 0 )
    {
        hd_placeholder_build();
        return 0;
    }

    g_textures = (struct EV_LoadedTexture*)calloc((size_t)count, sizeof(*g_textures));
    assert(g_textures);

    for( int i = 0; i < count; i++ )
    {
        struct EV_WireTexture wt;
        struct EV_LoadedTexture* slot;
        size_t texel_count;

        if( !ev_wire_read_texture(data, (size_t)len, i, &wt) )
            break;

        texel_count = (size_t)wt.size * (size_t)wt.size;
        slot = &g_textures[g_texture_count];
        slot->texels = (int*)malloc(texel_count * sizeof(*slot->texels));
        assert(slot->texels);
        for( size_t p = 0; p < texel_count; p++ )
            slot->texels[p] = (int)wt.texels[p];
        slot->id = wt.id;
        slot->size = wt.size;
        slot->gate = wt.gate;
        slot->clamp_s = wt.clamp_s;
        slot->clamp_t = wt.clamp_t;
        slot->modulate = wt.modulate;
        slot->mean_luma = wt.mean_luma;
        g_texture_count++;

        /*
         * The classic raster reads through the scene. The wrapper is a second
         * view of the same pixels, not a copy — which is why the map is never
         * allowed to own them; see ev_texture_map_put.
         */
        if( g_scene && wt.id >= 0 && wt.id < TORIDRAW_TEXTURE_ID_CAPACITY )
        {
            struct ToriDraw_Texture* tex =
                (struct ToriDraw_Texture*)calloc(1, sizeof(*tex));
            assert(tex);
            tex->texels = slot->texels;
            tex->width = wt.size;
            tex->height = wt.size;
            tex->opaque = (wt.gate == 0);
            ev_texture_map_put(wt.id, tex);
        }
    }

    hd_placeholder_build();
    return g_texture_count;
}

int
ev_texture_count(void)
{
    return g_texture_count;
}

void
ev_set_ignore_priorities(int on)
{
    g_ignore_priorities = on ? 1 : 0;
}

int
ev_ignore_priorities(void)
{
    return g_ignore_priorities;
}

void
ev_set_hd_placeholder(int on)
{
    g_hd_placeholder = on ? 1 : 0;
    hd_placeholder_build();
}
static struct ToriDraw_Animation* g_anim = NULL;

/*
 * The attached graphic.
 *
 * `g_spot` is the graphic's own model as the spotanim record built it, kept
 * pristine; `g_combined` is body+graphic as the client would have merged them,
 * rebuilt whenever the graphic's frame or height changes and posed by the
 * BODY's sequence thereafter. `g_combined_frame` is the graphic frame the
 * current merge was built for, so a body-only frame step does not rebuild it.
 */
static struct ToriDraw_Model* g_spot = NULL;
static struct ToriDraw_Animation* g_spot_anim = NULL;
static struct ToriDraw_Model* g_combined = NULL;
static int g_spot_frame = -1;
static int g_spot_height = 0;
static int g_combined_frame = -2; /* neither a frame nor the detached -1 */
static int g_combined_height = 0;
static int g_spot_vertex_first = -1;

/* The raster's own buffers, in toridraw's native pixel type. */
static toripixel_t* g_pixels = NULL;
/*
 * A MODEL widget is not necessarily opaque.  The native client rasterises it
 * directly over everything already drawn, while the browser receives each
 * widget as a separate canvas layer.  A second raster over white lets the
 * widget export recover the equivalent source-over RGBA layer instead of
 * baking translucent faces over black (see ev_render_widget).
 */
static toripixel_t* g_pixels_white = NULL;
/* What the page reads: the same image as RGBA bytes, which is what
 * ImageData wants. Kept separate rather than rasterising straight into RGBA
 * because the raster's blend maths is written against its own packing. */
static uint8_t* g_rgba = NULL;
static int g_pix_w = 0;
static int g_pix_h = 0;
static int g_last_cull = -1;
/* View pan in canvas pixels: where the orbit centre lands relative to the
 * canvas centre. Applied as a world-space offset to the model position, not to
 * view_port.x_center/y_center: the raster stage centres at width/2 regardless
 * of those fields (see toridraw_model_sprite.c's padded-buffer workaround), so
 * shifting the viewport centre moves nothing. The model centre sits at camera
 * depth `zoom` exactly, which makes the pixel→world conversion exact there. */
static int g_pan_x = 0;
static int g_pan_y = 0;

/*
 * A free-fly offset in WORLD units, distinct from the pan above.
 *
 * Pan is a screen-space nudge: it slides the image without changing depth, so
 * the subject never gets nearer or further and nothing about the view changes
 * except where it sits on the canvas. Flying is the opposite — it moves the
 * viewpoint through the scene, so depth, culling and apparent size all follow.
 * Keeping them separate means the drag-pan a user already has is not silently
 * redefined by adding movement keys.
 *
 * Held on the world axes, not the camera's: the caller decides how a key maps
 * to a direction (ev_move applies the current yaw), and the result accumulates
 * somewhere stable. Accumulating in camera space instead would make a turn
 * retroactively rotate every step already taken.
 */
static int g_fly_x = 0;
static int g_fly_y = 0;
static int g_fly_z = 0;
/* 0 = measure the lift off the model's own bounds, as before. See
 * ev_set_frame_height for why a caller stepping an animation pins it. */
static int g_frame_height = 0;
/* Render discipline, mirroring the client's per-npc choice (app_npc_wants_
 * zbuffer): 0 draws the painter's sort with face priorities — the authored
 * path — and 1 depth-tests instead, which also drops priorities at sort time
 * exactly as TORIDRAW_MODEL_FLAG_ZBUFFER does in-game. The page picks per
 * run: a search that rendered with --zbuffer is judged z-tested, so the
 * viewer must show the same picture. */
static int g_zbuffer = 0;
/*
 * The other depth discipline, and it is NOT a stronger g_zbuffer.
 *
 * g_zbuffer keeps the painter's sort and adds a depth test underneath it; this
 * one throws the sort away entirely and draws through the `zbuf` kernels in the
 * model's own face order (ToriDraw_RenderZBuffered / ToriDraw_RenderHDZBuffered).
 * Face priorities never enter the picture because nothing ranks the faces at
 * all — which is the question this toggle answers: is what I am looking at a
 * depth problem, or an ORDER problem the depth test is not allowed to overrule?
 *
 * Independent of "ignore priorities" for the same reason: that one still sorts,
 * by depth, and a wrong picture under both is a wrong DEPTH, not a wrong rank.
 */
static int g_zbuffer_kernels = 0;

/** Background behind the model. Matches the page's panel colour so the canvas
 *  does not read as a hole when the model is small. */
#define EV_BG 0xFF141821u

/*
 * The colour ev_render clears to, so a caller can change it.
 *
 * ev_render fabricates alpha: it paints this behind the model and then stamps
 * 0xFF on every pixel, so nothing downstream can separate background from a
 * model pixel that happens to share its colour. Guessing after the fact --
 * keying on a colour match -- deletes model pixels that resemble the
 * background, and for a dark model against a dark panel that is most of the
 * silhouette.
 *
 * Rendering one frame against two different backgrounds settles it exactly
 * instead. A pixel the model covers is identical in both; a pixel it does not
 * differs by the whole change. Translucent faces fall out of the same
 * arithmetic: c1 - c2 == (1 - alpha) * (bg1 - bg2), so coverage is recoverable
 * rather than merely detectable. ev_sheet.c does this.
 */
static toripixel_t g_bg = (toripixel_t)EV_BG;

void
ev_set_bg(uint32_t argb)
{
    g_bg = (toripixel_t)argb;
}

/*
 * Model orientation beyond the yaw ev_render already takes.
 *
 * ToriDraw_Position carries pitch, yaw and roll, but ev_render only ever set
 * yaw -- the orbit viewer had no use for the other two, so a caller wanting a
 * model tilted or rolled had no way to ask. These fill the gap; both are in
 * the client's 2048-per-turn units and default to 0, which is what the viewer
 * always drew.
 *
 * Distinct from ev_render's `pitch` argument, which elevates the CAMERA. That
 * one moves the eye around a level model; these turn the model itself.
 */
static int g_model_pitch = 0;
static int g_model_roll = 0;

void
ev_set_orientation(
    int pitch,
    int roll)
{
    g_model_pitch = pitch & 2047;
    g_model_roll = roll & 2047;
}

void
ev_init(void)
{
    if( g_scene )
        return;
    ToriDraw_Init();
    /* MODEL_ZBUFFER only allocates the depth scratch lazily, on the first
     * raster of a model that opts in — painter-mode sessions pay nothing. */
    g_scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K);
}

struct ToriDraw_Sprite*
ev_obj_icon_sprite(
    struct ToriDraw_Model* model,
    int zoom,
    int xan,
    int yan,
    int zan,
    int xof,
    int yof,
    int shadow)
{
    struct ToriDraw_ModelHandle hnd;

    assert(model);
    assert(g_scene);
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = model;
    /* The client's inventory raster: 36x32 with the projection centre at
     * (16,16) (uitree_scene_bridge.c bridge_rasterize_obj_icon). */
    return ToriDraw_SpriteNewFromObjIconRaster(g_scene, hnd, zoom > 0 ? zoom : 2000, xan, yan, zan,
                                               xof, yof, 36, 32, shadow != 0);
}

/* JS hands bytes over by writing into a block it asked for here. */
void*
ev_alloc(int size)
{
    return malloc((size_t)(size > 0 ? size : 1));
}

void
ev_release(void* p)
{
    free(p);
}

/**
 * Adopt a model. Returns its face count, or 0 when the blob did not parse —
 * which is a hard failure rather than an empty render, so the page can say so.
 */
/* Any change to a body, a graphic or the graphic's placement invalidates the
 * merge; the next pose rebuilds it. */
static void
drop_combined(void)
{
    ToriDraw_ModelFree(g_combined);
    g_combined = NULL;
    g_combined_frame = -2;
    g_spot_vertex_first = -1;
}

int
ev_set_model(const uint8_t* data, int len)
{
    struct ToriDraw_Model* next = ev_wire_read_model(data, (size_t)(len > 0 ? len : 0));
    if( !next )
        return 0;

    ToriDraw_ModelFree(g_model);
    g_model = next;
    drop_combined();
    if( g_zbuffer )
        g_model->flags |= TORIDRAW_MODEL_FLAG_ZBUFFER;
    else
        g_model->flags &= (uint8_t)~TORIDRAW_MODEL_FLAG_ZBUFFER;
    return g_model->face_count;
}

/*
 * Adopt an HD model (ev_wire EVH1 bytes) and make it the subject.
 *
 * Returns the face count, 0 on a bad blob. Adopting one does not disturb the
 * npc/player model; clearing it goes straight back to whatever was there.
 */
int
ev_set_model_hd(const uint8_t* data, int len)
{
    struct ToriDraw_ModelHD* next =
        ev_wire_read_model_hd(data, (size_t)(len > 0 ? len : 0));
    if( !next )
        return 0;

    ToriDraw_ModelHDFree(g_model_hd);
    g_model_hd = next;
    memset(&g_hd_stats, 0, sizeof(g_hd_stats));
    hd_placeholder_build();
    return g_model_hd->base.face_count;
}

void
ev_clear_model_hd(void)
{
    ToriDraw_ModelHDFree(g_model_hd);
    g_model_hd = NULL;
    memset(&g_hd_stats, 0, sizeof(g_hd_stats));
    free(g_hd_mats);
    g_hd_mats = NULL;
    g_hd_mat_count = 0;
}

int
ev_model_hd_active(void)
{
    return g_model_hd != NULL;
}

/*
 * The last render's routing tally, as 13 ints in the order the header lists
 * them. Returned as a flat buffer because that is what crosses the wasm
 * boundary cheaply; the page names the fields.
 */
const int*
ev_hd_stats(void)
{
    return (const int*)&g_hd_stats;
}

int
ev_hd_stats_count(void)
{
    return (int)(sizeof(g_hd_stats) / sizeof(int));
}

void
ev_set_zbuffer(int on)
{
    g_zbuffer = on ? 1 : 0;
    /* The merged model carries its own copy of the flag (ToriDraw_ModelNewMerge
     * ORs the parts' flags into the result), so flipping this after a merge has
     * to reach it too or the page keeps drawing the old discipline. */
    struct ToriDraw_Model* targets[2] = { g_model, g_combined };
    for( int i = 0; i < 2; i++ )
    {
        if( !targets[i] )
            continue;
        if( g_zbuffer )
            targets[i]->flags |= TORIDRAW_MODEL_FLAG_ZBUFFER;
        else
            targets[i]->flags &= (uint8_t)~TORIDRAW_MODEL_FLAG_ZBUFFER;
    }
}

void
ev_set_zbuffer_kernels(int on)
{
    /* Nothing to propagate to the models: this discipline is chosen at the
     * render call, not carried on a model flag, which is also why it works on an
     * adopted HD model that no flag on `g_model` would ever reach. */
    g_zbuffer_kernels = on ? 1 : 0;
}

int
ev_zbuffer_kernels(void)
{
    return g_zbuffer_kernels;
}

/** Adopt an animation. Returns its frame count, 0 when the blob did not parse. */
int
ev_set_anim(const uint8_t* data, int len)
{
    struct ToriDraw_Animation* next = ev_wire_read_anim(data, (size_t)(len > 0 ? len : 0));
    if( !next )
        return 0;

    ToriDraw_AnimationFree(g_anim);
    g_anim = next;
    return g_anim->frame_count;
}

/** Drop the animation, so the model renders in its bind pose. */
void
ev_clear_anim(void)
{
    ToriDraw_AnimationFree(g_anim);
    g_anim = NULL;
}

/* ---- the attached graphic ------------------------------------------------ */

int
ev_set_spot_model(const uint8_t* data, int len)
{
    struct ToriDraw_Model* next = ev_wire_read_model(data, (size_t)(len > 0 ? len : 0));
    if( !next )
        return 0;

    ToriDraw_ModelFree(g_spot);
    g_spot = next;
    drop_combined();
    return g_spot->face_count;
}

int
ev_set_spot_anim(const uint8_t* data, int len)
{
    struct ToriDraw_Animation* next = ev_wire_read_anim(data, (size_t)(len > 0 ? len : 0));
    if( !next )
        return 0;

    ToriDraw_AnimationFree(g_spot_anim);
    g_spot_anim = next;
    drop_combined();
    return g_spot_anim->frame_count;
}

void
ev_clear_spot(void)
{
    ToriDraw_ModelFree(g_spot);
    g_spot = NULL;
    ToriDraw_AnimationFree(g_spot_anim);
    g_spot_anim = NULL;
    g_spot_frame = -1;
    drop_combined();
}

void
ev_set_spot_state(int height, int frame)
{
    g_spot_height = height;
    g_spot_frame = frame;
}

int
ev_spot_frame_count(void)
{
    return g_spot_anim ? g_spot_anim->frame_count : 0;
}

int
ev_spot_frame_delay(int index)
{
    if( !g_spot_anim || index < 0 || index >= g_spot_anim->frame_count )
        return 0;
    /* Same NULL-frames guard ev_frame_delay carries, and for the same reason:
     * reading through a skeletal animation's absent frame table does not trap
     * in wasm, it returns whatever bytes are at low linear memory. */
    if( g_spot_anim->skeletal || !g_spot_anim->frames )
        return 1;
    return g_spot_anim->frames[index].delay;
}

/*
 * Merge the graphic into the body, exactly as the client does.
 *
 * The three steps that matter, in the order app_world_sync_one_entity_spotanim
 * takes them:
 *
 *   1. pose the graphic's OWN copy at its own frame,
 *   2. null its labels, so the body's sequence cannot address its vertices —
 *      this is what freezes the graphic in place while the body keeps moving,
 *      and it is the mechanical reason a player-attached graphic can never
 *      track a swinging blade,
 *   3. translate it by -height in y (model y is negative-up) and combine.
 *
 * There is no rotation and no lateral term anywhere in that list. Height is the
 * only placement the caller can express; the graphic's position in the player's
 * local XZ plane is a property of the model's vertices and nothing else.
 */
static void
rebuild_combined(void)
{
    struct ToriDraw_Model* posed;
    struct ToriDraw_Model* parts[2];

    drop_combined();
    if( !g_model || !g_spot || g_spot_frame < 0 )
        return;

    posed = ToriDraw_ModelCopy(g_spot);
    if( !posed )
        return;

    /* A frame with no transforms holds the rest pose — the renderer's own
     * hole-frame rule. */
    if( g_spot_anim && !g_spot_anim->skeletal && g_spot_anim->base && g_spot_anim->frames &&
        g_spot_frame < g_spot_anim->frame_count &&
        g_spot_anim->frames[g_spot_frame].length > 0 )
    {
        ToriDraw_ModelAnimateReset(posed);
        ToriDraw_ModelAnimateFrame(posed, g_spot_anim->base, &g_spot_anim->frames[g_spot_frame]);
    }

    if( posed->cold )
    {
        ToriDraw_BonesFree(posed->cold->vertex_bones);
        posed->cold->vertex_bones = NULL;
        ToriDraw_BonesFree(posed->cold->face_bones);
        posed->cold->face_bones = NULL;
    }

    if( g_spot_height != 0 )
        ToriDraw_ModelTranslate(posed, 0, -g_spot_height, 0);

    /* The body goes in at its REST pose. The merged model is captured below and
     * posed from that capture every frame, so merging a posed body would bake
     * one frame of the swing into the rest pose and every later frame would
     * compound on it. */
    ToriDraw_ModelAnimateReset(g_model);
    parts[0] = g_model;
    parts[1] = posed;
    g_combined = ToriDraw_ModelMergeLit(parts, 2);
    ToriDraw_ModelFree(posed);
    if( !g_combined )
        return;

    g_spot_vertex_first = g_model->vertex_count;
    g_combined_frame = g_spot_frame;
    g_combined_height = g_spot_height;
    if( g_zbuffer )
        g_combined->flags |= TORIDRAW_MODEL_FLAG_ZBUFFER;
    /* Capture AFTER the merge, so the per-frame reset restores the graphic's
     * posed alphas instead of clearing them: ToriDraw_ModelCaptureOriginal-
     * Vertices takes face_alphas too, and this sequence is an alpha animation. */
    ToriDraw_ModelCaptureOriginalVertices(g_combined);
    ToriDraw_ModelSetBoundsCylinder(g_combined);
}

/** What actually gets drawn and measured. */
static struct ToriDraw_Model*
draw_model(void)
{
    /*
     * An adopted HD model is the subject, and it is the subject HERE rather
     * than only at render time so everything downstream follows it: ev_pose
     * animates through this, ev_model_height frames the camera through this,
     * and the bounds cylinder is rebuilt on whatever this returns. Routing only
     * the render would leave an HD model posed by nothing and framed by the
     * npc it replaced.
     *
     * The graphic-merge branch below is deliberately not reachable while it is
     * set: a file off disk has no attached spotanim.
     */
    if( g_model_hd )
        return &g_model_hd->base;

    if( g_spot && g_spot_frame >= 0 )
    {
        if( !g_combined || g_combined_frame != g_spot_frame || g_combined_height != g_spot_height )
            rebuild_combined();
        if( g_combined )
            return g_combined;
    }
    else if( g_combined )
        drop_combined();
    return g_model;
}

struct ToriDraw_Model*
ev_drawn_model(void)
{
    return draw_model();
}

int
ev_spot_vertex_first(void)
{
    return g_combined ? g_spot_vertex_first : -1;
}

int
ev_face_screen_centroid(int face, int* out_x, int* out_y)
{
    struct ToriDraw_Model* m = draw_model();
    if( !m || !g_scene || g_last_cull != TORIDRAW_CULL_VISIBLE || face < 0 ||
        face >= m->face_count )
        return 0;

    int idx[3] = { m->face_indices_a[face], m->face_indices_b[face], m->face_indices_c[face] };
    /*
     * The projection of the face's 3D centroid, not the centroid of its
     * projected corners: those differ on a face that is tilted in depth, and
     * the difference moves as the face turns. Weighting each corner's screen
     * position by 1/z is perspective-correct interpolation of position at the
     * barycentric centre, which is the point on the face that stays the same
     * point of the face from every view and every pose.
     */
    double sx = 0.0;
    double sy = 0.0;
    double sw = 0.0;
    for( int k = 0; k < 3; k++ )
    {
        int z = g_scene->orthographic_vertices_z[idx[k]];
        if( g_scene->screen_vertices_x[idx[k]] == TORIDRAW_SCREEN_X_NEAR_CLIPPED || z <= 0 )
            return 0;
        double w = 1.0 / (double)z;
        sx += g_scene->screen_vertices_x[idx[k]] * w;
        sy += g_scene->screen_vertices_y[idx[k]] * w;
        sw += w;
    }
    /* Projected coordinates are relative to the canvas centre; the HD and the
     * stock raster both add the same half-extent back. */
    *out_x = (int)(sx / sw + 0.5) + g_pix_w / 2;
    *out_y = (int)(sy / sw + 0.5) + g_pix_h / 2;
    return 1;
}

int
ev_frame_count(void)
{
    return g_anim ? g_anim->frame_count : 0;
}

/** A frame's own duration, in client ticks (20ms each). 0 when unknown. */
int
ev_frame_delay(int index)
{
    if( !g_anim || index < 0 || index >= g_anim->frame_count )
        return 0;

    /*
     * A skeletal animation has no `frames` array at all — it is a baked matrix
     * palette — so this must not index one. The client's own tick makes the
     * same split: its skeletal branch advances one baked frame per client tick
     * unconditionally (app.c's `anim_cycle++; if (anim_cycle >= 1)`), where the
     * classic branch consults each frame's own length.
     *
     * Reading `frames[index]` through a NULL pointer does not trap in wasm —
     * low linear memory is ordinary addressable memory — so it returned
     * whatever bytes happened to live there. The player multiplied that by the
     * tick length and stalled at whichever index landed on a large value, the
     * same index every time because the layout is deterministic. It looked like
     * the sequence ending at frame 37.
     */
    if( g_anim->skeletal || !g_anim->frames )
        return 1;

    return g_anim->frames[index].delay;
}

/*
 * Sprite-export passes. Off by default; nothing the viewer page uses changes
 * unless a caller turns one on.
 *
 * Face-ID pass (ev_set_material_pass(1)): every face drawn flat in a colour no
 * other face has, through the SAME painter and priorities as the lit frame.
 * Never a depth test: an OSRS model's decals (eyes, mouth, laces) are coplanar
 * with what they decorate and only the priority order keeps them on top, so a
 * z-buffered pass disagrees with the lit frame exactly where detail lives.
 * Each pixel therefore names the face that won it in the real draw; the caller
 * maps the face to its base colour, its head flag and its depth.
 */
static int g_material_pass = 0;
static hsl16_t* g_face_code = NULL;
static float* g_face_depth = NULL;
static int g_face_cap = 0;
static uint8_t g_rgb_used[(1u << 24) / 8u];

void
ev_set_material_pass(int on)
{
    g_material_pass = on;
}

/* A distinct HSL16 per face whose table colour no earlier face took and which
 * is not the black background. Deterministic, so face i always gets the same
 * colour. */
static void
ensure_face_codes(int nf)
{
    if( nf <= g_face_cap )
        return;
    g_face_code = (hsl16_t*)realloc(g_face_code, sizeof(hsl16_t) * (size_t)nf);
    assert(g_face_code);
    g_face_depth = (float*)realloc(g_face_depth, sizeof(float) * (size_t)nf);
    assert(g_face_depth);
    memset(g_rgb_used, 0, sizeof(g_rgb_used));
    g_rgb_used[0] |= 1u;
    int c = 0;
    for( int i = 0; i < nf; i++ )
    {
        for( ;; c++ )
        {
            assert(c < 65536);
            if( c == TORIDRAWHSL16_HIDDEN || c == TORIDRAWHSL16_FLAT )
                continue;
            unsigned int rgb = (unsigned int)ToriDraw_Hsl16ToRgb((uint16_t)c) & 0xFFFFFFu;
            if( g_rgb_used[rgb >> 3] & (1u << (rgb & 7u)) )
                continue;
            g_rgb_used[rgb >> 3] |= (uint8_t)(1u << (rgb & 7u));
            g_face_code[i] = (hsl16_t)c;
            c++;
            break;
        }
    }
    g_face_cap = nf;
}

/* Layer rendering: only faces [first, first+count) are drawn, in every pass,
 * while the whole model is still posed and deformed -- so one component of a
 * composite is drawn exactly where it sits in the composite. count < 0: all. */
static int g_face_first = 0;
static int g_face_count = -1;

void
ev_set_face_range(
    int first,
    int count)
{
    g_face_first = first;
    g_face_count = count;
}

static bool
face_in_range(int i)
{
    return g_face_count < 0 || (i >= g_face_first && i < g_face_first + g_face_count);
}

/* Per vertex, after a face-ID pass: canvas x, canvas y, and camera z relative
 * to the model centre (which sits at camera z == zoom). With the
 * face-ID image this gives each pixel's exact depth by interpolating its
 * face -- no z-buffer, so it agrees with the painter that chose the face. */
static int* g_vtx_screen = NULL;
static int g_vtx_screen_cap = 0;

const int*
ev_vertex_screen(void)
{
    return g_vtx_screen;
}

int
ev_face_code_rgb(int face)
{
    assert(face >= 0);
    assert(face < g_face_cap);
    return ToriDraw_Hsl16ToRgb((uint16_t)g_face_code[face]) & 0xFFFFFF;
}

const float*
ev_face_depth(void)
{
    return g_face_depth;
}

/*
 * Chibi proportions, applied to the posed vertices. 0 disables.
 *
 * The head is chosen by WHOLE MESH, not by vertex: a connected component of
 * the model (faces sharing vertices) is head when most of its bind-pose
 * vertices are above the head line and it sits on the body's axis. An identity
 * kit is its own mesh, so the hair, the jaw or a helmet scales entire or not at
 * all; choosing per vertex tore a kit wherever it crossed the line (the back
 * of the hair hanging to the shoulders, a beard left behind the chin).
 *
 * Selection uses the BIND pose, so a head stays the head when an arm swings
 * across it; the scale is applied about the POSED neck, so the head follows
 * the body. The body is squashed in height and widened about its own axis.
 */
static int g_chibi_head_pct = 0;
static int g_chibi_frac_pct = 0;
static int g_chibi_body_pct = 0;
static int g_chibi_width_pct = 0;
/* World units every body (non-head) vertex is pushed out along its normal:
 * a chibi's limbs are chunky, and widening the body only spreads them. */
static int g_chibi_inflate = 0;
/* Vertices [first, first+count) are not inflated: a weapon or a shield keeps
 * its silhouette, where a fattened staff reads as a plank. */
static int g_inflate_skip_first = 0;
static int g_inflate_skip_count = 0;

void
ev_set_chibi_inflate(int units)
{
    g_chibi_inflate = units;
}

void
ev_set_chibi_inflate_skip(
    int first,
    int count)
{
    g_inflate_skip_first = first;
    g_inflate_skip_count = count;
}
static uint8_t* g_head_vertex = NULL;
static int g_head_vertex_cap = 0;
static int g_head_vertex_n = 0;
/* The vertices [0, n) that define the body's height and neck: a composite's
 * identity kits. A layer added on top (a helm, a plume) is still classified
 * against that line but cannot move it, so every layer of one body shares
 * one head line and one pivot. 0: every vertex. */
static int g_chibi_ref_vertices = 0;

void
ev_set_chibi_reference(int vertex_count)
{
    g_chibi_ref_vertices = vertex_count;
}

void
ev_set_chibi(
    int head_pct,
    int head_frac_pct,
    int body_pct,
    int width_pct)
{
    g_chibi_head_pct = head_pct;
    g_chibi_frac_pct = head_frac_pct;
    g_chibi_body_pct = body_pct;
    g_chibi_width_pct = width_pct;
}

int
ev_face_is_head(
    const struct ToriDraw_Model* m,
    int face)
{
    assert(m);
    assert(face >= 0);
    assert(face < m->face_count);
    int a = m->face_indices_a[face];
    return g_head_vertex && a < g_head_vertex_n ? g_head_vertex[a] : 0;
}

static int
uf_find(
    int* parent,
    int i)
{
    while( parent[i] != i )
    {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

static void
select_head(
    const struct ToriDraw_Model* m,
    int n,
    const vertexint_t* bx,
    const vertexint_t* by,
    const vertexint_t* bz,
    int head_line,
    int reach)
{
    int* parent = (int*)malloc(sizeof(int) * (size_t)n);
    assert(parent);
    long* stat = (long*)calloc((size_t)n * 4u, sizeof(long));
    assert(stat);
    for( int i = 0; i < n; i++ )
        parent[i] = i;
    for( int f = 0; f < m->face_count; f++ )
    {
        int a = m->face_indices_a[f], b = m->face_indices_b[f], c = m->face_indices_c[f];
        if( a >= n || b >= n || c >= n )
            continue;
        int ra = uf_find(parent, a), rb = uf_find(parent, b), rc = uf_find(parent, c);
        parent[rb] = ra;
        parent[uf_find(parent, rc)] = ra;
    }
    /* Per component: vertex count, count above the line, sum x, sum z. */
    for( int i = 0; i < n; i++ )
    {
        long* st = stat + (size_t)uf_find(parent, i) * 4u;
        st[0]++;
        st[1] += by[i] < head_line;
        st[2] += bx[i];
        st[3] += bz[i];
    }
    for( int i = 0; i < n; i++ )
    {
        const long* st = stat + (size_t)uf_find(parent, i) * 4u;
        long mx = st[2] / st[0], mz = st[3] / st[0];
        g_head_vertex[i] = (uint8_t)(st[1] * 2 > st[0] && mx > -reach && mx < reach &&
                                     mz > -reach && mz < reach);
    }
    free(stat);
    free(parent);
}

/* Push every non-head vertex of the posed body out along its area-weighted
 * normal. The winding's sense is not assumed: the normals are flipped when,
 * summed, they point inward. */
static void
inflate_body(
    struct ToriDraw_Model* m,
    int n)
{
    assert(m);
    float* nrm = (float*)calloc((size_t)n * 3u, sizeof(float));
    assert(nrm);
    for( int f = 0; f < m->face_count; f++ )
    {
        int a = m->face_indices_a[f], b = m->face_indices_b[f], c = m->face_indices_c[f];
        if( a >= n || b >= n || c >= n )
            continue;
        float ux = (float)(m->vertices_x[b] - m->vertices_x[a]);
        float uy = (float)(m->vertices_y[b] - m->vertices_y[a]);
        float uz = (float)(m->vertices_z[b] - m->vertices_z[a]);
        float vx = (float)(m->vertices_x[c] - m->vertices_x[a]);
        float vy = (float)(m->vertices_y[c] - m->vertices_y[a]);
        float vz = (float)(m->vertices_z[c] - m->vertices_z[a]);
        float cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
        int idx[3] = { a, b, c };
        for( int k = 0; k < 3; k++ )
        {
            nrm[idx[k] * 3 + 0] += cx;
            nrm[idx[k] * 3 + 1] += cy;
            nrm[idx[k] * 3 + 2] += cz;
        }
    }
    double mx = 0, my = 0, mz = 0;
    for( int i = 0; i < n; i++ )
    {
        mx += m->vertices_x[i];
        my += m->vertices_y[i];
        mz += m->vertices_z[i];
    }
    mx /= n;
    my /= n;
    mz /= n;
    double sense = 0;
    for( int i = 0; i < n; i++ )
        sense += nrm[i * 3 + 0] * (m->vertices_x[i] - mx) + nrm[i * 3 + 1] * (m->vertices_y[i] - my) +
                 nrm[i * 3 + 2] * (m->vertices_z[i] - mz);
    float sign = sense < 0 ? -1.0f : 1.0f;
    for( int i = 0; i < n; i++ )
    {
        if( g_head_vertex[i] ||
            (i >= g_inflate_skip_first && i < g_inflate_skip_first + g_inflate_skip_count) )
            continue;
        float x = nrm[i * 3 + 0], y = nrm[i * 3 + 1], z = nrm[i * 3 + 2];
        float len = sqrtf(x * x + y * y + z * z);
        if( len <= 0.0f )
            continue;
        float k = sign * (float)g_chibi_inflate / len;
        m->vertices_x[i] = (vertexint_t)(m->vertices_x[i] + x * k);
        m->vertices_y[i] = (vertexint_t)(m->vertices_y[i] + y * k);
        m->vertices_z[i] = (vertexint_t)(m->vertices_z[i] + z * k);
    }
    free(nrm);
}

static void
apply_chibi(struct ToriDraw_Model* m)
{
    assert(m);
    if( g_chibi_head_pct <= 0 || g_chibi_frac_pct <= 0 )
        return;

    /* An attached graphic is not part of the body: neither head nor squash. */
    int n = (g_combined && m == g_combined && g_spot_vertex_first >= 0)
                ? g_spot_vertex_first : m->vertex_count;
    const struct ToriDraw_ModelCold* bind = ToriDraw_ModelColdRead(m);
    const vertexint_t* bx = bind->original_vertices_x ? bind->original_vertices_x : m->vertices_x;
    const vertexint_t* by = bind->original_vertices_y ? bind->original_vertices_y : m->vertices_y;
    const vertexint_t* bz = bind->original_vertices_z ? bind->original_vertices_z : m->vertices_z;
    if( n <= 0 )
        return;
    int nref = (g_chibi_ref_vertices > 0 && g_chibi_ref_vertices < n) ? g_chibi_ref_vertices : n;

    /* RS models grow along -y from a floor at y=0. */
    int top = 0;
    for( int i = 0; i < nref; i++ )
        if( by[i] < top )
            top = by[i];
    int height = -top;
    if( height <= 0 )
        return;
    int head_line = top + height * g_chibi_frac_pct / 100;
    /* Only near the body's axis: an upright staff or a raised blade reaches
     * above the head line too, and must not be inflated with it. */
    int reach = height * 14 / 100;

    /* The selection depends only on the bind pose: make it once per model. */
    if( m->vertex_count > g_head_vertex_cap )
    {
        g_head_vertex = (uint8_t*)realloc(g_head_vertex, (size_t)m->vertex_count);
        assert(g_head_vertex);
        g_head_vertex_cap = m->vertex_count;
        g_head_vertex_n = 0;
    }
    if( g_head_vertex_n != n )
    {
        memset(g_head_vertex, 0, (size_t)m->vertex_count);
        select_head(m, n, bx, by, bz, head_line, reach);
        g_head_vertex_n = n;
    }

    /* Neck: the head meshes' lowest band, where they sit on the body. */
    int bottom = top;
    for( int i = 0; i < nref; i++ )
        if( g_head_vertex[i] && by[i] > bottom )
            bottom = by[i];
    /* A head mesh usually carries its neck. Scaling that whole makes a
     * column wider than the shoulders, so the scale eases in: 1x at the neck's
     * base, the full head scale from 30% of the way up the mesh. One smooth
     * field over the whole mesh, so nothing in it can tear. */
    int ease = (bottom - top) * 30 / 100;
    if( ease < 1 )
        ease = 1;
    int ring_line = bottom - height * 4 / 100;
    long px = 0, py = 0, pz = 0;
    int ring = 0;
    for( int i = 0; i < nref; i++ )
    {
        if( g_head_vertex[i] && by[i] >= ring_line )
        {
            px += m->vertices_x[i];
            py += m->vertices_y[i];
            pz += m->vertices_z[i];
            ring++;
        }
    }
    if( ring == 0 )
        return;
    px /= ring;
    py /= ring;
    pz /= ring;

    int body = g_chibi_body_pct > 0 ? g_chibi_body_pct : 100;
    int width = g_chibi_width_pct > 0 ? g_chibi_width_pct : 100;
    /* The neck moves with the body before the head is scaled about it. */
    long npx = px * width / 100, npy = py * body / 100, npz = pz * width / 100;
    for( int i = 0; i < n; i++ )
    {
        if( g_head_vertex[i] )
        {
            float t = (float)(bottom - by[i]) / (float)ease;
            t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
            float k = 1.0f + (g_chibi_head_pct / 100.0f - 1.0f) * t * t * (3.0f - 2.0f * t);
            m->vertices_x[i] = (vertexint_t)(npx + (m->vertices_x[i] - px) * k);
            m->vertices_y[i] = (vertexint_t)(npy + (m->vertices_y[i] - py) * k);
            m->vertices_z[i] = (vertexint_t)(npz + (m->vertices_z[i] - pz) * k);
        }
        else
        {
            m->vertices_x[i] = (vertexint_t)(m->vertices_x[i] * width / 100);
            m->vertices_y[i] = (vertexint_t)(m->vertices_y[i] * body / 100);
            m->vertices_z[i] = (vertexint_t)(m->vertices_z[i] * width / 100);
        }
    }
    if( g_chibi_inflate > 0 )
        inflate_body(m, n);
    ToriDraw_ModelSetBoundsCylinder(m);
}

/*
 * Put the model in the pose for `frame`; -1 is the bind pose.
 *
 * Two kinds of animation, one frame index. A skeletal (Animaya) sequence has no
 * base and no frames — it is a baked matrix palette, and posing goes through the
 * model's per-vertex bone influences instead. Only this call branches;
 * everything around it, including how frames are stepped, is the same.
 *
 * The guards are not decoration. ToriDraw_ModelAnimateSkeletal asserts on a
 * model with no Animaya skin, and such a model cannot play a skeletal sequence
 * at all — the catalog's `animaya_skinned` column asks the same question ahead
 * of time.
 *
 * Exported because the self-test needs the same pose the renderer uses. A
 * second copy of this branch is how the self-test crashed on the first skeletal
 * npc it was pointed at: it called ToriDraw_ModelAnimateFrame unconditionally,
 * on an animation whose `base` is NULL.
 */
void
ev_pose(int frame)
{
    /* The merged model when a graphic is attached — the body's sequence poses
     * body and graphic together from there, which is the client's arrangement
     * and the only one where the graphic sits still while the body swings. */
    struct ToriDraw_Model* m = draw_model();
    if( !m )
        return;

    ToriDraw_ModelAnimateReset(m);
    if( !g_anim || frame < 0 || frame >= g_anim->frame_count )
    {
        ToriDraw_ModelSetBoundsCylinder(m);
        apply_chibi(m);
        return;
    }

    if( g_anim->skeletal )
    {
        const struct ToriDraw_ModelCold* skin = ToriDraw_ModelColdRead(m);
        if( skin->animaya_group_counts && skin->animaya_groups && skin->animaya_scales &&
            skin->animaya_vertex_count > 0 && frame < g_anim->skeletal->frame_count &&
            ToriDraw_SkeletalTrackBaked(&g_anim->skeletal->palette) )
            ToriDraw_ModelAnimateSkeletal(m, g_anim->skeletal, frame);
    }
    /* A frame with no transforms holds the rest pose -- the renderer's own
     * hole-frame rule, as the attached graphic's path above applies it. */
    else if( g_anim->base && g_anim->frames && g_anim->frames[frame].length > 0 )
        ToriDraw_ModelAnimateFrame(m, g_anim->base, &g_anim->frames[frame]);
    apply_chibi(m);
}

int
ev_pose_moved_vertices(int frame)
{
    struct ToriDraw_Model* m = draw_model();
    if( !m || !ToriDraw_ModelColdRead(m)->original_vertices_x )
        return -1;

    ev_pose(frame);

    const struct ToriDraw_ModelCold* bind = ToriDraw_ModelColdRead(m);
    int moved = 0;
    for( int i = 0; i < m->vertex_count; i++ )
        if( m->vertices_x[i] != bind->original_vertices_x[i] ||
            m->vertices_y[i] != bind->original_vertices_y[i] ||
            m->vertices_z[i] != bind->original_vertices_z[i] )
            moved++;
    return moved;
}

/** Whether the loaded animation is a skeletal (Animaya) one. */
int
ev_anim_is_skeletal(void)
{
    return g_anim && g_anim->skeletal ? 1 : 0;
}

/** Whether the loaded model carries an Animaya skin, i.e. can be posed
 *  skeletally at all. */
int
ev_model_has_animaya(void)
{
    return g_model && ToriDraw_ModelColdRead(g_model)->animaya_vertex_count > 0 &&
                   ToriDraw_ModelColdRead(g_model)->animaya_group_counts
               ? 1
               : 0;
}

int
ev_model_vertex_count(void)
{
    struct ToriDraw_Model* m = draw_model();
    return m ? m->vertex_count : 0;
}

static int
ensure_buffers(int w, int h)
{
    if( w <= 0 || h <= 0 || w > EV_MAX_DIM || h > EV_MAX_DIM )
        return 0;
    if( g_pix_w == w && g_pix_h == h && g_pixels && g_pixels_white && g_rgba )
        return 1;

    free(g_pixels);
    free(g_pixels_white);
    free(g_rgba);
    g_pixels = malloc((size_t)w * (size_t)h * sizeof(toripixel_t));
    g_pixels_white = malloc((size_t)w * (size_t)h * sizeof(toripixel_t));
    g_rgba = malloc((size_t)w * (size_t)h * 4);
    assert(g_pixels);
    assert(g_pixels_white);
    assert(g_rgba);
    g_pix_w = w;
    g_pix_h = h;
    return 1;
}

/**
 * Render one frame.
 *
 * `yaw` and `pitch` are in the client's 2048-per-turn units; `zoom` is the
 * orbit distance in world units. `frame` selects the animation frame, or -1 for
 * the bind pose.
 *
 * Returns a pointer to width*height RGBA bytes, or NULL. The buffer is reused
 * between calls, so the page must copy it into the canvas before calling again.
 */
uint8_t*
ev_render(int width, int height, int yaw, int pitch, int zoom, int frame)
{
    /*
     * An adopted HD model is a subject in its own right, so `g_model` being
     * NULL is not "nothing to draw" any more. The page happens to always have
     * an npc loaded before a file is picked, which hides this — the standalone
     * harness that adopts only an HD model is what surfaced it.
     */
    if( !g_scene || (!g_model && !g_model_hd) || !ensure_buffers(width, height) )
        return NULL;
    /* Resolved before the pose so the handle below and ev_pose agree on which
     * model is current: draw_model() can rebuild the merge as a side effect. */
    struct ToriDraw_Model* subject = draw_model();
    if( !subject )
        return NULL;

    /*
     * Reset before applying, every frame.
     *
     * Frames are absolute poses expressed as transforms from the bind pose, not
     * deltas from the previous frame. Without the reset each frame compounds on
     * the last and the model tears itself apart over a few seconds — slowly
     * enough to look like a decode bug rather than a missing call.
     */
    ev_pose(frame);

    for( int i = 0; i < width * height; i++ )
        g_pixels[i] = g_bg;

    struct ToriDraw_ModelHandle hnd;
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = subject;

    struct ToriDraw_ViewPort view_port = { 0 };
    view_port.width = width;
    view_port.height = height;
    view_port.stride = width;
    view_port.clip_left = 0;
    view_port.clip_top = 0;
    view_port.clip_right = width;
    view_port.clip_bottom = height;
    view_port.x_center = width / 2;
    view_port.y_center = height / 2;

    struct ToriDraw_Camera camera = { 0 };
    camera.pitch = pitch & 2047;
    camera.yaw = 0;
    camera.roll = 0;
    camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    camera.projection_scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;
    /*
     * 1, not the world's 50.
     *
     * 50 is the scene near plane — Client-TS's `midZ - radiusZ <= 50` — and it
     * is right for a camera looking across a map. This camera orbits a single
     * model at roughly its own height, so a 50-unit near plane sits inside big
     * models and clips their nearest faces away. `ToriDraw_SpriteNewFromModelRaster`
     * uses 1 for the same reason: it is a close-up preview, and so is this.
     */
    camera.near_plane_z = 1;

    /*
     * The same framing ToriDraw_ModelSprite uses: a pitched orbit, with the
     * model lifted by half its own height. RS models grow along -y from a floor
     * at y=0, so without the lift an npc hangs off the top of the canvas.
     *
     * The bounds are read after the pose is applied, so a crouched or reared
     * frame stays centred instead of drifting.
     */
    int sin_pitch = (ToriDraw_Sin(camera.pitch) * zoom) >> 16;
    int cos_pitch = (ToriDraw_Cos(camera.pitch) * zoom) >> 16;

    struct ToriDraw_BoundsCylinder* bounds = ToriDraw_ModelGetBoundsCylinder(hnd);
    int model_height = g_frame_height > 0 ? g_frame_height
                                          : (bounds ? (bounds->max_y - bounds->min_y) : 0);

    /* Same placement as ToriDraw_SpriteNewFromModelRaster, minus its widget
     * term: that path blits into a widget rect and offsets by the widget's own
     * height, where this one centres in the viewport via y_center. */
    struct ToriDraw_Position position = { 0 };
    position.x = 0;
    position.y = sin_pitch + (model_height / 2);
    position.z = cos_pitch;
    position.yaw = yaw & 2047;
    position.pitch = g_model_pitch;
    position.roll = g_model_roll;

    /*
     * Pan, as a camera-space translation of the model.
     *
     * The projection is screen = centre + cam_coord * projection_scale / cam_z, and
     * the framing above puts the model centre at cam_z == zoom exactly
     * (cam_z = y*sin + z*cos = zoom*sin² + zoom*cos²), so a shift of
     * pan_px * zoom / projection_scale camera units moves the image by pan_px pixels.
     * Camera x is world x (camera yaw is 0); camera y maps back to world through
     * the inverse pitch rotation, with the z term keeping cam_z unchanged so the
     * pan never alters depth, culling, or apparent size.
     */
    if( g_pan_x || g_pan_y )
    {
        int dx_cam = (g_pan_x * zoom) / TORIDRAW_PROJECTION_SCALE_DEFAULT;
        int dy_cam = (g_pan_y * zoom) / TORIDRAW_PROJECTION_SCALE_DEFAULT;
        position.x += dx_cam;
        position.y += (int)(((int64_t)dy_cam * ToriDraw_Cos(camera.pitch)) >> 16);
        position.z -= (int)(((int64_t)dy_cam * ToriDraw_Sin(camera.pitch)) >> 16);
    }

    /*
     * The fly offset moves the VIEWPOINT, and `position` is the model's place
     * relative to the camera — so it subtracts. Adding would send the world the
     * same way as the key, which reads as the model running away from W.
     *
     * y is negated on top of that because RS models grow along -y from a floor
     * at y=0: "up" is negative y, and R has to raise the eye, not lower it.
     */
    position.x -= g_fly_x;
    position.y += g_fly_y;
    position.z -= g_fly_z;

    /*
     * The two SORTING paths both rank through ToriDraw_RenderModel2SortFaces, so
     * hiding the priorities here covers the HD and the classic route alike. The
     * zbuffered-kernel paths below never sort, so this is simply inert for them
     * — "ignore priorities" and "no order at all" are different questions and
     * the toggles do not have to agree.
     */
    uint8_t* saved_priorities = subject->face_priorities;
    int saved_model_priority = subject->model_priority;

    hsl16_t* saved_ca = subject->face_colors_a;
    hsl16_t* saved_cb = subject->face_colors_b;
    hsl16_t* saved_cc = subject->face_colors_c;
    faceint_t* saved_textures = subject->face_textures;
    alphaint_t* saved_alphas = subject->face_alphas;
    hsl16_t* flat = NULL;
    if( g_material_pass )
    {
        int nf = subject->face_count;
        ensure_face_codes(nf);
        flat = (hsl16_t*)malloc(sizeof(hsl16_t) * (size_t)nf * 2u);
        assert(flat);
        for( int i = 0; i < nf; i++ )
        {
            bool hidden = (saved_cc && saved_cc[i] == TORIDRAWHSL16_HIDDEN) || !face_in_range(i);
            flat[i] = g_face_code[i];
            flat[nf + i] = hidden ? TORIDRAWHSL16_HIDDEN : TORIDRAWHSL16_FLAT;
        }
        /* Opaque, so a pixel names one face rather than a blend of two. */
        subject->face_alphas = NULL;
        subject->face_colors_a = flat;
        subject->face_colors_b = flat;
        subject->face_colors_c = flat + nf;
        subject->face_textures = NULL;
    }
    else if( g_face_count >= 0 )
    {
        /* A lit layer: the same model, the other faces hidden. */
        assert(saved_cc);
        int nf = subject->face_count;
        flat = (hsl16_t*)malloc(sizeof(hsl16_t) * (size_t)nf);
        assert(flat);
        for( int i = 0; i < nf; i++ )
            flat[i] = face_in_range(i) ? saved_cc[i] : TORIDRAWHSL16_HIDDEN;
        subject->face_colors_c = flat;
    }
    if( g_ignore_priorities )
    {
        subject->face_priorities = NULL;
        subject->model_priority = 0;
    }

    if( g_model_hd )
    {
        /*
         * The HD flow does its own project + sort + raster, because the routing
         * decision is per face and has to sit inside the raster loop.
         *
         * No material table is supplied: a model file picked off disk carries
         * no textures, and inventing some would show a texture the file does
         * not describe. Every textured face therefore falls back to its flat
         * colour and is counted in `fallback_no_texels` — the geometry and the
         * per-face routing are what this view is for, and both are visible.
         */
        struct ToriDraw_ModelHandle hd_hnd = ToriDraw_ModelHandleFromHD(g_model_hd);
        struct ToriDraw_HDMaterials table = { g_hd_mats, g_hd_mat_count };
        const struct ToriDraw_HDMaterials* mats = g_hd_mats ? &table : NULL;

        /* The depth-tested twin of the same routing, so the per-face stats above
         * stay comparable between the two disciplines — the counters say which
         * kernel family a face reached, and that decision is unchanged. */
        g_last_cull = g_zbuffer_kernels
                          ? ToriDraw_RenderHDZBuffered(
                                hd_hnd, g_scene, &position, &view_port, &camera, g_pixels,
                                mats, &g_hd_stats)
                          : ToriDraw_RenderHD(
                                hd_hnd, g_scene, &position, &view_port, &camera, g_pixels,
                                mats, &g_hd_stats);
    }
    else if( g_zbuffer_kernels )
    {
        g_last_cull = ToriDraw_RenderZBuffered(
            hnd, g_scene, &position, &view_port, &camera, g_pixels, false);
    }
    else
    {
        /*
         * The software painter, through the table that names all three stages,
         * rather than three entries that each resolve their own stage from the
         * environment. Split rather than ToriDraw_RenderModelWithTable so the
         * cull verdict stays visible: this viewer reports it.
         *
         * The two branches above still take library entries that predate the
         * table -- HD has no table slot yet, and ToriDraw_RenderZBuffered is
         * the "no face sort at all" entry rather than the depth-tested table.
         * Both move when HD does.
         */
        const struct ToriDraw_Kernel* const table = ToriDraw_KernelGetStock();

        g_last_cull = ToriDraw_RenderModel1ProjectWithTable(
            hnd, g_scene, &position, &view_port, &camera, table);
        if( g_last_cull == TORIDRAW_CULL_VISIBLE )
        {
            ToriDraw_RenderModel2SortFacesWithTable(hnd, g_scene, table);
            ToriDraw_RenderModel3RasterWithTable(
                g_scene, &view_port, &camera, g_pixels, table);
        }
    }

    subject->face_priorities = saved_priorities;
    subject->model_priority = saved_model_priority;
    if( flat )
    {
        if( g_material_pass )
        {
            /* Each face's depth: the mean of its vertices' screen z, which is
             * camera z relative to the model's centre (the untextured kernels
             * do not fill the orthographic arrays; only the textured ones do).
             * The framing puts that centre at camera z == zoom, so absolute
             * depth is this plus zoom; compositing only needs the relative. */
            assert(g_scene->screen_vertices_z);
            const int* sz = g_scene->screen_vertices_z;
            for( int i = 0; i < subject->face_count; i++ )
                g_face_depth[i] = (float)(sz[subject->face_indices_a[i]] +
                                          sz[subject->face_indices_b[i]] +
                                          sz[subject->face_indices_c[i]]) / 3.0f;
            int nv = subject->vertex_count;
            if( nv > g_vtx_screen_cap )
            {
                g_vtx_screen = (int*)realloc(g_vtx_screen, sizeof(int) * 3u * (size_t)nv);
                assert(g_vtx_screen);
                g_vtx_screen_cap = nv;
            }
            for( int v = 0; v < nv; v++ )
            {
                g_vtx_screen[v * 3 + 0] = g_scene->screen_vertices_x[v] + width / 2;
                g_vtx_screen[v * 3 + 1] = g_scene->screen_vertices_y[v] + height / 2;
                g_vtx_screen[v * 3 + 2] = sz[v];
            }
        }
        subject->face_alphas = saved_alphas;
        subject->face_colors_a = saved_ca;
        subject->face_colors_b = saved_cb;
        subject->face_colors_c = saved_cc;
        subject->face_textures = saved_textures;
        free(flat);
    }

    /* toripixel_t is 0x00RRGGBB; the canvas wants RGBA bytes and every pixel is
     * opaque because the background was painted first. */
    for( int i = 0; i < width * height; i++ )
    {
        uint32_t p = (uint32_t)g_pixels[i];
        g_rgba[i * 4 + 0] = (uint8_t)((p >> 16) & 0xFF);
        g_rgba[i * 4 + 1] = (uint8_t)((p >> 8) & 0xFF);
        g_rgba[i * 4 + 2] = (uint8_t)(p & 0xFF);
        g_rgba[i * 4 + 3] = 0xFF;
    }

    return g_rgba;
}

/**
 * Render a MODEL component through the same projection/raster entry point as
 * the native client's Soft3D UI renderer.
 *
 * This is intentionally separate from ev_render.  ev_render is an orbiting
 * entity viewer: it measures model bounds, invents a camera placement, applies
 * pan/fly state, uses a near plane of 1, and paints EV_BG.  None of those are
 * widget semantics.  Interface records already supply every transform term,
 * and ToriDraw_RenderModelExtentsAtWidget is the native client's implementation
 * of those terms.
 */
uint8_t*
ev_render_widget(
    int canvas_width,
    int canvas_height,
    int widget_x,
    int widget_y,
    int widget_width,
    int widget_height,
    int zoom,
    int xan,
    int yan,
    int zan,
    int x_offset,
    int y_offset,
    int orthographic,
    int fixed_zoom,
    int object_composed,
    int frame)
{
    if( !g_scene || (!g_model && !g_model_hd) ||
        !ensure_buffers(canvas_width, canvas_height) )
        return NULL;

    /* Resolve before posing: draw_model() may rebuild an attached-model merge,
     * and ev_pose() must operate on exactly the handle rasterized below. */
    struct ToriDraw_Model* subject = draw_model();
    if( !subject )
        return NULL;

    ev_pose(frame);

    size_t const pixel_count = (size_t)canvas_width * (size_t)canvas_height;
    bool needs_source_alpha = false;
    if( subject->face_alphas )
        for( int face = 0; face < subject->face_count; face++ )
        {
            int const transparency = subject->face_alphas[face];
            /* 0 is opaque; 254/255 are discarded by the stock raster. */
            if( transparency > 0 && transparency < 254 )
            {
                needs_source_alpha = true;
                break;
            }
        }
    memset(g_pixels, 0, pixel_count * sizeof(*g_pixels));
    memset(g_rgba, 0, pixel_count * 4);

    struct ToriDraw_ModelHandle hnd;
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = subject;

    int model_zoom = zoom;
    int model_center_y = 0;
    if( object_composed )
    {
        int const box = widget_width < widget_height ? widget_width : widget_height;
        if( box > 0 )
            model_zoom = model_zoom * 32 / box;

        struct ToriDraw_BoundsCylinder* bounds = ToriDraw_ModelGetBoundsCylinder(hnd);
        if( bounds )
            model_center_y = -bounds->min_y / 2;
    }
    if( model_zoom <= 0 )
        model_zoom = 2000;

    int draw_x = 0;
    int draw_y = 0;
    int draw_width = 0;
    int draw_height = 0;
    bool rendered = ToriDraw_RenderModelExtentsAtWidget(
        g_scene,
        hnd,
        model_zoom,
        xan,
        yan,
        zan,
        x_offset,
        y_offset,
        model_center_y,
        orthographic != 0,
        fixed_zoom != 0,
        g_pixels,
        canvas_width,
        canvas_width,
        canvas_height,
        widget_x,
        widget_y,
        widget_width,
        widget_height,
        0,
        0,
        canvas_width,
        canvas_height,
        &draw_x,
        &draw_y,
        &draw_width,
        &draw_height);

    if( !rendered )
        return NULL;

    /* Most interface models are wholly opaque.  Keep that common path
     * byte-for-byte identical and avoid paying for a second full raster. */
    if( !needs_source_alpha )
    {
        for( size_t i = 0; i < pixel_count; i++ )
        {
            uint32_t const rgb = (uint32_t)g_pixels[i] & 0x00FFFFFFu;
            if( !rgb )
                continue;
            g_rgba[i * 4 + 0] = (uint8_t)((rgb >> 16) & 0xFF);
            g_rgba[i * 4 + 1] = (uint8_t)((rgb >> 8) & 0xFF);
            g_rgba[i * 4 + 2] = (uint8_t)(rgb & 0xFF);
            g_rgba[i * 4 + 3] = 0xFF;
        }
        return g_rgba;
    }

    /*
     * Raster the same projected model over white as well as black.  Every
     * stock face-alpha operation is affine in the destination, so for each
     * pixel
     *
     *   black result = source contribution
     *   white result - black result = destination contribution
     *
     * This remains true when several translucent faces overlap inside one
     * model.  Turning those two terms into straight RGBA gives the browser a
     * layer it can source-over the preceding DOM content, which is what the C
     * client gets by drawing the model directly into its existing framebuffer.
     * Opaque pixels still take the exact old path (delta zero, alpha 255), and
     * untouched pixels are black=0/white=255 (alpha zero).
     */
    for( size_t i = 0; i < pixel_count; i++ )
        g_pixels_white[i] = (toripixel_t)0x00FFFFFFu;
    rendered = ToriDraw_RenderModelExtentsAtWidget(
        g_scene,
        hnd,
        model_zoom,
        xan,
        yan,
        zan,
        x_offset,
        y_offset,
        model_center_y,
        orthographic != 0,
        fixed_zoom != 0,
        g_pixels_white,
        canvas_width,
        canvas_width,
        canvas_height,
        widget_x,
        widget_y,
        widget_width,
        widget_height,
        0,
        0,
        canvas_width,
        canvas_height,
        &draw_x,
        &draw_y,
        &draw_width,
        &draw_height);
    if( !rendered )
        return NULL;

    for( size_t i = 0; i < pixel_count; i++ )
    {
        uint32_t const black = (uint32_t)g_pixels[i] & 0x00FFFFFFu;
        uint32_t const white = (uint32_t)g_pixels_white[i] & 0x00FFFFFFu;
        int const br = (int)((black >> 16) & 0xFF);
        int const bg = (int)((black >> 8) & 0xFF);
        int const bb = (int)(black & 0xFF);
        int const wr = (int)((white >> 16) & 0xFF);
        int const wg = (int)((white >> 8) & 0xFF);
        int const wb = (int)(white & 0xFF);

        /* The destination coefficient is channel-independent.  Integer
         * raster rounding can separate the three observations by one; their
         * median rejects that without biasing toward a bright/dark channel. */
        int dr = wr - br;
        int dg = wg - bg;
        int db = wb - bb;
        if( dr < 0 ) dr = 0;
        if( dg < 0 ) dg = 0;
        if( db < 0 ) db = 0;
        if( dr > 255 ) dr = 255;
        if( dg > 255 ) dg = 255;
        if( db > 255 ) db = 255;
        int delta = dr + dg + db - (dr < dg ? (dr < db ? dr : db)
                                            : (dg < db ? dg : db)) -
                    (dr > dg ? (dr > db ? dr : db) : (dg > db ? dg : db));
        int const alpha = 255 - delta;
        if( alpha <= 0 )
            continue;

        /* ImageData takes straight (not premultiplied) RGBA.  Choose the
         * straight colour whose premultiplied contribution rounds back to the
         * black raster. */
        int r = (br * 255 + alpha / 2) / alpha;
        int g = (bg * 255 + alpha / 2) / alpha;
        int b = (bb * 255 + alpha / 2) / alpha;
        if( r > 255 ) r = 255;
        if( g > 255 ) g = 255;
        if( b > 255 ) b = 255;
        g_rgba[i * 4 + 0] = (uint8_t)r;
        g_rgba[i * 4 + 1] = (uint8_t)g;
        g_rgba[i * 4 + 2] = (uint8_t)b;
        g_rgba[i * 4 + 3] = (uint8_t)alpha;
    }

    return g_rgba;
}

/** The model's height in world units, so the page can pick a sane zoom. */
int
ev_model_height(void)
{
    struct ToriDraw_Model* m = draw_model();
    if( !m )
        return 0;
    struct ToriDraw_ModelHandle hnd;
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = m;
    struct ToriDraw_BoundsCylinder* b = ToriDraw_ModelGetBoundsCylinder(hnd);
    return b ? (b->max_y - b->min_y) : 0;
}

int
ev_last_cull(void)
{
    return g_last_cull;
}

void
ev_set_frame_height(int height)
{
    g_frame_height = height > 0 ? height : 0;
}

/**
 * Step the viewpoint, in the camera's own frame.
 *
 * ## Why there is no yaw term
 *
 * `yaw` in this viewer is the angle the MODEL is spun by — `camera.yaw` is
 * fixed at 0 and the camera only ever pitches. Dragging therefore spins the
 * subject rather than orbiting the eye, which looks identical and is not: the
 * screen axes never rotate. Right on screen is world x at every yaw, and
 * forward is world z at every yaw.
 *
 * Rotating the step by yaw — which is what this did first — makes the keys
 * correct near yaw 0 and INVERTED half a turn away, because it applies a
 * rotation the projection never applied. See ev_move_screen_probe, which
 * measures where the subject actually goes rather than asserting a convention.
 */
void
ev_move(int forward, int right, int up)
{
    g_fly_x += right;
    g_fly_z += forward;
    g_fly_y += up;
}

/** Back to the framed view. */
void
ev_move_reset(void)
{
    g_fly_x = 0;
    g_fly_y = 0;
    g_fly_z = 0;
}

/** The three world components, for a readout. */
void
ev_move_get(int* out_x, int* out_y, int* out_z)
{
    if( out_x )
        *out_x = g_fly_x;
    if( out_y )
        *out_y = g_fly_y;
    if( out_z )
        *out_z = g_fly_z;
}

void
ev_set_pan(int x, int y)
{
    /* Clamp to the raster's own dimension cap: a pan that far has already put
     * the model off every canvas this renderer can allocate. */
    g_pan_x = x < -EV_MAX_DIM ? -EV_MAX_DIM : (x > EV_MAX_DIM ? EV_MAX_DIM : x);
    g_pan_y = y < -EV_MAX_DIM ? -EV_MAX_DIM : (y > EV_MAX_DIM ? EV_MAX_DIM : y);
}
