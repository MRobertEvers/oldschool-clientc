#include "telemetry/telemetry.h"
#include "uitree_emit.h"
#include "mem/torirs_mem.h"

#include "ui/torirs_chrome_inkwell.h"

#include "uitree_frame.h"

#include "uitree_chatview.h"
#include "uitree_hovertext.h"
#include "uitree_inv_view.h"
#include "uitree_layout.h"
#include "uitree_minimenu.h"
#include "uitree_scroll.h"

/* A plugin's retained re-skin of a native picture-bearing widget: art and/or
 * mask (UITree_WidgetSetArt/SetMask). Applied last, after the lane's own
 * state, and only to a widget that is showing a graphic. */
static void
emit_apply_widget_skin(struct UITree const* tree, int32_t node_index, struct UITreeEmitDesc* out)
{
    int art = 0, mask = 0;
    int const flags = UITree_WidgetSkinAt(tree, node_index, &art, &mask);
    if( flags & 1 ) { out->scene_id = art; out->atlas_index = 0; }
    if( flags & 2 ) { out->mask_scene_id = mask; out->mask_atlas_index = 0; out->mask_keep_opaque = 0; }
}

static int
clip_intersect(
    struct UITreeEmitClip* out,
    struct UITreeEmitClip const* parent,
    int x,
    int y,
    int w,
    int h);

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * Height of the obj-icon raster, and the reference an obj drawn as a MODEL is
 * scaled against. The rasteriser's canvas is 36x32 (bridge_rasterize_obj_icon,
 * ItemIconRenderer.OSRS_SPRITE_W/H); the height is the one that matters here
 * because a cell is scaled by its smaller side.
 */
#define UITREE_OBJ_ICON_RASTER_H 32

static int
host_scrollbar_scene(struct UITreeHost const* host)
{
    struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_SCROLLBAR_SCENE };
    int scene_id = UITree_Host(host, &req);
    return scene_id > 0 ? scene_id : -1;
}

/** Scene id of a client-hardcoded sprite (no owning node), or -1. */
static int
host_static_sprite_scene(
    struct UITreeHost const* host,
    enum UITreeStaticSpriteSlot slot)
{
    struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_STATIC_SPRITE_SCENE };
    int scene_id;
    assert(host);
    req.u.static_sprite.slot = (int)slot;
    scene_id = UITree_Host(host, &req);
    return scene_id > 0 ? scene_id : -1;
}

static bool
layer_needs_scroll_offset(struct UITree const* tree, int c)
{
    assert(c >= 0);
    if( UITree_CompType(tree, c) != UIELEM_RS_LAYER )
        return false;
    return UITree_ScrollLayerNeedsVertical(tree, c) || UITree_ScrollLayerNeedsHorizontal(tree, c);
}

static bool
layer_is_if1_scrollbar(struct UITree const* tree, int c)
{
    return layer_needs_scroll_offset(tree, c) && !UITree_CompIf3(tree, c);
}

static void
fill_scrollbar_v(
    struct UITree const* tree,
    int component,
    int32_t node_index,
    int x,
    int y,
    int w,
    int h,
    int scrollbar_scene,
    struct UITreeEmitDesc* out)
{
    int scroll_x;
    int scroll_y;

    UITree_ScrollGetClamped(tree, component, &scroll_x, &scroll_y);
    memset(out, 0, sizeof(*out));
    out->kind = UITREE_EMIT_SCROLLBAR_V;
    out->node_index = node_index;
    out->component_id = UITree_CompComponentId(tree, component);
    out->x = x + w;
    out->y = y;
    out->w = UITREE_SCROLLBAR_THICKNESS;
    out->h = UITree_ScrollLayerNeedsHorizontal(tree, component) ? h - UITREE_SCROLLBAR_THICKNESS : h;
    out->scroll_off_x = scroll_x;
    out->scroll_off_y = scroll_y;
    out->scroll_content = UITree_CompRsLayer(tree, component)->scroll_height;
    out->scene_id = scrollbar_scene;
    out->atlas_index = 0;
    out->if3 = 0;
}

static void
fill_scrollbar_h(
    struct UITree const* tree,
    int component,
    int32_t node_index,
    int x,
    int y,
    int w,
    int h,
    int scrollbar_scene,
    struct UITreeEmitDesc* out)
{
    int scroll_x;
    int scroll_y;

    UITree_ScrollGetClamped(tree, component, &scroll_x, &scroll_y);
    memset(out, 0, sizeof(*out));
    out->kind = UITREE_EMIT_SCROLLBAR_H;
    out->node_index = node_index;
    out->component_id = UITree_CompComponentId(tree, component);
    out->x = x;
    out->y = y + h - UITREE_SCROLLBAR_THICKNESS;
    out->w = UITree_ScrollLayerNeedsVertical(tree, component) ? w - UITREE_SCROLLBAR_THICKNESS : w;
    out->h = UITREE_SCROLLBAR_THICKNESS;
    out->scroll_off_x = scroll_x;
    out->scroll_off_y = scroll_y;
    out->scroll_content = UITree_CompRsLayer(tree, component)->scroll_width;
    out->scene_id = scrollbar_scene;
    out->atlas_index = 0;
    out->if3 = 0;
}

/**
 * Expand CS1 %1..%5 placeholders into `dst` (empty when there are none).
 *
 * The reference client substitutes the value of the component's Nth value
 * script, rendering anything at or above CS1's "infinity" as "*" (the
 * inv-contains sentinel). Task_CS1Eval publishes the values on the component
 * before the frame fence, so drawing neither runs the VM nor round-trips the
 * already tree-owned result through the host.
 */
static void
uitree_emit_format_placeholders(
    struct UITree const* tree,
    int component,
    struct UITreeHost const* host,
    char const* text,
    char* dst,
    size_t cap)
{
    assert(component >= 0);
    assert(text);
    assert(dst);
    assert(cap > 0);

    dst[0] = '\0';
    if( UITree_CompScriptsCount(tree, component) <= 0 || !strchr(text, '%') )
        return;

    size_t written = 0;
    for( char const* src = text; *src && written + 1 < cap; )
    {
        if( src[0] == '%' && src[1] >= '1' && src[1] <= '0' + UITREE_CS1_VALUE_MAX )
        {
            int const value = host ? UITree_CompCs1Values(tree, component)[src[1] - '1'] : 0;

            char buf[16];
            int len;
            if( value < UITREE_CS1_VALUE_INFINITY )
                len = snprintf(buf, sizeof(buf), "%d", value);
            else
                len = snprintf(buf, sizeof(buf), "*");

            for( int i = 0; i < len && written + 1 < cap; i++ )
                dst[written++] = buf[i];

            src += 2;
            continue;
        }

        dst[written++] = *src++;
    }

    dst[written] = '\0';
}

/* Store `s` in the list's text and point `desc` at it. An empty string is not
 * stored: a zero length already means "draw `desc->text`". */
static void
emit_text_put(struct UITreeEmitText* text, struct UITreeEmitDesc* desc, char const* s)
{
    size_t len;

    assert(text);
    assert(desc);
    assert(s);
    len = strlen(s);
    desc->text_fmt_off = 0;
    desc->text_fmt_len = 0;
    if( len == 0 )
        return;
    assert(len < UITREE_EMIT_TEXT_FMT_MAX);
    if( (size_t)text->len + len + 1 > (size_t)text->cap )
    {
        int32_t cap = text->cap ? text->cap : 1024;
        while( (size_t)text->len + len + 1 > (size_t)cap )
            cap *= 2;
        text->bytes = ToriMem_Realloc(ToriMem_Ui(), text->bytes, (size_t)cap);
        assert(text->bytes);
        text->cap = cap;
    }
    memcpy(text->bytes + text->len, s, len + 1);
    desc->text_fmt_off = text->len;
    desc->text_fmt_len = (int32_t)len;
    text->len += (int32_t)len + 1;
}

void
UITree_EmitTextFree(struct UITreeEmitText* text)
{
    if( !text )
        return;
    ToriMem_Free(ToriMem_Ui(), text->bytes);
    memset(text, 0, sizeof(*text));
}

bool
UITree_EmitFill(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int component,
    int32_t node_index,
    int hovered_component_id,
    struct UITreeEmitText* text_out,
    struct UITreeEmitDesc* out)
{
    assert(tree);
    assert(component >= 0);
    assert(text_out);
    assert(out);

    /* The two guards below reject ~118 of the visits that reach this function in
     * a quiet frame — measured as the drop in host round trips, not off
     * `uitree_emit_skip`, which seven different sites share — and neither of
     * them reads `out`. Clearing a 520-byte descriptor above them therefore
     * zeroed ~61 KB per frame that was discarded on the next line; together with
     * the host call this is worth -1.4% of the emit stage. The clear sits after
     * them instead, and
     * `active` (a host round trip) is computed only once a node is going to
     * draw. Everything from here to the switch writes `out`, so the clear still
     * precedes the first field written and the untouched tail is still zero —
     * which the frame-to-frame byte compare in app.c depends on. */
    if( host )
    {
        if( !UITree_ComponentShouldEmit(tree, component, host) )
        {
            return false;
        }
    }

    /* Fully transparent: skip self content; children still walked by emit_walk_node. */
    if( UITree_CompTrans(tree, component) >= 255 )
    {
        return false;
    }

    memset(out, 0, sizeof(*out));

    /* TS Client draw: components swap to their "active" (getIfActive) or "over"
     * (hovered) colour / text / sprite variant. Active is host-evaluated; hover
     * matches this component's own id. */
    bool const hovered =
        hovered_component_id >= 0 && UITree_CompComponentId(tree, component) == hovered_component_id;
    /* Task_CS1Eval publishes this through UITree_SetCS1ActiveAt before the
     * settled frame fence. Reading the tree-owned cache directly avoids one
     * host callback per drawable node and makes that typed publication the
     * single mutation seam that retention observes. */
    bool const active = host && UITree_CompCs1Active(tree, component) != 0;

    int x = 0, y = 0, w = 0, h = 0;
    UITree_LayoutGetBounds(tree, component, &x, &y, &w, &h);

    out->node_index = node_index;
    out->component_id = UITree_CompComponentId(tree, component);
    out->x = x;
    out->y = y;
    out->w = w;
    out->h = h;
    out->if3 = UITree_CompIf3(tree, component);
    out->trans = UITree_CompTrans(tree, component);

    switch( UITree_CompType(tree, component) )
    {
    case UIELEM_BUILTIN_SPRITE:
    case UIELEM_RS_GRAPHIC:
        out->kind = UITREE_EMIT_SPRITE;
        if( UITree_CompType(tree, component) == UIELEM_BUILTIN_SPRITE )
        {
            out->scene_id = UITree_CompSprite(tree, component)->scene_id;
            out->atlas_index = UITree_CompSprite(tree, component)->atlas_index;
        }
        else
        {
            /* Match interfacex: world/minimap/compass placeholders are not blitted
             * as ordinary sprites (minimap mask would draw as opaque black).
             * uitree_build.c retypes these to their builtin, so this only catches
             * content slots that reached the tree some other way (CS2 dynamics). */
            switch( UITree_CompClientCode(tree, component) )
            {
            case UITREE_CLIENT_CODE_CONTENT_WORLD:
            case UITREE_CLIENT_CODE_CONTENT_MINIMAP:
            case UITREE_CLIENT_CODE_CONTENT_COMPASS:
                return false;
            default:
                break;
            }
            /* SETOBJECT on type-5 stores the icon in item_*; SETGRAPHIC chrome
             * stays in rs_graphic.scene_id. Prefer the item overlay when set.
             * Reference draws the 36x32 icon at the widget rect with no
             * draw-time centering (widgets-gl type-5 itemId path).
             *
             * Icon flavour selection (not stacked passes):
             * - outline==0 && graphic_shadow==0 (inventory/bank): use the
             *   SHADOW-baked item_scene_id and keep both fields at 0 — the
             *   drop shadow is already in the pixels.
             * - outline==1 && graphic_shadow==0 (collection log / bank cells):
             *   use a pre-baked black-border sprite so Soft3D does not call
             *   SpriteNewGraphicOutline every frame for each unique icon.
             * - graphic_shadow != 0 (skill-guide rows): swap to the plain bake
             *   and forward outline/shadow for Soft3D post-process once.
             *   Stacking on a SHADOW bake doubles the shadow at +2px. */
            if( UITree_CompItemId(tree, component) >= 0 && UITree_CompItemSceneId(tree, component) > 0 )
            {
                int outline = UITree_CompRsGraphic(tree, component)->outline;
                int graphic_shadow = UITree_CompRsGraphic(tree, component)->graphic_shadow;
                out->tiled = 0;
                out->flip_h = UITree_CompRsGraphic(tree, component)->flip_h;
                out->flip_v = UITree_CompRsGraphic(tree, component)->flip_v;
                if( outline == 0 && graphic_shadow == 0 )
                {
                    out->scene_id = UITree_CompItemSceneId(tree, component);
                    out->atlas_index = UITree_CompItemAtlasIndex(tree, component);
                    out->outline = 0;
                    out->graphic_shadow = 0;
                }
                else if( outline == 1 && graphic_shadow == 0 )
                {
                    int bordered = -1;
                    if( host )
                    {
                        struct UITreeHostRequest req = {
                            .kind = UITREE_HOST_GET_OBJ_ICON_BORDERED,
                            .u.get_obj_icon_bordered.obj_id = UITree_CompItemId(tree, component),
                            .u.get_obj_icon_bordered.count =
                                UITree_CompItemCount(tree, component) > 0 ? UITree_CompItemCount(tree, component) : 1,
                        };
                        bordered = UITree_Host(host, &req);
                    }
                    if( bordered > 0 )
                    {
                        out->scene_id = bordered;
                        out->atlas_index = 0;
                        out->outline = 0;
                        out->graphic_shadow = 0;
                    }
                    else
                    {
                        /* Model still loading — fall back to plain + Soft3D. */
                        int plain = -1;
                        if( host )
                        {
                            struct UITreeHostRequest req = {
                                .kind = UITREE_HOST_GET_OBJ_ICON_PLAIN,
                                .u.get_obj_icon_plain.obj_id = UITree_CompItemId(tree, component),
                                .u.get_obj_icon_plain.count =
                                    UITree_CompItemCount(tree, component) > 0 ? UITree_CompItemCount(tree, component) : 1,
                            };
                            plain = UITree_Host(host, &req);
                        }
                        out->scene_id = plain > 0 ? plain : UITree_CompItemSceneId(tree, component);
                        out->atlas_index = plain > 0 ? 0 : UITree_CompItemAtlasIndex(tree, component);
                        out->outline = outline;
                        out->graphic_shadow = 0;
                    }
                }
                else
                {
                    int plain = -1;
                    if( host )
                    {
                        struct UITreeHostRequest req = {
                            .kind = UITREE_HOST_GET_OBJ_ICON_PLAIN,
                            .u.get_obj_icon_plain.obj_id = UITree_CompItemId(tree, component),
                            .u.get_obj_icon_plain.count =
                                UITree_CompItemCount(tree, component) > 0 ? UITree_CompItemCount(tree, component) : 1,
                        };
                        plain = UITree_Host(host, &req);
                    }
                    out->scene_id = plain > 0 ? plain : UITree_CompItemSceneId(tree, component);
                    out->atlas_index = plain > 0 ? 0 : UITree_CompItemAtlasIndex(tree, component);
                    out->outline = outline;
                    out->graphic_shadow = graphic_shadow;
                }
            }
            else if( active && UITree_CompRsGraphic(tree, component)->scene_id_active > 0 )
            {
                /* getIfActive -> graphic2 (TS Client TYPE_GRAPHIC draw). */
                out->scene_id = UITree_CompRsGraphic(tree, component)->scene_id_active;
                out->atlas_index = UITree_CompRsGraphic(tree, component)->atlas_index_active;
                out->tiled = UITree_CompRsGraphic(tree, component)->tiled;
                out->outline = UITree_CompRsGraphic(tree, component)->outline;
                out->graphic_shadow = UITree_CompRsGraphic(tree, component)->graphic_shadow;
                out->flip_h = UITree_CompRsGraphic(tree, component)->flip_h;
                out->flip_v = UITree_CompRsGraphic(tree, component)->flip_v;
            }
            else
            {
                out->scene_id = UITree_CompRsGraphic(tree, component)->scene_id;
                out->atlas_index = UITree_CompRsGraphic(tree, component)->atlas_index;
                out->tiled = UITree_CompRsGraphic(tree, component)->tiled;
                out->outline = UITree_CompRsGraphic(tree, component)->outline;
                out->graphic_shadow = UITree_CompRsGraphic(tree, component)->graphic_shadow;
                out->flip_h = UITree_CompRsGraphic(tree, component)->flip_h;
                out->flip_v = UITree_CompRsGraphic(tree, component)->flip_v;
            }
            /* Independent of which graphic variant was chosen above — the
             * angle is a property of the component, not of the sprite. */
            out->sprite_angle_r2pi65536 = UITree_CompRsGraphic(tree, component)->sprite_angle_r2pi65536;
            if( UITree_CompRsGraphic(tree, component)->graphic_hitbox_only )
                return false;
        }
        if( out->scene_id <= 0 )
            return false;
        emit_apply_widget_skin(tree, node_index, out);
        return true;

    case UIELEM_RS_TEXT:
    {
        char const* text = UITree_CompRsText(tree, component)->text;
        int color = UITree_CompRsText(tree, component)->color;
        /* TS Client TYPE_TEXT: active -> colour2 (+ text2); else colour. Either way
         * a hover overrides to the matching *Over colour when non-zero. */
        if( active )
        {
            color = UITree_CompActiveColor(tree, component);
            if( hovered && UITree_CompActiveOverColor(tree, component) != 0 )
                color = UITree_CompActiveOverColor(tree, component);
            if( UITree_CompRsText(tree, component)->text_active && UITree_CompRsText(tree, component)->text_active[0] )
                text = UITree_CompRsText(tree, component)->text_active;
        }
        else if( hovered && UITree_CompOverColor(tree, component) != 0 )
        {
            color = UITree_CompOverColor(tree, component);
        }
        /* A plugin's retained native text edit (UITree_WidgetSetNativeText /
         * Color): the string replaces whichever the node would draw, the colour
         * replaces its base colour. The node's own fields are untouched, so a
         * reset shows them again. */
        char const* edit_text = NULL;
        int edit_rgb = 0;
        int const edits = tree ? UITree_WidgetNativeTextAt(tree, node_index, &edit_text, &edit_rgb) : 0;
        if( edits & 1 )
            text = edit_text;
        if( (edits & 2) && !active && !(hovered && UITree_CompOverColor(tree, component) != 0) )
            color = edit_rgb;
        /*
         * The click has gone out and the server has not answered yet: this one
         * component says "Please wait..." instead of whatever page it is still
         * holding, in its OWN colour -- the reference drops the active/hover
         * override here too (class163: `var44 = "Please wait..."; var45 =
         * field4064`), so the prompt stops looking clickable while it is not.
         *
         * A substitution and not a write, so the page underneath survives: the
         * latch is dropped by the next interface open or close, which is also
         * what replaces the text.
         */
        int32_t const pause_index = UITree_PausePendingIndex(tree);
        if( pause_index >= 0 && pause_index == node_index )
        {
            text = "Please wait...";
            color = (edits & 2) ? edit_rgb : UITree_CompRsText(tree, component)->color;
        }
        /* An editable field with the caret in it draws even while empty --
         * the caret IS the content, and a box that shows nothing until the
         * first keystroke looks exactly like a box that did not take the
         * click. @see `rs_text.input` in uitree.h. */
        bool const focused_input =
            UITree_CompRsText(tree, component)->input && tree &&
            UITree_InputFocusId(tree) == UITree_CompComponentId(tree, component);
        if( (!text || text[0] == '\0') && !focused_input )
            return false;
        if( !text )
            text = "";
        out->kind = UITREE_EMIT_TEXT;
        out->text = text;
        char composed[UITREE_EMIT_TEXT_FMT_MAX];
        uitree_emit_format_placeholders(tree, component, host, text, composed, sizeof(composed));
        out->font_id = UITree_CompRsText(tree, component)->font_id;
        out->color = color;
        out->text_center = UITree_CompRsText(tree, component)->center;
        out->text_y_align = UITree_CompRsText(tree, component)->y_align;
        out->text_baseline = UITree_CompRsText(tree, component)->baseline;
        out->text_shadowed = UITree_CompWidgetTextOutline(tree, component) ? 2 : UITree_CompRsText(tree, component)->shadowed;
        out->text_line_height = UITree_CompRsText(tree, component)->line_height;
        if( focused_input )
        {
            /*
             * The caret, spelled as a glyph in the line rather than drawn as a
             * rect of its own, and that is a consequence of the emit's shape:
             * one node produces one command, so a second draw for the cursor
             * would mean teaching the whole walk that a node can emit two. The
             * login screen's own caret is a string for the same reason
             * (`caret=` in revconfig, composed by app_title_field_line).
             *
             * Steady rather than blinking. A blink would have to reach a clock
             * from inside the emit, and -- worse -- would dirty the node twice
             * a second forever, defeating the retention gate on any frame a
             * panel with a focused box is open.
             */
            int caret = UITree_CompRsText(tree, component)->caret;
            int const length = (int)strlen(text);
            if( caret < 0 || caret > length )
                caret = length;
            snprintf(
                composed,
                sizeof(composed),
                "%.*s|%s",
                caret,
                text,
                text + caret);
        }
        emit_text_put(text_out, out, composed);
        return true;
    }

    case UIELEM_RS_RECT:
    {
        int color = UITree_CompRsRect(tree, component)->color;
        if( active )
        {
            color = UITree_CompActiveColor(tree, component);
            if( hovered && UITree_CompActiveOverColor(tree, component) != 0 )
                color = UITree_CompActiveOverColor(tree, component);
        }
        else if( hovered && UITree_CompOverColor(tree, component) != 0 )
        {
            color = UITree_CompOverColor(tree, component);
        }
        out->kind = UITREE_EMIT_RECT;
        out->color = color;
        out->filled = UITree_CompRsRect(tree, component)->filled;
        return true;
    }

    case UIELEM_RS_ARC:
        out->kind = UITREE_EMIT_ARC;
        out->color = UITree_CompRsArc(tree, component)->color;
        out->filled = UITree_CompRsArc(tree, component)->filled;
        out->line_width =
            UITree_CompRsArc(tree, component)->line_width > 0 ? UITree_CompRsArc(tree, component)->line_width : 1;
        out->arc_start = UITree_CompRsArc(tree, component)->arc_start;
        out->arc_end = UITree_CompRsArc(tree, component)->arc_end;
        return true;

    case UIELEM_RS_LINE:
        out->kind = UITREE_EMIT_LINE;
        out->color = UITree_CompRsLine(tree, component)->color;
        out->line_width = UITree_CompRsLine(tree, component)->line_width;
        out->line_direction = UITree_CompRsLine(tree, component)->horizontal ? 1 : 0;
        return true;

    case UIELEM_BUILTIN_PLAYERMODEL:
        /* Builtin player preview placeholder — same stub as clientCode 328. */
        out->kind = UITREE_EMIT_RECT;
        out->color = 0x2a2a2a;
        out->filled = 1;
        return true;

    case UIELEM_RS_MODEL:
    {
        /* Reference getTempModel(active): the active variant replaces the base
         * model outright, and a widget whose selected variant is "no model"
         * draws nothing (getModel returns null). The 254 special-attack bar is
         * built entirely out of that second half — ten dark cover segments sit
         * over a green bar, each with an if1script comparing varp 300 (spec
         * energy) against its threshold and no active model, so a cover
         * vanishes once the energy passes it. */
        int model_id = active ? UITree_CompRsModel(tree, component)->active_model_id
                              : UITree_CompRsModel(tree, component)->gamecache_model_id;

        /* clientCode 328 = local player preview; cache often has modelId=-1. */
        if( model_id < 0 )
        {
            if( !active && UITree_CompClientCode(tree, component) == 328 )
            {
                /* Explicit stub until appearance compositing exists — visible fill
                 * so the preview slot is not silently dropped from the emit list. */
                out->kind = UITREE_EMIT_RECT;
                out->color = 0x2a2a2a;
                out->filled = 1;
                return true;
            }
            return false;
        }
        out->kind = UITREE_EMIT_MODEL;
        out->model_id = model_id;
        out->model_anim_seq = active ? UITree_CompRsModel(tree, component)->active_anim_seq_id : UITree_CompRsModel(tree, component)->anim_seq_id;
        out->model_anim_frame = UITree_CompRsModel(tree, component)->anim_frame;
        /* Like the ID index, this is derived cache allocation, not a native mutation. */
        out->model_render_cache = UITree_ModelRenderCacheMut((struct UITree*)tree, component);
        out->model_zoom = UITree_CompRsModel(tree, component)->zoom;
        /*
         * An OBJ bound to a MODEL widget fills the widget; an obj icon fills a
         * 36x32 raster. Both go through the same projection, whose focal
         * length is the fixed WIDGET_MODEL_ZOOM3D of 512 — so the drawn size
         * depends only on the camera distance `zoom`, and a bigger box just
         * adds margin around an icon-sized model rather than showing a bigger
         * one. Scaling the distance by the box restores the proportion the
         * objtype's own `zoom2d` was authored for.
         *
         * `skillmulti` is where this shows: its cells are 65px and up (they
         * grow as the product count falls), so an arrow shaft drawn at icon
         * distance was a thin line in the middle of a large empty button.
         *
         * Gated on `item_id`, the reference's own test (class163.method5491
         * takes the obj branch, and its half-height lift, only when
         * field4176 != -1). CC_SETOBJECT and the IF3 arm of the server's
         * IF_SETOBJECT (`app_if_obj_pose`) both set it; IF1 IF_SETOBJECT does
         * not, and keeps the zoom its wire field asked for.
         */
        if( UITree_CompItemId(tree, component) >= 0 )
        {
            int const box = w < h ? w : h;

            if( box > 0 )
                out->model_zoom = UITree_CompRsModel(tree, component)->zoom * UITREE_OBJ_ICON_RASTER_H / box;
            out->model_obj_composed = 1;
        }
        out->model_xan = UITree_CompRsModel(tree, component)->xan;
        out->model_yan = UITree_CompRsModel(tree, component)->yan;
        out->model_zan = UITree_CompRsModel(tree, component)->zan;
        out->model_x_offset = UITree_CompRsModel(tree, component)->x_offset;
        out->model_y_offset = UITree_CompRsModel(tree, component)->y_offset;
        out->model_orthog = UITree_CompRsModel(tree, component)->orthog;
        out->model_fixed_zoom = UITree_CompRsModel(tree, component)->fixed_zoom;
        return true;
    }

    case UIELEM_CC_OBJ:
        if( UITree_CompItemId(tree, component) < 0 )
            return false;
        out->kind = UITREE_EMIT_CC_OBJ;
        out->obj_id = UITree_CompItemId(tree, component);
        out->obj_count = UITree_CompItemCount(tree, component);
        out->scene_id = UITree_CompItemSceneId(tree, component);
        out->atlas_index = UITree_CompItemAtlasIndex(tree, component);
        return true;

    case UIELEM_BUILTIN_WORLD:
        out->kind = UITREE_EMIT_WORLD;
        out->world_level_mask = UITree_CompWorld(tree, component)->level_mask;
        /* The reference draws the world into the part of the widget its
         * VIEWPORT_CLAMPFOV allows (class159.method5357 from the widget's draw,
         * class71.method2484) and paints the cut bands black. The box is kept
         * for those bands; the desc itself becomes the drawn rectangle, which is
         * what every reader of the world rect -- the 3D pass, picking, overlays
         * -- has to see, as the reference's client.field811..837 is. */
        out->world_box_x = x;
        out->world_box_y = y;
        out->world_box_w = w;
        out->world_box_h = h;
        if( host )
        {
            int cut_x = 0;
            int cut_y = 0;
            int cut_w = w;
            int cut_h = h;
            struct UITreeHostRequest req = {
                .kind = UITREE_HOST_GET_WORLD_LETTERBOX,
                .u.get_world_letterbox.box_w = w,
                .u.get_world_letterbox.box_h = h,
                .u.get_world_letterbox.out_x = &cut_x,
                .u.get_world_letterbox.out_y = &cut_y,
                .u.get_world_letterbox.out_w = &cut_w,
                .u.get_world_letterbox.out_h = &cut_h,
            };
            if( w > 0 && h > 0 && UITree_Host(host, &req) )
            {
                out->x = x + cut_x;
                out->y = y + cut_y;
                out->w = cut_w;
                out->h = cut_h;
            }
        }
        return true;

    case UIELEM_BUILTIN_MINIMAP:
    {
        /* The pack graphic is only a mask placeholder; the drawable is the world
         * map the host bakes, which also owns the camera pivot inside it. */
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_MINIMAP_STATE,
            .u.get_minimap_state.out_src_anchor_x = &out->src_anchor_x,
            .u.get_minimap_state.out_src_anchor_y = &out->src_anchor_y,
        };
        /* MINIMAP_TOGGLE: the server can take the map away. Nothing is
         * drawn in its place -- the hole in the mapback frame art is what
         * shows through, which is the reference's "hidden" too. */
        {
            struct UITreeHostRequest hidden_req = { .kind = UITREE_HOST_GET_MINIMAP_HIDDEN };
            if( UITree_Host(host, &hidden_req) )
                return false;
        }
        out->kind = UITREE_EMIT_MINIMAP;
        out->scene_id = UITree_Host(host, &req);
        if( out->scene_id <= 0 )
            return false;
        /* That mask placeholder clips the over-filled map to its round window.
         * Which side of the mask is the window is era art, not a widget
         * property — see UITree.mask_keep_opaque. */
        out->mask_scene_id = UITree_CompMinimap(tree, component)->mask_scene_id;
        out->mask_atlas_index = UITree_CompMinimap(tree, component)->mask_atlas_index;
        /* Native cache masks are era-dependent; a plugin mask (the widget skin
         * below) has one stable API convention: transparent pixels are the
         * window. */
        out->mask_keep_opaque = tree->mask_keep_opaque;
        emit_apply_widget_skin(tree, node_index, out);
        out->rotation_r2pi2048 = UITree_ComponentSpriteRotation(tree, component, host);
        /* Entity/flag overlay dots, computed by the host in center-relative
         * pixels (reference minimapDraw). */
        {
            struct UITreeHostRequest dots_req = {
                .kind = UITREE_HOST_GET_MINIMAP_DOTS,
                .u.get_minimap_dots.out_dots = &out->minimap_dots,
            };
            out->minimap_dot_count = UITree_Host(host, &dots_req);
        }
        return true;
    }

    case UIELEM_BUILTIN_WORLDMAP:
    {
        /* The host decides which regions are visible from the widget box plus
         * its own pan/zoom, bakes what it needs, and hands back positioned
         * blits. A zero count still emits: the background fill is the map
         * surface until the regions load. */
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_WORLDMAP_TILES,
            .u.get_worldmap_tiles.out_items = &out->worldmap_tiles,
            .u.get_worldmap_tiles.box_x = out->x,
            .u.get_worldmap_tiles.box_y = out->y,
            .u.get_worldmap_tiles.box_w = out->w,
            .u.get_worldmap_tiles.box_h = out->h,
            .u.get_worldmap_tiles.out_background_rgb = &out->color,
            .u.get_worldmap_tiles.out_loading_items = &out->worldmap_loading_items,
            .u.get_worldmap_tiles.out_loading_count = &out->worldmap_loading_count,
        };
        out->kind = UITREE_EMIT_WORLDMAP;
        out->worldmap_tile_count = UITree_Host(host, &req);
        out->filled = 1;
        return true;
    }

    case UIELEM_BUILTIN_WORLDMAP_OVERVIEW:
    {
        /* Same emit kind as the main map: step 0 is the background fill, then
         * one scaled compositetexture blit. Red viewport rects are CS2 on the
         * sibling overview_overlay layer. */
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_WORLDMAP_OVERVIEW,
            .u.get_worldmap_overview.out_items = &out->worldmap_tiles,
            .u.get_worldmap_overview.box_x = out->x,
            .u.get_worldmap_overview.box_y = out->y,
            .u.get_worldmap_overview.box_w = out->w,
            .u.get_worldmap_overview.box_h = out->h,
            .u.get_worldmap_overview.out_background_rgb = &out->color,
        };
        out->kind = UITREE_EMIT_WORLDMAP;
        out->worldmap_tile_count = UITree_Host(host, &req);
        /* -1: the map is not loaded, and the pane draws nothing. */
        if( out->worldmap_tile_count < 0 )
            return false;
        out->filled = 1;
        return true;
    }

    case UIELEM_BUILTIN_ENTITY_OVERLAY:
    {
        /* Reference drawEntities runs inside the scene pass, so the overlay is
         * clipped to the world box the app reports; positions are absolute
         * screen pixels the host already projected. */
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_ENTITY_OVERLAYS,
            .u.get_entity_overlays.out_items = &out->entity_overlays,
            .u.get_entity_overlays.out_clip_x = &out->clip.x,
            .u.get_entity_overlays.out_clip_y = &out->clip.y,
            .u.get_entity_overlays.out_clip_w = &out->clip.w,
            .u.get_entity_overlays.out_clip_h = &out->clip.h,
        };
        out->kind = UITREE_EMIT_ENTITY_OVERLAY;
        out->entity_overlay_count = UITree_Host(host, &req);
        out->entity_overlay_source = UITREE_EMIT_OVERLAY_ENTITY;
        /* The walk temporarily carries a zero-count descriptor through common
         * clipping so it can retain that exact shape out of band, then removes
         * it before publishing the renderer command list. */
        return true;
    }

    case UIELEM_BUILTIN_COMPASS:
    {
        out->kind = UITREE_EMIT_COMPASS;
        out->scene_id = UITree_CompSprite(tree, component)->scene_id;
        out->atlas_index = UITree_CompSprite(tree, component)->atlas_index;
        /* No RevConfig sprite= binding (interface-open path): fall back to the
         * client-hardcoded compass the host loaded. */
        if( out->scene_id <= 0 )
            out->scene_id = host_static_sprite_scene(host, UITREE_STATIC_SPRITE_COMPASS);
        if( out->scene_id <= 0 )
            return false;
        /* The pack's placeholder graphic doubles as the circular clip. */
        out->mask_scene_id = UITree_CompSprite(tree, component)->mask_scene_id;
        out->mask_atlas_index = UITree_CompSprite(tree, component)->mask_atlas_index;
        out->mask_keep_opaque = tree->mask_keep_opaque;
        emit_apply_widget_skin(tree, node_index, out);
        out->rotation_r2pi2048 = UITree_ComponentSpriteRotation(tree, component, host);
        return true;
    }

    case UIELEM_RS_LAYER:
    {
        int sb_scene;
        if( UITree_CompIf3(tree, component) )
            return false;
        if( !UITree_ScrollLayerNeedsVertical(tree, component) &&
            !UITree_ScrollLayerNeedsHorizontal(tree, component) )
            return false;
        sb_scene = host_scrollbar_scene(host);
        /* Prefer vertical when both axes need chrome (EmitWalk emits H after children). */
        if( UITree_ScrollLayerNeedsVertical(tree, component) )
        {
            fill_scrollbar_v(tree, component, node_index, x, y, w, h, sb_scene, out);
            return true;
        }
        fill_scrollbar_h(tree, component, node_index, x, y, w, h, sb_scene, out);
        return true;
    }

    case UIELEM_BUILTIN_CROSS:
    {
        /* Reference drawMinimenu-adjacent cross draw: 8-frame pack centered on
         * the click point (Client.ts plots cross[cycle/100] at crossX-8). */
        int cx = 0;
        int cy = 0;
        struct UITreeHostRequest pos_req = {
            .kind = UITREE_HOST_GET_CROSS_POSITION,
            .u.get_cross_position.out_x = &cx,
            .u.get_cross_position.out_y = &cy,
        };
        if( !UITree_Host(host, &pos_req) )
            return false;
        out->kind = UITREE_EMIT_SPRITE;
        /* RevConfig's sprite= binding owns the revision-specific pack. Keep
         * the static-sprite lookup as compatibility for a configured cross
         * node whose old profile omitted sprite=. */
        out->scene_id = UITree_CompSprite(tree, component)->scene_id;
        if( out->scene_id <= 0 )
            out->scene_id = host_static_sprite_scene(host, UITREE_STATIC_SPRITE_CROSS);
        if( out->scene_id <= 0 )
            return false;
        {
            struct UITreeHostRequest frame_req = { .kind =
                                                       UITREE_HOST_GET_CROSS_ATLAS_FRAME };
            out->atlas_index = UITree_Host(host, &frame_req);
        }
        out->x = cx - 8;
        out->y = cy - 8;
        out->w = 16;
        out->h = 16;
        return true;
    }

    case UIELEM_BUILTIN_INKWELL:
    {
        /*
         * The touch marker. A cache pack when there is one -- the one a
         * clientscript chose, else the one `sprite=` bound -- drawn at its own
         * canvas size like the cross; otherwise the generated atlas
         * (ui/torirs_chrome_inkwell.c), one scene entry holding every style and
         * colour.
         */
        int cx = 0;
        int cy = 0;
        int atlas = 0;
        int size = 0;
        int trans = 0;
        int scene_id = -1;
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_INKWELL,
            .u.get_inkwell = {
                .style = UITree_CompInkwell(tree, component)->style,
                .walk_color = UITree_CompInkwell(tree, component)->walk_color,
                .interact_color = UITree_CompInkwell(tree, component)->interact_color,
                .scene_id = UITree_CompInkwell(tree, component)->scene_id,
                .out_x = &cx,
                .out_y = &cy,
                .out_atlas_index = &atlas,
                .out_scene_id = &scene_id,
                .out_size = &size,
                .out_trans = &trans,
            },
        };

        if( !UITree_Host(host, &req) )
            return false; /* no marker running this frame */
        if( scene_id <= 0 )
        {
            struct UITreeHostRequest scene_req = { .kind = UITREE_HOST_GET_INKWELL_SCENE };
            scene_id = UITree_Host(host, &scene_req);
            if( scene_id <= 0 )
                return false;
        }

        out->kind = UITREE_EMIT_SPRITE;
        out->scene_id = scene_id;
        out->atlas_index = atlas;
        out->trans = trans;
        /* Centred on the touch, like the cross -- every frame sits centred in
         * the same square, so the marker does not drift as it grows. */
        out->x = cx - (size / 2);
        out->y = cy - (size / 2);
        out->w = size;
        out->h = size;
        return true;
    }

    case UIELEM_BUILTIN_MULTIWAY:
    {
        /* Reference drawScene tail: `if (inMultizone === 1) headicons[1]
         * .plotSprite(472, 296)`. Both of those numbers are revconfig's here
         * -- the frame through `sprite=headicons[1]`, the place through the
         * layout row -- so this is only the gate and the blit. */
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_MULTIWAY };
        if( !UITree_Host(host, &req) )
            return false;
        if( UITree_CompSprite(tree, component)->scene_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_SPRITE;
        out->scene_id = UITree_CompSprite(tree, component)->scene_id;
        out->atlas_index = UITree_CompSprite(tree, component)->atlas_index;
        return true;
    }

    case UIELEM_BUILTIN_REBOOT_TIMER:
    {
        /* Reference drawScene tail: 'System update in: M:SS' at (4, 329) in
         * yellow. The host owns the string because it owns the clock; the
         * font, the colour and the place are the widget's. */
        char const* text = NULL;
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_REBOOT_TIMER,
            .u.get_reboot_timer.out_text = &text,
        };
        if( !UITree_Host(host, &req) || !text || !text[0] )
            return false;
        if( UITree_CompRebootTimer(tree, component)->font_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_TEXT;
        out->font_id = UITree_CompRebootTimer(tree, component)->font_id;
        out->color = UITree_CompRebootTimer(tree, component)->color;
        out->text = text;
        /* The reference expresses this as font.drawString(s, x, y), so the
         * layout's y is the baseline and the box does not align it. That is
         * what lets the revconfig row carry the reference's own coordinates
         * rather than a guess at where the top of the line would be. */
        out->text_baseline = 1;
        return true;
    }

    case UIELEM_BUILTIN_LOGIN_INPUT:
    {
        /* One credential line. The host composes the string because the caret's
         * phase is the client's clock and the mask hides a value the widget
         * must never be handed; the widget supplies the spelling of both, plus
         * the font, the colour and the place. */
        struct UITreeLoginInputConfig const* cfg = UITree_LoginInput(tree, component);
        char const* text = NULL;
        int focused = 0;
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TITLE_FIELD,
            .u.get_title_field.config = cfg,
            .u.get_title_field.out_focused = &focused,
            .u.get_title_field.out_text = &text,
        };
        if( !UITree_Host(host, &req) || !text )
            return false;
        if( cfg->font_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_TEXT;
        out->font_id = cfg->font_id;
        out->color = cfg->color;
        out->text = text;
        out->text_center = cfg->center;
        out->text_shadowed = cfg->shadowed;
        /* The references draw these with font.drawString(s, x, y), so the
         * layout row's y IS the baseline -- same reasoning as the reboot
         * timer, and it is what lets a row carry the reference's own number. */
        out->text_baseline = 1;
        return true;
    }

    case UIELEM_BUILTIN_LOGIN_BUTTON:
    {
        /* Just the sprite. The label is a child rs_text and the click is
         * uitree_interact's: a button that drew its own label would need the
         * label's font and offset here, which is one more thing the INI could
         * then not move. */
        if( UITree_CompLoginButton(tree, component)->scene_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_SPRITE;
        out->scene_id = UITree_CompLoginButton(tree, component)->scene_id;
        out->atlas_index = UITree_CompLoginButton(tree, component)->atlas_index;
        return true;
    }

    case UIELEM_BUILTIN_LOGIN_TOGGLE:
    {
        /* Which plate this frame wears is the host's answer, asked every
         * frame rather than cached on the node: the state outlives the tree,
         * and a tree rebuilt on a window resize would otherwise come back
         * showing the wrong one. The label is a child rs_text, as with a
         * login_button. */
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TITLE_TOGGLE,
            .u.get_title_toggle.toggle = UITree_CompLoginToggle(tree, component)->toggle,
            .u.get_title_toggle.song = UITree_CompLoginToggle(tree, component)->song,
        };
        int on = host ? UITree_Host(host, &req) : 0;
        int scene_id = UITree_CompLoginToggle(tree, component)->scene_id;
        int atlas_index = UITree_CompLoginToggle(tree, component)->atlas_index;

        /* An `on` art the profile did not declare is not an error: a revision
         * whose checkbox is one plate plus a drawn mark declares one sprite
         * and both states wear it. */
        if( on && UITree_CompLoginToggle(tree, component)->scene_id_on > 0 )
        {
            scene_id = UITree_CompLoginToggle(tree, component)->scene_id_on;
            atlas_index = UITree_CompLoginToggle(tree, component)->atlas_index_on;
        }
        /* Under the pointer, the hover twin of whichever plate that is: the
         * deob's method9360 picks one of four frames by (on, hovered). */
        if( hovered && on && UITree_CompLoginToggle(tree, component)->scene_id_on_hover > 0 )
        {
            scene_id = UITree_CompLoginToggle(tree, component)->scene_id_on_hover;
            atlas_index = UITree_CompLoginToggle(tree, component)->atlas_index_on_hover;
        }
        else if( hovered && !on && UITree_CompLoginToggle(tree, component)->scene_id_hover > 0 )
        {
            scene_id = UITree_CompLoginToggle(tree, component)->scene_id_hover;
            atlas_index = UITree_CompLoginToggle(tree, component)->atlas_index_hover;
        }
        if( scene_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_SPRITE;
        out->scene_id = scene_id;
        out->atlas_index = atlas_index;
        return true;
    }

    case UIELEM_BUILTIN_LOGIN_MESSAGE:
    {
        /* One of the three reply lines. An empty line emits nothing rather
         * than an empty string, so a two-line reply on a three-line layout
         * leaves the third row's space alone. */
        char const* text = NULL;
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TITLE_MESSAGE,
            .u.get_title_message.index = UITree_CompLoginMessage(tree, component)->index,
            .u.get_title_message.out_text = &text,
        };
        if( !UITree_Host(host, &req) || !text || !text[0] )
            return false;
        if( UITree_CompLoginMessage(tree, component)->font_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_TEXT;
        out->font_id = UITree_CompLoginMessage(tree, component)->font_id;
        out->color = UITree_CompLoginMessage(tree, component)->color;
        out->text = text;
        out->text_center = UITree_CompLoginMessage(tree, component)->center;
        out->text_shadowed = UITree_CompLoginMessage(tree, component)->shadowed;
        out->text_baseline = 1;
        return true;
    }

    case UIELEM_BUILTIN_TITLE_PROGRESS:
    {
        /* The filled part only: the track and its border are rs_rect rows in
         * the layout, because they never change and the INI can then say what
         * colour and how thick without asking C.
         *
         * px_per_percent is stated rather than derived, so a revision whose bar
         * is not 300 wide needs no new code -- both references write the fill
         * as `percent * 3`. Unset fills the declared box at 100. */
        int percent = 0;
        char const* text = NULL;
        int scale;
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TITLE_PROGRESS,
            .u.get_title_progress.out_percent = &percent,
            .u.get_title_progress.out_text = &text,
        };
        if( !UITree_Host(host, &req) )
            return false;
        if( percent < 0 )
            percent = 0;
        if( percent > 100 )
            percent = 100;
        scale = UITree_CompTitleProgress(tree, component)->px_per_percent;
        out->kind = UITREE_EMIT_RECT;
        out->color = UITree_CompTitleProgress(tree, component)->color;
        out->filled = 1;
        out->w = scale > 0 ? percent * scale : (w * percent) / 100;
        if( out->w > w )
            out->w = w;
        return true;
    }

    case UIELEM_BUILTIN_TITLE_PROGRESS_TEXT:
    {
        int percent = 0;
        char const* text = NULL;
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TITLE_PROGRESS,
            .u.get_title_progress.out_percent = &percent,
            .u.get_title_progress.out_text = &text,
        };
        if( !UITree_Host(host, &req) || !text || !text[0] )
            return false;
        if( UITree_CompTitleProgressText(tree, component)->font_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_TEXT;
        out->font_id = UITree_CompTitleProgressText(tree, component)->font_id;
        out->color = UITree_CompTitleProgressText(tree, component)->color;
        out->text = text;
        out->text_center = UITree_CompTitleProgressText(tree, component)->center;
        out->text_shadowed = UITree_CompTitleProgressText(tree, component)->shadowed;
        out->text_baseline = 1;
        return true;
    }

    case UIELEM_BUILTIN_TITLE_FLAMES:
    {
        /* The fire is the host's simulation and arrives as a scene sprite it
         * reuploads each frame. Nothing about this desc changes as it burns,
         * which is exactly why the node is always_dirty: the pixels move under
         * a byte-identical command. */
        int scene_id = -1;
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TITLE_FLAMES,
            .u.get_title_flames.side = UITree_CompTitleFlames(tree, component)->side,
            .u.get_title_flames.bias = UITree_CompTitleFlames(tree, component)->bias,
            .u.get_title_flames.sway = UITree_CompTitleFlames(tree, component)->sway,
            .u.get_title_flames.run = UITree_CompTitleFlames(tree, component)->run,
            .u.get_title_flames.row = UITree_CompTitleFlames(tree, component)->row,
            .u.get_title_flames.blur = UITree_CompTitleFlames(tree, component)->blur,
            .u.get_title_flames.out_scene_id = &scene_id,
        };
        if( !UITree_Host(host, &req) || scene_id <= 0 )
            return false;
        out->kind = UITREE_EMIT_SPRITE;
        out->scene_id = scene_id;
        out->atlas_index = 0;
        return true;
    }

    case UIELEM_BUILTIN_TAB_ICONS:
    {
        /* Icons draw only for tabs with an interface assigned (reference
         * drawSidebarIcons gates on sideOverlayId[n] != -1). */
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TAB_ENABLED,
            .u.tab_enabled.tabno = UITree_CompTabIcon(tree, component)->tabno,
        };
        if( host && !UITree_Host(host, &req) )
            return false;
        /* TUT_FLASH: the tutorial points at a tab by blinking its icon, which
         * is drawn as NOT DRAWING it for half of each cycle -- there is no
         * highlight sprite, the gap is the signal (reference drawSidebarIcons).
         * It belongs here rather than in whatever handled the packet: the icon
         * is this component, and a blink is a property of drawing it. */
        req.kind = UITREE_HOST_GET_TAB_FLASH_HIDDEN;
        if( host && UITree_Host(host, &req) )
            return false;
        out->kind = UITREE_EMIT_SPRITE;
        out->scene_id = UITree_CompTabIcon(tree, component)->scene_id;
        out->atlas_index = UITree_CompTabIcon(tree, component)->atlas_index;
        if( out->scene_id <= 0 )
            return false;
        return true;
    }

    case UIELEM_BUILTIN_REDSTONE_TAB:
    {
        /* ShouldEmit already gated on this being the selected tab; the node
         * carries both variants and the highlight is the active one. */
        /* Like the icons above, the highlight draws only when the selected tab
         * has an interface assigned (reference gates the redstone plot on
         * sideOverlayId[sideTab] !== -1) — the tutorial hides tabs by leaving
         * them unassigned, and the redstone must not glow over an empty slot. */
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_TAB_ENABLED,
            .u.tab_enabled.tabno = UITree_CompRedstoneTab(tree, component)->tabno,
        };
        if( host && !UITree_Host(host, &req) )
            return false;
        out->kind = UITREE_EMIT_SPRITE;
        out->scene_id = UITree_CompRedstoneTab(tree, component)->scene_id_active > 0
                            ? UITree_CompRedstoneTab(tree, component)->scene_id_active
                            : UITree_CompRedstoneTab(tree, component)->scene_id;
        out->atlas_index = UITree_CompRedstoneTab(tree, component)->scene_id_active > 0
                               ? UITree_CompRedstoneTab(tree, component)->atlas_index_active
                               : UITree_CompRedstoneTab(tree, component)->atlas_index;
        if( out->scene_id <= 0 )
            return false;
        return true;
    }

    case UIELEM_BUILTIN_SIDEBAR:
    case UIELEM_BUILTIN_CHAT:
    case UIELEM_BUILTIN_CHAT_BUTTON:
    case UIELEM_BUILTIN_MINIMENU:
    case UIELEM_BUILTIN_HOVERTEXT:
    /* Emitted by emit_debug_overlay_pass after every walk pass, so that it
     * lands above the drag ghosts too. Nothing for the tree walk to do. */
    case UIELEM_BUILTIN_DEBUG_OVERLAY:
    case UIELEM_RS_INV:
    case UIELEM_RS_INV_TEXT:
        return false;
    }

    return false;
}

void
UITree_EmitBufferInit(struct UITreeEmitBuffer* buf)
{
    assert(buf);
    memset(buf, 0, sizeof(*buf));
}

void
UITree_EmitBufferFree(struct UITreeEmitBuffer* buf)
{
    if( !buf )
        return;
    ToriMem_Free(ToriMem_Ui(), buf->overlay_scratch);
    ToriMem_Free(ToriMem_Ui(), buf->cmds);
    ToriMem_Free(ToriMem_Ui(), buf->order);
    ToriMem_Free(ToriMem_Ui(), buf->order_scratch);
    UITree_EmitTextFree(&buf->text);
    ToriMem_Free(ToriMem_Ui(), buf->debug_faces);
    memset(buf, 0, sizeof(*buf));
}

static void
emit_buffer_advance_publication(struct UITreeEmitBuffer* buf)
{
    buf->publication_seq++;
    if( buf->publication_seq == 0 )
        buf->publication_seq++;
}

bool
UITree_EmitBufferHostInputsCurrent(
    struct UITreeEmitBuffer const* buf,
    struct UITreeHost const* host)
{
    assert(buf);
    return UITree_HostInputStampIsCurrent(&buf->host_input_stamp, host);
}

static bool
emit_retain_gate_sources_quiet(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer const* buf,
    int hovered_component_id,
    struct UITreeEmitRetainGate const* gate)
{
    /* A pending invalidation precedes the completed resolver-sequence bump.
     * Both pending flags therefore belong to the identity; otherwise the
     * frame between invalidation and resolution could retain stale boxes. */
    return gate->primed && gate->source_tree == tree && !UITree_HasActiveDrag(tree) &&
           !tree->layout_stale &&
           !tree->layout_force_full &&
           tree->dirty_gen == gate->dirty_gen &&
           tree->layout_resolve_seq == gate->layout_resolve_seq &&
           tree->generation == gate->tree_generation &&
           hovered_component_id == gate->hovered_component_id &&
           UITree_EmitBufferHostInputsCurrent(buf, host);
}

bool
UITree_EmitRetainGateQuiet(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer const* buf,
    int hovered_component_id,
    struct UITreeEmitRetainGate const* gate)
{
    assert(tree);
    assert(buf);
    assert(gate);

    return gate->source_buffer == buf &&
           gate->buffer_publication_seq == buf->publication_seq &&
           emit_retain_gate_sources_quiet(
               tree, host, buf, hovered_component_id, gate);
}

void
UITree_EmitRetainGateSetRetained(
    struct UITreeEmitRetainGate* gate,
    int retained)
{
    assert(gate);
    gate->retained_frame = retained ? 1 : 0;
}

int
UITree_EmitRetainGateRetained(struct UITreeEmitRetainGate const* gate)
{
    assert(gate);
    return gate->retained_frame;
}

void
UITree_EmitRetainGateCapture(
    struct UITree const* tree,
    struct UITreeEmitBuffer const* buf,
    int hovered_component_id,
    struct UITreeEmitRetainGate* gate)
{
    assert(tree);
    assert(buf);
    assert(gate);

    gate->source_tree = tree;
    gate->source_buffer = buf;
    gate->buffer_publication_seq = buf->publication_seq;
    gate->dirty_gen = tree->dirty_gen;
    gate->layout_resolve_seq = tree->layout_resolve_seq;
    gate->tree_generation = tree->generation;
    gate->hovered_component_id = hovered_component_id;
    gate->primed = 1;
}

bool
UITree_EmitRetainGateRefreshVolatile(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* buf,
    int const* hovered_component_id,
    struct UITreeEmitRetainGate const* gate)
{
    assert(tree);
    assert(buf);
    assert(hovered_component_id);
    assert(gate);

    if( !UITree_EmitRetainGateQuiet(
            tree, host, buf, *hovered_component_id, gate) ||
        buf->volatile_unrefreshable )
        return false;
    if( !buf->volatile_refs )
        return true;
    if( !UITree_EmitRefreshVolatile(tree, host, buf) )
        return false;

    /* Host callbacks are arbitrary App/plugin code. They can advance an input
     * epoch, change topology, invalidate layout, or move hover while refreshing
     * a same-frame pointer. Recheck the complete semantic identity captured by
     * the original full walk before publishing any partially refreshed list.
     * Ignore only publication_seq: this refresh itself deliberately advanced it. */
    return emit_retain_gate_sources_quiet(
        tree, host, buf, *hovered_component_id, gate);
}

static void
emit_buffer_append(
    struct UITreeEmitBuffer* buf,
    struct UITreeEmitDesc const* desc);

static void
emit_minimenu_rect(
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* clip,
    int x,
    int y,
    int w,
    int h,
    int color)
{
    struct UITreeEmitDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.kind = UITREE_EMIT_RECT;
    desc.node_index = idx;
    desc.component_id = UITree_CompComponentId(tree, c);
    desc.x = x;
    desc.y = y;
    desc.w = w;
    desc.h = h;
    desc.color = color;
    desc.filled = 1;
    desc.clip = *clip;
    emit_buffer_append(out, &desc);
}

static void
emit_minimenu_text(
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* clip,
    int x,
    int y,
    int w,
    int h,
    int font_id,
    int color,
    int shadowed,
    char const* text)
{
    struct UITreeEmitDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.kind = UITREE_EMIT_TEXT;
    desc.node_index = idx;
    desc.component_id = UITree_CompComponentId(tree, c);
    desc.x = x;
    desc.y = y;
    desc.w = w;
    desc.h = h;
    desc.font_id = font_id;
    desc.color = color;
    desc.text_shadowed = shadowed;
    desc.text = text;
    desc.clip = *clip;
    emit_buffer_append(out, &desc);
}

static void
emit_minimenu_popup(
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip,
    struct UIMinimenu const* menu,
    int body_color);

static void
emit_minimenu_afterimage(
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip,
    struct UIMinimenu const* menu);

/*
 * Expand the minimenu node into the reference "Choose Option" popup: body
 * fill, black title bar + border strips, title, then one row per option
 * (hover yellow / white, shadowed) drawn bottom-to-top. Model comes from the
 * host so the ui layer stays leaf (reference Client.drawMinimenu; geometry
 * mirrors v1 runescape.c minimenu steps). After a row is chosen its
 * afterimage draws from the same node, popup or no popup.
 */
static void
emit_minimenu(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip)
{
    struct UIMinimenu const* menu = NULL;
    struct UIMinimenu const* other = NULL;

    assert(c >= 0);
    assert(UITree_CompType(tree, c) == UIELEM_BUILTIN_MINIMENU);
    assert(out && parent_clip);

    if( !host )
        return;
    /* Same host gate EmitFill applies to every other node type. */
    if( !UITree_ComponentShouldEmit(tree, c, host) )
        return;
    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_MINIMENU_STATE,
            .u.get_minimenu_state.out = &menu,
            .u.get_minimenu_state.out_other = &other,
        };
        if( !UITree_Host(host, &req) || !menu )
            return;
    }
    /* The other view's menu first, in its own colour, so the presented one
     * draws over it where they overlap. */
    if( other && other->visible && other->option_count > 0 )
        emit_minimenu_popup(out, tree, c, idx, parent_clip, other, UITREE_MINIMENU_COLOR_OTHER_VIEW);
    if( menu->visible && menu->option_count > 0 )
        emit_minimenu_popup(out, tree, c, idx, parent_clip, menu, UITREE_MINIMENU_COLOR_BODY);
    if( UIMinimenu_AfterimageActive(menu) )
        emit_minimenu_afterimage(out, tree, c, idx, parent_clip, menu);
}

static void
emit_minimenu_popup(
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip,
    struct UIMinimenu const* menu,
    int body_color)
{
    int const mx = menu->x;
    int const my = menu->y;
    int const mw = menu->width;
    int const mh = menu->height;
    struct UIMinimenuLayout const* layout = &menu->layout;
    int font_id = UITree_CompMinimenu(tree, c)->font_id > 0 ? UITree_CompMinimenu(tree, c)->font_id : menu->font_id;

    /* Body + title bar + separator / bottom / left / right border strips. */
    emit_minimenu_rect(out, tree, c, idx, parent_clip, mx, my, mw, mh, body_color);
    emit_minimenu_rect(
        out, tree, c, idx, parent_clip, mx + 1, my + 1, mw - 2, layout->header_bar_h, 0x000000);
    emit_minimenu_rect(
        out, tree, c, idx, parent_clip, mx + 1, my + layout->separator_y, mw - 2, 1, 0x000000);
    emit_minimenu_rect(out, tree, c, idx, parent_clip, mx + 1, my + mh - 2, mw - 2, 1, 0x000000);
    emit_minimenu_rect(
        out,
        tree, c,
        idx,
        parent_clip,
        mx + 1,
        my + layout->separator_y,
        1,
        mh - layout->border_inset,
        0x000000);
    emit_minimenu_rect(
        out,
        tree, c,
        idx,
        parent_clip,
        mx + mw - 2,
        my + layout->separator_y,
        1,
        mh - layout->border_inset,
        0x000000);

    /* Title baseline sits at y+14 in the reference (drawString x+3,y+14);
     * DrawStringBox places the baseline at box_y + ascent, so the box starts
     * just under the border (header_text_top = 2 on the desktop layout). */
    emit_minimenu_text(
        out,
        tree, c,
        idx,
        parent_clip,
        mx + layout->text_inset_x,
        my + layout->header_text_top,
        mw - 2 * layout->text_inset_x,
        layout->header_bar_h,
        font_id,
        body_color,
        0,
        "Choose Option");

    /*
     * A popup taller than the viewport scrolls its rows under a title bar
     * that stays put (UIMinimenu_ShowAt). The rows are clipped to the window
     * between the separator and the bottom border, and a thumb inside the
     * right border says how much more there is and where this is in it. A
     * popup that fits draws exactly as it always did.
     */
    struct UITreeEmitClip rows_clip = *parent_clip;
    int rows_top = 0;
    int rows_bottom = 0;
    int const scroll_max = UIMinimenu_ScrollMax(menu);
    UIMinimenu_RowsWindow(menu, &rows_top, &rows_bottom);
    if( scroll_max > 0 )
    {
        int const clip_top = rows_top + 1 > parent_clip->y ? rows_top + 1 : parent_clip->y;
        int const parent_bottom = parent_clip->y + parent_clip->h;
        int const clip_bottom = rows_bottom < parent_bottom ? rows_bottom : parent_bottom;
        rows_clip.y = clip_top;
        rows_clip.h = clip_bottom > clip_top ? clip_bottom - clip_top : 0;

        {
            int const track_top = rows_top + 2;
            int const track_h = rows_bottom - rows_top - 4;
            int thumb_h = track_h * menu->height / menu->content_height;
            int thumb_y;
            if( thumb_h < 8 )
                thumb_h = 8;
            if( thumb_h > track_h )
                thumb_h = track_h;
            thumb_y = track_top + (track_h - thumb_h) * menu->scroll_y / scroll_max;
            if( track_h > 0 )
                emit_minimenu_rect(
                    out, tree, c, idx, parent_clip, mx + mw - 5, thumb_y, 2, thumb_h, 0x000000);
        }
    }

    for( int i = 0; i < menu->option_count; i++ )
    {
        int const hovered = menu->hovered_option == i;
        int text_x;
        int text_y;
        int text_w;
        int text_h;
        UIMinimenu_RowTextBox(menu, i, &text_x, &text_y, &text_w, &text_h);
        if( scroll_max > 0 && (text_y + text_h <= rows_top || text_y >= rows_bottom) )
            continue;
        emit_minimenu_text(
            out,
            tree, c,
            idx,
            &rows_clip,
            text_x,
            text_y,
            text_w,
            text_h,
            font_id,
            hovered ? 0xFFFF00 : 0xFFFFFF,
            1,
            menu->options[i].text);
    }
}

/** `from` moved toward `to` by t/255, per channel. */
static int
emit_lerp_rgb(int from, int to, int t)
{
    int out = 0;
    for( int shift = 0; shift <= 16; shift += 8 )
    {
        int const a = (from >> shift) & 0xFF;
        int const b = (to >> shift) & 0xFF;
        out |= (a + ((b - a) * t) / 255) << shift;
    }
    return out;
}

/*
 * The row a tap chose, after the popup has gone: the popup's body colour
 * under the row's band, the popup's one-pixel black border around it, and the
 * row's text exactly where the popup drew it. The box fades through the rect
 * transparency; text has no transparency of its own on this pipeline, so its
 * colour walks to the body colour underneath it at the same rate and its
 * shadow is dropped once the box is more gone than there.
 */
static void
emit_minimenu_afterimage(
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip,
    struct UIMinimenu const* menu)
{
    struct UIMinimenuAfterimage const* image = &menu->afterimage;
    int const trans = UIMinimenu_AfterimageTrans(menu);
    int const font_id = UITree_CompMinimenu(tree, c)->font_id > 0 ? UITree_CompMinimenu(tree, c)->font_id : image->font_id;
    struct UITreeEmitDesc desc;
    struct
    {
        int x;
        int y;
        int w;
        int h;
        int color;
    } const rects[] = {
        { image->x, image->y, image->w, image->h, UITREE_MINIMENU_COLOR_BODY },
        { image->x, image->y, image->w, 1, 0x000000 },
        { image->x, image->y + image->h - 1, image->w, 1, 0x000000 },
        { image->x, image->y, 1, image->h, 0x000000 },
        { image->x + image->w - 1, image->y, 1, image->h, 0x000000 },
    };

    for( size_t i = 0; i < sizeof(rects) / sizeof(rects[0]); i++ )
    {
        memset(&desc, 0, sizeof(desc));
        desc.kind = UITREE_EMIT_RECT;
        desc.node_index = idx;
        desc.component_id = UITree_CompComponentId(tree, c);
        desc.x = rects[i].x;
        desc.y = rects[i].y;
        desc.w = rects[i].w;
        desc.h = rects[i].h;
        desc.color = rects[i].color;
        desc.filled = 1;
        desc.trans = trans;
        desc.clip = *parent_clip;
        emit_buffer_append(out, &desc);
    }

    emit_minimenu_text(
        out,
        tree, c,
        idx,
        parent_clip,
        image->text_x,
        image->text_y,
        image->text_w,
        image->text_h,
        font_id,
        emit_lerp_rgb(image->color, UITREE_MINIMENU_COLOR_BODY, trans),
        trans < 128,
        image->text);
}

/*
 * Expand the mouseover-text node into the single top-left line the reference
 * builds from CS2 (script 4726 -> proc 4727: one cc_create'd TEXT child,
 * font 496, shadow on, colour 0xD8D8D8). Model comes from the host, and the
 * app owns placement, so this is one TEXT desc and nothing else.
 */
static void
emit_hovertext(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip)
{
    struct UIHoverText const* hover = NULL;

    assert(c >= 0);
    assert(UITree_CompType(tree, c) == UIELEM_BUILTIN_HOVERTEXT);
    assert(out && parent_clip);

    if( !host )
        return;
    if( !UITree_ComponentShouldEmit(tree, c, host) )
        return;
    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_HOVERTEXT_STATE,
            .u.get_hovertext_state.out = &hover,
        };
        if( !UITree_Host(host, &req) || !hover )
            return;
    }
    if( !hover->visible || hover->text[0] == '\0' )
        return;

    {
        int const font_id = UITree_CompHovertext(tree, c)->font_id > 0 ? UITree_CompHovertext(tree, c)->font_id : hover->font_id;
        struct UITreeEmitDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.kind = UITREE_EMIT_TEXT;
        desc.node_index = idx;
        desc.component_id = UITree_CompComponentId(tree, c);
        desc.x = hover->x;
        desc.y = hover->y;
        /* Left-aligned single line; the app sizes the box from the viewport. */
        desc.w = hover->w;
        desc.h = hover->h > 0 ? hover->h : UITREE_HOVERTEXT_BOX_H;
        desc.font_id = font_id;
        desc.color = UITREE_HOVERTEXT_COLOR;
        desc.text_shadowed = 1;
        desc.text = hover->text;
        desc.clip = *parent_clip;
        emit_buffer_append(out, &desc);
    }
}

static void
emit_chat_span(
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* clip,
    int x,
    int baseline_y,
    int w,
    int font_id,
    int color,
    int centered,
    char const* text)
{
    struct UITreeEmitDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.kind = UITREE_EMIT_TEXT;
    desc.node_index = idx;
    desc.component_id = UITree_CompComponentId(tree, c);
    desc.x = x;
    /* Baseline semantics: box top = baseline - line height (p12 ascent 12). */
    desc.y = baseline_y - 12;
    desc.w = w;
    desc.h = 14;
    desc.font_id = font_id;
    desc.color = color;
    desc.text_center = centered;
    desc.text = text;
    desc.clip = *clip;
    emit_buffer_append(out, &desc);
}

/*
 * Expand the chat panel into TEXT descs from the host's flattened draw model
 * (reference drawChat; layout math lives game-side in rs_chat.c). Clips the
 * message area to the region so scrolled lines never bleed into the input
 * line or outside the chatback.
 */
static void
emit_chat(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip)
{
    struct UIChatView const* view = NULL;
    int x = 0, y = 0, w = 0, h = 0;

    assert(c >= 0);
    assert(UITree_CompType(tree, c) == UIELEM_BUILTIN_CHAT);
    assert(out && parent_clip);

    if( !host )
        return;
    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_CHAT_STATE,
            .u.get_chat_state.out = &view,
        };
        if( !UITree_Host(host, &req) || !view )
            return;
    }
    if( !view->visible )
        return;

    UITree_LayoutGetBounds(tree, c, &x, &y, &w, &h);

    if( view->centered )
    {
        for( int i = 0; i < view->center_count; i++ )
        {
            struct UIChatViewLine const* line = &view->center_lines[i];
            for( int s = 0; s < line->span_count; s++ )
                emit_chat_span(
                    out,
                    tree, c,
                    idx,
                    parent_clip,
                    x,
                    y + line->baseline_y,
                    w,
                    view->font_id,
                    line->spans[s].color,
                    1,
                    line->spans[s].text);
        }
        return;
    }

    {
        /* Message window clip (reference setClipping(0,0,463,77)): 463 wide,
         * and as tall as the node's own box leaves above the input line, so a
         * gameframe that hands the chat a taller region gets more history
         * rather than the same five lines floating in it.
         * @see UI_CHATVIEW_WINDOW_H. */
        struct UITreeEmitClip msg_clip;
        if( !clip_intersect(
                &msg_clip, parent_clip, x, y, w < 463 ? w : 463, UI_CHATVIEW_WINDOW_H(h)) )
            msg_clip = *parent_clip;
        for( int i = 0; i < view->line_count; i++ )
        {
            struct UIChatViewLine const* line = &view->lines[i];
            for( int s = 0; s < line->span_count; s++ )
                emit_chat_span(
                    out,
                    tree, c,
                    idx,
                    &msg_clip,
                    x + line->spans[s].x,
                    y + line->baseline_y,
                    w - line->spans[s].x,
                    view->font_id,
                    line->spans[s].color,
                    0,
                    line->spans[s].text);
        }
    }

    /* Chat scrollbar, drawn unconditionally like the reference
     * (drawScrollbar(463, 0, chatScrollHeight-chatScrollPos-77, chatScrollHeight,
     * 77), Client.ts:11482). Local x=463 puts it just right of the 463-wide
     * message column; height is the message window, not the full chat node.
     * The desc-driven scrollbar_v render (torirs_frame.c) reads scroll_content /
     * scroll_off_y straight from here, so no component backing is needed.
     *
     * INVERTED: scroll_pos counts up from the newest line, so the grip offset
     * is its mirror -- at rest (scroll_pos 0) the grip sits at the bottom of
     * the track, beside the newest message. RS_Chat_ScrollbarInput reads a
     * moved grip back through the same mirror. */
    {
        struct UITreeEmitDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.kind = UITREE_EMIT_SCROLLBAR_V;
        desc.node_index = idx;
        desc.component_id = UITree_CompComponentId(tree, c);
        desc.x = x + 463;
        desc.y = y;
        desc.w = UITREE_SCROLLBAR_THICKNESS;
        desc.h = UI_CHATVIEW_WINDOW_H(h);
        desc.scroll_content = view->scroll_height;
        desc.scroll_off_y = view->scroll_height - UI_CHATVIEW_WINDOW_H(h) - view->scroll_pos;
        desc.scene_id = host_scrollbar_scene(host);
        desc.atlas_index = 0;
        desc.if3 = 0;
        desc.clip = *parent_clip;
        emit_buffer_append(out, &desc);
    }

    if( view->has_input_line )
    {
        struct UIChatViewLine const* line = &view->input_line;
        for( int s = 0; s < line->span_count; s++ )
            emit_chat_span(
                out,
                tree, c,
                idx,
                parent_clip,
                x + line->spans[s].x,
                y + line->baseline_y,
                w - line->spans[s].x,
                view->font_id,
                line->spans[s].color,
                0,
                line->spans[s].text);
        /* Separator above the input line (reference Pix2D.hline(0, 77, 479):
         * spans the 463-wide message column plus the scrollbar, so it runs
         * from the left edge all the way to the scrollbar's right side). It
         * rides the bottom of the message window, wherever the node's height
         * puts that. */
        {
            struct UITreeEmitDesc desc;
            memset(&desc, 0, sizeof(desc));
            desc.kind = UITREE_EMIT_RECT;
            desc.node_index = idx;
            desc.component_id = UITree_CompComponentId(tree, c);
            desc.x = x;
            desc.y = y + UI_CHATVIEW_WINDOW_H(h);
            desc.w = 463 + UITREE_SCROLLBAR_THICKNESS;
            desc.h = 1;
            desc.color = 0x000000;
            desc.filled = 1;
            desc.clip = *parent_clip;
            emit_buffer_append(out, &desc);
        }
    }
}

/*
 * Expand a privacy-bar button into its two lines (reference
 * redrawPrivacySettings: label centered in WHITE, current mode centered in the
 * mode's colour, both shadowed). All geometry, labels, and colours come from
 * the node's INI-decoded config; the live mode comes from the host.
 */
static void
emit_chat_button(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip)
{
    struct UITreeChatButtonConfig const* cfg;
    int x = 0, y = 0, w = 0, h = 0;
    int mode = 0;

    assert(c >= 0);
    assert(UITree_CompType(tree, c) == UIELEM_BUILTIN_CHAT_BUTTON);
    assert(out && parent_clip);

    if( !host )
        return;
    cfg = UITree_ChatButton(tree, c);
    UITree_LayoutGetBounds(tree, c, &x, &y, &w, &h);

    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_CHAT_FILTER_MODE,
            .u.chat_filter.filter = (int)cfg->filter,
        };
        mode = UITree_Host(host, &req);
        if( mode < 0 || mode >= 4 )
            mode = 0;
    }

    if( cfg->label[0] )
    {
        struct UITreeEmitDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.kind = UITREE_EMIT_TEXT;
        desc.node_index = idx;
        desc.component_id = UITree_CompComponentId(tree, c);
        desc.x = x;
        desc.y = y + cfg->label_y;
        desc.w = w;
        desc.h = h;
        desc.font_id = cfg->font_id;
        desc.color = 0xFFFFFF;
        desc.text_center = cfg->center;
        desc.text_shadowed = cfg->shadowed;
        desc.text = cfg->label;
        desc.clip = *parent_clip;
        emit_buffer_append(out, &desc);
    }

    if( cfg->mode_label[mode][0] )
    {
        struct UITreeEmitDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.kind = UITREE_EMIT_TEXT;
        desc.node_index = idx;
        desc.component_id = UITree_CompComponentId(tree, c);
        desc.x = x;
        desc.y = y + cfg->mode_y;
        desc.w = w;
        desc.h = h;
        desc.font_id = cfg->font_id;
        desc.color = cfg->mode_color[mode];
        desc.text_center = cfg->center;
        desc.text_shadowed = cfg->shadowed;
        desc.text = cfg->mode_label[mode];
        desc.clip = *parent_clip;
        emit_buffer_append(out, &desc);
    }
}

/*
 * Expand TYPE_INV_TEXT into per-slot obj-name lines (reference drawInterface
 * TYPE_INV_TEXT: "name" or "name xN" for stacks, grid stride marginX+115 /
 * marginY+12, y is the text baseline).
 */
static void
emit_rs_inv_text_slots(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    int x,
    int y,
    int scroll_off_x,
    int scroll_off_y,
    struct UITreeEmitClip const* clip)
{
    int slot = 0;

    assert(c >= 0);
    assert(UITree_CompType(tree, c) == UIELEM_RS_INV_TEXT);
    if( !host || UITree_CompRsInvText(tree, c)->inv_source_id < 0 )
        return;

    for( int row = 0; row < UITree_CompRsInvText(tree, c)->rows; row++ )
    {
        for( int col = 0; col < UITree_CompRsInvText(tree, c)->cols; col++, slot++ )
        {
            struct UIInvSlotData data = { 0 };
            char name[64] = { 0 };
            int stackable = 0;
            struct UITreeEmitDesc desc;

            {
                struct UITreeHostRequest req = {
                    .kind = UITREE_HOST_GET_INV_SOURCE_SLOT,
                    .u.get_inv_source_slot.source_id = UITree_CompRsInvText(tree, c)->inv_source_id,
                    .u.get_inv_source_slot.slot = slot,
                    .u.get_inv_source_slot.out = &data,
                };
                if( !UITree_Host(host, &req) || data.obj_id < 0 )
                    continue;
            }
            {
                struct UITreeHostRequest req = {
                    .kind = UITREE_HOST_GET_OBJ_NAME,
                    .u.get_obj_name.obj_id = data.obj_id,
                    .u.get_obj_name.out = name,
                    .u.get_obj_name.cap = (int)sizeof(name),
                    .u.get_obj_name.out_stackable = &stackable,
                };
                if( !UITree_Host(host, &req) || !name[0] )
                    continue;
            }

            memset(&desc, 0, sizeof(desc));
            desc.kind = UITREE_EMIT_TEXT;
            desc.node_index = idx;
            desc.component_id = UITree_CompComponentId(tree, c);
            desc.x = x + col * (UITree_CompRsInvText(tree, c)->margin_x + 115) - scroll_off_x;
            /* Reference y is the baseline; our text box top sits one line up. */
            desc.y = y + row * (UITree_CompRsInvText(tree, c)->margin_y + 12) - 12 - scroll_off_y;
            desc.w = 115;
            desc.h = 14;
            desc.font_id = UITree_CompRsInvText(tree, c)->font_id;
            desc.color = UITree_CompRsInvText(tree, c)->color;
            desc.text_center = UITree_CompRsInvText(tree, c)->center;
            desc.text_shadowed = UITree_CompRsInvText(tree, c)->shadowed;
            {
                char composed[UITREE_EMIT_TEXT_FMT_MAX];
                if( stackable || data.obj_count != 1 )
                    snprintf(composed, sizeof(composed), "%s x%d", name, data.obj_count);
                else
                    snprintf(composed, sizeof(composed), "%s", name);
                emit_text_put(&out->text, &desc, composed);
            }
            desc.text = ""; /* the renderer draws the composed text when set */
            desc.clip = *clip;
            emit_buffer_append(out, &desc);
        }
    }
}

/*
 * Stack-count formatting, colour included.
 *
 * The band arithmetic is the 254 client's `invNumber` (Client.ts:10502) — raw
 * below 100K, "<n/1000>K" below 10M, "<n/1000000>M" above — and it did not
 * change. What this used to miss is that the modern client does not draw the
 * three bands in one colour: `Inv.formatObjAmount` (rt4 `Inv.java:264`) wraps
 * each band in its own tag,
 *
 *     < 100K   <col=ffff00>  yellow
 *     < 10M    <col=ffffff>  white
 *     >= 10M   <col=00ff80>  green
 *
 * and hands the tagged string to `font.renderLeft(s, 0, 9, 16776960, 1)` — the
 * yellow it passes is only the fallback for a string that carries no tag.
 * Emitting the tag rather than resolving the colour here is the same choice
 * REV230_UI_BLANK_PANELS §9 forced on `parawidth`: the renderer owns what a
 * `<col=…>` means, and a second implementation of that drifts. Both back ends
 * tokenise it (`font_draw_string_range`, `ToriDraw_FontVisitGlyphsStyled`) and
 * both draw the shadow pass in black regardless of the tag, matching the
 * reference's black-then-colour pair.
 */
static void
uitree_emit_inv_number(int amount, char* buf, size_t cap)
{
    if( amount < 100000 )
        snprintf(buf, cap, "<col=ffff00>%d</col>", amount);
    else if( amount < 10000000 )
        snprintf(buf, cap, "<col=ffffff>%dK</col>", amount / 1000);
    else
        snprintf(buf, cap, "<col=00ff80>%dM</col>", amount / 1000000);
}

/*
 * Is this node the item cell armed for "Use"?
 *
 * Two spellings, because a rev-230 cell is addressed the way the protocol
 * addresses it: `app_obj_cell_at` resolves a backpack cell to its static
 * PARENT's uid (149:0) plus the child's index, not to the runtime child's own
 * id — the same (container, sub) pair IF_BUTTON carries. So a cell matches
 * either directly (it IS the armed component) or as child `slot` of it. This
 * is the identical test the drag path in emit_walk_node makes, and testing
 * only the first form is why that one changed nothing on its first attempt.
 */
static int
uitree_emit_node_is_armed_cell(
    struct UITree const* tree,
    int c,
    int armed_component,
    int armed_slot)
{
    if( armed_component < 0 )
        return 0;
    if( UITree_CompComponentId(tree, c) == armed_component )
        return 1;
    if( !UITree_CompDynamic(tree, c) || UITree_CompDynamicChildIndex(tree, c) != armed_slot )
        return 0;
    if( UITree_CompParent(tree, c) < 0 || (uint32_t)UITree_CompParent(tree, c) >= tree->component_count )
        return 0;
    return UITree_CompComponentId(tree, UITree_CompParent(tree, c)) == armed_component;
}

/*
 * Swap a cell's icon for its white-outlined variant while it is armed for "Use".
 *
 * The rev-230 cell is a CS2 `cc_create`d type-5 graphic carrying the obj, drawn
 * by the generic path — and the generic path never asked. The swap existed only
 * in `emit_rs_inv_slots`, the TYPE_INV grid, which rev 230 does not have: the
 * same shape of bug as the missing stack counts (REV230_UI_BLANK_PANELS §4),
 * one draw feature implemented against the era's dead widget.
 *
 * Reference: the item sprite is baked with an outline *state* —
 * `Inv.renderObjectSprite` draws a value-1 edge at state >= 1 and a white ring
 * on top at state >= 2 (rt4 `Inv.java:231`) — and the IF3 draw asks for
 * `max(2, borderType)` on the selected cell against `borderType` on every other
 * (xrsps `widgets-gl.ts:4180`; the bank's own onload sets borderType 1 with
 * `cc_setoutline(1)`). Here the two states are two baked scene ids, so "raise
 * the state" is "ask the host for the other id"; the host answers > 0 for the
 * one armed (component, slot) and 0 for everything else, so nothing else can
 * light up.
 */
static void
emit_obj_selected_icon(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int c,
    struct UITreeEmitDesc* desc)
{
    int armed_component = -1;
    int armed_slot = -1;
    int obj_id = UITree_CompItemId(tree, c);
    int obj_count;
    int outline_scene;

    if( obj_id < 0 )
        return;
    assert(host);
    assert(desc);
    /* Same two kinds emit_obj_stack_count accepts: a node with a stale item_id
     * under a plain SETGRAPHIC sprite is not an item cell. */
    if( desc->kind != UITREE_EMIT_CC_OBJ &&
        !(desc->kind == UITREE_EMIT_SPRITE && UITree_CompItemSceneId(tree, c) > 0) )
        return;

    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_INV_SELECTION,
            .u.get_inv_selection.out_component_id = &armed_component,
            .u.get_inv_selection.out_slot = &armed_slot,
        };
        if( !UITree_Host(host, &req) )
            return;
    }
    if( !uitree_emit_node_is_armed_cell(tree, c, armed_component, armed_slot) )
        return;

    obj_count = UITree_CompItemCount(tree, c) > 0 ? UITree_CompItemCount(tree, c) : 1;
    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_INV_SELECT_ICON,
            .u.get_inv_select_icon.com_id = armed_component,
            .u.get_inv_select_icon.slot = armed_slot,
            .u.get_inv_select_icon.obj_id = obj_id,
            .u.get_inv_select_icon.count = obj_count,
        };
        outline_scene = UITree_Host(host, &req);
    }
    if( outline_scene <= 0 )
        return;
    desc->scene_id = outline_scene;
    desc->atlas_index = 0;
}

/*
 * The stack count over a single item widget.
 *
 * The TYPE_INV grid draws its own counts per slot (below), but rev 230 has no
 * TYPE_INV inventory: the gameframe's CS2 `cc_create`s one widget per slot and
 * hangs the obj on it with SETOBJECT, so the count has to be drawn here or
 * nowhere. It was nowhere — every stack in the backpack, the bank and the shop
 * drew its icon with no number on it.
 *
 * `icon` is the desc just appended for the item, so the number inherits every
 * offset the icon took (scroll, drag, ghosting) by construction. Same
 * conventions as the grid path: p11 with a drop shadow, colour from the tag
 * `uitree_emit_inv_number` writes, and the baseline at `iconY + 9`.
 *
 * That 9 is not a nudge, and the number has to be *inside* the icon's box for
 * the same reason the reference never has to think about it: over there the
 * count is rasterised INTO the 36x32 item sprite (`Inv.renderObjectSprite` ->
 * `font.renderLeft(text, 0, 9, …)`), so it is clipped by exactly whatever
 * clips the icon and by nothing else. Here it is a sibling draw sharing the
 * icon's clip rect, which is equivalent only while it stays inside the icon's
 * own rows. It did not: the y was written as `iconY + 9 - 12`, "one line above
 * the baseline", against a renderer whose box path puts the *glyph top* at the
 * box y — so the digits drew three rows above the icon, and every stack in the
 * bank's top row lost its top third to the scroll viewport's clip. Asking for
 * baseline semantics (`text_baseline`) states the reference's number directly
 * and takes the ascent guess out of it.
 */
static void
emit_obj_stack_count(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    struct UITreeEmitDesc const* icon,
    struct UITreeEmitClip const* parent_clip)
{
    int obj_id = UITree_CompItemId(tree, c);
    int obj_count;
    int font_id;
    int stackable = 0;
    char namebuf[4] = { 0 };
    struct UITreeEmitDesc count_desc;

    if( !host || obj_id < 0 )
        return;
    /* Only the two kinds that actually carry an obj icon; a plain SETGRAPHIC
     * sprite that happens to sit on a node with a stale item_id must not
     * sprout a number. */
    if( icon->kind != UITREE_EMIT_CC_OBJ &&
        !(icon->kind == UITREE_EMIT_SPRITE && UITree_CompItemSceneId(tree, c) > 0) )
        return;
    /* Two "never a number" signals: the _NONUM opcode variant (mode 2), and a
     * negative count on any variant — cc_setobject($obj, -1) is how the spell
     * tooltip asks for a bare rune icon (the script draws its own have/need
     * text beside it). Reference: the item-sprite cache key forces the no-num
     * mode whenever qty == -1. Zero is NOT one of these signals — an
     * out-of-stock shop slot legitimately carries item_id >= 0 with count 0
     * and must print "0", so it falls through to the normal draw below rather
     * than being floored to 1 (that floor used to run unconditionally here
     * and made every 0-stock shop line read "1"). */
    if( UITree_CompItemNumMode(tree, c) == 2 || UITree_CompItemCount(tree, c) < 0 )
        return;
    obj_count = UITree_CompItemCount(tree, c);

    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_INV_COUNT_FONT };
        font_id = UITree_Host(host, &req);
    }
    if( font_id < 0 )
        return;
    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_OBJ_NAME,
            .u.get_obj_name.obj_id = obj_id,
            .u.get_obj_name.out = namebuf,
            .u.get_obj_name.cap = (int)sizeof(namebuf),
            .u.get_obj_name.out_stackable = &stackable,
        };
        UITree_Host(host, &req);
    }
    /*
     * A bank placeholder is NOT an exception. `bankmain_drawitem` (clientscript
     * 278) draws one with the plain opcode at a count of zero, and the
     * reference rasteriser (osrs239 deob Statics.method6735) has no placeholder
     * test on its number: the plain mode turns into "always" for any qty != 1,
     * so a placeholder wears a yellow "0" exactly as an out-of-stock shop line
     * does. The dimming comes from the placeholder obj's own sprite, not
     * from hiding the count.
     */
    /* _ALWAYS_NUM (mode 1) numbers even a lone unstackable; the plain opcode
     * numbers stacks only. */
    if( UITree_CompItemNumMode(tree, c) != 1 && !stackable && obj_count == 1 )
        return;

    memset(&count_desc, 0, sizeof(count_desc));
    count_desc.kind = UITREE_EMIT_TEXT;
    count_desc.node_index = idx;
    count_desc.component_id = UITree_CompComponentId(tree, c);
    count_desc.x = icon->x;
    count_desc.y = icon->y + 9;
    count_desc.text_baseline = 1;
    count_desc.w = icon->w > 0 ? icon->w : 36;
    count_desc.h = 14;
    count_desc.font_id = font_id;
    /* Fallback only: every string uitree_emit_inv_number writes carries its own
     * <col=…>. Same value the reference passes (16776960). */
    count_desc.color = 0xFFFF00;
    count_desc.text_shadowed = 1;
    count_desc.trans = icon->trans;
    {
        char composed[UITREE_EMIT_TEXT_FMT_MAX];
        uitree_emit_inv_number(obj_count, composed, sizeof(composed));
        emit_text_put(&out->text, &count_desc, composed);
    }
    count_desc.text = "";
    count_desc.scroll_off_x = icon->scroll_off_x;
    count_desc.scroll_off_y = icon->scroll_off_y;
    count_desc.clip = *parent_clip;
    emit_buffer_append(out, &count_desc);
}

/** Expand TYPE_INV grid into per-slot sprites via host GET_INV_SOURCE_SLOT. */
static void
emit_rs_inv_slots(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int c,
    int32_t idx,
    int x,
    int y,
    int scroll_off_x,
    int scroll_off_y,
    int in_drag,
    int drag_dx,
    int drag_dy,
    int in_deferred,
    struct UITreeEmitClip const* parent_clip)
{
    struct UITreeInvGridLayout layout;
    int slot_limit;
    int slot;
    int slot_drag_source = -1;
    int slot_drag_slot = -1;
    int slot_drag_dx = 0;
    int slot_drag_dy = 0;
    int count_font_id = -1;

    assert(c >= 0);
    assert(UITree_CompType(tree, c) == UIELEM_RS_INV);
    assert(out && parent_clip);

    if( host )
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_INV_COUNT_FONT };
        count_font_id = UITree_Host(host, &req);
    }

    layout.cols = UITree_CompRsInv(tree, c)->cols;
    layout.rows = UITree_CompRsInv(tree, c)->rows;
    layout.margin_x = UITree_CompRsInv(tree, c)->margin_x;
    layout.margin_y = UITree_CompRsInv(tree, c)->margin_y;
    layout.offset_x = UITree_InvSlots(tree, c)->offset_x;
    layout.offset_y = UITree_InvSlots(tree, c)->offset_y;
    slot_limit = UITree_InvViewGridSlotLimit(&layout);

    /* Armed slot press/drag (reference TYPE_INV draw: only the objDragSlot
     * icon renders at the mouse delta with trans 128; the host has already
     * applied the +-5px deadzone and the 5-cycle gate to dx/dy). */
    if( host )
    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_INV_DRAG,
            .u.get_inv_drag.out_source_id = &slot_drag_source,
            .u.get_inv_drag.out_slot = &slot_drag_slot,
            .u.get_inv_drag.out_dx = &slot_drag_dx,
            .u.get_inv_drag.out_dy = &slot_drag_dy,
        };
        if( !UITree_Host(host, &req) )
            slot_drag_slot = -1;
    }

    for( slot = 0; slot < slot_limit; slot++ )
    {
        struct UIInvSlotData slot_data;
        struct UITreeEmitDesc desc;
        int slot_x = 0;
        int slot_y = 0;
        int slot_w = 0;
        int slot_h = 0;
        int scene_id = -1;
        int atlas_index = 0;
        int obj_id = UITREE_NO_OBJ;
        int obj_count = 0;

        UITree_InvViewGridRect(x, y, &layout, slot, &slot_x, &slot_y, &slot_w, &slot_h);

        memset(&slot_data, 0, sizeof(slot_data));
        {
            struct UITreeHostRequest req = {
                .kind = UITREE_HOST_GET_INV_SOURCE_SLOT,
                .u.get_inv_source_slot.source_id = UITree_CompRsInv(tree, c)->inv_source_id,
                .u.get_inv_source_slot.slot = slot,
                .u.get_inv_source_slot.out = &slot_data,
            };
            if( UITree_Host(host, &req) )
            {
                obj_id = slot_data.obj_id;
                obj_count = slot_data.obj_count;
                scene_id = slot_data.scene_id;
                atlas_index = slot_data.atlas_index;
            }
        }

        /* scene_id > 0, not >= 0: the bridge allocates icon scene ids from 1
         * up and answers -1 when it cannot build one, so 0 is not an icon — it
         * is a slot whose icon reference was never set. Drawing it emitted an
         * empty sprite and then the stack count on top, which reads as a
         * floating number with no item under it. obj_id >= 0, though: obj 0
         * is a real item (Dwarf remains); an empty slot is -1. */
        if( obj_id >= 0 && scene_id > 0 )
        {
            /* Selected for "Use" (reference outline = 0xFFFFFF): swap the plain
             * icon for the white-outlined variant. The host answers >0 only for
             * the one armed (component, slot); every other slot keeps its icon. */
            if( host )
            {
                struct UITreeHostRequest sel_req = {
                    .kind = UITREE_HOST_GET_INV_SELECT_ICON,
                    .u.get_inv_select_icon.com_id = UITree_CompComponentId(tree, c),
                    .u.get_inv_select_icon.slot = slot,
                    .u.get_inv_select_icon.obj_id = obj_id,
                    .u.get_inv_select_icon.count = obj_count,
                };
                int outline_scene = UITree_Host(host, &sel_req);
                if( outline_scene > 0 )
                {
                    scene_id = outline_scene;
                    atlas_index = 0;
                }
            }
        }
        else if( slot < UI_INV_SLOT_OFFSET_MAX )
        {
            int bg_scene = UITree_InvSlots(tree, c)->bg_scene_id[slot];
            int bg_atlas = UITree_InvSlots(tree, c)->bg_atlas_index[slot];
            if( bg_scene < 0 )
                continue;
            scene_id = bg_scene;
            atlas_index = bg_atlas;
            obj_id = UITREE_NO_OBJ;
            obj_count = 0;
        }
        else
        {
            continue;
        }

        memset(&desc, 0, sizeof(desc));
        desc.kind = UITREE_EMIT_SPRITE;
        desc.node_index = idx;
        desc.component_id = UITree_CompComponentId(tree, c);
        desc.x = slot_x;
        desc.y = slot_y;
        desc.w = slot_w;
        desc.h = slot_h;
        desc.scene_id = scene_id;
        desc.atlas_index = atlas_index;
        desc.obj_id = obj_id;
        desc.obj_count = obj_count;
        desc.inv_source_id = UITree_CompRsInv(tree, c)->inv_source_id;
        desc.inv_slot = slot;
        desc.if3 = 0;

        desc.x -= scroll_off_x;
        desc.y -= scroll_off_y;
        if( in_drag )
        {
            desc.x += drag_dx;
            desc.y += drag_dy;
        }
        /* Armed slot: this one icon follows the mouse semi-transparently
         * (reference transPlotSprite(slotX+dx, slotY+dy, 128)); every other
         * slot stays put. Background fallbacks (UITREE_NO_OBJ) are never armed. */
        if( obj_id >= 0 && slot == slot_drag_slot &&
            slot_drag_source == UITree_CompRsInv(tree, c)->inv_source_id )
        {
            desc.x += slot_drag_dx;
            desc.y += slot_drag_dy;
            desc.trans = 128;
        }
        if( in_deferred )
        {
            if( UITree_CompDragVisualTrans(tree, c) >= 0 )
                desc.trans = UITree_CompDragVisualTrans(tree, c);
            else if( desc.trans < 128 )
                desc.trans = 128;
        }
        desc.scroll_off_x = scroll_off_x;
        desc.scroll_off_y = scroll_off_y;
        desc.clip = *parent_clip;
        emit_buffer_append(out, &desc);

        /* Stack count (reference: p11 with a black drop shadow, baseline at
         * (slotX+dx, slotY+9), drawn when the icon is stackable (owi==33) or
         * the count isn't 1). desc.x/y already carry every offset the icon
         * got — scroll, whole-node drag, armed-slot drag — so the number
         * rides along. Shadow is the font's +1/+1 pass (identical to the
         * reference's black-then-colour pair). Baseline semantics and the
         * per-band colour tag are shared with the CS2 item path above; see
         * emit_obj_stack_count for why neither is a box measurement. */
        if( obj_id >= 0 && count_font_id >= 0 )
        {
            int stackable = 0;
            char namebuf[4] = { 0 };
            struct UITreeHostRequest req = {
                .kind = UITREE_HOST_GET_OBJ_NAME,
                .u.get_obj_name.obj_id = obj_id,
                .u.get_obj_name.out = namebuf,
                .u.get_obj_name.cap = (int)sizeof(namebuf),
                .u.get_obj_name.out_stackable = &stackable,
            };
            UITree_Host(host, &req);
            if( stackable || obj_count != 1 )
            {
                struct UITreeEmitDesc count_desc;
                memset(&count_desc, 0, sizeof(count_desc));
                count_desc.kind = UITREE_EMIT_TEXT;
                count_desc.node_index = idx;
                count_desc.component_id = UITree_CompComponentId(tree, c);
                count_desc.x = desc.x;
                count_desc.y = desc.y + 9;
                count_desc.text_baseline = 1;
                count_desc.w = slot_w;
                count_desc.h = 14;
                count_desc.font_id = count_font_id;
                count_desc.color = 0xFFFF00; /* fallback; the string is tagged */
                count_desc.text_shadowed = 1;
                {
                    char composed[UITREE_EMIT_TEXT_FMT_MAX];
                    uitree_emit_inv_number(obj_count, composed, sizeof(composed));
                    emit_text_put(&out->text, &count_desc, composed);
                }
                count_desc.text = "";
                count_desc.scroll_off_x = scroll_off_x;
                count_desc.scroll_off_y = scroll_off_y;
                count_desc.clip = *parent_clip;
                emit_buffer_append(out, &count_desc);
            }
        }
    }
}

/*
 * The slot the next desc is written into, in place: cmds[count], with room
 * guaranteed for it and for UITREE_EMIT_HELD_DRAG_MAX more, so a desc that has
 * just been committed survives the stack-count append its cell makes. Nothing
 * is published until emit_buffer_commit. Filling a stack desc and copying it
 * in moved every drawn desc (732 bytes) once more per frame -- ~110 KB of the
 * Moto X's kind-12 frame.
 */
static struct UITreeEmitDesc*
emit_buffer_reserve(struct UITreeEmitBuffer* buf)
{
    assert(buf);
    if( buf->count + 1 + UITREE_EMIT_HELD_DRAG_MAX > buf->cap )
    {
        int n = buf->cap == 0 ? 64 : buf->cap * 2;
        struct UITreeEmitDesc* grown =
            ToriMem_Realloc(ToriMem_Ui(), buf->cmds, (size_t)n * sizeof(struct UITreeEmitDesc));
        assert(grown);
        buf->cmds = grown;
        buf->cap = n;
    }
    return &buf->cmds[buf->count];
}

/* Publish the reserved slot. */
static void
emit_buffer_commit(struct UITreeEmitBuffer* buf)
{
    struct UITreeEmitDesc* d;
    assert(buf);
    assert(buf->count < buf->cap);
    d = &buf->cmds[buf->count];
    if( !d->frame_owner_plus_one && d->node_index >= 0 )
        d->frame_owner_plus_one = d->node_index + 1;
    buf->count++;
}

static void
emit_buffer_append(
    struct UITreeEmitBuffer* buf,
    struct UITreeEmitDesc const* desc)
{
    assert(buf);
    assert(desc);
    *emit_buffer_reserve(buf) = *desc;
    emit_buffer_commit(buf);
}

/* UITree_EmitFill straight into the list's next slot. False: nothing to draw,
 * and the slot stays unpublished. */
static bool
emit_fill_reserved(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int c,
    int32_t idx,
    int hovered_component_id,
    struct UITreeEmitBuffer* out,
    struct UITreeEmitDesc** desc_out)
{
    assert(desc_out);
    *desc_out = emit_buffer_reserve(out);
    return UITree_EmitFill(tree, host, c, idx, hovered_component_id, &out->text, *desc_out);
}

static int
clip_intersect(
    struct UITreeEmitClip* dst,
    struct UITreeEmitClip const* a,
    int x,
    int y,
    int w,
    int h)
{
    int x0 = a->x;
    int y0 = a->y;
    int x1 = a->x + a->w;
    int y1 = a->y + a->h;
    int bx0 = x;
    int by0 = y;
    int bx1 = x + w;
    int by1 = y + h;
    if( bx0 > x0 )
        x0 = bx0;
    if( by0 > y0 )
        y0 = by0;
    if( bx1 < x1 )
        x1 = bx1;
    if( by1 < y1 )
        y1 = by1;
    if( x0 >= x1 || y0 >= y1 )
    {
        dst->x = dst->y = dst->w = dst->h = 0;
        return 0;
    }
    dst->x = x0;
    dst->y = y0;
    dst->w = x1 - x0;
    dst->h = y1 - y0;
    return 1;
}

static void
emit_append_layer_scrollbars(
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    struct UITree const* tree,
    int layer,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip,
    int x,
    int y,
    int w,
    int h)
{
    int sb_scene;
    int vscroll;
    int hscroll;
    struct UITreeEmitDesc desc;
    struct UITreeEmitClip bar_clip;

    assert(layer >= 0);
    assert(out);
    assert(parent_clip);
    assert(UITree_CompType(tree, layer) == UIELEM_RS_LAYER);
    assert(!UITree_CompIf3(tree, layer));

    sb_scene = host_scrollbar_scene(host);
    vscroll = UITree_ScrollLayerNeedsVertical(tree, layer);
    hscroll = UITree_ScrollLayerNeedsHorizontal(tree, layer);

    if( vscroll )
    {
        int bar_h = hscroll ? h - UITREE_SCROLLBAR_THICKNESS : h;
        fill_scrollbar_v(tree, layer, idx, x, y, w, h, sb_scene, &desc);
        if( clip_intersect(
                &bar_clip, parent_clip, x + w, y, UITREE_SCROLLBAR_THICKNESS, bar_h) )
        {
            desc.clip = bar_clip;
            emit_buffer_append(out, &desc);
        }
    }
    if( hscroll )
    {
        int bar_w = vscroll ? w - UITREE_SCROLLBAR_THICKNESS : w;
        fill_scrollbar_h(tree, layer, idx, x, y, w, h, sb_scene, &desc);
        if( clip_intersect(
                &bar_clip,
                parent_clip,
                x,
                y + h - UITREE_SCROLLBAR_THICKNESS,
                bar_w,
                UITREE_SCROLLBAR_THICKNESS) )
        {
            desc.clip = bar_clip;
            emit_buffer_append(out, &desc);
        }
    }
}

static int
child_is_interface_parent_mount(
    struct UITree const* tree,
    int container_uid,
    int child)
{
    return UITree_ChildMountType(tree, container_uid, child) >= 0;
}

/*
 * The armed item cell is drawn after its whole interface group, not in tree
 * order.
 *
 * Reference: rev 239 class163.method5467 skips the clicked (dragged) widget
 * when it reaches it -- it saves the sibling array and the parent's offset in
 * field2388/2389/2390 and `continue`s -- and method5464/method5478, once the
 * group's whole tree has drawn, walk that array again with the sentinel
 * -1412584499, which draws only the clicked widget, at alpha 128, under the
 * clip the GROUP was drawn under (their var2..var5), not its own layer's.
 *
 * Drawn in place, a bank item dragged up to make a new tab went under the tab
 * strip (a later sibling of the items layer) and was cut off at the items
 * layer's top edge.
 *
 * The descs [from, out->count) are the cell's; they leave the list here.
 */
static void
emit_hold_armed_cell(struct UITreeEmitBuffer* out, int from)
{
    int const n = out->count - from;

    assert(from >= 0);
    assert(from <= out->count);
    /* One cell is armed at a time, and a cell is reached once per walk. */
    assert(out->held_drag_count == 0);
    assert(n <= UITREE_EMIT_HELD_DRAG_MAX);
    memcpy(out->held_drag, &out->cmds[from], (size_t)n * sizeof(*out->cmds));
    out->held_drag_count = n;
    out->count = from;
}

static void
emit_flush_held_drag(struct UITreeEmitBuffer* out, struct UITreeEmitClip const* group_clip)
{
    for( int i = 0; i < out->held_drag_count; i++ )
    {
        struct UITreeEmitDesc desc = out->held_drag[i];
        desc.clip = *group_clip;
        emit_buffer_append(out, &desc);
    }
    out->held_drag_count = 0;
}

/* An interface group's root: a tree root, or a pack root mounted under an
 * InterfaceParent container (the reference's method5478 call). */
static int
emit_node_is_group_root(struct UITree const* tree, int c)
{
    if( UITree_CompParent(tree, c) < 0 || (uint32_t)UITree_CompParent(tree, c) >= tree->component_count )
        return 1;
    return child_is_interface_parent_mount(tree, UITree_CompComponentId(tree, UITree_CompParent(tree, c)), c);
}

/* TORIRS_MODEL_CLIP_DEBUG, read once -- it sits on a per-model-desc path in
 * the emit walk, where a getenv() per frame per model is a linear scan of the
 * environment block to decide not to print. */
static int
model_clip_debug_armed(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = ToriTelemetry_DebugEnv("TORIRS_MODEL_CLIP_DEBUG") ? 1 : 0;
    return armed;
}

static void
emit_walk_node(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    int32_t idx,
    struct UITreeEmitClip const* parent_clip,
    struct UITreeEmitClip const* surface_clip,
    int scroll_off_x,
    int scroll_off_y,
    int hovered_component_id,
    int drag_pass,
    int in_drag,
    int drag_dx,
    int drag_dy,
    int in_deferred,
    int32_t verified_parent)
{
    int c;
    struct UITreeEmitDesc* desc;
    struct UITreeEmitClip layer_clip;
    struct UITreeEmitClip layer_surface;
    struct UITreeEmitClip const* child_clip;
    struct UITreeEmitClip const* child_surface;
    int x = 0, y = 0, w = 0, h = 0;
    int32_t child;
    int if1_bar;
    int scroll_layer;
    int child_scroll_x;
    int child_scroll_y;
    int held_drag = 0;
    int const held_at_entry = out->held_drag_count;

    assert(tree);
    assert(out);
    assert(parent_clip);
    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return;

    c = idx;
    /*
     * Native visibility is this node's own state AND every ancestor's. A node
     * entered from its own parent (`verified_parent`, which this walk has just
     * found visible under the same hover id) needs only its own half --
     * UITree_NodeNativeVisible would re-walk the chain to the root, one host
     * request per ancestor, for every node of every frame (O(n x depth): 5%
     * of the Moto X's frame thread in Varrock, with component_native_
     * availability, 2026-12-03). A root, or a node reached any other way,
     * still asks the whole chain.
     */
    if( verified_parent >= 0 && UITree_CompParent(tree, c) == verified_parent )
    {
        if( !UITree_NodeNativeGate(tree, c, hovered_component_id, host).visible )
            return;
    }
    else if( !UITree_NodeNativeVisible(tree, host, idx, hovered_component_id) )
        return;

    /*
     * Native/script hiding outranks anchored art: an anchor is local to a
     * target that is actually present in this frame, not a way to resurrect a
     * collapsed tab or a surface the screen has no room for. Screen and
     * projection hiding prune the subtree the same way: they say the surface
     * itself is gone.
     */
    if( UITree_CompScreenHidden(tree, c) || (UITree_CompProjectionHidden(tree, c) || UITree_CompWidgetHidden(tree, c)) )
    {
        return;
    }
    /* Hide-gated layers stay invisible unless their component_id is hovered. */
    if( !UITree_ComponentVisibleById(tree, c, hovered_component_id) )
    {
        return;
    }

    /* After the own-hide reject, not before: a self-hidden node contributes
     * nothing to the list, so marks on it are worth filtering, and that is
     * where two thirds of this client's per-frame UI damage lands (closed
     * interfaces still ticking their 3D models). Safe only because every write
     * to a `hide` bit bumps dirty_gen unconditionally rather than through the
     * filtered MarkNodeDirty path — see UITree_SetHide. */
    if( (uint32_t)idx < tree->emit_visited_cap )
        tree->emit_visited[idx] = tree->emit_epoch;

    /* Inactive sidebar tabs prune their whole mounted subtree (same gate as
     * UITree_ComponentVisibleHost; ShouldEmit only skips the container's own
     * draw, not its children). */
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_SIDEBAR && host )
    {
        struct UITreeHostRequest tab_req = { .kind = UITREE_HOST_GET_SELECTED_TAB };
        if( UITree_Host(host, &tab_req) != UITree_CompSidebar(tree, c)->tabno )
        {
            return;
        }
    }

    UITree_LayoutGetBounds(tree, c, &x, &y, &w, &h);

    /* Structural collapse is decided before drag: a zero-sized clipping
     * layer never enters the deferred-drag machinery. */
    if( UITree_LayerCullsChildren(tree, c, w, h) )
    {
        return;
    }

    /* A drag source begins a screen-space translation that carries to its whole
     * subtree, so a composite widget (e.g. a scrollbar thumb built from cap +
     * middle sprites) moves as one unit rather than only its own drawn content.
     * drag_visual_x/y are screen coords (mouse - pickup), so the delta is taken
     * against this node's pre-drag screen position (abs - scroll offset). */
    if( UITree_CompDragActive(tree, c) )
    {
        drag_dx = UITree_CompDragVisualX(tree, c) - (x - scroll_off_x);
        drag_dy = UITree_CompDragVisualY(tree, c) - (y - scroll_off_y);
        in_drag = 1;
        /* Picked-up drags (behavior != 1) defer the whole subtree to the top
         * drag pass; scrollbar-style drags (behavior 1) stay in place. */
        in_deferred = (UITree_CompDragBehavior(tree, c) != 1);
    }

    if( in_deferred )
    {
        /* A deferred drag subtree draws only on the drag pass. */
        if( !drag_pass )
        {
            return;
        }
    }
    else if( drag_pass )
    {
        /* On the drag pass, non-deferred nodes only descend to reach any
         * deferred drag source deeper in the tree; they do not draw here.
         * Same mount-last sweep as the draw path so both agree on order. */
        int const has_mounts = UITree_ContainerHasMounts(tree, UITree_CompComponentId(tree, c));
        /* Children through the reachable-children sidecar: the hidden ones are
     * never entered. Re-read per step; a host callback can append. */
    { int32_t vis_count; (void)UITree_VisibleChildren(tree, idx, &vis_count); }
        for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
        {
            for( int32_t vi = 0; vi < UITree_CompVisibleChildCount(tree, idx); vi++ )
            {
                child = UITree_CompVisibleChildren(tree, idx)[vi];
                if( has_mounts &&
                    child_is_interface_parent_mount(
                        tree, UITree_CompComponentId(tree, c), child) != mount_sweep )
                    continue;
                emit_walk_node(
                    tree,
                    host,
                    out,
                    child,
                    parent_clip,
                    surface_clip,
                    scroll_off_x,
                    scroll_off_y,
                    hovered_component_id,
                    drag_pass,
                    in_drag,
                    drag_dx,
                    drag_dy,
                    in_deferred,
                    idx);
            }
        }
        return;
    }

    scroll_layer = layer_needs_scroll_offset(tree, c);
    if1_bar = layer_is_if1_scrollbar(tree, c);

    child_scroll_x = scroll_off_x;
    child_scroll_y = scroll_off_y;
    if( scroll_layer )
    {
        int clamped_x;
        int clamped_y;
        UITree_ScrollGetClamped(tree, c, &clamped_x, &clamped_y);
        if( UITree_ScrollLayerNeedsHorizontal(tree, c) )
            child_scroll_x += clamped_x;
        if( UITree_ScrollLayerNeedsVertical(tree, c) )
            child_scroll_y += clamped_y;
    }

    child_clip = parent_clip;
    child_surface = surface_clip;
    {
        /* Shared interface layer child-clip rule (UITree_LayerChildClip): own
         * bounds ∩ the clip this node was drawn under (OldSchool) or ∩ the
         * enclosing surface (2004) — same helper the hit/hover/drop walks use,
         * so drawn pixels and hitboxes agree. UITreeEmitClip and
         * UITreeScrollClip are the same rect; convert at this one seam. */
        int clip_x = x - scroll_off_x + (in_drag ? drag_dx : 0);
        int clip_y = y - scroll_off_y + (in_drag ? drag_dy : 0);
        struct UITreeScrollClip surf = { surface_clip->x, surface_clip->y, surface_clip->w,
                                         surface_clip->h };
        struct UITreeScrollClip encl = { parent_clip->x, parent_clip->y, parent_clip->w,
                                         parent_clip->h };
        struct UITreeScrollClip cc, cs;
        enum UITreeChildClip const rule =
            UITree_LayerChildClip(tree, c, &encl, &surf, clip_x, clip_y, w, h, &cc, &cs);
        /* Wholly outside the clip it was drawn under: its children are clipped
         * away entirely. Returning here also skips this node's own draw, which
         * draws nothing either -- it would be clipped by that same clip. */
        if( rule == UITREE_CHILD_CLIP_EMPTY )
        {
            return;
        }
        if( rule == UITREE_CHILD_CLIP_SET )
        {
            layer_clip = (struct UITreeEmitClip){ cc.clip_x, cc.clip_y, cc.clip_w, cc.clip_h };
            layer_surface = (struct UITreeEmitClip){ cs.clip_x, cs.clip_y, cs.clip_w, cs.clip_h };
            child_clip = &layer_clip;
            child_surface = &layer_surface;
        }
        /*
         * The entity overlay clips its CHILDREN to the world rect, and only
         * them.
         *
         * Its children are the scripted entity overlays
         * (game/rs_entity_overlay.h) -- world content, which the reference
         * draws inside the scene pass under the same clip the health bars get.
         * A 60x60 marker on a loc at the edge of the viewport paints over the
         * inventory without this.
         *
         * It is NOT in UITree_ComponentClipsChildren, because that predicate
         * carries a second meaning this node cannot accept: a clipping layer
         * with a degenerate box prunes its whole subtree AND skips its own
         * draw (UITree_LayerCullsChildren). This node's own content is the
         * host's health bars and hitsplats, which carry their own clip and
         * must still draw on a tree whose App never wrote a world rect here.
         */
        if( UITree_CompType(tree, c) == UIELEM_BUILTIN_ENTITY_OVERLAY && w > 0 && h > 0 )
        {
            struct UITreeScrollClip cc2 = surf;
            UITree_ScrollIntersectClip(&cc2, clip_x, clip_y, w, h);
            layer_clip = (struct UITreeEmitClip){ cc2.clip_x, cc2.clip_y, cc2.clip_w, cc2.clip_h };
            child_clip = &layer_clip;
            child_surface = &layer_clip;
        }
    }

    if( !if1_bar && UITree_CompType(tree, c) == UIELEM_RS_INV )
    {
        emit_rs_inv_slots(
            host,
            out,
            tree, c,
            idx,
            x,
            y,
            scroll_off_x,
            scroll_off_y,
            in_drag,
            drag_dx,
            drag_dy,
            in_deferred,
            parent_clip);
    }
    else if( !if1_bar &&
             UITree_CompType(tree, c) == UIELEM_BUILTIN_MINIMENU )
    {
        /* Screen-anchored popup chrome: multi-desc expansion, never scrolled
         * or dragged (same shape as the RS_INV slot expansion above). */
        emit_minimenu(host, out, tree, c, idx, parent_clip);
    }
    else if( !if1_bar &&
             UITree_CompType(tree, c) == UIELEM_BUILTIN_HOVERTEXT )
    {
        emit_hovertext(host, out, tree, c, idx, parent_clip);
    }
    else if( !if1_bar &&
             UITree_CompType(tree, c) == UIELEM_BUILTIN_CHAT_BUTTON )
    {
        /* Fixed chrome: multi-desc expansion, never scrolled or dragged. */
        emit_chat_button(host, out, tree, c, idx, parent_clip);
    }
    else if( !if1_bar &&
             UITree_CompType(tree, c) == UIELEM_BUILTIN_CHAT )
    {
        emit_chat(host, out, tree, c, idx, parent_clip);
    }
    else if( !if1_bar &&
             UITree_CompType(tree, c) == UIELEM_RS_INV_TEXT )
    {
        emit_rs_inv_text_slots(
            host, out, tree, c, idx, x, y, scroll_off_x, scroll_off_y, parent_clip);
    }
    else if( !if1_bar &&
             emit_fill_reserved(tree, host, c, idx, hovered_component_id, out, &desc) )
    {
        /* World/minimap/compass are screen-anchored chrome: they still emit,
         * but never take the scroll/drag translation. */
        if( desc->kind != UITREE_EMIT_WORLD && desc->kind != UITREE_EMIT_MINIMAP &&
            desc->kind != UITREE_EMIT_COMPASS )
        {
            desc->x -= scroll_off_x;
            desc->y -= scroll_off_y;
            if( in_drag )
            {
                /* Shift the whole picked-up subtree by the drag delta. */
                desc->x += drag_dx;
                desc->y += drag_dy;
            }
            /*
             * A dragged CS2 item cell follows the mouse at trans 128, the same
             * way an armed TYPE_INV grid slot does.
             *
             * The grid path (emit_rs_inv_slots) has done this for a long time
             * and this one had not, so at rev 230 — where the backpack is
             * `cc_create`d cells and there is no grid node at all — a drag
             * showed nothing at all until the release, and then the item
             * appeared in its new slot. That is the whole of "drag and drop
             * just snaps to the destination and doesn't render the dimmed
             * object": the *machine* was working (the swap is correct, the
             * deadzone and dead-time are applied, the packet goes out), only
             * its feedback was missing.
             *
             * Matched on component id ALONE — not on the draw kind. A rev-230
             * item cell emits as an ordinary SPRITE (the obj icon is baked into
             * a scene atlas), not as UITREE_EMIT_CC_OBJ, so gating on the kind
             * looks right and matches nothing. What makes a node the dragged
             * one is that the drag machine armed it, which is a question about
             * identity and not about how it draws.
             */
            if( host && UITree_CompComponentId(tree, c) >= 0 )
            {
                int armed_component = -1;
                int armed_slot = -1;
                int armed_dx = 0;
                int armed_dy = 0;
                struct UITreeHostRequest drag_req = {
                    .kind = UITREE_HOST_GET_INV_DRAG,
                    .u.get_inv_drag.out_slot = &armed_slot,
                    .u.get_inv_drag.out_dx = &armed_dx,
                    .u.get_inv_drag.out_dy = &armed_dy,
                    .u.get_inv_drag.out_component_id = &armed_component,
                };

                if( UITree_Host(host, &drag_req) && armed_component >= 0 )
                {
                    /*
                     * The armed cell is named the way every dynamic child is
                     * named: (container, index within it). `app_obj_cell_at`
                     * resolves a rev-230 backpack cell to `149:0` plus a slot,
                     * not to the cell's own runtime component id — the same
                     * (container, sub) addressing IF_BUTTON uses.
                     *
                     * Both forms are accepted because both exist: a cell that
                     * IS its own component matches directly, and one that is a
                     * child of the armed container matches on its index. Testing
                     * only the first is why the first version of this changed
                     * nothing at all.
                     */
                    int is_armed = armed_component == UITree_CompComponentId(tree, c);

                    if( !is_armed && UITree_CompDynamic(tree, c) && UITree_CompDynamicChildIndex(tree, c) == armed_slot &&
                        UITree_CompParent(tree, c) >= 0 && (uint32_t)UITree_CompParent(tree, c) < tree->component_count )
                        is_armed = UITree_CompComponentId(tree, UITree_CompParent(tree, c)) == armed_component;

                    if( is_armed )
                    {
                        desc->x += armed_dx;
                        desc->y += armed_dy;
                        desc->trans = 128;
                        held_drag = 1;
                    }
                }
            }
            if( in_deferred )
            {
                /* Ghost the picked-up widget (source uses its own trans;
                 * children fall back to a translucent default). */
                if( UITree_CompDragVisualTrans(tree, c) >= 0 )
                    desc->trans = UITree_CompDragVisualTrans(tree, c);
                else if( desc->trans < 128 )
                    desc->trans = 128;
            }

        }
        desc->scroll_off_x = scroll_off_x;
        desc->scroll_off_y = scroll_off_y;
        if( desc->kind == UITREE_EMIT_ENTITY_OVERLAY )
        {
            /* EmitFill already put the world viewport box (reported by the
             * host) in desc->clip. Intersect it with the enclosing clip instead
             * of clobbering it, so overhead chat, prayer/skull headicons,
             * health bars and hitsplats stay inside the scene viewport and
             * never paint over the sidebar or chatbox — the overlay node is a
             * late root sibling, so *parent_clip is the whole canvas (reference
             * drawEntities runs inside the scene pass, clipped to the game
             * viewport). */
            struct UITreeEmitClip world_box = desc->clip;
            if( desc->entity_overlay_source != UITREE_EMIT_OVERLAY_NONE )
                out->volatile_overlay_enclosing_clip[desc->entity_overlay_source] = *parent_clip;
            clip_intersect(
                &desc->clip, parent_clip, world_box.x, world_box.y, world_box.w, world_box.h);
        }
        else
        {
            desc->clip = *parent_clip;
        }
        /* TORIRS_MODEL_CLIP_DEBUG: model widget box vs. the clip it will be
         * scissored to — the model overflows its box and is only bounded by
         * this clip (the enclosing interface layer ∩ surface). A clip narrower
         * than the widget's own right edge is what crops a chathead. The pose
         * is printed too: a pose that never landed draws at the .if's own
         * zoom with no pitch or offset, which reads as "drawn too high". */
        if( desc->kind == UITREE_EMIT_MODEL && model_clip_debug_armed() )
            TORIRS_LOG("model com=0x%08x box=%d,%d %dx%d (right=%d) clip=%d,%d %dx%d (right=%d) "
                       "model=%d zoom=%d xan=%d yan=%d zan=%d off=%d,%d obj=%d\n",
                desc->component_id, desc->x, desc->y, desc->w, desc->h, desc->x + desc->w,
                desc->clip.x, desc->clip.y, desc->clip.w, desc->clip.h,
                desc->clip.x + desc->clip.w, desc->model_id, desc->model_zoom, desc->model_xan,
                desc->model_yan, desc->model_zan, desc->model_x_offset, desc->model_y_offset,
                desc->model_obj_composed);
        emit_obj_selected_icon(tree, host, c, desc);
        {
            int const cell_from = out->count;
            emit_buffer_commit(out);
            /* `desc` is cmds[cell_from] until the next append can grow the
             * list; the stack count reads it before it appends. */
            emit_obj_stack_count(host, out, tree, c, idx, &out->cmds[cell_from], parent_clip);
            if( held_drag )
                emit_hold_armed_cell(out, cell_from);
        }
    }

    /* Sweep 0 draws the container's own children, sweep 1 the InterfaceParent
     * mounts — reference widgets-gl renders mounted interface roots LAST, on top
     * of the container's own children. Mounts are ordinary children here
     * (task_cs2_run reparents the pack root under the container) and
     * link_under_parent appends, so without this they only stay on top until the
     * container gains another child. */
    int const has_mounts = UITree_ContainerHasMounts(tree, UITree_CompComponentId(tree, c));
    /* Children through the reachable-children sidecar: the hidden ones are
     * never entered. Re-read per step; a host callback can append. */
    { int32_t vis_count; (void)UITree_VisibleChildren(tree, idx, &vis_count); }
    for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
    {
        for( int32_t vi = 0; vi < UITree_CompVisibleChildCount(tree, idx); vi++ )
        {
            child = UITree_CompVisibleChildren(tree, idx)[vi];
            int sx = child_scroll_x;
            int sy = child_scroll_y;
            int const is_mount =
                has_mounts
                    ? child_is_interface_parent_mount(
                          tree, UITree_CompComponentId(tree, c), child)
                    : 0;
            if( is_mount != mount_sweep )
                continue;
            /* InterfaceParent mounts: no scroll offset (TS widgets-gl). */
            if( is_mount )
            {
                sx = scroll_off_x;
                sy = scroll_off_y;
            }
            emit_walk_node(
                tree,
                host,
                out,
                child,
                child_clip,
                child_surface,
                sx,
                sy,
                hovered_component_id,
                drag_pass,
                in_drag,
                drag_dx,
                drag_dy,
                in_deferred,
                idx);
        }
    }

    if( if1_bar && !drag_pass )
    {
        emit_append_layer_scrollbars(
            host, out, tree, c, idx, parent_clip, x - scroll_off_x, y - scroll_off_y, w, h);
    }

    /* The innermost group that took the armed cell in: its whole tree has
     * drawn, so the cell goes on top of it (emit_hold_armed_cell). A group
     * entered with the cell already held is a nested one drawn after it, and
     * is not where it belongs. */
    if( held_at_entry == 0 && out->held_drag_count > 0 && emit_node_is_group_root(tree, c) )
        emit_flush_held_drag(out, parent_clip);
}

static void
emit_walk_pass(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    int canvas_w,
    int canvas_h,
    int hovered_component_id,
    int drag_pass)
{
    struct UITreeEmitClip root_clip;
    int32_t root;

    assert(tree && out);
    root_clip.x = 0;
    root_clip.y = 0;
    root_clip.w = canvas_w;
    root_clip.h = canvas_h;

    for( root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
    {
        /* Don't render unplaced orphan interface groups (CS2 auto-mounts them for
         * property access, not display) — they would cover the gameframe. */
        if( !UITree_RootIsDisplayable(tree, root) )
            continue;
        emit_walk_node(
            tree,
            host,
            out,
            root,
            &root_clip,
            &root_clip,
            0,
            0,
            hovered_component_id,
            drag_pass,
            0,
            0,
            0,
            0,
            -1);
        /* A root is a group; on the drag pass a non-deferred root returns from
         * its descend-only branch before its own flush can run. */
        if( out->held_drag_count > 0 )
            emit_flush_held_drag(out, &root_clip);
    }
}

/*
 * The debug overlay's own pass. It is not a layout walk: the overlay's content
 * is a display list the host already built in screen space, so the pass only
 * has to find the nodes and make one host call each. Running it after the walk
 * passes — rather than emitting the node in tree order — is what makes the
 * overlay unconditionally topmost, drag ghosts included, which is the whole
 * point of a debug overlay.
 *
 * The nodes come from `tree->debug_overlays`, not from a descent. The boot
 * manifest's RevConfig can park the overlay under any container it likes
 * (`p=<some_panel>` in the layout record), so finding it used to mean walking
 * the whole tree — and every lane's manifest declares an overlay that is
 * switched off until the P key, so the walk ran on every frame of every
 * session to arrive at a node that draws nothing. Measured in the browser at
 * 512.4 ms across a 23.5 s trace, 5.5% of all non-idle main-thread time: not
 * the visiting, but ~3600 cache misses a frame reading four fields out of a
 * 1.7 KB component each. The live set answers the same question in O(overlays).
 *
 * One desc for the entire display list. The render layer walks the prims
 * itself (torirs_frame's sb_steps expansion), so nothing here copies per-prim
 * state into the emit buffer.
 */
static void
emit_debug_overlay_node(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    int32_t idx,
    struct UITreeEmitChromeFaces* faces)
{
    struct UITreeEmitDesc desc;
    struct UITreeHostRequest req;

    assert(!UITree_CompFreed(tree, idx));
    assert(UITree_CompType(tree, idx) == UIELEM_BUILTIN_DEBUG_OVERLAY);

    memset(&desc, 0, sizeof(desc));
    req.kind = UITREE_HOST_GET_DEBUG_OVERLAY;
    req.u.get_debug_overlay.out_prims = &desc.debug_prims;
    desc.debug_prim_count = UITree_Host(host, &req);
    if( desc.debug_prim_count <= 0 || !desc.debug_prims )
        return;

    desc.kind = UITREE_EMIT_DEBUG_OVERLAY;
    desc.node_index = idx;
    desc.component_id = UITree_CompComponentId(tree, idx);
    struct UITreeDebugOverlayConfig const* overlay = UITree_DebugOverlay(tree, idx);
    assert(faces);
    faces->font_id[TORIRS_CHROME_FONT_SMALL] = overlay->font_id_small;
    faces->font_id[TORIRS_CHROME_FONT_MENU] = overlay->font_id_menu;
    faces->font_id[TORIRS_CHROME_FONT_BODY] = overlay->font_id_body;
    /* The UI faces: -1 where the host registered none, and a text prim in
     * such a slot is then not drawn (torirs_frame.c). */
    for( int slot = TORIRS_CHROME_FONT_GAME_COUNT; slot < TORIRS_CHROME_FONT_SLOT_COUNT; slot++ )
        faces->font_id[slot] = overlay->font_id_ui[slot - TORIRS_CHROME_FONT_GAME_COUNT];
    faces->skin_scene_id = overlay->skin_scene_id;
    for( int i = 0; i < TORIRS_CHROME_SKIN_SLOT_COUNT; i++ )
        faces->skin_atlas[i] = overlay->skin_atlas[i];
    desc.debug_faces = faces;
    /* Screen-space, not laid out: every prim already carries absolute
     * pixels and its own scissor box. The desc clip is the canvas. */
    desc.clip.x = 0;
    desc.clip.y = 0;
    desc.clip.w = UITREE_LAYOUT_ROOT_W;
    desc.clip.h = UITREE_LAYOUT_ROOT_H;
    emit_buffer_append(out, &desc);
}

static void
emit_debug_overlay_pass(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out)
{
    struct UITreeNodeSet const* set = &tree->debug_overlays;

    if( set->count > out->debug_faces_cap )
    {
        out->debug_faces = ToriMem_Realloc(
            ToriMem_Ui(), out->debug_faces, (size_t)set->count * sizeof(*out->debug_faces));
        assert(out->debug_faces);
        out->debug_faces_cap = set->count;
    }
    for( int32_t s = 0; s < set->count; s++ )
        emit_debug_overlay_node(tree, host, out, set->slots[s], &out->debug_faces[s]);
}

/*
 * The plugin CANVAS overlay: one desc, in canvas space, above everything the
 * tree drew.
 *
 * No node behind it, unlike the entity overlay and the debug overlay, and that
 * is deliberate. Both of those are components a profile has to author, and a
 * profile that forgot one is a lane where the feature silently does not exist
 * -- which is exactly what a plugin must not depend on. A plugin runs on every
 * lane this client boots, including the ones whose gameframe comes out of a
 * 2004 cache and knows nothing about any of this, so its surface is the
 * canvas itself and the pass that emits it is unconditional.
 *
 * It costs one host call per frame when no plugin drew, and that call answers
 * zero -- the same shape as the entity overlay's, which also asks every frame.
 *
 * Placed BEFORE the debug overlay pass: developer chrome stays on top of
 * everything, plugin chrome sits over the game.
 */
static void
emit_plugin_canvas_pass(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out)
{
    assert(tree);

    struct UITreeEmitDesc desc;
    struct UITreeHostRequest req;

    memset(&desc, 0, sizeof(desc));
    memset(&req, 0, sizeof(req));
    req.kind = UITREE_HOST_GET_CANVAS_OVERLAYS;
    req.u.get_entity_overlays.out_items = &desc.entity_overlays;
    req.u.get_entity_overlays.out_clip_x = &desc.clip.x;
    req.u.get_entity_overlays.out_clip_y = &desc.clip.y;
    req.u.get_entity_overlays.out_clip_w = &desc.clip.w;
    req.u.get_entity_overlays.out_clip_h = &desc.clip.h;
    out->volatile_overlay_seen |= (uint8_t)(1u << UITREE_EMIT_OVERLAY_CANVAS);
    desc.entity_overlay_count = UITree_Host(host, &req);
    desc.kind = UITREE_EMIT_ENTITY_OVERLAY;
    desc.entity_overlay_source = UITREE_EMIT_OVERLAY_CANVAS;
    desc.node_index = -1;
    desc.component_id = -1;
    out->volatile_overlay_template[UITREE_EMIT_OVERLAY_CANVAS] = desc;
    if( desc.entity_overlay_count <= 0 || !desc.entity_overlays )
        return;
    /* The same emit kind, because the item vocabulary and the renderer's
     * expansion of it are the same; only the clip the host reported differs. */
    out->volatile_overlay_nonempty |= (uint8_t)(1u << UITREE_EMIT_OVERLAY_CANVAS);
    emit_buffer_append(out, &desc);

    /*
     * ...and then slide it back under the POINTER FEEDBACK.
     *
     * Plugin chrome belongs over the game and under the things that answer the
     * pointer: the right-click menu, the mouseover line and the click cross.
     * Appending puts it over all three, and an orb drawn across an open
     * minimenu is not a layering nicety -- the menu is what the player is
     * reading, and half of it is behind an orb.
     *
     * Found by NODE TYPE rather than by emit kind, because those three carry
     * no kind of their own: the minimenu is a run of RECT and TEXT descs, the
     * hover line is TEXT, the cross is a SPRITE. What they have in common is
     * the builtin they were emitted from, which every desc names.
     */
    {
        int insert_at = -1;

        for( int i = 0; i < out->count - 1; i++ )
        {
            int32_t const node = out->cmds[i].node_index;
            enum UITreeComponentType type;

            if( node < 0 || (uint32_t)node >= tree->component_count )
                continue;
            type = UITree_CompType(tree, node);
            if( type != UIELEM_BUILTIN_MINIMENU && type != UIELEM_BUILTIN_HOVERTEXT &&
                type != UIELEM_BUILTIN_CROSS )
                continue;
            insert_at = i;
            break;
        }

        if( insert_at >= 0 )
        {
            /* A dropped empty overlay's recorded slot (emit_publish_order)
             * behind this insertion moves up by one, as the desc itself
             * would have. */
            for( int source = UITREE_EMIT_OVERLAY_ENTITY; source < UITREE_EMIT_OVERLAY_CANVAS; source++ )
                if( out->volatile_overlay_insert_at[source] > insert_at )
                    out->volatile_overlay_insert_at[source]++;
            struct UITreeEmitDesc const moved = out->cmds[out->count - 1];
            memmove(
                &out->cmds[insert_at + 1],
                &out->cmds[insert_at],
                (size_t)(out->count - 1 - insert_at) * sizeof(*out->cmds));
            out->cmds[insert_at] = moved;
        }
    }
}

/*
 * Entity overlays belong to the SCENE pass, not to their place in the tree.
 *
 * The reference draws health bars and hitsplats inside drawEntities, which is
 * part of the 3D pass -- so every interface painted afterwards covers them.
 * Ours is a root-level builtin listed after the gameframe, which is the right
 * place to READ it from (it is projected against the world rect the
 * gameframe's viewport reports) and the wrong place to DRAW it: at a
 * resizable layout the viewport is the whole canvas and the chatbox floats
 * over it, so a bar or a hitsplat above an entity standing behind the chat
 * drew on top of the chat text.
 *
 * Clipping cannot express that -- the chat is INSIDE the world rect, so the
 * scene clip the overlay already carries is no help. Z-order is the fix: the
 * descs move to directly after the world they were projected against, which
 * leaves the interfaces, drag ghosts and screen chrome (cross, hovertext,
 * minimenu) above them, exactly as the reference orders them.
 */
static int
emit_is_in_entity_overlay(struct UITree const* tree, int32_t idx)
{
    int32_t const owner = tree->entity_overlay_index;

    if( owner < 0 || idx < 0 )
        return 0;
    for( int guard = 0; idx >= 0 && guard < 64; guard++ )
    {
        if( idx == owner )
            return 1;
        if( (uint32_t)idx >= tree->component_count )
            return 0;
        idx = UITree_CompParent(tree, idx);
    }
    return 0;
}

static int
emit_is_hoisted(struct UITree const* tree, struct UITreeEmitDesc const* d)
{
    /*
     * The host-drawn items are one desc; the SCRIPTED overlays
     * (game/rs_entity_overlay.h) are ordinary components under the same
     * builtin, emitting ordinary sprites and text. Both have to move, or a
     * fishing-spot marker draws over the inventory instead of in the world.
     */
    return (d->kind == UITREE_EMIT_ENTITY_OVERLAY &&
            d->entity_overlay_source == UITREE_EMIT_OVERLAY_ENTITY) ||
           emit_is_in_entity_overlay(tree, d->node_index);
}

static void
emit_order_reserve(struct UITreeEmitBuffer* out, int need)
{
    assert(out);
    if( out->order_cap >= need )
        return;
    int const cap = need > out->cap ? need : out->cap;
    out->order = ToriMem_Realloc(ToriMem_Ui(), out->order, (size_t)cap * sizeof(*out->order));
    assert(out->order);
    out->order_scratch =
        ToriMem_Realloc(ToriMem_Ui(), out->order_scratch, (size_t)cap * sizeof(*out->order_scratch));
    assert(out->order_scratch);
    out->order_cap = cap;
}

/*
 * The walk's list in publication order, every desc moved at most once.
 *
 * Three permutations, composed on indices and applied to `cmds` together:
 *
 *  1. The frame's anchored order (UITree_FrameReorderOrder), which also
 *     processes hover and input barriers.
 *  2. The entity-overlay hoist. A layout plugin's gameframe draws over the
 *     scene and under the interfaces, so the overlays it moves sit right
 *     behind the LAST world desc (a tree can only draw one world, and the app
 *     latches the last WORLD desc as the viewport for the same reason), each
 *     keeping its own relative order, and so does everything they jump over.
 *  3. The drop of an overlay desc whose host list is empty: it is placement
 *     metadata only and is never exposed to the renderer or a golden list. It
 *     is dropped HERE, after it has been through both z-order steps, and the
 *     slot it would have had is recorded in volatile_overlay_insert_at for a
 *     later retained refresh to put it back into (the publication scan sees
 *     only the descs left; emit_plugin_canvas_pass keeps the slot true when it
 *     inserts ahead of it).
 */
static void
emit_publish_order(struct UITree const* tree, struct UITreeHost const* host, struct UITreeEmitBuffer* out)
{
    int const n = out->count;
    int kept;
    int world = -1;
    int published = 0;
    int dropped = 0;
    int32_t* order;
    int32_t* scratch;
    struct UITreeEmitDesc temp;

    assert(tree);
    assert(out);
    if( n <= 0 )
        return;
    emit_order_reserve(out, n);
    order = out->order;
    scratch = out->order_scratch;
    kept = UITree_FrameReorderOrder(tree, host, out->cmds, n, sizeof(*out->cmds),
                                   offsetof(struct UITreeEmitDesc, frame_owner_plus_one), order);

    /* 2. The hoist: a stable partition of everything after the world. */
    for( int j = 0; j < kept; j++ )
        if( out->cmds[order[j]].kind == UITREE_EMIT_WORLD )
            world = j;
    if( world >= 0 )
    {
        int hoisted = 0;
        int rest = world + 1;
        for( int j = world + 1; j < kept; j++ )
        {
            int32_t const at = order[j];
            if( emit_is_hoisted(tree, &out->cmds[at]) )
                scratch[hoisted++] = at;
            else
                order[rest++] = at;
        }
        if( hoisted > 0 )
        {
            memmove(&order[world + 1 + hoisted], &order[world + 1],
                    (size_t)(rest - world - 1) * sizeof(*order));
            memcpy(&order[world + 1], scratch, (size_t)hoisted * sizeof(*order));
        }
    }

    /* 3. The drop. */
    for( int j = 0; j < kept; j++ )
    {
        int32_t const at = order[j];
        struct UITreeEmitDesc const* d = &out->cmds[at];
        if( d->entity_overlay_source != UITREE_EMIT_OVERLAY_NONE &&
            (d->entity_overlay_count <= 0 || !d->entity_overlays) )
        {
            out->volatile_overlay_seen |= (uint8_t)(1u << d->entity_overlay_source);
            out->volatile_overlay_template[d->entity_overlay_source] = *d;
            out->volatile_overlay_insert_at[d->entity_overlay_source] = published;
            scratch[dropped++] = at;
            continue;
        }
        order[published++] = at;
    }
    /* The dropped follow the published, ahead of what the reorder dropped;
     * order[kept, n) already holds those. */
    memcpy(&order[published], scratch, (size_t)dropped * sizeof(*order));
    UITree_FrameApplyOrder(order, n, out->cmds, sizeof(*out->cmds), &temp);
    out->count = published;
}

static int overlay_retain_policy = -1;
void UITree_EmitSetOverlayRetain(int enabled) { overlay_retain_policy = enabled != 0; }
static int emit_overlay_retain_enabled(void)
{
    if( overlay_retain_policy < 0 )
    {
        const char* value = getenv("TORIRS_UI_OVERLAY_RETAIN");
#if defined(__arm__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
        overlay_retain_policy = !value || value[0] != '0';
#else
        overlay_retain_policy = value && value[0] == '1';
#endif
    }
    return overlay_retain_policy;
}
static void emit_overlay_range_capture(struct UITree const* tree, struct UITreeEmitBuffer* out);

void
UITree_EmitWalk(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    int hovered_component_id)
{
    struct UITreeHost const* stamp_host = host;
    struct UITreeHost observed_host;

    assert(tree);
    assert(out);
    if( !UITree_GeometryAuditCheck(tree, "publication") ) abort();


    /* Observe host reads through a shallow copy: the application's host stays
     * immutable, while every UITree_Host call made by this walk contributes
     * its classified input domains to the buffer. This records requests which
     * return "nothing" too — important because a later zero-to-nonzero answer
     * can add a descriptor that did not exist to be refreshed in place. */
    out->host_input_dependencies = 0;
    if( host )
    {
        observed_host = *host;
        observed_host.observed_input_mask = &out->host_input_dependencies;
        host = &observed_host;
    }

    /* A full walk composes every string its list draws again. */
    out->text.len = 0;
    out->volatile_overlay_seen = 0;
    out->volatile_overlay_nonempty = 0;
    memset(out->volatile_overlay_template, 0, sizeof(out->volatile_overlay_template));
    memset(
        out->volatile_overlay_enclosing_clip,
        0,
        sizeof(out->volatile_overlay_enclosing_clip));
    for( int source = UITREE_EMIT_OVERLAY_NONE;
         source <= UITREE_EMIT_OVERLAY_CANVAS;
         source++ )
        out->volatile_overlay_insert_at[source] = -1;
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_BEGIN_OVERLAYS };
        (void)UITree_Host(host, &req);
    }
    /*
     * Draw never reads a stale box (reference ensureLayout, run before the
     * widget draw for exactly this reason). A layout input can be written from
     * anywhere between two frames -- the CS1 clientCode tick resizes the
     * friends/ignore list scroll extents, which invalidates every resolved box
     * -- and UITree_LayoutGetBounds answers an unresolved node with its
     * AUTHORED x/y/w/h. For a mounted IF1 subtree those are relative to the
     * interface, so the sidebar's whole inventory drew at 16,8 under a clip of
     * zero width: no item icons at all. No-op when nothing invalidated.
     */
    /* Every script this frame has run: a plugin edit parked by a delete that
     * no create adopted belongs to a node that is gone. @see
     * UITree::parked_edits. */
    UITree_ParkedEditsDrop((struct UITree*)tree);
    UITree_EnsureLayout(tree);
    /* Reachability scratch for the retention signal — see UITree::emit_visited.
     * Grown to the current node count and cleared here so that what it holds
     * during the frame after this walk is exactly "entered by this walk". */
    {
        struct UITree* mut = (struct UITree*)tree;
        if( mut->emit_visited_cap < tree->component_count )
        {
            uint32_t cap = tree->component_capacity > tree->component_count
                               ? tree->component_capacity
                               : tree->component_count;
            uint8_t* grown = ToriMem_Realloc(ToriMem_Ui(), mut->emit_visited, cap);
            assert(grown);
            /* The new tail must not read as this walk's stamp by chance. */
            memset(grown + mut->emit_visited_cap, 0, cap - mut->emit_visited_cap);
            mut->emit_visited = grown;
            mut->emit_visited_cap = cap;
        }
        /* A new stamp is the clear; the array itself is cleared only when the
         * stamp wraps, once in 255 walks. See UITree::emit_epoch. */
        mut->emit_epoch = (uint8_t)(mut->emit_epoch + 1u);
        if( mut->emit_epoch == 0u )
        {
            mut->emit_epoch = 1u;
            if( mut->emit_visited_cap > 0 )
                memset(mut->emit_visited, 0, mut->emit_visited_cap);
        }
    }
    /* Single interleaved pass in tree order (reference widgets-gl drawNode emits a
     * widget's own fill/sprite/text inline, then descends into children), then
     * deferred drag sources on top. Splitting text into its own pass put every
     * text in the tree above every non-text, so a widget group that should cover
     * an earlier one — an open dropdown over a label — drew under its text. */
    emit_walk_pass(
        tree,
        host,
        out,
        UITREE_LAYOUT_ROOT_W,
        UITREE_LAYOUT_ROOT_H,
        hovered_component_id,
        0);
    /* The second pass has nothing to draw unless a drag is running: every node it
     * reaches takes the descend-only branch. It was the single largest traversal
     * in the client (more visits than the draw pass, since descend-only bypasses
     * the collapsed-layer prune) and on an ordinary frame all of it was waste. */
    if( UITree_HasActiveDrag(tree) )
    {
        emit_walk_pass(
            tree,
            host,
            out,
            UITREE_LAYOUT_ROOT_W,
            UITREE_LAYOUT_ROOT_H,
            hovered_component_id,
            1);
    }
    /* Keep an empty builtin overlay in the private working list through every
     * z-order rotation. The final scan removes it before publication, after it
     * has captured the exact slot where a later retained refresh must put it
     * back. Recording its earlier tree-order slot is insufficient on a lane
     * without a world, where the canvas overlay can still rotate ahead of it. */
    for( int i = 0; i < out->count; i++ )
    {
        struct UITreeEmitDesc const* d = &out->cmds[i];
        if( d->entity_overlay_source != UITREE_EMIT_OVERLAY_ENTITY )
            continue;
        out->volatile_overlay_seen |= (uint8_t)(1u << UITREE_EMIT_OVERLAY_ENTITY);
        out->volatile_overlay_template[UITREE_EMIT_OVERLAY_ENTITY] = *d;
    }
    /* The anchored order, then a layout plugin's gameframe: over the scene,
     * under the interfaces -- the hoist, which is what puts the bars and
     * hitsplats it moves BEHIND the chrome rather than over it. */
    emit_publish_order(tree, host, out);
    /* Plugin chrome: over the interfaces, under the pointer feedback and the
     * developer overlay. */
    emit_plugin_canvas_pass(tree, host, out);
    /* Last, so developer chrome is over everything including drag ghosts. */
    emit_debug_overlay_pass(tree, host, out);

    /* One pass over the finished list to answer "may this list be retained?".
     * See UITreeEmitBuffer.volatile_refs — the test is on the pointers, so it
     * stays correct as kinds are added. A few hundred predictable loads against
     * a walk that visits millions of nodes; it does not register in the stage. */
    out->volatile_refs = 0;
    out->volatile_desc_refs = 0;
    out->volatile_unrefreshable = 0;
    for( int i = 0; i < out->count; i++ )
    {
        struct UITreeEmitDesc const* d = &out->cmds[i];
        if( d->entity_overlay_source != UITREE_EMIT_OVERLAY_NONE )
        {
            uint8_t const bit = (uint8_t)(1u << d->entity_overlay_source);
            out->volatile_overlay_seen |= bit;
            out->volatile_overlay_template[d->entity_overlay_source] = *d;
            out->volatile_overlay_insert_at[d->entity_overlay_source] = i;
            if( d->entity_overlay_count <= 0 || !d->entity_overlays )
            {
                /* Empty descriptors are useful only as placement metadata;
                 * never expose them to renderer or golden-list consumers. */
                if( i + 1 < out->count )
                    memmove(
                        &out->cmds[i],
                        &out->cmds[i + 1],
                        (size_t)(out->count - i - 1) * sizeof(*out->cmds));
                out->count--;
                i--;
                continue;
            }
            out->volatile_overlay_nonempty |= bit;
            continue;
        }
        if( !d->minimap_dots && !d->entity_overlays && !d->worldmap_tiles && !d->debug_prims )
            continue;
        out->volatile_refs++;
        out->volatile_desc_refs++;
        /* A WORLDMAP desc does not record which of the two host requests filled
         * it (tiles vs overview), so it cannot be re-issued from the desc alone.
         * Likewise an overlay without provenance is unsafe to guess. Refusing
         * to refresh falls back to the full walk, which was always correct. */
        if( d->worldmap_tiles ||
            (d->entity_overlays &&
             d->entity_overlay_source == UITREE_EMIT_OVERLAY_NONE) )
            out->volatile_unrefreshable = 1;
    }
    for( int source = UITREE_EMIT_OVERLAY_ENTITY;
         source <= UITREE_EMIT_OVERLAY_CANVAS;
         source++ )
        if( out->volatile_overlay_seen & (uint8_t)(1u << source) )
            out->volatile_refs++;

    out->text.walk_len = out->text.len;
    emit_overlay_range_capture(tree, out);
    UITree_HostInputStampCapture(
        stamp_host, out->host_input_dependencies, &out->host_input_stamp);
    emit_buffer_advance_publication(out);
}

static void
emit_buffer_insert_at(
    struct UITreeEmitBuffer* out,
    int at,
    struct UITreeEmitDesc const* desc)
{
    int const old_count = out->count;
    int const source = desc->entity_overlay_source;

    assert(out);
    assert(desc);
    assert(at >= 0);
    assert(at <= old_count);
    assert(source >= UITREE_EMIT_OVERLAY_ENTITY);
    assert(source <= UITREE_EMIT_OVERLAY_CANVAS);
    emit_buffer_append(out, desc);
    if( at < old_count )
    {
        memmove(
            &out->cmds[at + 1],
            &out->cmds[at],
            (size_t)(old_count - at) * sizeof(*out->cmds));
        out->cmds[at] = *desc;
    }
    /* Preserve conceptual insertion slots for sources that are currently
     * empty. A strictly later slot moves with this insertion; an equal slot
     * remains before it, which preserves the order captured by the full walk
     * when two absent overlays share the same boundary. */
    for( int other = UITREE_EMIT_OVERLAY_ENTITY;
         other <= UITREE_EMIT_OVERLAY_CANVAS;
         other++ )
        if( other != source && out->volatile_overlay_insert_at[other] > at )
            out->volatile_overlay_insert_at[other]++;
    if( out->overlay_range_valid && (at < out->overlay_range_start ||
        (at == out->overlay_range_start && source == UITREE_EMIT_OVERLAY_ENTITY)) )
        out->overlay_range_start++;
    out->volatile_overlay_insert_at[source] = at;
}

static void
emit_buffer_remove_at(struct UITreeEmitBuffer* out, int at)
{
    int source;

    assert(out);
    assert(at >= 0);
    assert(at < out->count);
    source = out->cmds[at].entity_overlay_source;
    assert(source >= UITREE_EMIT_OVERLAY_ENTITY);
    assert(source <= UITREE_EMIT_OVERLAY_CANVAS);
    if( at + 1 < out->count )
        memmove(
            &out->cmds[at],
            &out->cmds[at + 1],
            (size_t)(out->count - at - 1) * sizeof(*out->cmds));
    out->count--;
    for( int other = UITREE_EMIT_OVERLAY_ENTITY;
         other <= UITREE_EMIT_OVERLAY_CANVAS;
         other++ )
        if( other != source && out->volatile_overlay_insert_at[other] > at )
            out->volatile_overlay_insert_at[other]--;
    /* The removed source still belongs immediately before the command that
     * slid into its old slot (or at end if it was last). */
    if( out->overlay_range_valid && at < out->overlay_range_start )
        out->overlay_range_start--;
    out->volatile_overlay_insert_at[source] = at;
}

static int
emit_overlay_insert_index(
    struct UITree const* tree,
    struct UITreeEmitBuffer const* out,
    enum UITreeEmitOverlaySource source)
{
    int world = -1;

    assert(tree);
    assert(out);
    if( source == UITREE_EMIT_OVERLAY_CANVAS )
    {
        int debug = -1;
        for( int i = 0; i < out->count; i++ )
        {
            int32_t const node = out->cmds[i].node_index;
            if( out->cmds[i].kind == UITREE_EMIT_DEBUG_OVERLAY && debug < 0 )
                debug = i;
            if( node >= 0 && (uint32_t)node < tree->component_count )
            {
                enum UITreeComponentType const type = UITree_CompType(tree, node);
                if( type == UIELEM_BUILTIN_MINIMENU ||
                    type == UIELEM_BUILTIN_HOVERTEXT ||
                    type == UIELEM_BUILTIN_CROSS )
                    return i;
            }
        }
        return debug >= 0 ? debug : out->count;
    }

    for( int i = 0; i < out->count; i++ )
        if( out->cmds[i].kind == UITREE_EMIT_WORLD )
            world = i;
    if( world < 0 )
        return -1;
    if( source == UITREE_EMIT_OVERLAY_ENTITY )
        return world + 1;

    /* Frame chrome belongs after host + scripted entity overlays and before
     * every interface. The full walk's hoist establishes the same block. */
    for( int at = world + 1; at < out->count; at++ )
    {
        struct UITreeEmitDesc const* d = &out->cmds[at];
        if( (d->kind == UITREE_EMIT_ENTITY_OVERLAY &&
             d->entity_overlay_source == UITREE_EMIT_OVERLAY_ENTITY) ||
            emit_is_in_entity_overlay(tree, d->node_index) )
            continue;
        return at;
    }
    return out->count;
}

int
UITree_EmitRefreshVolatile(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out)
{
    static enum UITreeEmitOverlaySource const overlay_order[] = {
        UITREE_EMIT_OVERLAY_ENTITY,
        UITREE_EMIT_OVERLAY_CANVAS,
    };
    uint32_t dirty_before;

    assert(tree);
    assert(out);
    assert(!out->volatile_unrefreshable);
    /* Invalidate any gate bound to the pre-refresh buffer even if a callback
     * aborts after changing only part of the volatile descriptor set. */
    emit_buffer_advance_publication(out);
    dirty_before = tree->dirty_gen;

    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_BEGIN_OVERLAYS };
        (void)UITree_Host(host, &req);
    }
    if( tree->dirty_gen != dirty_before )
        return 0;

    /* Reissue even sources that were empty on the full walk. Keep its host-call
     * order: ENTITY, then CANVAS. Insert/remove commands from the returned data directly so
     * a zero crossing never dispatches plugin draw callbacks twice. */
    for( size_t oi = 0; oi < sizeof(overlay_order) / sizeof(overlay_order[0]); oi++ )
    {
        enum UITreeEmitOverlaySource const source = overlay_order[oi];
        uint8_t const bit = (uint8_t)(1u << source);
        struct UITreeEntityOverlay const* items = NULL;
        struct UITreeEmitClip clip = { 0 };
        enum UITreeHostRequestKind request_kind;
        int desc_index = -1;
        int count;
        int now_nonempty;

        if( !(out->volatile_overlay_seen & bit) )
            continue;
        /* A zero-count standing source has no descriptor in the published
         * list. Trust the metadata built by the full walk instead of scanning
         * thousands of unrelated commands three times on every retained frame. */
        if( out->volatile_overlay_nonempty & bit )
        {
            int const hint = out->volatile_overlay_insert_at[source];
            if( hint >= 0 && hint < out->count &&
                out->cmds[hint].entity_overlay_source == source )
                desc_index = hint;
            else
                for( int i = 0; i < out->count; i++ )
                    if( out->cmds[i].entity_overlay_source == source )
                    {
                        desc_index = i;
                        break;
                    }
            if( desc_index >= 0 )
            {
                out->volatile_overlay_template[source] = out->cmds[desc_index];
                out->volatile_overlay_insert_at[source] = desc_index;
            }
        }

        switch( source )
        {
        case UITREE_EMIT_OVERLAY_ENTITY:
            request_kind = UITREE_HOST_GET_ENTITY_OVERLAYS;
            break;
        case UITREE_EMIT_OVERLAY_CANVAS:
            request_kind = UITREE_HOST_GET_CANVAS_OVERLAYS;
            break;
        default:
            assert(!"invalid volatile overlay source");
            continue;
        }
        {
            struct UITreeHostRequest req = {
                .kind = request_kind,
                .u.get_entity_overlays.out_items = &items,
                .u.get_entity_overlays.out_clip_x = &clip.x,
                .u.get_entity_overlays.out_clip_y = &clip.y,
                .u.get_entity_overlays.out_clip_w = &clip.w,
                .u.get_entity_overlays.out_clip_h = &clip.h,
            };
            count = UITree_Host(host, &req);
        }
        if( tree->dirty_gen != dirty_before )
            return 0;
        if( source == UITREE_EMIT_OVERLAY_ENTITY )
        {
            struct UITreeEmitClip const host_clip = clip;
            (void)clip_intersect(
                &clip,
                &out->volatile_overlay_enclosing_clip[source],
                host_clip.x,
                host_clip.y,
                host_clip.w,
                host_clip.h);
        }
        now_nonempty = count > 0 && items;
        if( !now_nonempty )
        {
            if( desc_index >= 0 )
                emit_buffer_remove_at(out, desc_index);
            out->volatile_overlay_nonempty &= (uint8_t)~bit;
            continue;
        }

        if( desc_index < 0 )
        {
            struct UITreeEmitDesc desc = out->volatile_overlay_template[source];
            int insert_at = emit_overlay_insert_index(tree, out, source);
            if( insert_at < 0 )
                insert_at = out->volatile_overlay_insert_at[source];
            if( insert_at < 0 )
                insert_at = out->count;
            if( insert_at > out->count )
                insert_at = out->count;
            desc.kind = UITREE_EMIT_ENTITY_OVERLAY;
            desc.entity_overlay_source = (uint8_t)source;
            desc.entity_overlays = items;
            desc.entity_overlay_count = count;
            desc.clip = clip;
            emit_buffer_insert_at(out, insert_at, &desc);
        }
        else
        {
            struct UITreeEmitDesc* d = &out->cmds[desc_index];
            d->entity_overlays = items;
            d->entity_overlay_count = count;
            d->clip = clip;
        }
        out->volatile_overlay_nonempty |= bit;
    }

    if( out->volatile_desc_refs )
        for( int i = 0; i < out->count; i++ )
        {
            struct UITreeEmitDesc* d = &out->cmds[i];

            if( d->minimap_dots )
            {
                struct UITreeHostRequest req = {
                    .kind = UITREE_HOST_GET_MINIMAP_DOTS,
                    .u.get_minimap_dots.out_dots = &d->minimap_dots,
                };
                d->minimap_dot_count = UITree_Host(host, &req);
            }
            if( d->debug_prims )
            {
                struct UITreeHostRequest req;
                req.kind = UITREE_HOST_GET_DEBUG_OVERLAY;
                req.u.get_debug_overlay.out_prims = &d->debug_prims;
                d->debug_prim_count = UITree_Host(host, &req);
            }
            if( tree->dirty_gen != dirty_before )
                return 0;
        }
    return 1;
}

/*
 * DOES THIS SUBTREE PAINT A PICTURE THIS FRAME?
 *
 * The question a plugin has to answer before it REPLACES a native control:
 * the frame reorder drops the target's records and writes the replacement's
 * where they were, so a target that was painting its own button art leaves a
 * HOLE the replacement has to fill, and a target whose art belongs to the
 * strip behind it leaves nothing at all. The two are the same description and
 * the same `graphic_token` -- zero on both, because the art is on a CHILD and
 * the token is a change token rather than an identity -- and the screenshot
 * plugin spent a morning painting a plate over the second kind for want of
 * this answer.
 *
 * `out` is the emit pass's own verdict, not a second statement of it: a node
 * paints when UITree_EmitFill fills a descriptor for it, and what it paints is
 * a PICTURE when that descriptor is not text. A caption is not art -- a
 * replacement that stands where a label stood owes nothing to the label.
 *
 * The ANCESTOR half is the caller's: every caller here has already computed
 * the node's own `presented`, which walks the chain and the mount hops above
 * it, so this walks DOWN and tests each node's own flags only -- the shape
 * UITree_NodeNativeGate exists for. The four specialised emitters (chat,
 * chat buttons, minimenu, hovertext) paint through their own walk and answer
 * false here; they are screen chrome and never the subtree of a REPLACE
 * target.
 */
static bool
uitree_node_subtree_paints_art(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node_index,
    int hovered_component_id,
    struct UITreeEmitText* scratch_text,
    struct UITreeEmitDesc* scratch,
    int depth,
    uint32_t* visited)
{
    int component;
    struct UITreeNativeGate gate;

    assert(tree);
    assert(host);
    assert(scratch);
    assert(visited);
    (*visited)++;

    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return false;
    /* A malformed parent/child cycle is a tree bug, not a reason to hang. */
    if( depth > (int)tree->component_count )
        return false;
    component = node_index;
    gate = UITree_NodeNativeGate(tree, component, hovered_component_id, host);
    /* The OWN half of what `presented` folds in: the gate carries freed,
     * screen, projection, the widget API's hide and the id test, and the
     * display fence adds the script's own hide and an unmounted group.
     * @see UITree_NodeOrAncestorDisplayHiddenEx.
     */
    if( !gate.visible || UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component) )
        return false;
    /* Only the kind is read: the composed text is dropped right away. */
    scratch_text->len = 0;
    if( UITree_EmitFill(tree, host, component, node_index, hovered_component_id, scratch_text, scratch) &&
        scratch->kind != UITREE_EMIT_NONE && scratch->kind != UITREE_EMIT_TEXT )
        return true;
    /* Still the children on a node that drew nothing itself: a fully
     * transparent parent is exactly the case emit_walk_node keeps walking. */
    /* Children through the reachable-children sidecar: the hidden ones are
     * never entered. Re-read per step; a host callback can append. */
    { int32_t vis_count; (void)UITree_VisibleChildren(tree, node_index, &vis_count); }
    for( int32_t vi = 0; vi < UITree_CompVisibleChildCount(tree, node_index); vi++ )
        if( uitree_node_subtree_paints_art(
                tree, host, UITree_CompVisibleChildren(tree, node_index)[vi],
                hovered_component_id, scratch_text, scratch, depth + 1, visited) )
            return true;
    return false;
}

bool
UITree_NodeSubtreePaintsArt(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node_index,
    int hovered_component_id)
{
    struct UITreeEmitDesc scratch;
    /* A TEXT node's composed string fits in this without a heap block: the
     * arena is reset before each fill. */
    char scratch_bytes[UITREE_EMIT_TEXT_FMT_MAX];
    struct UITreeEmitText scratch_text = { scratch_bytes, 0, (int32_t)sizeof(scratch_bytes), 0 };
    uint32_t visited = 0;
    bool paints;

    assert(tree);
    assert(host);

    paints = uitree_node_subtree_paints_art(
        tree, host, node_index, hovered_component_id, &scratch_text, &scratch, 0, &visited);
    assert(scratch_text.bytes == scratch_bytes);
    /* Asked per watched widget per frame and not remembered: a container that
     * paints nothing is walked whole every time. Metered so a large one
     * cannot hide (@see UITREE_SCAN_METER). */
    UITREE_SCAN_METER_NODES(visited);
    return paints;
}

/*
 * A retained refresh (UITree_EmitOverlayMotionRefresh) composes its range's
 * strings again on top of the ones they replace, and nothing empties the text
 * until the next full walk. Once the dead strings outweigh the live ones,
 * copy the live ones -- those a published desc refers to -- to the front.
 */
static void
emit_text_compact(struct UITreeEmitBuffer* out)
{
    struct UITreeEmitText* text;
    int32_t len = 0;

    assert(out);
    text = &out->text;
    if( text->len <= 2 * text->walk_len + 4096 )
        return;
    for( int source = 0; source <= UITREE_EMIT_OVERLAY_CANVAS; source++ )
        assert(out->volatile_overlay_template[source].text_fmt_len == 0);
    assert(out->held_drag_count == 0);
    /* Taken in offset order, so each string moves toward the front and never
     * onto one not yet moved. A refresh puts its range's strings last while
     * the range sits mid-list, so list order is not offset order. Rare, and
     * a few hundred descs: an insertion sort of the indices does. */
    {
        int32_t* by_offset;
        int n = 0;
        emit_order_reserve(out, out->count);
        by_offset = out->order_scratch;
        for( int i = 0; i < out->count; i++ )
            if( out->cmds[i].text_fmt_len > 0 )
            {
                int at = n++;
                while( at > 0 && out->cmds[by_offset[at - 1]].text_fmt_off > out->cmds[i].text_fmt_off )
                {
                    by_offset[at] = by_offset[at - 1];
                    at--;
                }
                by_offset[at] = i;
            }
        for( int k = 0; k < n; k++ )
        {
            struct UITreeEmitDesc* d = &out->cmds[by_offset[k]];
            int32_t const size = d->text_fmt_len + 1;
            assert(d->text_fmt_off >= len);
            memmove(text->bytes + len, text->bytes + d->text_fmt_off, (size_t)size);
            d->text_fmt_off = len;
            len += size;
        }
    }
    text->len = len;
    text->walk_len = len;
}

#include "uitree_emit_overlay.u.h"
