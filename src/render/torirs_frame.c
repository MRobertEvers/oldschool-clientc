#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "render/torirs_frame.h"
#include "engine/uitree_anim.h"

#include "painters/painters.h"
#include "platform/platform_web_telemetry.h"
#include "render/torirs_arc.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_scroll.h"
#include "world/world.h"

#include "impl/projection/projection.scalar_reference.h"
#include "toridraw_scene.h"
#include "toridraw_types.h"
#include "render/torirs_frame_flat.u.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"
#include "toridraw.h"
#include "toridraw_element_id.h"
#include "engine/world_builder/scenery_element.h"

static void
frame_queue(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand const* cmd)
{
    assert(frame);
    assert(cmd);
    assert(!frame->has_queued);
    frame->queued = *cmd;
    frame->has_queued = true;
}

static bool
frame_take_queued(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out)
{
    assert(frame);
    assert(out);
    if( !frame->has_queued )
        return false;
    *out = frame->queued;
    frame->has_queued = false;
    return true;
}

/** Translate ToriDraw resource events into the retained renderer command
 * stream.  Static models and all of their animation poses must be baked before
 * DRAW; texture loads must also reach a retained VBO after asynchronous cache
 * loading.  Soft3D safely ignores the resource-only commands. */
/*
 * Hand an emitter a command it is about to fill.
 *
 * `kind` is the only field a reader may consult before the emitter has
 * chosen an arm, and a reader never looks at an arm other than the one
 * `kind` names.  So wiping all 128 bytes bought nothing but the appearance
 * that an unassigned field reads as 0 -- and at 1,621 world DRAW_MODELs a
 * frame that appearance cost ~207 KB of stores per frame.
 *
 * What each emitter does after calling this is deliberately not uniform,
 * because the emitters are not:
 *
 *   - try_emit_world_draw_model assigns every field of the model arm, so it
 *     needs nothing further.  It is the one that runs 1,621 times a frame,
 *     and it is the whole reason this exists.
 *   - the single-arm helpers (fill_rect_cmd, sprite_cmd) zero THEIR ARM,
 *     40 or 100 bytes rather than the union's 120.  sprite_cmd genuinely
 *     leaves seventeen optional fields implicit and spelling them out per
 *     call site would be worse than saying so once.
 *   - the two switch emitters (frame_translate_scene_event,
 *     translate_ui_cmd) still zero the union: they pick an arm per case and
 *     the cases disagree about which fields they set, so dropping it would
 *     need a per-case audit worth more than they cost.
 *
 * The implicit zero is the hazard, so a checked build POISONS the union
 * here: an emitter that starts leaning on one renders visibly wrong under
 * OPT=0 instead of correctly here and wrongly in the shipping lane.  A
 * deliberate behaviour difference between builds -- it exists to make an
 * untested assumption fail where it is cheap to notice.  It caught two
 * while this was written: the model arm's pick_terrain/pick_only on the
 * non-terrain branch, and anim_index.
 */
static void
frame_command_reset(struct ToriRS_RenderCommand* out)
{
    assert(out);
    out->kind = TORIRSRC_NONE;
#ifndef NDEBUG
    memset(&out->u, 0xCD, sizeof(out->u));
#endif
}

/* The element's place from the base there was when the event was made. */
static struct ToriDraw_Position
event_place(
    struct ToriDraw_Event const* ev,
    struct ToriDraw_SceneElement const* element)
{
    struct ToriDraw_Position place = element->world_position;

    if( element->zone_plus1 )
    {
        place.x -= ev->zone.origin_x;
        place.z -= ev->zone.origin_z;
    }
    return place;
}

static bool
frame_translate_scene_event(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_Event const* ev,
    struct ToriRS_RenderCommand* out)
{
    struct ToriDraw_SceneElement* element;
    assert(ev);
    assert(out);
    /* This emitter chooses its arm in a switch below, and the cases do not
     * agree on which of that arm's fields they set -- so unlike the single-
     * arm emitters it cannot drop the zero without an audit of every case.
     * It is off the per-model path, which is where the 128 bytes were being
     * paid 1,621 times a frame. */
    frame_command_reset(out);
    memset(&out->u, 0, sizeof(out->u));
    switch( ev->kind )
    {
    case TORIDRAW_EVENT_MODEL_LOAD:
        assert(scene);
        if( !ToriDraw_SceneElementIsLive(scene, ev->element_id) )
            return false;
        element = ToriDraw_SceneElementGet(scene, ev->element_id);
        /* Dynamic entities are rebuilt in the per-frame TRSPK group.  Their
         * MODEL_LOAD event is emitted just before the creator marks them
         * dynamic, so baking that snapshot would only leak persistent arena
         * space at its pre-position origin. */
        if( !element || element->dynamic || element->model.kind == TORIDRAWMK_NONE )
            return false;
        out->kind = TORIRSRC_MODEL_LOAD;
        out->u.model_load.element_id = ev->element_id;
        out->u.model_load.model = element->model;
        out->u.model_load.world_position = event_place(ev, element);
        return true;
    case TORIDRAW_EVENT_MODEL_UNLOAD:
        out->kind = TORIRSRC_MODEL_UNLOAD;
        out->u.model_load.element_id = ev->element_id;
        return true;
    case TORIDRAW_EVENT_ANIM_LOAD:
        assert(scene);
        if( !ToriDraw_SceneElementIsLive(scene, ev->element_id) )
            return false;
        element = ToriDraw_SceneElementGet(scene, ev->element_id);
        if( !element || element->dynamic || element->model.kind == TORIDRAWMK_NONE )
            return false;
        out->kind = TORIRSRC_ANIM_LOAD;
        out->u.anim_load.element_id = ev->element_id;
        out->u.anim_load.anim_index = ev->anim_index;
        out->u.anim_load.animation =
            ev->anim_index == 0 ? element->animation : element->secondary_animation;
        if( !out->u.anim_load.animation )
            return false;
        out->u.anim_load.model = element->model;
        out->u.anim_load.world_position = event_place(ev, element);
        return true;
    case TORIDRAW_EVENT_ANIM_UNLOAD:
        out->kind = TORIRSRC_ANIM_UNLOAD;
        out->u.anim_load.element_id = ev->element_id;
        out->u.anim_load.anim_index = ev->anim_index;
        return true;
    case TORIDRAW_EVENT_TEX_LOAD:
        out->kind = TORIRSRC_TEX_LOAD;
        out->u.tex_load.texture_id = ev->texture_id;
        out->u.tex_load.texture =
            scene && ToriDraw_SceneTexState(scene)
                ? ToriDraw_TextureMapGet(
                      &ToriDraw_SceneTexState(scene)->texture_map,
                      ev->texture_id)
                : NULL;
        if( !out->u.tex_load.texture )
            return false;
        return true;
    case TORIDRAW_EVENT_TEX_UNLOAD:
        out->kind = TORIRSRC_TEX_UNLOAD;
        out->u.tex_load.texture_id = ev->texture_id;
        return true;
    case TORIDRAW_EVENT_ZONE_MODEL_ADD:
        assert(scene);
        /* Removed, or made dynamic, since the zone was sent: the zone keeps no
         * record of it, and is no longer what was sent (never kept). */
        element = ToriDraw_SceneElementIsLive(scene, ev->element_id) ? ToriDraw_SceneElementGet(scene, ev->element_id)
                                                                      : NULL;
        if( !element || element->dynamic || element->model.kind == TORIDRAWMK_NONE )
        {
            ToriDraw_SceneZoneAddLost(scene, ev->zone.x, ev->zone.z, ev->zone.tag);
            return false;
        }
        out->kind = TORIRSRC_BATCH3D_MODEL_ADD;
        out->u.batch.element_id = ev->element_id;
        out->u.batch.model = element->model;
        /* Placed relative to its zone's origin. */
        out->u.batch.world_position = element->world_position;
        out->u.batch.world_position.x -=
            element->zone_plus1 ? ev->zone.x * TORIDRAW_ZONE_UNITS : ev->zone.origin_x;
        out->u.batch.world_position.z -=
            element->zone_plus1 ? ev->zone.z * TORIDRAW_ZONE_UNITS : ev->zone.origin_z;
        out->u.batch.zone_x = ev->zone.x;
        out->u.batch.zone_z = ev->zone.z;
        return true;
    case TORIDRAW_EVENT_WORLD_CLEAR:
        out->kind = TORIRSRC_WORLD_CLEAR;
        out->u.world_clear.scene_reset = false;
        return true;
    /*
     * Sprite unload.
     *
     * The scene has emitted this since it was written and nothing here ever
     * translated it, so TORIRSRC_SPRITE_UNLOAD was a command no producer
     * produced. The GPU lanes cache an uploaded sprite by element id and
     * rely on that command to drop it, so a sprite REPLACED over a live id
     * kept its first upload for the rest of the session.
     *
     * The title screen's braziers are what showed it: the fire replaces its
     * 128x265 column every 35 ms over the same two ids, and D3D9 drew the
     * very first one -- a single bright row, all the heat there is one step
     * in -- for as long as the client ran. The software lane reads sprites
     * straight out of the scene, so it never showed the fault, and every
     * capture taken through App_Render looked correct while the window did
     * not.
     *
     * Only the id is carried. The scene frees the sprite array immediately
     * after emitting, and this queue is drained later, so the pointer in the
     * event is not ours to pass on.
     */
    case TORIDRAW_EVENT_SPRITE_UNLOAD:
        out->kind = TORIRSRC_SPRITE_UNLOAD;
        out->u.sprite_load.element_id = ev->element_id;
        return true;
    case TORIDRAW_EVENT_SCENE_RESET:
        out->kind = TORIRSRC_WORLD_CLEAR;
        out->u.world_clear.scene_reset = true;
        return true;
    case TORIDRAW_EVENT_ZONE_BEGIN:
    case TORIDRAW_EVENT_ZONE_END:
    case TORIDRAW_EVENT_ZONE_UNBIND:
    case TORIDRAW_EVENT_ZONE_DROP:
    case TORIDRAW_EVENT_ZONE_KEEP:
    case TORIDRAW_EVENT_WORLD_PRESENT:
        out->kind = ev->kind == TORIDRAW_EVENT_ZONE_BEGIN    ? TORIRSRC_ZONE_BEGIN
                    : ev->kind == TORIDRAW_EVENT_ZONE_END    ? TORIRSRC_ZONE_END
                    : ev->kind == TORIDRAW_EVENT_ZONE_DROP   ? TORIRSRC_ZONE_DROP
                    : ev->kind == TORIDRAW_EVENT_ZONE_UNBIND ? TORIRSRC_ZONE_UNBIND
                    : ev->kind == TORIDRAW_EVENT_ZONE_KEEP   ? TORIRSRC_ZONE_KEEP
                                                             : TORIRSRC_WORLD_PRESENT;
        out->u.zone.zone_x = ev->zone.x;
        out->u.zone.zone_z = ev->zone.z;
        out->u.zone.tag = ev->zone.tag;
        out->u.zone.size_zones = ev->zone.size;
        out->u.zone.keep = NULL;
        out->u.zone.keep_count = 0;
        if( ev->kind == TORIDRAW_EVENT_ZONE_KEEP )
        {
            assert(scene);
            out->u.zone.keep = ToriDraw_SceneZoneKeepEntries(scene, ev);
            out->u.zone.keep_count = ev->zone.keep_count;
        }
        return true;
    default:
        return false;
    }
}

/*
 * What the frame handed the renderer of the static world, for the page's
 * black box (world_emit): one line a WORLD_PRESENT (the zones begun and
 * dropped since the last one, and their adds) and one a WORLD_CLEAR. A
 * rebuild whose window was built but never delivered (no present left here)
 * is told from one that was delivered and never drawn (the renderer's
 * gpu_zone_window) -- the black world of sid 0281bc61
 * (logs/taskq/painter_nocopy/WEB_MINIMAP_BLACK.md).
 */
static struct
{
    int zones;
    int drops;
    int adds;
    int kept;
    int rebinds;
} s_world_emit = { 0, 0, 0, 0, 0 };

static void
frame_note_world_command(
    struct ToriDraw_Scene* scene,
    struct ToriRS_RenderCommand const* cmd)
{
    switch( cmd->kind )
    {
    case TORIRSRC_BATCH3D_MODEL_ADD:
        s_world_emit.adds++;
        return;
    case TORIRSRC_ZONE_BEGIN:
        s_world_emit.zones++;
        return;
    case TORIRSRC_ZONE_DROP:
    case TORIRSRC_ZONE_UNBIND:
        s_world_emit.drops++;
        return;
    case TORIRSRC_ZONE_KEEP:
        s_world_emit.kept++;
        s_world_emit.rebinds += cmd->u.zone.keep_count;
        return;
    case TORIRSRC_WORLD_PRESENT:
        /* The drops a present makes (the zones it did not keep) follow it:
         * they are counted into the next line. */
        TORI_TELEM_EVENT(WEB_EVENTS,
            "world_emit",
            "{\"what\":\"present\",\"base_x\":%d,\"base_z\":%d,\"size\":%d,\"zones\":%d,\"adds\":%d,"
            "\"drops\":%d,\"kept\":%d,\"rebinds\":%d,\"keep_fallbacks\":%d,\"rule_refused\":%d,"
            "\"dirty_refused\":%d}",
            cmd->u.zone.zone_x,
            cmd->u.zone.zone_z,
            cmd->u.zone.size_zones,
            s_world_emit.zones,
            s_world_emit.adds,
            s_world_emit.drops,
            s_world_emit.kept,
            s_world_emit.rebinds,
            scene ? ToriDraw_SceneZoneKeepFallbacks(scene) : 0,
            scene ? ToriDraw_SceneZoneRuleRefused(scene) : 0,
            scene ? ToriDraw_SceneZoneDirtyRefused(scene) : 0);
        s_world_emit.zones = 0;
        s_world_emit.drops = 0;
        s_world_emit.adds = 0;
        s_world_emit.kept = 0;
        s_world_emit.rebinds = 0;
        return;
    case TORIRSRC_WORLD_CLEAR:
        TORI_TELEM_EVENT(WEB_EVENTS,
            "world_emit",
            "{\"what\":\"%s\"}",
            cmd->u.world_clear.scene_reset ? "reset" : "clear");
        return;
    default:
        return;
    }
}
static bool
frame_take_scene_event(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out)
{
    struct ToriDraw_EventQueue* eq;
    assert(frame);
    assert(out);
    assert(frame->scene);
    if( frame->scene_events && frame->scene_events_of == frame->scene )
        eq = frame->scene_events;
    else
        eq = ToriDraw_SceneEvents(frame->scene);
    if( !eq )
        return false;
    while( frame->event_index < eq->count )
    {
        struct ToriDraw_Event const* ev = &eq->events[frame->event_index++];
        if( frame_translate_scene_event(frame->scene, ev, out) )
        {
            frame_note_world_command(frame->scene, out);
            return true;
        }
    }
    return false;
}

bool
ToriRS_SceneNextResourceCommand(
    struct ToriDraw_Scene* scene,
    int* cursor,
    struct ToriRS_RenderCommand* out)
{
    struct ToriDraw_EventQueue* eq;

    assert(scene);
    assert(cursor);
    assert(out);
    eq = ToriDraw_SceneEvents(scene);
    if( !eq )
        return false;
    while( *cursor < eq->count )
    {
        struct ToriDraw_Event const* ev = &eq->events[(*cursor)++];

        if( frame_translate_scene_event(scene, ev, out) )
            return true;
    }
    return false;
}

static void
frame_emit_begin_2d(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out)
{
    assert(frame);
    assert(out);
    frame_command_reset(out);
    out->kind = TORIRSRC_BEGIN_2D;
    frame->pass = TORIRS_FRAME_PASS_2D;
}

static void
frame_emit_end_2d(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out)
{
    assert(frame);
    assert(out);
    frame_command_reset(out);
    out->kind = TORIRSRC_END_2D;
    frame->pass = TORIRS_FRAME_PASS_NONE;
}

static void
frame_emit_end_3d(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out)
{
    assert(frame);
    assert(out);
    frame_command_reset(out);
    out->kind = TORIRSRC_END_3D;
    out->u.end_3d.overlay = NULL;
    out->u.end_3d.overlay_vertex_count = 0;
    out->u.end_3d.overlay_line_first = 0;
    if( !frame->world_only && frame->world_overlay_vertex_count > 0 )
    {
        out->u.end_3d.overlay = frame->world_overlay;
        out->u.end_3d.overlay_vertex_count = frame->world_overlay_vertex_count;
        out->u.end_3d.overlay_line_first = frame->world_overlay_line_first;
    }
    frame->pass = TORIRS_FRAME_PASS_NONE;
    frame->in_world = false;
    frame->world_begun = false;
}

static int
emit_color_argb(
    int color,
    int trans)
{
    int alpha;
    if( trans < 0 )
        trans = 0;
    else if( trans > 255 )
        trans = 255;
    alpha = 255 - trans;
    return (int)(((uint32_t)alpha << 24) | ((uint32_t)color & 0xFFFFFFu));
}

/* Whether the world desc was narrowed inside its widget's box (the emit walk's
 * UITREE_HOST_GET_WORLD_LETTERBOX). */
static bool
frame_world_letterboxed(struct UITreeEmitDesc const* desc)
{
    return desc->world_box_w > 0 && desc->world_box_h > 0 &&
           (desc->x != desc->world_box_x || desc->y != desc->world_box_y ||
            desc->w != desc->world_box_w || desc->h != desc->world_box_h);
}

/* The bands: the whole box in opaque black (class158.method5313(..., -16777216)),
 * under the world the 3D pass draws into the narrower rectangle next. */
static void
frame_world_letterbox_fill(
    struct UITreeEmitDesc const* desc,
    struct ToriRS_RenderCommand* out)
{
    frame_command_reset(out);
    out->kind = TORIRSRC_FILL_RECT;
    out->u.fill_rect.x = desc->world_box_x;
    out->u.fill_rect.y = desc->world_box_y;
    out->u.fill_rect.w = desc->world_box_w;
    out->u.fill_rect.h = desc->world_box_h;
    out->u.fill_rect.argb = emit_color_argb(0x000000, 0);
    out->u.fill_rect.scissor_x = desc->clip.x;
    out->u.fill_rect.scissor_y = desc->clip.y;
    out->u.fill_rect.scissor_w = desc->clip.w;
    out->u.fill_rect.scissor_h = desc->clip.h;
    out->u.fill_rect.filled = 1;
}

/* The emit desc's arc fields, as the shape render/torirs_arc.c wants. Shared by
 * the step count and the step itself so the two cannot disagree about how many
 * rows there are. */
static void
frame_arc_shape(
    struct UITreeEmitDesc const* desc,
    struct ToriRS_ArcShape* out)
{
    assert(desc);
    assert(out);
    out->x = desc->x;
    out->y = desc->y;
    out->w = desc->w;
    out->h = desc->h;
    out->arc_start = desc->arc_start;
    out->arc_end = desc->arc_end;
    out->filled = desc->filled;
    out->line_width = desc->line_width;
}

static void
fill_rect_cmd(
    struct ToriRS_RenderCommand* out,
    int x,
    int y,
    int w,
    int h,
    int argb,
    struct UITreeEmitClip const* clip)
{
    /* One arm, and a reader only ever looks at the arm `kind` names,
     * so this is exactly as safe as wiping the union and costs 40
     * bytes instead of 120. */
    frame_command_reset(out);
    memset(&out->u.fill_rect, 0, sizeof(out->u.fill_rect));
    out->kind = TORIRSRC_FILL_RECT;
    out->u.fill_rect.x = x;
    out->u.fill_rect.y = y;
    out->u.fill_rect.w = w;
    out->u.fill_rect.h = h;
    out->u.fill_rect.argb = argb;
    out->u.fill_rect.scissor_x = clip->x;
    out->u.fill_rect.scissor_y = clip->y;
    out->u.fill_rect.scissor_w = clip->w;
    out->u.fill_rect.scissor_h = clip->h;
    out->u.fill_rect.filled = 1;
}

/* Centre of a scene sprite's cropped sub-rect (the pivot BlitSpriteRotatedEx
 * samples around). Leaves the outs untouched when the sprite is not resident. */
static void
sprite_src_center(
    struct ToriRS_Frame* frame,
    int scene_id,
    int atlas_index,
    int* out_cx,
    int* out_cy)
{
    int count = 0;
    struct ToriDraw_Sprite** sprites;
    struct ToriDraw_Sprite* sprite;

    assert(frame);
    assert(frame->scene);

    sprites = ToriDraw_SceneSpriteGet(frame->scene, scene_id, &count);
    if( !sprites || atlas_index < 0 || atlas_index >= count )
        return;
    sprite = sprites[atlas_index];
    if( !sprite )
        return;
    *out_cx = (sprite->crop_width > 0 ? sprite->crop_width : sprite->width) / 2;
    *out_cy = (sprite->crop_height > 0 ? sprite->crop_height : sprite->height) / 2;
}

/* Canvas size of a scene sprite (crop dims when trimmed, else pixel dims).
 * Leaves the outs untouched when the sprite is not resident. */
static void
sprite_canvas_dims(
    struct ToriRS_Frame* frame,
    int scene_id,
    int atlas_index,
    int* out_w,
    int* out_h)
{
    int count = 0;
    struct ToriDraw_Sprite** sprites;
    struct ToriDraw_Sprite* sprite;

    assert(frame);
    assert(frame->scene);

    sprites = ToriDraw_SceneSpriteGet(frame->scene, scene_id, &count);
    if( !sprites || atlas_index < 0 || atlas_index >= count )
        return;
    sprite = sprites[atlas_index];
    if( !sprite )
        return;
    *out_w = sprite->crop_width > 0 ? sprite->crop_width : sprite->width;
    *out_h = sprite->crop_height > 0 ? sprite->crop_height : sprite->height;
}

/* Arm the inverse-mapped rotated blit. Rotation is in camera-yaw units (2048 =
 * full turn); zero leaves the command on the plain blit path. */
static void
sprite_set_rotated(
    struct ToriRS_RenderCommand_Sprite* sprite,
    int rotation_r2pi2048,
    int dst_anchor_x,
    int dst_anchor_y,
    int src_anchor_x,
    int src_anchor_y)
{
    if( rotation_r2pi2048 == 0 )
        return;
    sprite->rotated = 1;
    sprite->rotation_r2pi2048 = rotation_r2pi2048;
    sprite->dst_anchor_x = dst_anchor_x;
    sprite->dst_anchor_y = dst_anchor_y;
    sprite->src_anchor_x = src_anchor_x;
    sprite->src_anchor_y = src_anchor_y;
}

static void
sprite_cmd(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out,
    int scene_id,
    int atlas,
    int x,
    int y,
    int w,
    int h,
    int rotation_r2pi2048,
    struct UITreeEmitClip const* clip)
{
    int src_cx = w / 2;
    int src_cy = h / 2;

    /* Unlike the emitters around it this one leaves the sprite arm's
     * optional half -- rotation, mask, flip, outline, tiling -- to the
     * zero rather than spelling out seventeen fields per call site.  So it
     * zeroes, but only the arm it is about to write (100 bytes), not the
     * whole command; and it is chrome, not the per-model path. */
    frame_command_reset(out);
    memset(&out->u.sprite, 0, sizeof(out->u.sprite));
    out->kind = TORIRSRC_SPRITE;
    out->u.sprite.scene_id = scene_id;
    out->u.sprite.atlas_index = atlas;
    out->u.sprite.x = x;
    out->u.sprite.y = y;
    out->u.sprite.w = w;
    out->u.sprite.h = h;
    out->u.sprite.scissor_x = clip->x;
    out->u.sprite.scissor_y = clip->y;
    out->u.sprite.scissor_w = clip->w;
    out->u.sprite.scissor_h = clip->h;
    /* Chrome pivots on the box centre; the source pivot is the sprite's own
     * centre, which need not match the box (arrows are drawn at native size). */
    if( rotation_r2pi2048 != 0 )
        sprite_src_center(frame, scene_id, atlas, &src_cx, &src_cy);
    sprite_set_rotated(&out->u.sprite, rotation_r2pi2048, w / 2, h / 2, src_cx, src_cy);
    out->u.sprite.if3 = 0;
}

static bool
vertical_scrollbar_grip(
    struct UITreeEmitDesc const* desc,
    int vh,
    int* grip_y,
    int* grip_size,
    int* track_h)
{
    int scroll_height = desc->scroll_content;
    int scroll_y = desc->scroll_off_y;
    int range;

    *track_h = vh - 32;
    if( *track_h <= 0 || scroll_height <= 0 )
        return false;
    *grip_size = (*track_h * vh) / scroll_height;
    if( *grip_size < 8 )
        *grip_size = 8;
    if( *grip_size > *track_h )
        *grip_size = *track_h;
    range = scroll_height - vh;
    *grip_y = range > 0 ? ((*track_h - *grip_size) * scroll_y) / range : 0;
    return true;
}

static bool
horizontal_scrollbar_grip(
    struct UITreeEmitDesc const* desc,
    int sw,
    int* grip_x,
    int* grip_size,
    int* track_w)
{
    int scroll_width = desc->scroll_content;
    int scroll_x = desc->scroll_off_x;
    int range;

    *track_w = sw - 32;
    if( *track_w <= 0 || scroll_width <= 0 )
        return false;
    *grip_size = (*track_w * sw) / scroll_width;
    if( *grip_size < 8 )
        *grip_size = 8;
    if( *grip_size > *track_w )
        *grip_size = *track_w;
    range = scroll_width - sw;
    *grip_x = range > 0 ? ((*track_w - *grip_size) * scroll_x) / range : 0;
    return true;
}

static bool
translate_scrollbar_v_step(
    struct ToriRS_Frame* frame,
    struct UITreeEmitDesc const* desc,
    int step,
    struct ToriRS_RenderCommand* out)
{
    int sb_x = desc->x;
    int ly = desc->y;
    int vh = desc->h;
    int grip_y = 0;
    int grip_size = 0;
    int track_h = 0;
    int grip_y0;
    struct UITreeEmitClip const* clip = &desc->clip;

    switch( step )
    {
    case 0:
        if( desc->scene_id > 0 )
            sprite_cmd(
                frame,
                out,
                desc->scene_id,
                0,
                sb_x,
                ly,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                0,
                clip);
        else
            fill_rect_cmd(
                out,
                sb_x,
                ly,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_GRIP_ARGB,
                clip);
        return true;
    case 1:
        if( desc->scene_id > 0 )
            sprite_cmd(
                frame,
                out,
                desc->scene_id,
                1,
                sb_x,
                ly + vh - UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                0,
                clip);
        else
            fill_rect_cmd(
                out,
                sb_x,
                ly + vh - UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_GRIP_ARGB,
                clip);
        return true;
    case 2:
        if( !vertical_scrollbar_grip(desc, vh, &grip_y, &grip_size, &track_h) )
            return false;
        fill_rect_cmd(
            out,
            sb_x,
            ly + UITREE_SCROLLBAR_THICKNESS,
            UITREE_SCROLLBAR_THICKNESS,
            track_h,
            UITREE_SCROLLBAR_TRACK_ARGB,
            clip);
        return true;
    case 3:
        if( !vertical_scrollbar_grip(desc, vh, &grip_y, &grip_size, &track_h) )
            return false;
        fill_rect_cmd(
            out,
            sb_x,
            ly + UITREE_SCROLLBAR_THICKNESS + grip_y,
            UITREE_SCROLLBAR_THICKNESS,
            grip_size,
            UITREE_SCROLLBAR_GRIP_ARGB,
            clip);
        return true;
    case 4:
    case 5:
    case 6:
    case 7:
    case 8:
        if( !vertical_scrollbar_grip(desc, vh, &grip_y, &grip_size, &track_h) )
            return false;
        grip_y0 = ly + UITREE_SCROLLBAR_THICKNESS + grip_y;
        switch( step )
        {
        case 4:
            fill_rect_cmd(out, sb_x, grip_y0, 2, grip_size, UITREE_SCROLLBAR_GRIP_HI_ARGB, clip);
            return true;
        case 5:
            fill_rect_cmd(
                out,
                sb_x,
                grip_y0,
                UITREE_SCROLLBAR_THICKNESS,
                2,
                UITREE_SCROLLBAR_GRIP_HI_ARGB,
                clip);
            return true;
        case 6:
            fill_rect_cmd(
                out,
                sb_x + UITREE_SCROLLBAR_THICKNESS - 1,
                grip_y0,
                1,
                grip_size,
                UITREE_SCROLLBAR_GRIP_LO_ARGB,
                clip);
            return true;
        case 7:
            if( grip_size > 1 )
            {
                fill_rect_cmd(
                    out,
                    sb_x + UITREE_SCROLLBAR_THICKNESS - 2,
                    grip_y0 + 1,
                    1,
                    grip_size - 1,
                    UITREE_SCROLLBAR_GRIP_LO_ARGB,
                    clip);
            }
            else
                return false;
            return true;
        case 8:
            fill_rect_cmd(
                out,
                sb_x,
                grip_y0 + grip_size - 1,
                UITREE_SCROLLBAR_THICKNESS,
                1,
                UITREE_SCROLLBAR_GRIP_LO_ARGB,
                clip);
            return true;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return false;
}

static bool
translate_scrollbar_h_step(
    struct ToriRS_Frame* frame,
    struct UITreeEmitDesc const* desc,
    int step,
    struct ToriRS_RenderCommand* out)
{
    int lx = desc->x;
    int sb_y = desc->y;
    int sw = desc->w;
    int grip_x = 0;
    int grip_size = 0;
    int track_w = 0;
    int grip_x0;
    int const h_arrow_rotation = 512;
    struct UITreeEmitClip const* clip = &desc->clip;

    switch( step )
    {
    case 0:
        if( desc->scene_id > 0 )
            sprite_cmd(
                frame,
                out,
                desc->scene_id,
                0,
                lx,
                sb_y,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                h_arrow_rotation,
                clip);
        else
            fill_rect_cmd(
                out,
                lx,
                sb_y,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_GRIP_ARGB,
                clip);
        return true;
    case 1:
        if( desc->scene_id > 0 )
            sprite_cmd(
                frame,
                out,
                desc->scene_id,
                1,
                lx + sw - UITREE_SCROLLBAR_THICKNESS,
                sb_y,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                h_arrow_rotation,
                clip);
        else
            fill_rect_cmd(
                out,
                lx + sw - UITREE_SCROLLBAR_THICKNESS,
                sb_y,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_GRIP_ARGB,
                clip);
        return true;
    case 2:
        if( !horizontal_scrollbar_grip(desc, sw, &grip_x, &grip_size, &track_w) )
            return false;
        fill_rect_cmd(
            out,
            lx + UITREE_SCROLLBAR_THICKNESS,
            sb_y,
            track_w,
            UITREE_SCROLLBAR_THICKNESS,
            UITREE_SCROLLBAR_TRACK_ARGB,
            clip);
        return true;
    case 3:
        if( !horizontal_scrollbar_grip(desc, sw, &grip_x, &grip_size, &track_w) )
            return false;
        fill_rect_cmd(
            out,
            lx + UITREE_SCROLLBAR_THICKNESS + grip_x,
            sb_y,
            grip_size,
            UITREE_SCROLLBAR_THICKNESS,
            UITREE_SCROLLBAR_GRIP_ARGB,
            clip);
        return true;
    case 4:
    case 5:
    case 6:
    case 7:
    case 8:
        if( !horizontal_scrollbar_grip(desc, sw, &grip_x, &grip_size, &track_w) )
            return false;
        grip_x0 = lx + UITREE_SCROLLBAR_THICKNESS + grip_x;
        switch( step )
        {
        case 4:
            fill_rect_cmd(out, grip_x0, sb_y, 2, UITREE_SCROLLBAR_THICKNESS, UITREE_SCROLLBAR_GRIP_HI_ARGB, clip);
            return true;
        case 5:
            fill_rect_cmd(out, grip_x0, sb_y, grip_size, 2, UITREE_SCROLLBAR_GRIP_HI_ARGB, clip);
            return true;
        case 6:
            fill_rect_cmd(
                out,
                grip_x0 + grip_size - 1,
                sb_y,
                1,
                UITREE_SCROLLBAR_THICKNESS,
                UITREE_SCROLLBAR_GRIP_LO_ARGB,
                clip);
            return true;
        case 7:
            if( grip_size > 1 )
            {
                fill_rect_cmd(
                    out,
                    grip_x0 + 1,
                    sb_y + UITREE_SCROLLBAR_THICKNESS - 2,
                    grip_size - 1,
                    1,
                    UITREE_SCROLLBAR_GRIP_LO_ARGB,
                    clip);
            }
            else
                return false;
            return true;
        case 8:
            fill_rect_cmd(
                out,
                grip_x0,
                sb_y + UITREE_SCROLLBAR_THICKNESS - 1,
                grip_size,
                1,
                UITREE_SCROLLBAR_GRIP_LO_ARGB,
                clip);
            return true;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return false;
}

/*
 * One entity-overlay primitive as one render command.
 *
 * Lifted out of the UITREE_EMIT_ENTITY_OVERLAY arm so the WORLD pass can
 * replay the very same items. A tile marker whose highlight group did not ask
 * to be always on top is drawn inside the 3D pass rather than over it, and it
 * has to be the same primitives spelled the same way -- one conversion means
 * the two orderings can differ in WHEN a marker is drawn and never in what it
 * is made of.
 */
static bool
frame_emit_overlay_item(
    struct UITreeEntityOverlay const* item,
    int clip_x,
    int clip_y,
    int clip_w,
    int clip_h,
    struct ToriRS_RenderCommand* out)
{
    assert(item);
    assert(out);

    switch( item->kind )
    {
    case UITREE_ENTITY_OVERLAY_SPRITE:
        if( item->scene_id <= 0 )
            return false;
        out->kind = TORIRSRC_SPRITE;
        out->u.sprite.scene_id = item->scene_id;
        out->u.sprite.atlas_index = item->atlas_index;
        out->u.sprite.x = item->x;
        out->u.sprite.y = item->y;
        out->u.sprite.w = item->w;
        out->u.sprite.h = item->h;
        out->u.sprite.trans = item->trans;
        out->u.sprite.scissor_x = clip_x;
        out->u.sprite.scissor_y = clip_y;
        out->u.sprite.scissor_w = clip_w;
        out->u.sprite.scissor_h = clip_h;
        /* Native entity art (hitsplats, headicons and health bars) leaves
         * the destination size at zero and is blitted 1:1. Plugin image
         * draws carry an explicit destination box; honouring that box
         * requires the renderers' IF3/scaled sprite path. In particular,
         * the retained chrome panel doubles both the bitmap's placement
         * and its destination size at 2x -- a native blit would otherwise
         * occupy only the upper-left quarter of the scaled well. */
        out->u.sprite.if3 = (uint8_t)(item->w > 0 && item->h > 0);
        return true;
    case UITREE_ENTITY_OVERLAY_TEXT:
        /* >= 0: dat1 p11 is cache font id 0, and scene font ids are the
         * cache ids (see app_hitsplat_font_scene_id). */
        if( item->font_id < 0 || item->text[0] == '\0' )
            return false;
        out->kind = TORIRSRC_FONT;
        out->u.font.font_id = item->font_id;
        out->u.font.text = item->text;
        out->u.font.x = item->x;
        out->u.font.y = item->y;
        out->u.font.w = item->w;
        out->u.font.h = item->h;
        out->u.font.color = (int)item->color;
        out->u.font.center = 1;
        /* Reference draws hitsplat numbers with `p11.centreString`, whose
         * y is the text baseline/bottom (drawString does `y -= height2d`),
         * not a widget-box top. Without this the number lands ~1 line
         * height too low and drifts off the hitmark sprite. */
        out->u.font.baseline = 1;
        /* Hitsplats and the world overlay layer keep the game's markup. */
        out->u.font.plain = 0;
        out->u.font.scissor_x = clip_x;
        out->u.font.scissor_y = clip_y;
        out->u.font.scissor_w = clip_w;
        out->u.font.scissor_h = clip_h;
        return true;
    case UITREE_ENTITY_OVERLAY_LINE:
        out->kind = TORIRSRC_LINE;
        out->u.line.x = item->x;
        out->u.line.y = item->y;
        out->u.line.w = item->w;
        out->u.line.h = item->h;
        out->u.line.argb = item->color;
        out->u.line.line_width = item->line_width > 0 ? item->line_width : 1;
        out->u.line.line_direction = item->line_direction;
        out->u.line.scissor_x = clip_x;
        out->u.line.scissor_y = clip_y;
        out->u.line.scissor_w = clip_w;
        out->u.line.scissor_h = clip_h;
        return true;
    case UITREE_ENTITY_OVERLAY_POLY_BEGIN:
        out->kind = TORIRSRC_POLYGON_BEGIN;
        out->u.polygon_begin.argb = (int)item->color;
        out->u.polygon_begin.trans = item->trans;
        out->u.polygon_begin.scissor_x = clip_x;
        out->u.polygon_begin.scissor_y = clip_y;
        out->u.polygon_begin.scissor_w = clip_w;
        out->u.polygon_begin.scissor_h = clip_h;
        return true;
    case UITREE_ENTITY_OVERLAY_POLY_POINT:
        out->kind = TORIRSRC_POLYGON_POINT;
        out->u.polygon_point.x = item->x;
        out->u.polygon_point.y = item->y;
        return true;
    case UITREE_ENTITY_OVERLAY_POLY_END:
        out->kind = TORIRSRC_POLYGON_END;
        return true;
    case UITREE_ENTITY_OVERLAY_RECT:
    default:
        out->kind = TORIRSRC_FILL_RECT;
        out->u.fill_rect.x = item->x;
        out->u.fill_rect.y = item->y;
        out->u.fill_rect.w = item->w;
        out->u.fill_rect.h = item->h;
        out->u.fill_rect.argb = emit_color_argb((int)item->color,item->trans);
        out->u.fill_rect.filled = 1;
        out->u.fill_rect.scissor_x = clip_x;
        out->u.fill_rect.scissor_y = clip_y;
        out->u.fill_rect.scissor_w = clip_w;
        out->u.fill_rect.scissor_h = clip_h;
        return true;
    }
}

static bool
translate_ui_cmd(
    struct ToriRS_Frame* frame,
    struct UITreeEmitDesc const* desc,
    struct ToriRS_RenderCommand* out)
{
    assert(frame);
    assert(desc);
    assert(out);
    assert(frame->scene);

    /* This emitter chooses its arm in a switch below, and the cases do not
     * agree on which of that arm's fields they set -- so unlike the single-
     * arm emitters it cannot drop the zero without an audit of every case.
     * It is off the per-model path, which is where the 128 bytes were being
     * paid 1,621 times a frame. */
    frame_command_reset(out);
    memset(&out->u, 0, sizeof(out->u));

    switch( desc->kind )
    {
    case UITREE_EMIT_SPRITE:
    case UITREE_EMIT_CC_OBJ:
        if( desc->scene_id <= 0 )
            return false;
        out->kind = TORIRSRC_SPRITE;
        out->u.sprite.scene_id = desc->scene_id;
        out->u.sprite.atlas_index = desc->atlas_index;
        out->u.sprite.x = desc->x;
        out->u.sprite.y = desc->y;
        out->u.sprite.w = desc->w;
        out->u.sprite.h = desc->h;
        out->u.sprite.scissor_x = desc->clip.x;
        out->u.sprite.scissor_y = desc->clip.y;
        out->u.sprite.scissor_w = desc->clip.w;
        out->u.sprite.scissor_h = desc->clip.h;
        out->u.sprite.outline = desc->outline;
        out->u.sprite.graphic_shadow = desc->graphic_shadow;
        out->u.sprite.trans = desc->trans;
        out->u.sprite.if3 = desc->if3;
        out->u.sprite.tiled = desc->tiled;
        out->u.sprite.flip_h = desc->flip_h;
        out->u.sprite.flip_v = desc->flip_v;
        out->u.sprite.sprite_angle_r2pi65536 = desc->sprite_angle_r2pi65536;
        return true;

    case UITREE_EMIT_TEXT:
        if( desc->font_id < 0 || !desc->text )
            return false;
        out->kind = TORIRSRC_FONT;
        out->u.font.font_id = desc->font_id;
        out->u.font.x = desc->x;
        out->u.font.y = desc->y;
        out->u.font.w = desc->w;
        out->u.font.h = desc->h;
        out->u.font.color = desc->color;
        out->u.font.center = desc->text_center;
        out->u.font.y_align = desc->text_y_align;
        out->u.font.line_height = desc->text_line_height;
        out->u.font.shadowed = desc->text_shadowed;
        out->u.font.baseline = desc->text_baseline;
        /* The game's interfaces: markup is theirs. */
        out->u.font.plain = 0;
        /* CS1 %N expansion supersedes the raw cache text when present. */
        out->u.font.text = UITree_EmitDescText(frame->emit_text, desc);
        out->u.font.scissor_x = desc->clip.x;
        out->u.font.scissor_y = desc->clip.y;
        out->u.font.scissor_w = desc->clip.w;
        out->u.font.scissor_h = desc->clip.h;
        return true;

    case UITREE_EMIT_RECT:
        out->kind = TORIRSRC_FILL_RECT;
        out->u.fill_rect.x = desc->x;
        out->u.fill_rect.y = desc->y;
        out->u.fill_rect.w = desc->w;
        out->u.fill_rect.h = desc->h;
        out->u.fill_rect.argb = emit_color_argb(desc->color, desc->trans);
        out->u.fill_rect.scissor_x = desc->clip.x;
        out->u.fill_rect.scissor_y = desc->clip.y;
        out->u.fill_rect.scissor_w = desc->clip.w;
        out->u.fill_rect.scissor_h = desc->clip.h;
        out->u.fill_rect.filled = desc->filled;
        return true;

    case UITREE_EMIT_ARC:
    {
        /* One horizontal run per step. Widget type 10 is an annulus sector
         * (render/torirs_arc.h), and every backend already fills a run, so the
         * arc never becomes a render command of its own -- the alternative is
         * the same rasteriser written out four times. */
        struct ToriRS_ArcShape arc;
        struct ToriRS_ArcSpan spans[TORIRS_ARC_ROW_SPANS_MAX];
        int const row = frame->scrollbar_step / TORIRS_ARC_ROW_SPANS_MAX;
        int const slot = frame->scrollbar_step % TORIRS_ARC_ROW_SPANS_MAX;
        int found;

        frame_arc_shape(desc, &arc);
        found = ToriRS_ArcRowSpans(&arc, row, spans);
        if( slot >= found )
            return false;

        out->kind = TORIRSRC_FILL_RECT;
        out->u.fill_rect.x = spans[slot].x;
        out->u.fill_rect.y = spans[slot].y;
        out->u.fill_rect.w = spans[slot].w;
        out->u.fill_rect.h = 1;
        out->u.fill_rect.argb = emit_color_argb(desc->color, desc->trans);
        out->u.fill_rect.filled = 1;
        out->u.fill_rect.scissor_x = desc->clip.x;
        out->u.fill_rect.scissor_y = desc->clip.y;
        out->u.fill_rect.scissor_w = desc->clip.w;
        out->u.fill_rect.scissor_h = desc->clip.h;
        return true;
    }

    case UITREE_EMIT_LINE:
        out->kind = TORIRSRC_LINE;
        out->u.line.x = desc->x;
        out->u.line.y = desc->y;
        out->u.line.w = desc->w;
        out->u.line.h = desc->h;
        out->u.line.argb = emit_color_argb(desc->color, desc->trans);
        out->u.line.line_width = desc->line_width;
        out->u.line.line_direction = desc->line_direction;
        out->u.line.scissor_x = desc->clip.x;
        out->u.line.scissor_y = desc->clip.y;
        out->u.line.scissor_w = desc->clip.w;
        out->u.line.scissor_h = desc->clip.h;
        return true;

    case UITREE_EMIT_MODEL:
    {
        struct ToriDraw_ModelHandle hnd;
        if( desc->model_id < 0 )
            return false;
        hnd = UITreeAnim_ModelForDraw(frame->scene, desc->model_render_cache,
            desc->model_id, desc->model_anim_seq, desc->model_anim_frame);
        if( !ToriDraw_ModelKindIsFull(hnd.kind) || !hnd.u.model.model )
            return false;
        out->kind = TORIRSRC_DRAW_MODEL_WIDGET;
        out->u.model_widget.model = hnd;
        out->u.model_widget.x = desc->x;
        out->u.model_widget.y = desc->y;
        out->u.model_widget.w = desc->w;
        out->u.model_widget.h = desc->h;
        out->u.model_widget.scissor_x = desc->clip.x;
        out->u.model_widget.scissor_y = desc->clip.y;
        out->u.model_widget.scissor_w = desc->clip.w;
        out->u.model_widget.scissor_h = desc->clip.h;
        out->u.model_widget.model_zoom = desc->model_zoom;
        out->u.model_widget.model_xan = desc->model_xan;
        out->u.model_widget.model_yan = desc->model_yan;
        out->u.model_widget.model_zan = desc->model_zan;
        out->u.model_widget.model_x_offset = desc->model_x_offset;
        out->u.model_widget.model_y_offset = desc->model_y_offset;
        out->u.model_widget.model_orthog = desc->model_orthog;
        out->u.model_widget.model_fixed_zoom = desc->model_fixed_zoom;
        /*
         * An obj on a MODEL widget is composed the way its icon is, and half
         * the composition is this: the icon rasteriser translates by
         * `-bounds->min_y / 2` so the model sits centred rather than hanging
         * off its origin. Widget models pass 0 here because their own record
         * places them; an obj has no such record, and without the term the
         * make-menu drew every item high and left of its cell.
         */
        if( desc->model_obj_composed )
        {
            struct ToriDraw_BoundsCylinder* bounds = ToriDraw_ModelGetBoundsCylinder(hnd);

            if( bounds )
                out->u.model_widget.model_center_y = -bounds->min_y / 2;
        }
        return true;
    }

    case UITREE_EMIT_SCROLLBAR_V:
        return translate_scrollbar_v_step(frame, desc, frame->scrollbar_step, out);

    case UITREE_EMIT_SCROLLBAR_H:
        return translate_scrollbar_h_step(frame, desc, frame->scrollbar_step, out);

    case UITREE_EMIT_COMPASS:
    {
        /* Native-size blit rotated by camera yaw: chrome, never IF3-stretched.
         * Both pivots are centres, so the needle spins in place. Matching the
         * reference (widgets-gl drawTextureRotatedMasked): when the pack's
         * placeholder graphic is resident it is the inverted circular mask,
         * and the draw box takes the mask's size centred in the node box. */
        int box_x = desc->x;
        int box_y = desc->y;
        int box_w = desc->w;
        int box_h = desc->h;
        int src_cx = desc->w / 2;
        int src_cy = desc->h / 2;
        int mask_scene_id = 0;
        if( desc->scene_id <= 0 )
            return false;
        sprite_src_center(frame, desc->scene_id, desc->atlas_index, &src_cx, &src_cy);
        if( desc->mask_scene_id > 0 )
        {
            int mask_w = 0;
            int mask_h = 0;
            sprite_canvas_dims(
                frame, desc->mask_scene_id, desc->mask_atlas_index, &mask_w, &mask_h);
            if( mask_w > 0 && mask_h > 0 )
            {
                box_x = desc->x + (desc->w - mask_w) / 2;
                box_y = desc->y + (desc->h - mask_h) / 2;
                box_w = mask_w;
                box_h = mask_h;
                mask_scene_id = desc->mask_scene_id;
            }
        }
        out->kind = TORIRSRC_SPRITE;
        out->u.sprite.scene_id = desc->scene_id;
        out->u.sprite.atlas_index = desc->atlas_index;
        out->u.sprite.x = box_x;
        out->u.sprite.y = box_y;
        out->u.sprite.w = box_w;
        out->u.sprite.h = box_h;
        out->u.sprite.scissor_x = desc->clip.x;
        out->u.sprite.scissor_y = desc->clip.y;
        out->u.sprite.scissor_w = desc->clip.w;
        out->u.sprite.scissor_h = desc->clip.h;
        out->u.sprite.trans = desc->trans;
        out->u.sprite.if3 = 0;
        out->u.sprite.mask_scene_id = mask_scene_id;
        out->u.sprite.mask_atlas_index = desc->mask_atlas_index;
        out->u.sprite.mask_keep_opaque = desc->mask_keep_opaque;
        /* The compass is a disc in a square box, so the corners fall outside
         * the mask and the blit never writes them. */
        out->u.sprite.mask_needs_clear = 1;
        /* Rotation 0 (camera facing north) still needs the anchored blit:
         * the plain path would draw the padded canvas top-left-anchored. */
        out->u.sprite.rotated = 1;
        out->u.sprite.rotation_r2pi2048 = desc->rotation_r2pi2048;
        out->u.sprite.dst_anchor_x = box_w / 2;
        out->u.sprite.dst_anchor_y = box_h / 2;
        out->u.sprite.src_anchor_x = src_cx;
        out->u.sprite.src_anchor_y = src_cy;
        return true;
    }

    case UITREE_EMIT_MINIMAP:
        /* Steps past 0 draw the host-computed dot overlay (reference
         * minimapDraw: obj/NPC/player dots, flag, white local square) on top
         * of the map blit, clipped to the same box. */
        if( frame->scrollbar_step > 0 )
        {
            struct UITreeMinimapDot const* dot;
            int box_cx = desc->x + desc->w / 2;
            int box_cy = desc->y + desc->h / 2;
            int box_right = desc->x + desc->w;
            int box_bottom = desc->y + desc->h;
            int clip_right = desc->clip.x + desc->clip.w;
            int clip_bottom = desc->clip.y + desc->clip.h;
            int left = desc->x > desc->clip.x ? desc->x : desc->clip.x;
            int top = desc->y > desc->clip.y ? desc->y : desc->clip.y;
            int right = box_right < clip_right ? box_right : clip_right;
            int bottom = box_bottom < clip_bottom ? box_bottom : clip_bottom;

            if( !desc->minimap_dots || frame->scrollbar_step > desc->minimap_dot_count )
                return false;
            dot = &desc->minimap_dots[frame->scrollbar_step - 1];
            if( dot->scene_id > 0 )
            {
                out->kind = TORIRSRC_SPRITE;
                out->u.sprite.scene_id = dot->scene_id;
                out->u.sprite.atlas_index = dot->atlas_index;
                out->u.sprite.x = box_cx + dot->dx;
                out->u.sprite.y = box_cy + dot->dy;
                out->u.sprite.w = dot->w;
                out->u.sprite.h = dot->h;
                out->u.sprite.scissor_x = left;
                out->u.sprite.scissor_y = top;
                out->u.sprite.scissor_w = right > left ? right - left : 0;
                out->u.sprite.scissor_h = bottom > top ? bottom - top : 0;
                out->u.sprite.if3 = 0;
                /* A hull icon spins with its yaw, pivoted at its centre. The
                 * anchors are BOX-LOCAL (the blit subtracts the dst box origin
                 * itself) — a screen-absolute pivot double-counts the origin
                 * and maps every pixel outside the source. */
                sprite_set_rotated(
                    &out->u.sprite,
                    dot->rotate,
                    dot->w / 2,
                    dot->h / 2,
                    dot->w / 2,
                    dot->h / 2);
            }
            else
            {
                out->kind = TORIRSRC_FILL_RECT;
                out->u.fill_rect.x = box_cx + dot->dx;
                out->u.fill_rect.y = box_cy + dot->dy;
                out->u.fill_rect.w = dot->w;
                out->u.fill_rect.h = dot->h;
                out->u.fill_rect.argb = dot->color;
                out->u.fill_rect.scissor_x = left;
                out->u.fill_rect.scissor_y = top;
                out->u.fill_rect.scissor_w = right > left ? right - left : 0;
                out->u.fill_rect.scissor_h = bottom > top ? bottom - top : 0;
                out->u.fill_rect.filled = 1;
            }
            return true;
        }
        /* The baked world map is far larger than the widget: the source pivot
         * follows the camera position while the destination pivot stays at the
         * box centre, so the map scrolls and spins under a fixed frame. */
        if( desc->scene_id <= 0 )
            return false;
        out->kind = TORIRSRC_SPRITE;
        out->u.sprite.scene_id = desc->scene_id;
        out->u.sprite.atlas_index = 0;
        out->u.sprite.x = desc->x;
        out->u.sprite.y = desc->y;
        out->u.sprite.w = desc->w;
        out->u.sprite.h = desc->h;
        /* Clip to the widget box intersected with the node's own clip rect:
         * the map always over-fills its frame, so the box is what bounds it —
         * but a box that sticks out past its parent (or the canvas) must not
         * paint there, which the plain box alone would allow. */
        {
            int box_right = desc->x + desc->w;
            int box_bottom = desc->y + desc->h;
            int clip_right = desc->clip.x + desc->clip.w;
            int clip_bottom = desc->clip.y + desc->clip.h;
            int left = desc->x > desc->clip.x ? desc->x : desc->clip.x;
            int top = desc->y > desc->clip.y ? desc->y : desc->clip.y;
            int right = box_right < clip_right ? box_right : clip_right;
            int bottom = box_bottom < clip_bottom ? box_bottom : clip_bottom;

            out->u.sprite.scissor_x = left;
            out->u.sprite.scissor_y = top;
            out->u.sprite.scissor_w = right > left ? right - left : 0;
            out->u.sprite.scissor_h = bottom > top ? bottom - top : 0;
        }
        out->u.sprite.if3 = 0;
        /* The pack's mask placeholder clips the over-filled map to its round
         * window (inverted: map shows where the mask is transparent). */
        out->u.sprite.mask_scene_id = desc->mask_scene_id;
        out->u.sprite.mask_atlas_index = desc->mask_atlas_index;
        out->u.sprite.mask_keep_opaque = desc->mask_keep_opaque;
        /* Same round window as the compass: the map over-fills its box and the
         * mask clips it to a circle, so the corners are never written. */
        out->u.sprite.mask_needs_clear = 1;
        /* Rotation 0 (camera facing north) still needs the anchored blit. */
        out->u.sprite.rotated = 1;
        out->u.sprite.rotation_r2pi2048 = desc->rotation_r2pi2048;
        out->u.sprite.dst_anchor_x = desc->w / 2;
        out->u.sprite.dst_anchor_y = desc->h / 2;
        out->u.sprite.src_anchor_x = desc->src_anchor_x;
        out->u.sprite.src_anchor_y = desc->src_anchor_y;
        return true;

    case UITREE_EMIT_WORLDMAP:
    {
        /* Step 0 paints the surface background (what shows where a region is
         * missing or still loading); steps 1..N blit the baked regions, each
         * 1:1 because the host baked them at the view's pixels-per-tile; and
         * a map that is not loaded has no regions but its loading bar. */
        int step = frame->scrollbar_step;
        if( step == 0 )
        {
            out->kind = TORIRSRC_FILL_RECT;
            out->u.fill_rect.x = desc->x;
            out->u.fill_rect.y = desc->y;
            out->u.fill_rect.w = desc->w;
            out->u.fill_rect.h = desc->h;
            out->u.fill_rect.argb = emit_color_argb(desc->color, 0);
            out->u.fill_rect.scissor_x = desc->clip.x;
            out->u.fill_rect.scissor_y = desc->clip.y;
            out->u.fill_rect.scissor_w = desc->clip.w;
            out->u.fill_rect.scissor_h = desc->clip.h;
            out->u.fill_rect.filled = 1;
            return true;
        }
        /* After the tiles, the loading bar of a map that is not loaded. */
        if( step - 1 >= desc->worldmap_tile_count )
        {
            int const item = step - 1 - desc->worldmap_tile_count;
            if( !desc->worldmap_loading_items || item >= desc->worldmap_loading_count )
                return false;
            return frame_emit_overlay_item(
                &desc->worldmap_loading_items[item], desc->clip.x, desc->clip.y, desc->clip.w, desc->clip.h, out);
        }
        if( !desc->worldmap_tiles )
            return false;
        {
            struct UITreeWorldMapTile const* tile = &desc->worldmap_tiles[step - 1];
            if( tile->scene_id <= 0 )
                return false;
            out->kind = TORIRSRC_SPRITE;
            out->u.sprite.scene_id = tile->scene_id;
            out->u.sprite.atlas_index = tile->atlas_index;
            out->u.sprite.x = tile->x;
            out->u.sprite.y = tile->y;
            out->u.sprite.w = tile->w;
            out->u.sprite.h = tile->h;
            /* if3 is the renderers' "scale to the destination box" flag, in both
             * the software and GL paths. */
            out->u.sprite.if3 = (uint8_t)(tile->scaled ? 1 : 0);
            out->u.sprite.scissor_x = desc->clip.x;
            out->u.sprite.scissor_y = desc->clip.y;
            out->u.sprite.scissor_w = desc->clip.w;
            out->u.sprite.scissor_h = desc->clip.h;
            return true;
        }
    }

    case UITREE_EMIT_ENTITY_OVERLAY:
    {
        /* One primitive per multi-step (reference drawEntities emits a health
         * bar as two rects and a hitsplat as sprite + shadow text + text).
         * Coordinates are absolute screen px; the desc box is the world
         * viewport, which is also the clip — the reference draws these with
         * Pix2D clipped to the scene viewport. */
        struct UITreeEntityOverlay const* item;
        int clip_x;
        int clip_y;
        int clip_w;
        int clip_h;
        if( !desc->entity_overlays || frame->scrollbar_step >= desc->entity_overlay_count )
            return false;
        item = &desc->entity_overlays[frame->scrollbar_step];

        /* The world viewport, narrowed by the primitive's own box when it has
         * one. Intersecting rather than replacing: an item clip is always an
         * extra cut inside the scene, never a licence to draw outside it. */
        clip_x = desc->clip.x;
        clip_y = desc->clip.y;
        clip_w = desc->clip.w;
        clip_h = desc->clip.h;
        if( item->clip_w > 0 && item->clip_h > 0 )
        {
            int right = clip_x + clip_w;
            int bottom = clip_y + clip_h;
            if( item->clip_x > clip_x )
                clip_x = item->clip_x;
            if( item->clip_y > clip_y )
                clip_y = item->clip_y;
            if( item->clip_x + item->clip_w < right )
                right = item->clip_x + item->clip_w;
            if( item->clip_y + item->clip_h < bottom )
                bottom = item->clip_y + item->clip_h;
            clip_w = right - clip_x;
            clip_h = bottom - clip_y;
            if( clip_w <= 0 || clip_h <= 0 )
                return false;
        }

        return frame_emit_overlay_item(item, clip_x, clip_y, clip_w, clip_h, out);
    }

    case UITREE_EMIT_DEBUG_OVERLAY:
    {
        /* One display-list primitive per multi-step. The prims are already in
         * absolute screen pixels and carry their own scissor box, so this is a
         * straight field copy — no layout, no measurement, no allocation. */
        struct ToriRSChromePrim const* prim;
        int font_id;

        if( !desc->debug_prims || frame->scrollbar_step >= desc->debug_prim_count )
            return false;
        assert(desc->debug_faces);
        prim = &desc->debug_prims[frame->scrollbar_step];

        if( prim->kind == TORIRS_CHROME_PRIM_TEXT )
        {
            if( !prim->text || prim->text[0] == '\0' )
                return false;
            if( prim->font_slot < 0 || prim->font_slot >= TORIRS_CHROME_FONT_SLOT_COUNT )
                return false;
            font_id = desc->debug_faces->font_id[prim->font_slot];
            /* >= 0: scene font ids are cache ids, and 0 is a real one. A
             * negative id means the host never registered that baked face. */
            if( font_id < 0 )
                return false;
            out->kind = TORIRSRC_FONT;
            out->u.font.font_id = font_id;
            out->u.font.text = prim->text;
            out->u.font.x = prim->x;
            out->u.font.y = prim->y;
            out->u.font.color = (int)prim->color;
            out->u.font.shadowed = prim->shadowed;
            /* The overlay lays out from the baked advance tables and places a
             * baseline, matching ToriDraw2D_DrawString's `y -= line_height`. */
            out->u.font.baseline = prim->baseline;
            /* The chrome's text is plain: its labels, captions, rows and
             * tooltips are the plugins' and its own, and every byte of them
             * is drawn as typed -- `<` included (owner, 2026-12-03: "Do not
             * allow markup"). The one place that says so, for every
             * renderer; the chrome measures with the same rule (its advance
             * tables are per byte). */
            out->u.font.plain = 1;
            out->u.font.scissor_x = prim->clip.x;
            out->u.font.scissor_y = prim->clip.y;
            out->u.font.scissor_w = prim->clip.w;
            out->u.font.scissor_h = prim->clip.h;
            return true;
        }

        if( prim->kind == TORIRS_CHROME_PRIM_SPRITE )
        {
            int atlas;

            /* A prim carrying its own scene id (a model-view preview) blits
             * that sprite directly; only slot-addressed prims go through the
             * baked-skin mapping. */
            if( prim->sprite_scene_id > 0 )
            {
                out->kind = TORIRSRC_SPRITE;
                out->u.sprite.scene_id = prim->sprite_scene_id;
                out->u.sprite.atlas_index = 0;
                out->u.sprite.x = prim->x;
                out->u.sprite.y = prim->y;
                out->u.sprite.w = prim->w;
                out->u.sprite.h = prim->h;
                out->u.sprite.if3 = prim->w > 0 && prim->h > 0;
                out->u.sprite.trans = prim->trans;
                out->u.sprite.scissor_x = prim->clip.x;
                out->u.sprite.scissor_y = prim->clip.y;
                out->u.sprite.scissor_w = prim->clip.w;
                out->u.sprite.scissor_h = prim->clip.h;
                return true;
            }

            if( prim->sprite_slot < 0 || prim->sprite_slot >= TORIRS_CHROME_SKIN_SLOT_COUNT )
                return false;
            atlas = desc->debug_faces->skin_atlas[prim->sprite_slot];
            /* No skin uploaded for this slot. The chrome only emits these once
             * the host set the matching skin_avail bit, so reaching here means
             * the two disagree -- draw nothing rather than blit slot 0 of some
             * unrelated scene. */
            if( desc->debug_faces->skin_scene_id < 0 || atlas < 0 )
                return false;
            out->kind = TORIRSRC_SPRITE;
            out->u.sprite.scene_id = desc->debug_faces->skin_scene_id;
            out->u.sprite.atlas_index = atlas;
            out->u.sprite.x = prim->x;
            out->u.sprite.y = prim->y;
            /* 0 stays "blit at the sprite's own size" -- tiling emits one prim
             * per copy and asks for that. A non-zero box is the chrome drawing
             * a 1x image at a scaled size, or stretching the grip's middle
             * piece over the run between its caps.
             *
             * `if3` is the renderer's flag for "scale the image into w x h"
             * rather than a statement about where the sprite came from, and
             * without it the destination box is read and then ignored: a 3x
             * chrome drew 16px arrows in a 48px bar. Set only when a box was
             * actually asked for, so native tiling keeps the plain-blit path. */
            out->u.sprite.w = prim->w;
            out->u.sprite.h = prim->h;
            out->u.sprite.if3 = prim->w > 0 && prim->h > 0;
            out->u.sprite.scissor_x = prim->clip.x;
            out->u.sprite.scissor_y = prim->clip.y;
            out->u.sprite.scissor_w = prim->clip.w;
            out->u.sprite.scissor_h = prim->clip.h;
            return true;
        }

        if( prim->kind == TORIRS_CHROME_PRIM_LINE )
        {
            out->kind = TORIRSRC_LINE;
            out->u.line.x = prim->x;
            out->u.line.y = prim->y;
            out->u.line.w = prim->w;
            out->u.line.h = prim->h;
            out->u.line.argb = emit_color_argb((int)prim->color, prim->trans);
            out->u.line.line_width = prim->line_width > 0 ? prim->line_width : 1;
            out->u.line.line_direction = prim->line_direction;
            out->u.line.scissor_x = prim->clip.x;
            out->u.line.scissor_y = prim->clip.y;
            out->u.line.scissor_w = prim->clip.w;
            out->u.line.scissor_h = prim->clip.h;
            return true;
        }

        /* RECT. filled == 0 reaches ToriDraw2D_DrawRectOutline, which is what
         * makes a bordered background one primitive instead of four. */
        out->kind = TORIRSRC_FILL_RECT;
        out->u.fill_rect.x = prim->x;
        out->u.fill_rect.y = prim->y;
        out->u.fill_rect.w = prim->w;
        out->u.fill_rect.h = prim->h;
        /* Prims carry 0xRRGGBB, the same convention the UITree colour fields
         * use; the alpha byte is this layer's to supply. ToriDraw2D_FillRect
         * early-outs on alpha 0, so a raw copy here draws nothing at all. The
         * prim's own trans is the reference's 0-opaque..255-invisible sense,
         * which emit_color_argb already speaks -- the dropdown's row bands are
         * the cache's `cc_settrans` values unchanged. */
        out->u.fill_rect.argb = emit_color_argb((int)prim->color, prim->trans);
        out->u.fill_rect.filled = prim->filled;
        out->u.fill_rect.scissor_x = prim->clip.x;
        out->u.fill_rect.scissor_y = prim->clip.y;
        out->u.fill_rect.scissor_w = prim->clip.w;
        out->u.fill_rect.scissor_h = prim->clip.h;
        return true;
    }

    case UITREE_EMIT_WORLD:
    case UITREE_EMIT_NONE:
        return false;
    }

    return false;
}

/* TORIRS_VP_DEBUG, read once -- this runs once per frame, so the getenv was
 * cheap, but leaving one live getenv on the frame path invites the next one. */
static int
vp_debug_armed(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = ToriTelemetry_DebugEnv("TORIRS_VP_DEBUG") ? 1 : 0;
    return armed;
}

void
ToriRS_Frame_BuildWorldViewPort(
    struct UITreeEmitDesc const* desc,
    int canvas_w,
    int canvas_h,
    struct ToriDraw_ViewPort* out)
{
    assert(desc);
    assert(out);

    /* width/height are the *world box*, not the canvas (v1
     * GameRunescape_UpdateWorldViewport). The raster centers the projection at
     * width/2 while the perspective texture kernel anchors its uv basis at the
     * center of the clip rect; feeding the canvas size here moved the geometry
     * center to the canvas center and left the texture basis on the box center,
     * skewing every textured face by that difference. Only `stride` stays the
     * canvas width — the pixel buffer is still the full frame. */
    memset(out, 0, sizeof(*out));
    out->width = desc->w > 0 ? desc->w : canvas_w;
    out->height = desc->h > 0 ? desc->h : canvas_h;
    out->stride = canvas_w;
    out->x_center = desc->x + desc->w / 2;
    out->y_center = desc->y + desc->h / 2;
    /* Clip to the world box intersected with the node's inherited clip rect.
     * The emit walk hands every desc its *parent's* clip, which for the
     * screen-anchored world node is the whole canvas — a 2D draw is bounded by
     * its own w/h anyway, but 3D geometry fills whatever the scissor allows, so
     * the box has to be folded in here or the scene paints over the chrome (and
     * the texture kernel's clip-center basis drifts off x_center/y_center). */
    {
        int box_right = desc->x + out->width;
        int box_bottom = desc->y + out->height;
        int clip_right = desc->clip.x + desc->clip.w;
        int clip_bottom = desc->clip.y + desc->clip.h;

        out->clip_left = desc->x > desc->clip.x ? desc->x : desc->clip.x;
        out->clip_top = desc->y > desc->clip.y ? desc->y : desc->clip.y;
        out->clip_right = box_right < clip_right ? box_right : clip_right;
        out->clip_bottom = box_bottom < clip_bottom ? box_bottom : clip_bottom;
        /* The 3D pass sets its viewport straight from this desc, bypassing the
         * raster backend's per-command canvas clamp — a box anchored past a
         * screen edge has to be bounded here or it writes outside the buffer. */
        if( out->clip_left < 0 )
            out->clip_left = 0;
        if( out->clip_top < 0 )
            out->clip_top = 0;
        if( out->clip_right > canvas_w )
            out->clip_right = canvas_w;
        if( out->clip_bottom > canvas_h )
            out->clip_bottom = canvas_h;
        if( out->clip_right < out->clip_left )
            out->clip_right = out->clip_left;
        if( out->clip_bottom < out->clip_top )
            out->clip_bottom = out->clip_top;
    }
    /* TORIRS_VP_DEBUG=1: the raster/texture origin is the clip-rect center;
     * it must land on x_center/y_center or textured faces skew. */
    if( vp_debug_armed() )
        TORIRS_LOG("world_vp: desc=(%d,%d %dx%d) clip=(%d,%d %dx%d) canvas=%dx%d "
            "-> w=%d h=%d center=(%d,%d) raster_origin=(%d,%d)\n",
            desc->x, desc->y, desc->w, desc->h,
            desc->clip.x, desc->clip.y, desc->clip.w, desc->clip.h,
            canvas_w, canvas_h,
            out->width, out->height, out->x_center, out->y_center,
            out->clip_left + ((out->clip_right - out->clip_left) >> 1),
            out->clip_top + ((out->clip_bottom - out->clip_top) >> 1));
}

static void
build_begin_3d_from_world_emit(
    struct ToriRS_Frame* frame,
    struct UITreeEmitDesc const* desc,
    struct ToriRS_RenderCommand_Begin3D* out)
{
    assert(frame);
    assert(desc);
    assert(out);

    memset(out, 0, sizeof(*out));
    ToriRS_Frame_BuildWorldViewPort(desc, frame->canvas_w, frame->canvas_h, &out->view_port);

    if( frame->has_world_camera )
    {
        out->camera = frame->world_camera;
        out->camera_position.x = frame->cam_x;
        out->camera_position.y = frame->cam_y;
        out->camera_position.z = frame->cam_z;
    }
    else
    {
        out->camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
        out->camera.projection_scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;
        out->camera.near_plane_z = 50;
        out->camera.pitch = 128;
        out->camera.yaw = 0;
        out->camera.roll = 0;
    }
}

/*
 * TORIRS_EMIT_LOC=<loc_id>: trace the position of every draw command emitted
 * for that loc.
 *
 * This is the last place a loc's position is anything a human can read. After
 * this it is a camera-relative delta fed to the projection kernel, so a loc
 * that draws on the wrong tile and a loc that is *placed* on the wrong tile
 * look identical downstream. Printing the element's world position, the
 * camera, the delta the renderer receives, and the tile that world position
 * implies separates the two: `tile` disagreeing with `slot` means the build
 * placed it wrong, while both agreeing on a loc that visibly draws elsewhere
 * means the geometry (extent below) or the projection is responsible.
 *
 * Capped so a 200-frame run does not emit 200 identical lines per element.
 */
#define EMIT_LOC_DEBUG_MAX 12

static void
emit_loc_debug(
    struct ToriRS_Frame* frame,
    struct ToriDraw_SceneElement const* el,
    struct ToriDraw_Position const* rel,
    int element_id)
{
    static int budget = -1;
    static int want_loc = -1;
    struct ToriDraw_Position const place = ToriDraw_SceneElementPlace(frame->scene, el);
    struct WorldEntity_Scenery* scenery;

    if( budget < 0 )
    {
        char const* env = getenv("TORIRS_EMIT_LOC");
        want_loc = env ? (int)strtol(env, NULL, 0) : -1;
        budget = env ? EMIT_LOC_DEBUG_MAX : 0;
    }
    if( budget == 0 || want_loc < 0 )
        return;

    /* Negative-result cache. The lookup below is a linear walk of the scenery
     * pool, and it runs per element command per frame — thousands x thousands,
     * which drops the client to single-digit fps and makes the flag unusable
     * in the live session it exists for. An element's loc never changes, so a
     * miss stays a miss until the scene is rebuilt; keyed on load_seq so a
     * rebuild that recycles element ids cannot serve a stale answer. */
    {
        static int miss_key[4096];
        static unsigned miss_seq = (unsigned)-1;
        int const slot_idx = element_id & 4095;
        if( miss_seq != frame->world->load_seq )
        {
            memset(miss_key, -1, sizeof(miss_key));
            miss_seq = frame->world->load_seq;
        }
        if( miss_key[slot_idx] == element_id )
            return;

        scenery = SceneryElement_Get(frame->world, element_id);
        if( !scenery || scenery->loc_id != want_loc )
        {
            miss_key[slot_idx] = element_id;
            return;
        }
    }

    /* One line per element until the loc actually moves. Without this a live
     * session spends the whole budget re-printing an unchanging position every
     * frame, and the interesting event — a position that CHANGES, e.g. across
     * a scene rebuild — scrolls past unnoticed. The camera is deliberately not
     * part of the key: it moves constantly and is not what is being watched. */
    {
#define EMIT_LOC_SEEN_MAX 64
        static int seen_element[EMIT_LOC_SEEN_MAX];
        static int seen_x[EMIT_LOC_SEEN_MAX];
        static int seen_z[EMIT_LOC_SEEN_MAX];
        static int seen_yaw[EMIT_LOC_SEEN_MAX];
        static int seen_count;
        for( int i = 0; i < seen_count; i++ )
        {
            if( seen_element[i] != element_id )
                continue;
            if( seen_x[i] == place.x && seen_z[i] == place.z && seen_yaw[i] == place.yaw )
                return; /* unchanged since the last line for this element */
            seen_x[i] = place.x;
            seen_z[i] = place.z;
            seen_yaw[i] = place.yaw;
            goto emit;
        }
        /* Table full: stay silent rather than reprint an untracked element
         * every frame, which is what drowns the trace when a loc has more
         * instances on screen than the table holds. */
        if( seen_count >= EMIT_LOC_SEEN_MAX )
            return;
        seen_element[seen_count] = element_id;
        seen_x[seen_count] = place.x;
        seen_z[seen_count] = place.z;
        seen_yaw[seen_count] = place.yaw;
        seen_count++;
    }
emit:
    budget--;

    TORIRS_LOG(
        "emit_loc %d el=%d: world=(%d,%d,%d) yaw=%d cam=(%d,%d,%d) rel=(%d,%d,%d) "
        "tile=(%d,%d) slot=(%d,%d) lvl=%d\n",
        want_loc,
        element_id,
        place.x,
        place.y,
        place.z,
        place.yaw,
        frame->cam_x,
        frame->cam_y,
        frame->cam_z,
        rel->x,
        rel->y,
        rel->z,
        /* Anchor tile, NOT world_position >> 7. Placement centres a model over
         * its draw footprint, so a 2x2 loc anchored on tile 13 sits at fine
         * 1792 whose raw tile is 14 — printing that reads as an off-by-one
         * against `slot` on every even-footprint loc in the scene. Back the
         * footprint out so `tile` and `slot` are directly comparable and only
         * differ when something is actually wrong. */
        (place.x - 64 * scenery->draw_size_x) >> 7,
        (place.z - 64 * scenery->draw_size_z) >> 7,
        scenery->grid_position.x,
        scenery->grid_position.z,
        scenery->grid_position.level);

    /* The geometry the projection will actually receive, in model-local units.
     * Reported here rather than from the build-time capture because anything
     * that rewrote vertices after the build (animation frames, contour ground)
     * is already applied by now. */
    if( ToriDraw_ModelKindIsFull(el->model.kind) && el->model.u.model.model )
    {
        struct ToriDraw_Model const* m = el->model.u.model.model;
        if( m->vertex_count > 0 )
        {
            int xmin = m->vertices_x[0], xmax = m->vertices_x[0];
            int zmin = m->vertices_z[0], zmax = m->vertices_z[0];
            for( int v = 1; v < m->vertex_count; v++ )
            {
                if( m->vertices_x[v] < xmin ) xmin = m->vertices_x[v];
                if( m->vertices_x[v] > xmax ) xmax = m->vertices_x[v];
                if( m->vertices_z[v] < zmin ) zmin = m->vertices_z[v];
                if( m->vertices_z[v] > zmax ) zmax = m->vertices_z[v];
            }
            TORIRS_LOG(
                "          extent x[%d..%d] z[%d..%d] -> world x[%d..%d] z[%d..%d] "
                "tiles x[%d..%d] z[%d..%d] (pre-yaw)\n",
                xmin,
                xmax,
                zmin,
                zmax,
                place.x + xmin,
                place.x + xmax,
                place.z + zmin,
                place.z + zmax,
                (place.x + xmin) >> 7,
                (place.x + xmax) >> 7,
                (place.z + zmin) >> 7,
                (place.z + zmax) >> 7);
        }
    }
}

/* Painter-command stepping (see torirs_frame.h). -2 = env not read yet. */
static int g_paint_limit = -2;
static int g_paint_limit_step = -2;
static long g_paint_limit_step_at = 0; /* TORIRS_PAINT_LIMIT_STEP_AT */
static long g_paint_limit_frame = 0;

static void
paint_limit_init(void)
{
    if( g_paint_limit == -2 )
    {
        char const* env = getenv("TORIRS_PAINT_LIMIT");
        g_paint_limit = (env && env[0]) ? (int)strtol(env, NULL, 0) : -1;
        if( g_paint_limit < -1 )
            g_paint_limit = -1;
    }
    if( g_paint_limit_step == -2 )
    {
        char const* env = getenv("TORIRS_PAINT_LIMIT_STEP");
        g_paint_limit_step = (env && env[0]) ? (int)strtol(env, NULL, 0) : 0;
        env = getenv("TORIRS_PAINT_LIMIT_STEP_AT");
        g_paint_limit_step_at = (env && env[0]) ? strtol(env, NULL, 0) : 0;
    }
}

void
ToriRS_Frame_PaintLimitSet(int limit)
{
    paint_limit_init();
    g_paint_limit = limit < 0 ? -1 : limit;
}

int
ToriRS_Frame_PaintLimitGet(void)
{
    paint_limit_init();
    return g_paint_limit;
}

/*
 * TORIRS_ONLY_LOC=<id>[,<id>...] — draw ONLY scenery whose loc id is listed,
 * and no terrain at all. Everything else in the world pass is dropped, so the
 * named locs stand alone against the cleared frame.
 *
 * A screenshot of a wall inside a cave cannot answer "is this one loc or three,
 * and are they moving together" — the neighbouring cliff, the floor and the
 * lava all read as part of the same rock, and an occluding loc in front hides
 * exactly the seam in question. Isolating the locs makes the seam the only
 * thing on screen. Built for the Inferno seal (30337 / 30338 / 30336 and their
 * state2 ids), where three separately-animated pieces have to look like one
 * wall face going down.
 *
 * Debug-only and off unless the variable is set: parsed once, then a linear
 * scan of at most ONLY_LOC_MAX ids per emitted element.
 */
#define ONLY_LOC_MAX 16
static int g_only_loc[ONLY_LOC_MAX];
static int g_only_loc_count = -1;

static void
only_loc_init(void)
{
    char const* env;
    char const* p;

    if( g_only_loc_count >= 0 )
        return;
    g_only_loc_count = 0;
    env = getenv("TORIRS_ONLY_LOC");
    if( !env )
        return;
    for( p = env; *p && g_only_loc_count < ONLY_LOC_MAX; )
    {
        char* end;
        long v = strtol(p, &end, 0);
        if( end == p )
            break;
        g_only_loc[g_only_loc_count++] = (int)v;
        p = (*end == ',') ? end + 1 : end;
    }
    TORIRS_LOG("only_loc: %d id(s), terrain suppressed\n", g_only_loc_count);
}

static bool
frame_only_loc_allows(
    struct World* world,
    int cmd_kind,
    int element_id)
{
    struct WorldEntity_Scenery* sc;

    only_loc_init();
    if( g_only_loc_count <= 0 )
        return true;
    if( cmd_kind != PNTR_CMD_ELEMENT )
        return false; /* terrain and pick-only commands */
    sc = SceneryElement_Get(world, element_id);
    if( !sc )
        return false;
    for( int i = 0; i < g_only_loc_count; i++ )
        if( sc->loc_id == g_only_loc[i] )
            return true;
    return false;
}

/* --- SAILING_PLAN C3: the descent stack -------------------------------- */

/**
 * `TORIRS_WEV_DEBUG=1` — print the composed transform for every view the drain
 * descends into.
 *
 * A hull at the wrong place and a hull that is not drawn at all look identical
 * from outside; this is where the difference is legible, because the offset it
 * prints can be read against the camera. It is how the deck was caught floating
 * 600 units up — the terrain sample had run at the wrong level.
 *
 * Read once, not per view: this is on the per-frame drain path.
 * @see app_wev_debug_enabled
 */
static void
frame_lookahead_reset(struct ToriRS_Frame* frame)
{
    assert(frame);
    for( int i = 0; i < TORIRS_FRAME_LOOKAHEAD_RING; i++ )
        frame->lookahead_index[i] = -1;
}

/*
 * TORIRS_FRAME_TERRAIN_ID: 1 (default) takes a terrain command's element id
 * from the command itself -- the painter stamps it from its own per-tile
 * table when it emits -- instead of resolving it through the world's terrain
 * entity pool (index arithmetic, the pool's active bit, the entity record,
 * its element_id: two to three dependent loads into a ~43K-entry pool per
 * terrain command, 763 of them a frame). 0 keeps the pool lookup (the
 * control arm). Debug builds check the two agree. Read once.
 */
static int
frame_terrain_id_from_command(void)
{
    static int cached = -1;

    if( cached < 0 )
    {
        char const* v = getenv("TORIRS_FRAME_TERRAIN_ID");

        cached = (v && v[0] == '0') ? 0 : 1;
    }
    return cached;
}

/*
 * TORIRS_FRAME_TRIM: 1 (default) applies the per-command trims -- the scene
 * event queue pointer taken once a frame, one validity walk for the element
 * instead of IsLive followed by Get, and both cache lines of the 112-byte
 * element warmed by the data prefetch step. 0 is the control arm. Read once.
 */
static int
frame_trim_enabled(void)
{
    static int cached = -1;

    if( cached < 0 )
    {
        char const* v = getenv("TORIRS_FRAME_TRIM");

        cached = (v && v[0] == '0') ? 0 : 1;
    }
    return cached;
}

/*
 * TORIRS_FRAME_PREFETCH_MODEL: how deep the emit loop's prefetch pipeline
 * runs. 0 = the element node and data only (the original), 1 = plus the
 * model struct (the default), 2 = plus the model's vertex and face arrays.
 *
 * Measured on the Moto X (Lumbridge, 1,641 commands a frame, CPU ms per
 * frame, two runs each, arms interleaved): 0 = 14.67 / 14.78, 1 = 14.07 /
 * 14.50, 2 = 14.41 / 14.88. The model step takes FastCull from 0.81 to 0.29
 * ms and the projection kernel from 0.76 to 0.70 by having the model's
 * counts, array pointers and bounds cylinder warm when the renderer
 * projects the command. The array step warms the kernel further (0.70 ->
 * 0.50) but its six pointer reads and six PLDs per command cost the emit
 * loop 0.4 ms -- more than they save -- so it is off. Read once.
 */
static int
frame_prefetch_model_mode(void)
{
    static int cached = -1;

    if( cached < 0 )
    {
        char const* v = getenv("TORIRS_FRAME_PREFETCH_MODEL");

        cached = 1;
        if( v && (v[0] == '0' || v[0] == '2') )
            cached = v[0] - '0';
    }
    return cached;
}

/*
 * The element id painter command `index` names, resolved in the CURRENT view
 * world -- the caller has checked no view marker lies between here and it --
 * and remembered in the frame's lookahead ring so the prefetch steps and the
 * command's own turn share one resolution. -1 for a command that names no
 * element (a marker, an unknown kind, a dead tile).
 */
static int
frame_lookahead_element_id(
    struct ToriRS_Frame* frame,
    int index)
{
    int const slot = index & (TORIRS_FRAME_LOOKAHEAD_RING - 1);
    const struct PaintersElementCommand* cmd;
    int element_id;

    assert(frame);
    assert(index >= 0);
    assert(index < frame->painters->command_count);

    if( frame->lookahead_index[slot] == index )
        return frame->lookahead_id[slot];

    cmd = &frame->painters->commands[index];
    if( cmd->_bf_kind == PNTR_CMD_ELEMENT )
    {
        element_id = painter_command_element_id(cmd);
        assert(element_id == cmd->_element_id);
    }
    else if( cmd->_bf_kind == PNTR_CMD_TERRAIN || cmd->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY )
    {
        if( frame_terrain_id_from_command() )
        {
            element_id = cmd->_element_id;
            assert(
                element_id == World_TerrainElementAt(
                                  frame->view_stack[frame->view_depth].world,
                                  (int)cmd->_terrain._bf_terrain_x,
                                  (int)cmd->_terrain._bf_terrain_z,
                                  (int)cmd->_terrain._bf_terrain_y));
        }
        else
            element_id = World_TerrainElementAt(
                frame->view_stack[frame->view_depth].world,
                (int)cmd->_terrain._bf_terrain_x,
                (int)cmd->_terrain._bf_terrain_z,
                (int)cmd->_terrain._bf_terrain_y);
    }
    else
        element_id = -1;
    /* What that place shows while the world is still coming in. */
    if( frame->scene->stream || frame->scene->zones_shown < frame->scene->zones_live )
        element_id = ToriDraw_SceneElementShown(frame->scene, element_id);

    frame->lookahead_index[slot] = index;
    frame->lookahead_id[slot] = element_id;
    return element_id;
}

int
ToriRS_FrameLookaheadElementId(
    const struct ToriRS_Frame* frame,
    int distance)
{
    int index;
    int slot;

    assert(frame);
    assert(distance >= 1);
    assert(distance <= 3);
    if( !frame->in_world || !frame->painters )
        return -1;
    index = frame->painters_index - 1 + distance;
    if( index < 0 || index >= frame->painters->command_count )
        return -1;
    slot = index & (TORIRS_FRAME_LOOKAHEAD_RING - 1);
    if( frame->lookahead_index[slot] != index )
        return -1;
    return frame->lookahead_id[slot];
}

bool
ToriRS_FrameHasWorldPassAhead(const struct ToriRS_Frame* frame)
{
    int i;

    assert(frame);
    if( frame->in_world )
        return true;
    /* The emit list is the interface's: a few hundred descs at most, and a
     * consumer asks once per pass. */
    for( i = frame->emit_index; i < frame->emit_count; i++ )
        if( frame->emit_cmds[i].kind == UITREE_EMIT_WORLD )
            return true;
    return false;
}

static int
frame_wev_debug_enabled(void)
{
    static int cached = -1;

    if( cached < 0 )
    {
        char const* v = ToriTelemetry_DebugEnv("TORIRS_WEV_DEBUG");

        cached = (v && v[0] && v[0] != '0') ? 1 : 0;
    }
    return cached;
}

/**
 * PNTR_CMD_BEGIN_WORLD: compose this view's transform onto the stack top.
 *
 * With the parent already reduced to `root = R(Y) * p + O`, one more level of
 * `p -> R(y) * (local + recenter) + translate` gives
 *   Y' = Y + y
 *   O' = R(Y) * (R(y) * recenter + translate) + O
 * which is why an element pays one rotate no matter how deeply it nests. The
 * vertical axis never rotates, so O'.y is a plain sum.
 */
static void
frame_view_push(
    struct ToriRS_Frame* frame,
    int view_id)
{
    const struct ToriRS_FrameViewXform* xf;
    int depth;
    int parent_yaw;
    int rx;
    int rz;
    int cs;
    int sn;
    int px;
    int pz;

    assert(frame);
    assert(view_id > 0);
    assert(view_id < TORIRS_FRAME_MAX_VIEWS);
    /* The painter caps its own descent at PAINTER_MAX_WORLD_VIEWS, which is the
     * same 16, so a deeper stack than this is a corrupt command stream. */
    assert(frame->view_depth + 1 < TORIRS_FRAME_MAX_VIEWS);

    depth = frame->view_depth;
    parent_yaw = frame->view_stack[depth].yaw;
    xf = &frame->views[view_id];

    frame->view_depth = depth + 1;
    frame->dbg_view_traced = false;
    if( !xf->live )
    {
        /* The painter descended into a view the App never bound this frame.
         * Carry the parent's transform through so the stack still balances and
         * the geometry lands somewhere sane rather than at the origin. */
        frame->view_stack[depth + 1] = frame->view_stack[depth];
        frame->view_stack[depth + 1].view_id = view_id;
        return;
    }

    /* R(yaw) * recenter */
    cs = ToriDraw_Cos(xf->yaw);
    sn = ToriDraw_Sin(xf->yaw);
    rx = (xf->recenter_x * cs + xf->recenter_z * sn) >> 16;
    rz = (xf->recenter_z * cs - xf->recenter_x * sn) >> 16;
    rx += xf->translate_x;
    rz += xf->translate_z;

    /* R(parent_yaw) * that */
    cs = ToriDraw_Cos(parent_yaw);
    sn = ToriDraw_Sin(parent_yaw);
    px = (rx * cs + rz * sn) >> 16;
    pz = (rz * cs - rx * sn) >> 16;

    frame->view_stack[depth + 1].world = xf->world ? xf->world : frame->view_stack[depth].world;
    frame->view_stack[depth + 1].off_x = frame->view_stack[depth].off_x + px;
    frame->view_stack[depth + 1].off_z = frame->view_stack[depth].off_z + pz;
    frame->view_stack[depth + 1].off_y = frame->view_stack[depth].off_y +
        (int)(frame->view_stack[depth].scale_y *
              (xf->translate_y + xf->flatten_scale * xf->flatten_y_offset));
    frame->view_stack[depth + 1].scale_y =
        frame->view_stack[depth].scale_y * xf->flatten_scale;
    frame->view_stack[depth + 1].flat_hsl = xf->flat_hsl >= 0
        ? xf->flat_hsl : frame->view_stack[depth].flat_hsl;
    frame->view_stack[depth + 1].flat =
        xf->flat || xf->flat_hsl >= 0 || frame->view_stack[depth].flat;
    frame->view_stack[depth + 1].yaw = (parent_yaw + xf->yaw) & 0x7ff;
    frame->view_stack[depth + 1].view_id = view_id;

    if( frame_wev_debug_enabled() )
        fprintf(
            stderr,
            "wev: XFORM view %d recenter %d,%d translate %d,%d,%d yaw %d -> "
            "off %d,%d,%d (cam %d,%d,%d)\n",
            view_id,
            xf->recenter_x,
            xf->recenter_z,
            xf->translate_x,
            xf->translate_y,
            xf->translate_z,
            xf->yaw,
            frame->view_stack[depth + 1].off_x,
            frame->view_stack[depth + 1].off_y,
            frame->view_stack[depth + 1].off_z,
            frame->cam_x,
            frame->cam_y,
            frame->cam_z);
}

/** PNTR_CMD_END_WORLD. A close at depth 0 is an unbalanced command stream. */
static void
frame_view_pop(
    struct ToriRS_Frame* frame,
    int view_id)
{
    assert(frame);
    assert(view_id > 0);
    assert(view_id < TORIRS_FRAME_MAX_VIEWS);
    assert(frame->view_depth > 0);
    assert(frame->view_stack[frame->view_depth].view_id == view_id);
    /* Only the asserts above read it; NDEBUG drops them. */
    (void)view_id;
    frame->view_depth--;
}

/** Deck-local -> root space. Element yaw composes additively with the stack. */
static struct ToriDraw_Position
frame_view_apply(
    const struct ToriRS_Frame* frame,
    const struct ToriDraw_Position* local)
{
    struct ToriDraw_Position out = *local;
    int depth;
    int yaw;
    int cs;
    int sn;

    assert(frame);
    assert(local);

    depth = frame->view_depth;
    if( depth == 0 )
        return out;

    yaw = frame->view_stack[depth].yaw;
    cs = ToriDraw_Cos(yaw);
    sn = ToriDraw_Sin(yaw);
    out.x = ((local->x * cs + local->z * sn) >> 16) + frame->view_stack[depth].off_x;
    out.z = ((local->z * cs - local->x * sn) >> 16) + frame->view_stack[depth].off_z;
    out.y = (int)(local->y * frame->view_stack[depth].scale_y) +
            frame->view_stack[depth].off_y;
    out.yaw = ToriDraw_NormalizeAngle(local->yaw + yaw);
    return out;
}

static bool
try_emit_world_draw_model(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out)
{
    int paint_limit;

    assert(frame);
    assert(out);

    if( !frame->world || !frame->painters || !frame->scene )
        return false;
    /* The renderer's world went onto the replace path inside this frame,
     * after the app built its emit list -- a GPU lost at the frame's start
     * (a D3D9 Reset): nothing of the world is drawn, not even the entities
     * standing on it (they would float on the clear colour); the next frame's
     * list carries the loading box (ToriDraw_SceneWorldPending). Not on the
     * world-only iterator, which reads no scene state. */
    if( !frame->world_only && ToriDraw_SceneWorldPending(frame->scene) )
        return false;

    /*
     * A tile marker staged against a command already consumed goes first.
     *
     * This is the whole of "not always on top": the wash is the same overlay
     * primitive it has always been, and the only thing that changed is that it
     * leaves here, between the tile's ground and the things standing on the
     * tile, instead of from the entity-overlay list after the scene. Drained
     * before the next command is consumed, so a mark placed after command i is
     * drawn before command i+1 -- which is what puts the player over it.
     *
     * An item the conversion declines (a degenerate run) is skipped and the
     * cursor still advances: a mark that cannot become a command must not stop
     * the walk, and the loop is what turns "no command" into "try the next".
     *
     * Not on the world-only iterator. That one exists to hand a worker thread
     * the MODEL commands to project and sort ahead of the draw; it is not the
     * stream that reaches a framebuffer, and a 2D primitive in it would be a
     * command that lane has no job for.
     */
    while( !frame->world_only &&
           frame->world_tile_mark_cursor < frame->world_tile_mark_count )
    {
        struct ToriRS_WorldTileMark const* mark =
            &frame->world_tile_marks[frame->world_tile_mark_cursor];

        assert(mark->after_command >= 0);
        if( mark->after_command >= frame->painters_index )
            break;
        frame->world_tile_mark_cursor++;
        if( frame_emit_overlay_item(
                &mark->item,
                mark->item.clip_x,
                mark->item.clip_y,
                mark->item.clip_w,
                mark->item.clip_h,
                out) )
            return true;
    }

    /* Truncate the stream at the cap: commands past it simply do not exist
     * this frame, so the raster shows the scene as of paint N. The index
     * counts every consumed command, drawn or dropped, so a cap position
     * names the same command on every frame of the same scene. */
    paint_limit = ToriRS_Frame_PaintLimitGet();

    while( frame->painters_index < frame->painters->command_count )
    {
        if( paint_limit >= 0 && frame->painters_index >= paint_limit )
            break;
        struct PaintersElementCommand* cmd =
            &frame->painters->commands[frame->painters_index++];
        int element_id = -1;
        struct ToriDraw_SceneElement* el;
        struct ToriDraw_Position rel;
        struct ToriDraw_Position place;
        struct ToriDraw_Position abs_pos;
        struct World* view_world;

        /*
         * Warm the next commands' lines while this one is worked on. Painter
         * order is depth order, so every element here is a cold line, and
         * the walk was measured spending its time on exactly that load.
         *
         * A four-deep pipeline, one line class per step, each step reading
         * only what the step before it fetched: the pool NODE at +4, the
         * element DATA at +3 (read off the node), the MODEL struct at +2
         * (read off the data), the model's vertex and face ARRAYS at +1
         * (read off the model). The renderer projects and sorts the command
         * the moment it is handed over, so +1 is the last chance for the
         * arrays. Terrain commands resolve their element through the world's
         * tile pool; that lookup runs once, here, and the ring remembers it.
         * TORIRS_FRAME_PREFETCH_MODEL=0 keeps only the two element steps
         * (the A/B control arm); 1 adds the model step.
         */
        {
            int const cur = frame->painters_index - 1;
            int const count = frame->painters->command_count;
            int const depth = 2 + frame_prefetch_model_mode();
            int reach = cur;
            int i;
            /* A view marker between here and a command moves the world the
             * command resolves in: stop the lookahead at the marker.
             *
             * The walk starts at `cur` itself, not at cur + 1. The markers are
             * consumed BELOW this block, so while the current command is one,
             * the view it opens (or closes) is not on the stack yet: every
             * command after it would be resolved against the outgoing view's
             * world and the ring would remember that answer for the command's
             * own turn. A marker therefore prefetches nothing; the command
             * after it resolves at its own turn, under its own view. */
            for( i = cur; i <= cur + depth && i < count; i++ )
            {
                uint32_t const kind = frame->painters->commands[i]._bf_kind;
                if( kind == PNTR_CMD_BEGIN_WORLD || kind == PNTR_CMD_END_WORLD )
                    break;
                reach = i;
            }
            if( reach >= cur + depth )
                ToriDraw_SceneElementPrefetchNode(
                    frame->scene, frame_lookahead_element_id(frame, cur + depth));
            if( reach >= cur + depth - 1 )
            {
                if( frame_trim_enabled() )
                    ToriDraw_SceneElementPrefetchDataBothLines(
                        frame->scene, frame_lookahead_element_id(frame, cur + depth - 1));
                else
                    ToriDraw_SceneElementPrefetchData(
                        frame->scene, frame_lookahead_element_id(frame, cur + depth - 1));
            }
            if( depth >= 3 && reach >= cur + depth - 2 )
                ToriDraw_SceneElementPrefetchModel(
                    frame->scene, frame_lookahead_element_id(frame, cur + depth - 2));
            if( depth >= 4 && reach >= cur + 1 )
                ToriDraw_SceneElementPrefetchArrays(
                    frame->scene, frame_lookahead_element_id(frame, cur + 1));
        }

        /* The descent markers are bookkeeping, not draws: they move the view
         * stack and are consumed here, ahead of every filter below, so a
         * TORIRS_ONLY_LOC or TORIRS_PAINT_LIMIT run cannot desync the stack. */
        if( cmd->_bf_kind == PNTR_CMD_BEGIN_WORLD )
        {
            /* A refused descent is an adjacent empty pair. Consume it without
             * another context: at the registry bound even that empty push
             * would require a seventeenth frame. */
            if( frame->painters_index < frame->painters->command_count )
            {
                const struct PaintersElementCommand* next =
                    &frame->painters->commands[frame->painters_index];
                if( next->_bf_kind == PNTR_CMD_END_WORLD &&
                    next->_entity._bf_entity == cmd->_entity._bf_entity )
                { ++frame->painters_index; continue; }
            }
            frame_view_push(frame, (int)cmd->_entity._bf_entity);
            continue;
        }
        if( cmd->_bf_kind == PNTR_CMD_END_WORLD )
        {
            frame_view_pop(frame, (int)cmd->_entity._bf_entity);
            continue;
        }

        assert(frame->view_depth >= 0);
        assert(frame->view_depth < TORIRS_FRAME_MAX_VIEWS);
        view_world = frame->view_stack[frame->view_depth].world;
        bool flat = frame->view_stack[frame->view_depth].flat;
        bool recolour = frame->view_stack[frame->view_depth].flat_hsl >= 0;
        if( flat && cmd->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY ) continue;

        if( cmd->_bf_kind == PNTR_CMD_ELEMENT || cmd->_bf_kind == PNTR_CMD_TERRAIN ||
            cmd->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY )
            element_id = frame_lookahead_element_id(frame, frame->painters_index - 1);
        else
            continue;
        /* A zone not in yet draws nothing, and its ground can be walked on:
         * the tile's own mesh is there, to be picked only. */
        bool pick_only = cmd->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY;
        if( element_id < 0 && (frame->scene->stream || frame->scene->zones_live > 0) &&
            cmd->_bf_kind != PNTR_CMD_ELEMENT && !flat )
        {
            element_id = cmd->_element_id;
            pick_only = true;
        }

        /* TORIRS_FRAME_DEBUG: a painted command that never becomes a draw. The
         * painter emitting a command is not the same as geometry reaching the
         * raster — a dead element id or a model-less element drops out here
         * silently, which looks identical to "the painter found nothing". */
        if( frame_trim_enabled() )
        {
            /* One validity walk: Get answers NULL for a dead id, which is
             * the same question IsLive asked of the same list a moment
             * earlier. */
            el = element_id < 0 ? NULL : ToriDraw_SceneElementGet(frame->scene, element_id);
            if( !el )
            {
                if( cmd->_bf_kind == PNTR_CMD_ELEMENT )
                    frame->dbg_drop_not_live++;
                continue;
            }
        }
        else
        {
            if( element_id < 0 || !ToriDraw_SceneElementIsLive(frame->scene, element_id) )
            {
                if( cmd->_bf_kind == PNTR_CMD_ELEMENT )
                    frame->dbg_drop_not_live++;
                continue;
            }
            el = ToriDraw_SceneElementGet(frame->scene, element_id);
        }
        if( !el || el->model.kind == TORIDRAWMK_NONE )
        {
            if( cmd->_bf_kind == PNTR_CMD_ELEMENT )
                frame->dbg_drop_no_model++;
            continue;
        }

        if( !frame_only_loc_allows(view_world, cmd->_bf_kind, element_id) )
            continue;

        if( cmd->_bf_kind == PNTR_CMD_ELEMENT )
            frame->dbg_emit_element++;
        else
            frame->dbg_emit_terrain++;

        /* Deck-local -> root space through the composed descent transform, then
         * camera-relative. At depth 0 the transform is the identity and this is
         * the plain camera subtract it has always been. */
        place = ToriDraw_SceneElementPlace(frame->scene, el);
        abs_pos = frame_view_apply(frame, &place);
        rel = abs_pos;
        rel.x -= frame->cam_x;
        rel.y -= frame->cam_y;
        rel.z -= frame->cam_z;

        /* The first draw inside each descent, in all three spaces. "The
         * transform looks sane" and "the geometry lands in front of the
         * camera" are different claims, and only this one answers the second:
         * a deck-local position that was never deck-local, or a `rel` a
         * hundred thousand units off, both read as "nothing composited". */
        if( frame->view_depth > 0 && !frame->dbg_view_traced && frame_wev_debug_enabled() )
        {
            frame->dbg_view_traced = true;
            fprintf(
                stderr,
                "wev: DRAW view %d element %d local %d,%d,%d -> abs %d,%d,%d "
                "-> rel %d,%d,%d\n",
                frame->view_stack[frame->view_depth].view_id,
                element_id,
                place.x,
                place.y,
                place.z,
                abs_pos.x,
                abs_pos.y,
                abs_pos.z,
                rel.x,
                rel.y,
                rel.z);
        }

        if( cmd->_bf_kind == PNTR_CMD_ELEMENT )
            emit_loc_debug(frame, el, &rel, element_id);

        /* TORIRS_DRAW_ORDER=N: dump frame N's whole emit sequence — the
         * painter's back-to-front order — with each element resolved to a loc
         * id and footprint and each terrain command to its tile.
         *
         * The only tool that answers "what draws before what", which is the
         * question every draw-order bug actually poses and the one a screenshot
         * cannot settle. It found the recycled-scene-element defect (the same
         * loc emitted at two different depths, 30340 at order 482 and again at
         * 1341 in one frame) and it is what rules a draw-order explanation OUT,
         * which is just as useful: pair it with TORIRS_EMIT_LOC's model-extent
         * line to tell "drawn in the wrong order" from "the model overhangs its
         * footprint" from "the terrain is where it says it is". */
        {
            static long want = -2; static long seen = -1; static int in_f = 0;
            static int once = 0; static long last_i = -1; static int seq = 0;
            if( want == -2 ) { const char* e = getenv("TORIRS_DRAW_ORDER"); want = e ? strtol(e,NULL,0) : -1; }
            if( want >= 0 )
            {
                if( (long)frame->painters_index <= last_i )
                { seen++; in_f = (seen >= want) && !once; if( in_f ) once = 1; seq = 0; }
                last_i = (long)frame->painters_index;
                if( in_f )
                {
                    struct WorldEntity_Scenery* sc =
                        cmd->_bf_kind == PNTR_CMD_ELEMENT
                            ? SceneryElement_Get(view_world, element_id) : NULL;
                    /* cmd= is the painters_index of this command — the unit
                     * TORIRS_PAINT_LIMIT caps at, so a cap of cmd+1 draws up
                     * to and including this line. */
                    if( cmd->_bf_kind == PNTR_CMD_TERRAIN ||
                        cmd->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY )
                        TORIRS_LOG("order %4d cmd=%4d TERRAIN%s tile=%d,%d L%d\n", seq++,
                                frame->painters_index - 1,
                                cmd->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY ? "(pick)" : "",
                                (int)cmd->_terrain._bf_terrain_x, (int)cmd->_terrain._bf_terrain_z,
                                (int)cmd->_terrain._bf_terrain_y);
                    else if( sc )
                        TORIRS_LOG("order %4d cmd=%4d LOC loc=%d slot=%d,%d L%d size=%dx%d\n", seq++,
                                frame->painters_index - 1,
                                sc->loc_id, sc->grid_position.x, sc->grid_position.z,
                                sc->grid_position.level,
                                sc->draw_size_x, sc->draw_size_z);
                    else
                    {
                        /* Everything that is not baked scenery: npcs, players,
                         * projectiles, spotanims. A draw-order question about a
                         * loc almost always has an npc on the other side of it,
                         * and "loc=-1" cannot answer which npc. */
                        struct WorldEntity_NPC* npc =
                            World_NpcGetByElementId(view_world, element_id, NULL);
                        if( npc )
                            TORIRS_LOG("order %4d cmd=%4d NPC npc=%d tile=%d,%d L%d size=%d "
                                    "draw=%d,%d\n",
                                    seq++, frame->painters_index - 1, npc->npc_id,
                                    npc->grid_position.x, npc->grid_position.z,
                                    npc->grid_position.level, npc->size,
                                    (int)npc->draw_position.x, (int)npc->draw_position.z);
                        else
                            TORIRS_LOG(
                                "order %4d cmd=%4d ELEM element=%d at=%d,%d,%d\n",
                                seq++,
                                frame->painters_index - 1,
                                element_id,
                                place.x,
                                place.y,
                                place.z);
                    }
                }
            }
        }

        /* A GPU frame may freeze each requested pose here. The model is
         * element-owned and the world update cannot advance until FrameEnd.
         * The feed release publishes these geometry writes to the worker. */
        if( (frame->prepare_gpu_poses || recolour) && el->animation )
            ToriDraw_SceneElementApplyAnimationResolved(el,element_id,true,el->anim_frame,true);

        frame_command_reset(out);
        out->kind = TORIRSRC_DRAW_MODEL;
        out->u.model.model = recolour
            ? frame_flat_model(frame->flat_arena, el->model,
                               frame->view_stack[frame->view_depth].scale_y,
                               frame->view_stack[frame->view_depth].flat_hsl)
            : el->model;
        out->u.model.position = rel;
        /* Root space, not deck space: picking and the debug dumps both read
         * this as "where the thing is in the world". */
        out->u.model.world_position = abs_pos;
        out->u.model.element_id = element_id;
        out->u.model.animation = flat ? NULL : el->animation;
        out->u.model.anim_frame = el->anim_frame;
        /* A static deck model moves in root space with its carrier. Retained
         * GPU vertices baked at the deck's original placement cannot serve
         * this draw: publish the composed placement through the dynamic lane. */
        out->u.model.dynamic = el->dynamic || frame->view_depth>0;
        /* Primary pose track.  Assigned rather than left to a zeroed
         * command: this is the one field on the 1,621-per-frame path
         * that used to arrive as 0 by accident rather than on
         * purpose. */
        out->u.model.anim_index = 0;
        out->u.model.pickable = !flat;
        /* The deob's box rule (Model.field2167): players and ground objs
         * always, npcs only at size 1 -- set on the element by
         * app_world_scene_element_create and app_world_sync_positions. A
         * size-1 npc drawn with nothing but hidden faces (Biohazard's Chancy
         * and Da Vinci, model 25362) still picks, because the box is built
         * over every vertex, hidden ones included. */
        out->u.model.pick_aabb = el->pick_aabb;
        /* Which view this draw belongs to, off the descent stack: a deck
         * tile's pick coords are the DECK's own tiles, and the click layer
         * resolves them against that view's staging base (deob: each scene
         * records its own hovered tile in its own local coordinates). */
        out->u.model.pick_view = frame->view_stack[frame->view_depth].view_id;
        if( cmd->_bf_kind == PNTR_CMD_TERRAIN ||
            cmd->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY )
        {
            out->u.model.pick_terrain = true;
            out->u.model.pick_only = pick_only;
            out->u.model.pick_tile_x = (int)cmd->_terrain._bf_terrain_x;
            out->u.model.pick_tile_z = (int)cmd->_terrain._bf_terrain_z;
            out->u.model.pick_tile_level = (int)cmd->_terrain._bf_terrain_y;
        }
        else
        {
            /* Both were reached as zero from the blanket command wipe.
             * They are the model arm's last two implicit fields, and
             * this is the branch every non-terrain model takes. */
            out->u.model.pick_terrain = false;
            out->u.model.pick_only = false;
            out->u.model.pick_tile_x = -1;
            out->u.model.pick_tile_z = -1;
            out->u.model.pick_tile_level = -1;
        }
        return true;
    }

    return false;
}

void
ToriRS_FrameInit(struct ToriRS_Frame* frame)
{
    assert(frame);
    memset(frame, 0, sizeof(*frame));
}

void
ToriRS_FrameSetEmit(
    struct ToriRS_Frame* frame,
    struct UITreeEmitDesc const* cmds,
    int count)
{
    assert(frame);
    if( count > 0 )
        assert(cmds);
    frame->emit_cmds = cmds;
    frame->emit_count = count;
    frame->emit_text = NULL;
}

void
ToriRS_FrameSetEmitBuffer(
    struct ToriRS_Frame* frame,
    struct UITreeEmitBuffer const* buf)
{
    assert(frame);
    assert(buf);
    ToriRS_FrameSetEmit(frame, buf->cmds, buf->count);
    frame->emit_text = &buf->text;
}

void
ToriRS_FrameSetScene(
    struct ToriRS_Frame* frame,
    struct ToriDraw_Scene* scene)
{
    assert(frame);
    assert(scene);
    frame->scene = scene;
}

void
ToriRS_FrameLeaveSceneEvents(struct ToriRS_Frame* frame)
{
    assert(frame);
    assert(frame->scene);
    frame->leaves_scene_events = true;
}

void
ToriRS_FrameSetCanvas(
    struct ToriRS_Frame* frame,
    int width,
    int height)
{
    assert(frame);
    assert(width > 0 && height > 0);
    frame->canvas_w = width;
    frame->canvas_h = height;
}

void
ToriRS_FrameSetWorld(
    struct ToriRS_Frame* frame,
    struct World* world,
    struct PaintersBuffer* painters,
    struct ToriDraw_Camera const* camera,
    int cam_x,
    int cam_y,
    int cam_z)
{
    assert(frame);
    frame->world = world;
    frame->painters = painters;
    frame->cam_x = cam_x;
    frame->cam_y = cam_y;
    frame->cam_z = cam_z;
    if( camera )
    {
        frame->world_camera = *camera;
        frame->has_world_camera = true;
    }
    else
    {
        memset(&frame->world_camera, 0, sizeof(frame->world_camera));
        frame->has_world_camera = false;
    }
    /* Slot 0 is the root view and is the identity by construction: the descent
     * stack starts there, so every un-nested element takes the plain camera
     * subtract it always has. */
    frame->views[0] = (struct ToriRS_FrameViewXform){
        .world = world,
        .flatten_scale = 1.0f,
        .flat_hsl = -1,
        .live = true,
    };
}

void
ToriRS_FrameSetWorldHold(
    struct ToriRS_Frame* frame,
    enum ToriRS_WorldHoldOp op)
{
    assert(frame);
    assert((unsigned)op <= (unsigned)TORIRS_WORLD_HOLD_DRAW);
    frame->world_hold = op;
}

void
ToriRS_FrameSetWorldTileMarks(
    struct ToriRS_Frame* frame,
    struct ToriRS_WorldTileMark const* marks,
    int count)
{
    assert(frame);
    assert(count >= 0);
    if( count > 0 )
        assert(marks);
    frame->world_tile_marks = marks;
    frame->world_tile_mark_count = count;
    frame->world_tile_mark_cursor = 0;
}

void
ToriRS_FrameSetWorldOverlay(
    struct ToriRS_Frame* frame,
    struct ToriRS_WorldOverlayVertex const* vertices,
    int vertex_count,
    int line_first)
{
    assert(frame);
    assert(vertex_count >= 0);
    assert(line_first >= 0);
    assert(line_first <= vertex_count);
    if( vertex_count > 0 )
        assert(vertices);
    frame->world_overlay = vertices;
    frame->world_overlay_vertex_count = vertex_count;
    frame->world_overlay_line_first = line_first;
}

void
ToriRS_FrameClearViewXforms(struct ToriRS_Frame* frame)
{
    assert(frame);
    for( int i = 1; i < TORIRS_FRAME_MAX_VIEWS; i++ )
        memset(&frame->views[i], 0, sizeof(frame->views[i]));
}

void
ToriRS_FrameSetViewXform(
    struct ToriRS_Frame* frame,
    int view_id,
    struct World* world,
    int recenter_x,
    int recenter_z,
    int translate_x,
    int translate_y,
    int translate_z,
    int yaw)
{
    assert(frame);
    assert(world);
    assert(view_id > 0);
    assert(view_id < TORIRS_FRAME_MAX_VIEWS);
    frame->views[view_id] = (struct ToriRS_FrameViewXform){
        .world = world,
        .recenter_x = recenter_x,
        .recenter_z = recenter_z,
        .translate_x = translate_x,
        .translate_y = translate_y,
        .translate_z = translate_z,
        .yaw = yaw & 0x7ff,
        /* C4 fills these; identity keeps the compose arithmetic uniform. */
        .flatten_scale = 1.0f,
        .flatten_y_offset = 0,
        .flat_hsl = -1,
        .live = true,
    };
}

void
ToriRS_FrameBegin(struct ToriRS_Frame* frame)
{
    assert(frame);
    assert(frame->scene);
    assert(frame->canvas_w > 0 && frame->canvas_h > 0);
    assert(!frame->flat_arena);
    for( int i = 1; i < TORIRS_FRAME_MAX_VIEWS; ++i )
        if( frame->views[i].live && frame->views[i].flat_hsl >= 0 )
        {
            /* FRAME: one render's flat-HSL copies, freed in ToriRS_FrameEnd. */
            frame->flat_arena = ToriMem_Calloc(ToriMem_Frame(), 1, sizeof(*frame->flat_arena));
            break;
        }
    /* TORIRS_PAINT_LIMIT_STEP: advance the cap once per frame (from frame
     * TORIRS_PAINT_LIMIT_STEP_AT on, so a login/cinematic prefix does not
     * consume the sweep), so a TORIRS_BMP_SERIES run flips through the paint
     * order. */
    paint_limit_init();
    g_paint_limit_frame++;
    if( g_paint_limit >= 0 && g_paint_limit_step > 0 &&
        g_paint_limit_frame > g_paint_limit_step_at )
        g_paint_limit += g_paint_limit_step;
    frame->pass = TORIRS_FRAME_PASS_NONE;
    frame->emit_index = 0;
    frame->painters_index = 0;
    /* The mark cursor walks the painter buffer beside painters_index, so it
     * rewinds with it and not with the array it points into: the marks are
     * restated once a frame and the WALK is what happens twice, on this
     * iterator and on the world-only copy below. */
    frame->world_tile_mark_cursor = 0;
    frame_lookahead_reset(frame);
    /* The queue's address is a fact about the scene, not about the command;
     * take it once here rather than on every FrameNextCommand call. */
    if( frame_trim_enabled() )
    {
        frame->scene_events = ToriDraw_SceneEvents(frame->scene);
        frame->scene_events_of = frame->scene;
    }
    else
    {
        frame->scene_events = NULL;
        frame->scene_events_of = NULL;
    }
    /* Depth 0 is the root: identity transform, frame->world for terrain. */
    frame->view_depth = 0;
    memset(&frame->view_stack[0], 0, sizeof(frame->view_stack[0]));
    frame->view_stack[0].world = frame->world;
    frame->view_stack[0].scale_y = 1.0f;
    frame->view_stack[0].flat_hsl = -1;
    frame->view_stack[0].flat = false;
    frame->scrollbar_step = 0;
    frame->event_index = 0;
    frame->in_world = false;
    frame->world_begun = false;
    frame->has_queued = false;
    frame->world_only = false;
    frame->prepare_gpu_poses = false;
    memset(&frame->queued, 0, sizeof(frame->queued));
    memset(&frame->pending_begin_3d, 0, sizeof(frame->pending_begin_3d));
}

void
ToriRS_FrameBeginWorldOnly(struct ToriRS_Frame* frame)
{
    assert(frame);
    assert(frame->scene);
    assert(frame->canvas_w > 0 && frame->canvas_h > 0);
    /* ToriRS_FrameBegin minus the paint-limit step: that is a per-frame
     * count, and the frame this is a copy of already counted. */
    frame->pass = TORIRS_FRAME_PASS_NONE;
    frame->emit_index = 0;
    frame->painters_index = 0;
    frame->world_tile_mark_cursor = 0;
    frame_lookahead_reset(frame);
    /* No events are taken on a world-only replay; leave no queue to take
     * them from either. */
    frame->scene_events = NULL;
    frame->scene_events_of = NULL;
    frame->view_depth = 0;
    memset(&frame->view_stack[0], 0, sizeof(frame->view_stack[0]));
    frame->view_stack[0].world = frame->world;
    frame->view_stack[0].scale_y = 1.0f;
    frame->view_stack[0].flat_hsl = -1;
    frame->view_stack[0].flat = false;
    frame->scrollbar_step = 0;
    frame->event_index = 0;
    frame->in_world = false;
    frame->world_begun = false;
    frame->has_queued = false;
    frame->world_only = true;
    frame->prepare_gpu_poses = false;
    memset(&frame->queued, 0, sizeof(frame->queued));
    memset(&frame->pending_begin_3d, 0, sizeof(frame->pending_begin_3d));
}

bool
ToriRS_FrameNextCommand(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out)
{
    assert(frame);
    assert(out);
    assert(frame->scene);

    if( frame_take_queued(frame, out) )
        return true;

    /* Drain ordered scene resource events before any DRAW_MODEL so retained
     * model/pose buffers and asynchronous textures are ready for the pass.
     * A world-only replay leaves them to the frame that draws: they are
     * loads and unloads of renderer resources, not part of the walk. */
    if( !frame->world_only && !frame->leaves_scene_events && frame_take_scene_event(frame, out) )
        return true;

again:
    /* Finish / drain world 3D pass. */
    if( frame->in_world )
    {
        if( !frame->world_begun )
        {
            frame_command_reset(out);
            out->kind = TORIRSRC_BEGIN_3D;
            out->u.begin_3d = frame->pending_begin_3d;
            out->u.begin_3d.skybox = frame->skybox;
            frame->pass = TORIRS_FRAME_PASS_3D;
            frame->world_begun = true;
            return true;
        }

        if( try_emit_world_draw_model(frame, out) )
            return true;

        frame_emit_end_3d(frame, out);
        /* The held world picture's step, on the pass's own rectangle: after
         * END_3D, so a KEEP copies a world that is all drawn. */
        if( !frame->world_only && frame->world_hold != TORIRS_WORLD_HOLD_NONE )
        {
            struct ToriRS_RenderCommand hold;
            frame_command_reset(&hold);
            hold.kind = TORIRSRC_WORLD_HOLD;
            hold.u.world_hold.op = frame->world_hold;
            frame_queue(frame, &hold);
        }
        return true;
    }

    while( frame->emit_index < frame->emit_count )
    {
        struct UITreeEmitDesc const* desc = &frame->emit_cmds[frame->emit_index];
        int is_scrollbar = desc->kind == UITREE_EMIT_SCROLLBAR_V ||
                           desc->kind == UITREE_EMIT_SCROLLBAR_H;
        int sb_steps = desc->kind == UITREE_EMIT_SCROLLBAR_V
                           ? UITREE_SCROLLBAR_V_DRAW_STEPS
                           : UITREE_SCROLLBAR_H_DRAW_STEPS;
        /* Minimap descs also multi-step: step 0 = map blit, 1..N = overlay
         * dots (same scrollbar_step counter — only one desc steps at a time). */
        if( desc->kind == UITREE_EMIT_MINIMAP && desc->minimap_dot_count > 0 )
        {
            is_scrollbar = 1;
            sb_steps = 1 + desc->minimap_dot_count;
        }
        /* Entity overlays step one primitive at a time (step 0 is already a
         * primitive here, unlike MINIMAP where step 0 is the map blit). */
        if( desc->kind == UITREE_EMIT_ENTITY_OVERLAY && desc->entity_overlay_count > 0 )
        {
            is_scrollbar = 1;
            sb_steps = desc->entity_overlay_count;
        }
        /* World map: step 0 is the background, then one blit per baked region,
         * then the loading bar's primitives while the map is not loaded. */
        if( desc->kind == UITREE_EMIT_WORLDMAP )
        {
            is_scrollbar = 1;
            sb_steps = 1 + desc->worldmap_tile_count + desc->worldmap_loading_count;
        }
        /* An arc steps its bounding circle a row at a time, with a slot per
         * run on that row. Rows and slots that hold nothing translate to
         * nothing and are skipped, which costs an iteration and keeps the step
         * count a pure function of the desc -- so the driver never has to ask
         * the arc anything before it starts. */
        if( desc->kind == UITREE_EMIT_ARC )
        {
            struct ToriRS_ArcShape arc;
            frame_arc_shape(desc, &arc);
            is_scrollbar = 1;
            sb_steps = ToriRS_ArcRowCount(&arc) * TORIRS_ARC_ROW_SPANS_MAX;
        }
        /* Debug overlay: one step per display-list primitive. Stepping the
         * host's array in place is the reason the overlay's whole per-frame
         * cost is a pointer copy — an emit desc per prim would mean copying
         * ~300 bytes each, every frame, for a list that rarely changes. */
        if( desc->kind == UITREE_EMIT_DEBUG_OVERLAY && desc->debug_prim_count > 0 )
        {
            is_scrollbar = 1;
            sb_steps = desc->debug_prim_count;
        }

        /* A world-only replay steps over every interface desc untranslated:
         * the interface is the drawing frame's, and translating it here would
         * touch font and sprite caches from a second thread. */
        if( frame->world_only && desc->kind != UITREE_EMIT_WORLD )
        {
            frame->emit_index++;
            frame->scrollbar_step = 0;
            continue;
        }

        if( desc->kind == UITREE_EMIT_WORLD )
        {
            /* A letterboxed world (class159.method5357 with its paint flag): the
             * widget's box goes black first -- an ordinary filled rect, so every
             * backend draws the bands -- and the 3D pass then opens on the
             * narrower rectangle the desc carries. Step 1 is the world. A
             * world-only replay draws no interface, the bands included. */
            if( frame->scrollbar_step == 0 && !frame->world_only && frame_world_letterboxed(desc) )
            {
                struct ToriRS_RenderCommand draw;

                frame->scrollbar_step = 1;
                frame_world_letterbox_fill(desc, &draw);
                if( frame->pass != TORIRS_FRAME_PASS_2D )
                {
                    frame_queue(frame, &draw);
                    frame_emit_begin_2d(frame, out);
                    return true;
                }
                *out = draw;
                return true;
            }
            frame->emit_index++;
            frame->scrollbar_step = 0;
            build_begin_3d_from_world_emit(frame, desc, &frame->pending_begin_3d);
            frame->in_world = true;
            frame->world_begun = false;
            frame->painters_index = 0;
            frame_lookahead_reset(frame);
            /* The painter walk restarts here, so the descent stack does too. */
            frame->view_depth = 0;
            memset(&frame->view_stack[0], 0, sizeof(frame->view_stack[0]));
            frame->view_stack[0].world = frame->world;
            frame->view_stack[0].scale_y = 1.0f;
            frame->view_stack[0].flat_hsl = -1;
            frame->view_stack[0].flat = false;

            if( frame->pass == TORIRS_FRAME_PASS_2D )
            {
                frame_emit_end_2d(frame, out);
                return true;
            }
            goto again;
        }

        {
            struct ToriRS_RenderCommand draw;
            if( !translate_ui_cmd(frame, desc, &draw) )
            {
                if( is_scrollbar )
                {
                    frame->scrollbar_step++;
                    if( frame->scrollbar_step >= sb_steps )
                    {
                        frame->emit_index++;
                        frame->scrollbar_step = 0;
                    }
                    continue;
                }
                frame->emit_index++;
                frame->scrollbar_step = 0;
                continue;
            }

            if( is_scrollbar )
            {
                frame->scrollbar_step++;
                if( frame->scrollbar_step >= sb_steps )
                {
                    frame->emit_index++;
                    frame->scrollbar_step = 0;
                }
            }
            else
            {
                frame->emit_index++;
                frame->scrollbar_step = 0;
            }

            if( frame->pass != TORIRS_FRAME_PASS_2D )
            {
                frame_queue(frame, &draw);
                frame_emit_begin_2d(frame, out);
                return true;
            }

            *out = draw;
            return true;
        }
    }

    if( frame->pass == TORIRS_FRAME_PASS_2D )
    {
        frame_emit_end_2d(frame, out);
        return true;
    }
    if( frame->pass == TORIRS_FRAME_PASS_3D )
    {
        frame_emit_end_3d(frame, out);
        return true;
    }

    return false;
}

void
ToriRS_FrameEnd(struct ToriRS_Frame* frame)
{
    assert(frame);
    assert(!frame->world_only);
    frame_flat_free(frame->flat_arena);
    frame->flat_arena = NULL;
    frame->prepare_gpu_poses = false;
    /* The scene's frame is the presenting frame's to end: ending it clears
     * the event queue that frame has not taken yet. */
    if( frame->scene && !frame->leaves_scene_events )
        ToriDraw_SceneFrameEnd(frame->scene);
    frame->pass = TORIRS_FRAME_PASS_NONE;
    frame->emit_index = 0;
    frame->painters_index = 0;
    frame_lookahead_reset(frame);
    frame->scrollbar_step = 0;
    frame->event_index = 0;
    frame->in_world = false;
    frame->world_begun = false;
    frame->has_queued = false;
}
