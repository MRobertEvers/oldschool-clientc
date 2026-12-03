#ifndef SRC_UITREE_EMIT_H
#define SRC_UITREE_EMIT_H

#include "uitree.h"
#include "uitree_host.h"
#include "uitree_frame.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

/** Longest text after CS1 %N placeholder substitution (and the other strings
 *  the emit composes: caret lines, inventory names, stack counts), NUL
 *  included. */
#define UITREE_EMIT_TEXT_FMT_MAX 128
/** Descs one armed item cell can emit: its icon and its stack count. */
#define UITREE_EMIT_HELD_DRAG_MAX 4

/** Draw descriptors produced by a UITree walk. Game resolves scene_ids. */
enum UITreeEmitKind
{
    UITREE_EMIT_NONE = 0,
    UITREE_EMIT_SPRITE,
    UITREE_EMIT_TEXT,
    UITREE_EMIT_RECT,
    UITREE_EMIT_LINE,
    UITREE_EMIT_ARC,
    UITREE_EMIT_MODEL,
    UITREE_EMIT_CC_OBJ,
    UITREE_EMIT_SCROLLBAR_V,
    UITREE_EMIT_SCROLLBAR_H,
    UITREE_EMIT_WORLD,
    UITREE_EMIT_MINIMAP,
    UITREE_EMIT_COMPASS,
    UITREE_EMIT_ENTITY_OVERLAY,
    UITREE_EMIT_WORLDMAP,
    UITREE_EMIT_DEBUG_OVERLAY,
};

/** Host request that owns an ENTITY_OVERLAY descriptor's volatile array. */
enum UITreeEmitOverlaySource
{
    UITREE_EMIT_OVERLAY_NONE = 0,
    UITREE_EMIT_OVERLAY_ENTITY,
    UITREE_EMIT_OVERLAY_CANVAS,
};

struct UITreeEmitClip
{
    int x;
    int y;
    int w;
    int h;
};

/**
 * The text an emit composes, for one list.
 *
 * A desc names its composed string by offset and length into this, rather
 * than holding a 128-byte array inline: that array was the largest part of a
 * desc every kind carried (a sprite, a world, a minimap) and was copied with
 * it every time the desc moved. Each string is stored NUL-terminated.
 *
 * Owned by the UITreeEmitBuffer whose descs refer to it; emptied at the start
 * of each full walk, so its strings live exactly as long as the list.
 */
struct UITreeEmitText
{
    char* bytes;
    int32_t len;
    int32_t cap;
    /** `len` when the last full walk finished: what a retained refresh that
     *  composes more text compares its growth with (see emit_text_compact). */
    int32_t walk_len;
};

/**
 * DEBUG_OVERLAY: what a chrome prim's slots resolve to -- the scene font per
 * enum ToriRSChromeFontSlot (a prim names a slot, not a font), the scene the
 * baked chrome skin was uploaded under and the atlas index within it per enum
 * ToriRSChromeSkinSlot. -1 in a skin field means "no skin", and the chrome has
 * already fallen back to its flat form.
 *
 * Referred to by pointer from the one desc kind that reads it: inline, its 312
 * bytes were the larger half of every desc of every kind.
 */
struct UITreeEmitChromeFaces
{
    int font_id[TORIRS_CHROME_FONT_SLOT_COUNT];
    int skin_scene_id;
    int skin_atlas[TORIRS_CHROME_SKIN_SLOT_COUNT];
};

struct UITreeEmitDesc
{
    enum UITreeEmitKind kind;
    int32_t node_index;
    /** Semantic owner for ordering paint-only attachments; zero means none. */
    int32_t frame_owner_plus_one;
    int component_id;
    int x;
    int y;
    int w;
    int h;
    struct UITreeEmitClip clip;
    int scroll_off_x;
    int scroll_off_y;
    /** For SCROLLBAR_*: content scroll_height (V) or scroll_width (H). */
    int scroll_content;
    int scene_id;
    int atlas_index;
    /** COMPASS/MINIMAP: circular alpha mask (the pack's placeholder graphic);
     *  0 = draw unmasked. Sampled axis-aligned, never rotates with content. */
    int mask_scene_id;
    int mask_atlas_index;
    /** Which of the mask's pixels are the window: 1 = the opaque ones,
     *  0 = the transparent ones. See UITree.mask_keep_opaque. */
    int mask_keep_opaque;
    int font_id;
    int color;
    int filled;
    /** Camera-yaw rotation for compass/minimap chrome (2048 = full turn). */
    int rotation_r2pi2048;
    /** SPRITE: IF3 spriteAngle / CC_SET2DANGLE (65536 = full turn). Rotates the
     *  image about the widget box centre; a different scale to the field above,
     *  and the two never apply to the same emit. */
    int sprite_angle_r2pi65536;
    /** MINIMAP: pivot inside the baked map texture for the camera position. */
    int src_anchor_x;
    int src_anchor_y;
    /** MINIMAP: host-computed dot overlay (players/NPCs/objs/flag) for this
     * frame. Host-owned pointer, valid same-frame only (like `text`). */
    struct UITreeMinimapDot const* minimap_dots;
    int minimap_dot_count;
    /** ENTITY_OVERLAY: host-computed health bars + hitsplats for this frame.
     * Host-owned pointer, same-frame lifetime (like `minimap_dots`). */
    struct UITreeEntityOverlay const* entity_overlays;
    int entity_overlay_count;
    /** Which host list produced entity_overlays; retained refresh must reissue
     *  that exact request because ENTITY, CANVAS, and FRAME layer differently. */
    uint8_t entity_overlay_source;
    /** WORLDMAP: the baked map-surface regions covering the widget this frame,
     * already positioned in absolute screen pixels by the host. Host-owned
     * pointer, same-frame lifetime (like `minimap_dots`). */
    struct UITreeWorldMapTile const* worldmap_tiles;
    int worldmap_tile_count;
    /** WORLDMAP, while the map is not loaded: the loading bar's primitives,
     * drawn after the tiles (there are none then). Host-owned, same-frame
     * lifetime; the desc is refreshed by a full walk only (worldmap_tiles is
     * set whenever these are). */
    struct UITreeEntityOverlay const* worldmap_loading_items;
    int worldmap_loading_count;
    /** DEBUG_OVERLAY: the retained display list, handed on by pointer — it is
     * rebuilt only when a widget changed, so a steady overlay costs one pointer
     * copy per frame. Owned by the host's ToriRSChrome. */
    struct ToriRSChromePrim const* debug_prims;
    int debug_prim_count;
    /** DEBUG_OVERLAY: the fonts and skin the prims' slots name. Owned by
     * whoever built the desc and valid as long as the desc is -- the emit
     * buffer's `debug_faces` for a walked list. */
    struct UITreeEmitChromeFaces const* debug_faces;
    int model_id;
    int model_anim_seq;
    int model_anim_frame;
    struct UITreeModelRenderCache* model_render_cache;
    int model_zoom;
    int model_xan;
    int model_yan;
    int model_zan;
    int model_x_offset;
    int model_y_offset;
    uint8_t model_orthog;
    uint8_t model_fixed_zoom;
    /* This MODEL node is drawing an OBJ (CC_SETOBJECT), so it wants the obj
     * icon's composition: the model's own vertical centring, which an ordinary
     * widget model does not get because its record already places it. */
    uint8_t model_obj_composed;
    int inv_source_id;
    int inv_slot;
    int obj_id;
    int obj_count;
    char const* text;
    /** The composed string (%N substitution, a caret line, an inventory name,
     *  a stack count) in the list's UITreeEmitText: `text_fmt_len` bytes at
     *  `text_fmt_off`, NUL-terminated there. A length above zero supersedes
     *  `text`. Read it through UITree_EmitDescText. */
    int32_t text_fmt_off;
    int32_t text_fmt_len;
    int text_center;      /* h_align 0/1/2 */
    int text_y_align;     /* v_align 0/1/2 */
    int text_shadowed;
    int text_line_height;
    /** Baseline text: `y` is the reference `PixFont.drawString` y — the bottom
     *  of the line box, from which the renderer subtracts the font's line
     *  height — instead of the top of a w x h alignment box. Set it for any
     *  draw the reference expresses as `font.drawString(s, x, y)` /
     *  `renderLeft(s, x, y, …)`; `text_center`/`text_y_align`/`w`/`h` do not
     *  apply. Anything else has to guess the font's ascent, and guessing it as
     *  the line height is what put the item stack count three pixels above the
     *  icon it belongs inside. */
    int text_baseline;
    /* Sprite blit params (interfacex-aligned). */
    uint8_t if3;
    uint8_t tiled;
    int outline;
    int graphic_shadow;
    int trans;
    uint8_t flip_h;
    uint8_t flip_v;
    /* Type-9 LINE: cache lineWidth + lineDirection (stored as rs_line.horizontal). */
    int line_width;
    uint8_t line_direction;
    /* Type-10 ARC: the sector's start and end angle, 65536 to a full turn, 0
     * straight up and clockwise. `filled` and `line_width` are shared with RECT
     * and LINE and mean the same things they do there: a filled arc is the whole
     * disc, an unfilled one a `line_width`-pixel band along the arc. */
    int arc_start;
    int arc_end;
    /* WORLD: scene levels the painter may draw (bit per level). */
    uint8_t world_level_mask;
    /* WORLD: the viewport widget's own box. x/y/w/h is the part of it the
     * world is drawn into (UITREE_HOST_GET_WORLD_LETTERBOX, class159.method5357);
     * where they differ the rest of the box is painted black. */
    int world_box_x;
    int world_box_y;
    int world_box_w;
    int world_box_h;
};

/** Fill a single emit descriptor for a node. Returns false if nothing to draw.
 * @param hovered_component_id id currently hovered (-1 = none). Selects over_*
 *        colour/text/sprite variants for the matching component (TS Client draw). */
bool
UITree_EmitFill(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeComponent const* component,
    int32_t node_index,
    int hovered_component_id,
    struct UITreeEmitText* text,
    struct UITreeEmitDesc* out);

/** The string a TEXT desc draws: its composed text in `text` when it has one,
 *  else its own `text` pointer. Inline: the frame command stream asks it per
 *  text command and links without the emitter. */
static inline char const*
UITree_EmitDescText(struct UITreeEmitText const* text, struct UITreeEmitDesc const* desc)
{
    assert(desc);
    if( desc->text_fmt_len <= 0 )
        return desc->text;
    assert(text);
    assert(text->bytes);
    assert(desc->text_fmt_off >= 0);
    assert(desc->text_fmt_off + desc->text_fmt_len < text->len);
    return text->bytes + desc->text_fmt_off;
}

/** Release a UITreeEmitText's storage (NULL-safe, as a deallocator). */
void
UITree_EmitTextFree(struct UITreeEmitText* text);

struct UITreeEmitBuffer
{
    /* Stable commands stay in cmds; only scripted entity children are rebuilt
     * in this reusable scratch, then replace their contiguous published range. */
    struct UITreeEmitDesc* overlay_scratch;
    int overlay_scratch_cap;
    int overlay_range_start, overlay_range_count;
    uint8_t overlay_range_valid;
    struct UITreeEmitDesc* cmds;
    int count;
    int cap;
    /** The strings `cmds` refer to by offset. @see UITreeEmitText. */
    struct UITreeEmitText text;
    /** One per debug-overlay node: what its desc's `debug_faces` points at.
     *  Sized before the pass that fills it, so it never moves under a desc. */
    struct UITreeEmitChromeFaces* debug_faces;
    int debug_faces_cap;
    /** Walk scratch: the published order as indices into `cmds`, and a second
     *  array the hoist and the empty-overlay drop compose through. The anchor
     *  reorder, the entity-overlay hoist and the drop are one permutation,
     *  applied to `cmds` once (UITree_FrameApplyOrder): a desc moves only if
     *  its final position differs from where the walk wrote it. Moving the
     *  descs at each step rotated the whole list behind the world twice a
     *  frame -- the hoist forward, the drop of the (usually empty) overlay
     *  back -- ~290 desc copies, ~210 KB, on a standing Varrock frame. */
    int32_t* order;
    int32_t* order_scratch;
    int order_cap;
    /** Walk scratch: the armed item cell's descs (its icon and stack count),
     *  taken out of tree order when the walk reaches the cell and put back
     *  when the interface group holding it is finished, under the clip that
     *  group was drawn under. Empty between walks. See emit_hold_armed_cell. */
    struct UITreeEmitDesc held_drag[UITREE_EMIT_HELD_DRAG_MAX];
    int held_drag_count;
    /** Set by `UITree_EmitWalk` when any desc in `cmds` carries a host-owned
     *  pointer whose lifetime is this frame only — minimap dots, entity
     *  overlays, worldmap tiles, debug prims.
     *
     *  Such a desc can compare byte-identical to last frame's while the buffer
     *  behind the pointer holds entirely different contents, so a list that is
     *  "unchanged" by memcmp is NOT evidence that the pixels are unchanged.
     *  Emit retention must not skip a frame whose previous list had any. This is
     *  computed by testing the pointers, not by listing the kinds that set them,
     *  so a kind added later cannot quietly opt itself out of the check. */
    int volatile_refs;
    /** Non-overlay volatile descriptors which require a command-list scan to
     * refresh (currently minimap dots and debug prims). Standing overlay
     * sources are tracked separately, so an all-empty overlay frame can skip
     * that scan entirely. */
    int volatile_desc_refs;
    /** Bitsets keyed by enum UITreeEmitOverlaySource. `seen` includes a source
     *  that returned zero items, so retained refresh can detect its first item
     *  without putting a no-op descriptor in the renderer's command list. */
    uint8_t volatile_overlay_seen;
    uint8_t volatile_overlay_nonempty;
    /** Fully processed descriptor shapes, including node identity and common
     *  clipping/scroll fields, retained even while a source has zero items. */
    struct UITreeEmitDesc volatile_overlay_template[UITREE_EMIT_OVERLAY_CANVAS + 1];
    struct UITreeEmitClip volatile_overlay_enclosing_clip[UITREE_EMIT_OVERLAY_CANVAS + 1];
    int volatile_overlay_insert_at[UITREE_EMIT_OVERLAY_CANVAS + 1];
    /** Set when at least one volatile desc cannot be re-issued from the desc
     *  alone, so the whole list must be rebuilt by the walk instead of
     *  refreshed. Today that is WORLDMAP, whose desc does not record tiles vs
     *  overview, or a legacy entity-overlay desc with no recorded source. */
    int volatile_unrefreshable;
    /** External host domains actually read while constructing this list, and
     * their versions at publication. Unlike `volatile_refs`, these cover host
     * values copied into ordinary descriptors (camera yaw, selected tab,
     * inventory contents, asset availability, etc.). */
    UITreeHostInputMask host_input_dependencies;
    struct UITreeHostInputStamp host_input_stamp;
    /** Advances after every full walk or attempted volatile refresh. Retain
     * gates bind to one exact buffer publication, not merely to a tree whose
     * counters happen to match. Zero is reserved for an unpublished buffer. */
    uint64_t publication_seq;
};

/**
 * Publication identity retained between frames by the whole-buffer emit gate.
 *
 * Keep the predicate beside the emitter instead of open-coding it in App or a
 * test harness: a new input to the emitted command list must have one shared
 * place to join the identity.  The snapshot is intentionally per App/tree;
 * process-global statics can make a newly initialized client inherit another
 * client's quiet verdict.
 */
struct UITreeEmitRetainGate
{
    /** Exact tree whose publication identity was captured. Generations can
     * coincide across two independently initialized trees, so the owner is a
     * required part of the identity rather than an assertion-only aid. */
    struct UITree const* source_tree;
    /** Exact emitted publication described by this identity. */
    struct UITreeEmitBuffer const* source_buffer;
    uint64_t buffer_publication_seq;
    uint32_t dirty_gen;
    uint32_t layout_resolve_seq;
    uint32_t tree_generation;
    int hovered_component_id;
    uint8_t primed;
    /** Set when THIS frame reused the previous command list unchanged. The
     * chrome pixels are then identical to what is already on screen, which is
     * what a damaged-rect present needs to know. Cleared at the start of each
     * frame's decision, never by Capture. */
    uint8_t retained_frame;
};

void UITree_EmitSetOverlayRetain(int enabled);
bool UITree_EmitOverlayMotionBegin(struct UITree* tree, struct UITreeHost const* host,
    struct UITreeEmitBuffer const* buf, int hovered, struct UITreeEmitRetainGate const* gate);
bool UITree_EmitOverlayMotionEnd(struct UITree* tree, struct UITreeEmitRetainGate const* gate,
    struct UITreeEmitRetainGate* moved_gate);
bool UITree_EmitOverlayMotionRefresh(struct UITree const* tree, struct UITreeHost const* host,
    struct UITreeEmitBuffer* buf, int const* hovered, struct UITreeEmitRetainGate const* gate);

void
UITree_EmitBufferInit(struct UITreeEmitBuffer* buf);

void
UITree_EmitBufferFree(struct UITreeEmitBuffer* buf);

/** True when every external host input consumed by the last full walk still
 * has the version captured in `buf`. The retained-list gate should require
 * this in addition to tree/layout/hover identity. */
bool
UITree_EmitBufferHostInputsCurrent(
    struct UITreeEmitBuffer const* buf,
    struct UITreeHost const* host);

/** True only when a previously emitted whole command buffer is reusable. */
bool
UITree_EmitRetainGateQuiet(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer const* buf,
    int hovered_component_id,
    struct UITreeEmitRetainGate const* gate);

/** Record whether this frame retained the previous command list. */
void
UITree_EmitRetainGateSetRetained(
    struct UITreeEmitRetainGate* gate,
    int retained);

/** Nonzero when this frame retained the previous command list. */
int
UITree_EmitRetainGateRetained(struct UITreeEmitRetainGate const* gate);

/** Capture the identity of the tree/hover state about to be published. */
void
UITree_EmitRetainGateCapture(
    struct UITree const* tree,
    struct UITreeEmitBuffer const* buf,
    int hovered_component_id,
    struct UITreeEmitRetainGate* gate);

/** Refresh same-frame host pointers only while the complete pre-refresh
 * publication identity remains current. The hover pointer is read both before
 * and after callbacks, since a callback is permitted to invalidate App state.
 * Returns false when the caller must discard the partial refresh and full-walk. */
bool
UITree_EmitRetainGateRefreshVolatile(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* buf,
    int const* hovered_component_id,
    struct UITreeEmitRetainGate const* gate);

/**
 * Full DFS walk: fill clip, EmitFill, append drawable cmds.
 * Two passes (non-text then text). No asset backends — scene_ids only.
 * @param hovered_component_id component id that makes hide-gated nodes visible (-1 = none).
 */
void
UITree_EmitWalk(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out,
    int hovered_component_id);

/**
 * Re-issue the host requests behind the same-frame pointers in an already-built
 * list, leaving every other desc untouched.
 *
 * The point of the emit retention gate is to skip the tree walk on a frame where
 * nothing the walk reads has moved. On such a frame most descs are genuinely
 * reusable, but a handful hold host-owned pointers whose *contents* change every
 * frame regardless of the tree — health bars, hitsplats, minimap dots. Those are
 * the reason a byte-identical list is not a byte-identical picture. Refreshing
 * just them costs a few host calls against a walk that visits every node.
 *
 * Requires `volatile_unrefreshable == 0`.
 */
/** Returns 1 when every refreshable volatile source was re-issued in place.
 *  The retained overlay templates also handle empty/non-empty transitions
 *  without exposing empty commands to the renderer. */
int
UITree_EmitRefreshVolatile(
    struct UITree const* tree,
    struct UITreeHost const* host,
    struct UITreeEmitBuffer* out);

/**
 * Does `node_index` or anything below it PAINT A PICTURE this frame?
 *
 * The answer a REPLACE needs and cannot get from the state it already has:
 * `graphic_token` is zero on a container whose art is on a child, and it is a
 * change token rather than an identity either way. Text does not count -- a
 * replacement that stands where a caption stood owes the caption nothing.
 *
 * The ancestor condition is the CALLER'S: this walks down from `node_index`
 * and tests each node's own flags, so the caller must already know the node
 * itself is presented (which is what every caller here reads first).
 */
bool
UITree_NodeSubtreePaintsArt(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node_index,
    int hovered_component_id);

#endif
