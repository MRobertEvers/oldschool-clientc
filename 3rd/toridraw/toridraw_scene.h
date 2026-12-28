#ifndef TORIDRAW_SCENE_H
#define TORIDRAW_SCENE_H

#include "toridraw_types.h"
#include "toridraw_element_id.h"
#include "toridraw_scene_zones.h"
#include <assert.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TORIDRAW_SCENE_FULL          0u
#define TORIDRAW_SCENE_SMALL         (1u << 0)
#define TORIDRAW_SCENE_LAZY_TEXTURES (1u << 1)
/**
 * Allocate 16,384 face-sort depth levels instead of the reference-era 1,500.
 *
 * This is independent of the vertex/face scratch tier below.  Large imported
 * models can fit HIGH_8K's projection and face-order arrays while still having
 * a bounding-sphere diameter greater than 1,500; without this flag their
 * otherwise valid faces fall outside the depth table and are omitted.  In a
 * full scene the dense sorter adds about 14.56 MiB versus the reference depth.
 */
#define TORIDRAW_SCENE_DEPTH_16K     (1u << 2)

/**
 * Carry a z-buffer scratch, so models tagged TORIDRAW_MODEL_FLAG_ZBUFFER
 * resolve their faces per pixel instead of by face order alone.
 *
 * One buffer for the scene, screen sized, reused by every model that opts in —
 * each resets it before drawing, which is what keeps one model's depths from
 * reaching the next. It cannot be allocated here because the viewport is not
 * known until a model is drawn, so this flag is permission plus intent: the
 * first raster of a model that opts in sizes the buffer to that viewport (and
 * regrows it if a later viewport is larger). Callers that would rather pay the
 * allocation up front, or want to know it succeeded before a frame is on the
 * line, call ToriDraw_SceneZBufferResize instead; the flag is not required for
 * that, and a scene that has a buffer honours the model flag either way.
 *
 * Cost is `stride * rows * sizeof(torizdepth_t)` — 4 bytes per pixel, a 32-bit
 * float on every target (graphics/zdepth.h).
 */
#define TORIDRAW_SCENE_MODEL_ZBUFFER (1u << 3)

/**
 * Capacity tier for a scene's reusable model-render scratch buffers.
 *
 * The tier is deliberately separate from TORIDRAW_SCENE_SMALL: that flag
 * selects the compact CSR face sorter, whereas this enum selects the model's
 * vertex/face capacity.  Depth capacity is independently selected with
 * TORIDRAW_SCENE_DEPTH_16K.  HIGH_8K preserves the post-QBD vertex/face limits.
 */
enum ToriDraw_ScratchBufferSize
{
    TORIDRAW_SCRATCH_BUFFER_LOW_2K,
    TORIDRAW_SCRATCH_BUFFER_MED_4K,
    TORIDRAW_SCRATCH_BUFFER_HIGH_8K,
    TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K,
    TORIDRAW_SCRATCH_BUFFER_SIZE_COUNT,
};

bool
ToriDraw_SceneGraphInit(struct ToriDraw_Scene* scene);

void
ToriDraw_SceneGraphShutdown(struct ToriDraw_Scene* scene);

/** Allocate a scene with an explicit reusable model-render scratch tier. */
struct ToriDraw_Scene*
ToriDraw_SceneNew(
    uint32_t flags,
    enum ToriDraw_ScratchBufferSize scratch_buffer_size);

void
ToriDraw_SceneFree(struct ToriDraw_Scene* scene);

/** Version of model/sprite/font registry state observable by UITree. */
uint64_t
ToriDraw_SceneUIAssetRevision(struct ToriDraw_Scene const* scene);

size_t
ToriDraw_SceneSize(
    uint32_t flags,
    enum ToriDraw_ScratchBufferSize scratch_buffer_size);

void
ToriDraw_ScenePrintSize(
    uint32_t flags,
    enum ToriDraw_ScratchBufferSize scratch_buffer_size);

struct ToriDraw_RasterKernelSD;

struct ToriDraw_TextureState*
ToriDraw_SceneTexState(struct ToriDraw_Scene* scene);

/**
 * The texture map, or NULL when this scene has no texture state.
 *
 * Unlike ToriDraw_SceneTexState this never BUILDS one, which is what the
 * raster context needs: it takes the map for every model, textured or not, so
 * building on demand there puts a 16 KB calloc behind an untextured icon and
 * makes an arena scene -- which has no allocator -- unable to draw one at all.
 *
 * Handing NULL onward is safe: the two raster sites that resolve a texture
 * test the map alongside the id, and a NULL map takes the same road as an id
 * the map does not hold -- the face is skipped and the miss is tallied. That
 * is a state this engine already supports and reports, not a caller error: a
 * lazy-textures scene meets its first textured model before its first texture
 * whenever the cache load is asynchronous, which is always.
 */
struct ToriDraw_TextureMap*
ToriDraw_SceneTextureMapOrNull(struct ToriDraw_Scene* scene);

/* ---- Kernel scratch ------------------------------------------------- */

/**
 * The scratch groups a kernel's three stages read and write.
 *
 * A scene allocates by tier and by the SMALL flag, which is a decision made at
 * ToriDraw_SceneNew, before anyone has chosen a kernel. These bits let the two
 * be reconciled afterwards: ask a kernel what it needs, ask the scene what it
 * has, and allocate the difference.
 *
 * They also make one long-standing trap visible. The bitonic+radix sort's key
 * arrays and the batched walk's y-ordered stash are small-tier scratch, so on
 * a full scene that face-sort kernel silently runs the same bucket sort the
 * bucket kernel runs, and a presorted raster never sees a presorted face. That
 * is safe -- sm_face_xy_valid records what the sort actually did, and the walk
 * reads the flag rather than the request -- but until now a caller had no way
 * to find out except by profiling. ToriDraw_SceneHasScratch answers it.
 */
enum ToriDraw_SceneScratch
{
    /** Projected vertex arrays. Every kernel, always. */
    TORIDRAW_SCENE_SCRATCH_VERTICES = 1u << 0,
    /** tmp_face_order: the back-to-front order stage 3 walks. */
    TORIDRAW_SCENE_SCRATCH_FACE_ORDER = 1u << 1,
    /** The full scene's dense depth_levels x depth_stride bucket table. */
    TORIDRAW_SCENE_SCRATCH_BUCKET_SORT = 1u << 2,
    /** The small scene's CSR sorter arrays, sized off max_faces. */
    TORIDRAW_SCENE_SCRATCH_CSR_SORT = 1u << 3,
    /** sm_sort_keys / sm_sort_tmp: the bitonic+radix sort's composite keys. */
    TORIDRAW_SCENE_SCRATCH_BITONIC_RADIX_KEYS = 1u << 4,
    /** sm_face_x4 / y4: the y-ordered stash the batched raster walk reads. */
    TORIDRAW_SCENE_SCRATCH_PRESORT_XY = 1u << 5,
    /** The rev-241 projection's float vertices and its face walk's ordering
     *  arrays (graphics/raster/rszbuf/rszbuf_model.h). Only the rszbuffered
     *  tables touch it. */
    TORIDRAW_SCENE_SCRATCH_RSZBUF = 1u << 6,
};

/**
 * What this kernel will read and write, given this scene.
 *
 * Depends on both: the bitonic+radix face sort needs BITONIC_RADIX_KEYS only
 * where the scene runs the CSR sorter, and the presort stash is only ever
 * asked for by the stock branching raster, which is the batched walk's only
 * door.
 *
 * `kernel` may be NULL, meaning the stock defaults.
 */
uint32_t
ToriDraw_SceneKernelScratchNeeds(
    const struct ToriDraw_Scene* scene,
    const struct ToriDraw_RasterKernelSD* kernel);

/** Which groups are currently allocated. */
uint32_t
ToriDraw_SceneScratchResident(const struct ToriDraw_Scene* scene);

/** Whether every group in `needs` is resident. */
bool
ToriDraw_SceneHasScratch(const struct ToriDraw_Scene* scene, uint32_t needs);

/**
 * Allocate every group in `needs` that is not already resident.
 *
 * Idempotent, and never frees: a scene that has been prepared for two kernels
 * keeps the union of what they need, so switching between them costs nothing.
 * Returns false only when a group cannot be satisfied for this scene at all.
 */
bool
ToriDraw_SceneEnsureScratch(struct ToriDraw_Scene* scene, uint32_t needs);

/**
 * The pair above, applied: prepare `scene` for `kernel`.
 *
 * Call once, after ToriDraw_SceneNew and before the first frame, with the
 * kernel the renderer intends to hold. Does NOT provision the z-buffer, which
 * is sized from the viewport rather than the scene tier -- use
 * ToriDraw_SceneZBufferResize for that.
 */
bool
ToriDraw_SceneEnsureKernelScratch(
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_RasterKernelSD* kernel);

/* The scene's z-buffer scratch (TORIDRAW_SCENE_MODEL_ZBUFFER). */

/**
 * Ensure the z-buffer covers `stride` x `rows`, allocating or growing it.
 * Idempotent, and never shrinks — a scene that has drawn into a large viewport
 * keeps the capacity for the next one. Returns false only on allocation
 * failure, which leaves any existing buffer intact and usable.
 *
 * `stride` must be the viewport's pixel stride, not its width: the z-buffer is
 * indexed with the same offsets as the frame buffer.
 */
bool
ToriDraw_SceneZBufferResize(
    struct ToriDraw_Scene* scene,
    int stride,
    int rows);

/** Release the z-buffer. Models that opt in then draw as if they had not, so
 *  this is a way to turn the feature off without touching the models. */
void
ToriDraw_SceneZBufferFree(struct ToriDraw_Scene* scene);

/** Whether a z-buffer large enough for `stride` x `rows` is resident. */
bool
ToriDraw_SceneHasZBuffer(
    const struct ToriDraw_Scene* scene,
    int stride,
    int rows);

/**
 * Open a frame-wide depth pass over `stride` x `rows`.
 *
 * Provisions the buffer, clears it to the farthest key for `camera`'s
 * projection, and until ToriDraw_SceneZBufferEndPass every depth-tested model
 * draws into it WITHOUT resetting it first -- so models occlude each other per
 * pixel, as they do under a GPU depth buffer, instead of each resolving only
 * against itself. Draw every model of the pass with the same camera: a
 * perspective key and a parallel one do not compare.
 *
 * Passes do not nest.
 */
void
ToriDraw_SceneZBufferBeginPass(
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_Camera* camera,
    int stride,
    int rows);

/** Close the pass ToriDraw_SceneZBufferBeginPass opened; depth-tested models
 *  reset the buffer per model again from here on. */
void
ToriDraw_SceneZBufferEndPass(struct ToriDraw_Scene* scene);

/* Asset registry: models */

void
ToriDraw_SceneModelAdd(
    struct ToriDraw_Scene* scene,
    int model_id,
    struct ToriDraw_ModelHandle model);

struct ToriDraw_ModelHandle
ToriDraw_SceneModelGet(
    struct ToriDraw_Scene* scene,
    int model_id);

/** Process-unique registration revision; zero when the model is absent. */
uint64_t ToriDraw_SceneModelRevision(struct ToriDraw_Scene* scene, int model_id);

bool
ToriDraw_SceneModelHas(
    struct ToriDraw_Scene* scene,
    int model_id);

struct ToriDraw_ModelHandle
ToriDraw_SceneModelRemove(
    struct ToriDraw_Scene* scene,
    int model_id);

void
ToriDraw_SceneModelsClearAll(struct ToriDraw_Scene* scene);

/* Asset registry: animations */

void
ToriDraw_SceneAnimationAdd(
    struct ToriDraw_Scene* scene,
    int anim_id,
    struct ToriDraw_Animation* animation);

struct ToriDraw_Animation*
ToriDraw_SceneAnimationGet(
    struct ToriDraw_Scene* scene,
    int anim_id);

bool
ToriDraw_SceneAnimationHas(
    struct ToriDraw_Scene* scene,
    int anim_id);

/**
 * The ids registered so far, oldest first; `*out_count` of them. A reader
 * that copied the first N has everything new at [N, count). The array may
 * move when an animation is added, so take it again after one.
 */
int const*
ToriDraw_SceneAnimationLog(
    struct ToriDraw_Scene const* scene,
    int* out_count);

/*
 * The matrices of a skeletal animation, which is registered without them: they are
 * large, come later (Set), and go again when they are not shown and all of them
 * together are over what the owner allows (Tick).
 */

/** How many ticks after it was last shown an animation is taken to be on the
 * screen: a second of the client's. */
#define TORIDRAW_SKELETAL_KEEP_TICKS 50

/** `skeletal` (taken) to the registered skeletal animation `anim_id`. */
void
ToriDraw_SceneSkeletalSet(
    struct ToriDraw_Scene* scene,
    int anim_id,
    struct ToriDraw_SkeletalAnim* skeletal);

/** `animation` is shown now. */
void
ToriDraw_SceneSkeletalShown(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_Animation* animation);

/** A tick of the owner's clock. While all of them are over `budget` bytes, the
 * matrices shown the longest ago go: not those an element of the scene plays, nor
 * those shown in the last TORIDRAW_SKELETAL_KEEP_TICKS, which may be more than
 * that. Looks when some have come, and else once in that many ticks. */
void
ToriDraw_SceneSkeletalTick(
    struct ToriDraw_Scene* scene,
    size_t budget);

/** What those that are here take. */
size_t
ToriDraw_SceneSkeletalBytes(struct ToriDraw_Scene const* scene);

/* Asset registry: textures */

void
ToriDraw_SceneSetTexture(
    struct ToriDraw_Scene* scene,
    int id,
    struct ToriDraw_Texture* texture);

/* Asset registry: sprites */

void
ToriDraw_SceneSpriteAdd(
    struct ToriDraw_Scene* scene,
    int element_id,
    struct ToriDraw_Sprite** sprites,
    int count);

/** Drop a sprite entry: frees the sprites and emits the unload event. Adding
 *  over an id already does this; this is for evicting without a replacement. */
void
ToriDraw_SceneSpriteRemove(
    struct ToriDraw_Scene* scene,
    int element_id);

struct ToriDraw_Sprite**
ToriDraw_SceneSpriteGet(
    struct ToriDraw_Scene* scene,
    int element_id,
    int* out_count);

bool
ToriDraw_SceneSpriteHas(
    struct ToriDraw_Scene* scene,
    int element_id);

/* Asset registry: fonts */

void
ToriDraw_SceneFontAdd(
    struct ToriDraw_Scene* scene,
    int font_id,
    struct ToriDraw_Font* font);

/** Drop a font entry: frees the font and emits the unload event, as
 *  ToriDraw_SceneSpriteRemove does for a sprite. Adding over an id already
 *  does this; this is for evicting without a replacement (the chrome's faces
 *  at a fractional scale the chrome has left). An id the scene does not hold
 *  is no entry to drop, and nothing happens. */
void
ToriDraw_SceneFontRemove(
    struct ToriDraw_Scene* scene,
    int font_id);

struct ToriDraw_Font*
ToriDraw_SceneFontGet(
    struct ToriDraw_Scene* scene,
    int font_id);

bool
ToriDraw_SceneFontHas(
    struct ToriDraw_Scene* scene,
    int font_id);

void
ToriDraw_SceneCacheFontSet(
    struct ToriDraw_Scene* scene,
    int cache_font_id,
    struct ToriDraw_Font* font);

struct ToriDraw_Font*
ToriDraw_SceneCacheFontGet(
    struct ToriDraw_Scene* scene,
    int cache_font_id);

/* Asset registry: sounds
 *
 * Decoded audio clips, held exactly like sprites and fonts. Adding emits a
 * TORIDRAW_EVENT_SOUND_LOAD; replacing or removing emits an UNLOAD first, so a
 * backend holding a copy is always told before the original goes away. The
 * scene owns the clip and frees it on shutdown.
 */

/** Wrap owned PCM in a sound. Takes ownership of `samples` (and frees it if the
 *  sound cannot be built, so the caller has one ownership rule). */
struct ToriDraw_Sound*
ToriDraw_SoundNew(
    int16_t* samples,
    int sample_count,
    int sample_rate,
    int loop_start,
    int loop_end,
    bool ping_pong,
    int queue_delay);

void
ToriDraw_SoundFree(struct ToriDraw_Sound* sound);

void
ToriDraw_SceneSoundAdd(
    struct ToriDraw_Scene* scene,
    int sound_id,
    struct ToriDraw_Sound* sound);

struct ToriDraw_Sound*
ToriDraw_SceneSoundGet(
    struct ToriDraw_Scene* scene,
    int sound_id);

bool
ToriDraw_SceneSoundHas(
    struct ToriDraw_Scene* scene,
    int sound_id);

/** Drop a clip: emits the unload event, then frees it. */
void
ToriDraw_SceneSoundRemove(
    struct ToriDraw_Scene* scene,
    int sound_id);

/** Re-emit a load event for every resident clip — for a backend that lost its
 *  table (a device re-open, a page reload). */
void
ToriDraw_SceneSoundsReemitLoads(struct ToriDraw_Scene* scene);

/* Scene elements */

/* Element clear groups. STATIC is the world-builder's terrain/scenery set —
 * torn down and rebuilt wholesale on every map rebuild (view 0's is the
 * renderer's zones). DYNAMIC holds app-spawned entity elements (players, npcs,
 * ground objs, projectiles) whose element ids must stay stable across a
 * rebuild. ToriDraw_SceneClear still frees both. */
#define TORIDRAW_SCENE_POOL_STATIC 0
#define TORIDRAW_SCENE_POOL_DYNAMIC 1

/*
 * One scene, many world views. Element ids are scene-global and the painter
 * stores bare ids, so a client that draws several worlds at once (the OSRS
 * sailing views: the mainland plus up to 15 boat decks — src/world/worldview.h)
 * keeps them all in ONE scene and tells them apart by pool: every view owns a
 * STATIC/DYNAMIC pair, so a boat's rebuild frees its own deck and sweeps its
 * own entities and the mainland's elements never move.
 *
 * View 0's pair IS the historic {STATIC, DYNAMIC}, so a single-world client is
 * byte-for-byte what it was. Only view 0's STATIC clear touches the
 * renderer's zones, which is why only view 0's geometry is zoned — see
 * ToriDraw_SceneClearPool.
 */
#define TORIDRAW_SCENE_POOL_VIEW_STRIDE 2
#define TORIDRAW_SCENE_POOL_STATIC_VIEW(view_id)                                                   \
    ((view_id)*TORIDRAW_SCENE_POOL_VIEW_STRIDE + TORIDRAW_SCENE_POOL_STATIC)
#define TORIDRAW_SCENE_POOL_DYNAMIC_VIEW(view_id)                                                  \
    ((view_id)*TORIDRAW_SCENE_POOL_VIEW_STRIDE + TORIDRAW_SCENE_POOL_DYNAMIC)
/** Views a pool pair can be minted for: the tag is one byte per element. */
#define TORIDRAW_SCENE_POOL_VIEW_MAX (256 / TORIDRAW_SCENE_POOL_VIEW_STRIDE)

void
ToriDraw_SceneClear(struct ToriDraw_Scene* scene);

/** Free only the elements tagged with `pool`. Freed ids return to the shared
 *  free list; live elements in other pools are untouched. Clearing the
 *  STATIC pool (view 0's static half) also drops the drawn window's zones
 *  and the renderer's retained models of it (WORLD_CLEAR) — zones are that
 *  pool's alone; every other pool
 *  is unloaded element by element instead. */
/**
 * ToriDraw_SceneClearPool, but the elements' models are not freed here: they
 * go to the scene's graveyard and ToriDraw_SceneGraveyardDrain frees them over
 * the following frames. For a clear whose cost lands on one frame that must
 * stay short. The elements and their ids are released at once, as by
 * ToriDraw_SceneClearPool; nothing can reach a buried model.
 */
void
ToriDraw_SceneClearPoolDeferFree(
    struct ToriDraw_Scene* scene,
    int pool);

/** Free up to `max_models` buried models. Returns how many are left. */
int
ToriDraw_SceneGraveyardDrain(
    struct ToriDraw_Scene* scene,
    int max_models);

void
ToriDraw_SceneClearPool(
    struct ToriDraw_Scene* scene,
    int pool);

int
ToriDraw_SceneElementAdd(struct ToriDraw_Scene* scene);

/** ToriDraw_SceneElementAdd tags TORIDRAW_SCENE_POOL_STATIC; this variant
 *  picks the pool explicitly. */
int
ToriDraw_SceneElementAddPool(
    struct ToriDraw_Scene* scene,
    int pool);

/**
 * Retag a live element into another pool. The element keeps its id, its model,
 * its position and every other field — only which clear/sweep owns it changes.
 *
 * This is what an entity crossing a view boundary needs (the OSRS sailing case:
 * a player walking onto a boat's deck, SAILING_PLAN C5). Free-and-reallocate
 * cannot serve there: the element id is stored on the entity record and on the
 * painter's scenery chains, and the model would have to be rebuilt for what is
 * a bookkeeping move.
 */
void
ToriDraw_SceneElementSetPool(
    struct ToriDraw_Scene* scene,
    int element_id,
    int pool);

/** The pool tag of a live element, or -1 when `element_id` names no element. */
int
ToriDraw_SceneElementPool(
    struct ToriDraw_Scene* scene,
    int element_id);

/** Elements allocated and not freed, every pool. Not ToriDraw_SceneElementSlotCount,
 *  which is the high-water slot index. */
int
ToriDraw_SceneElementLiveCount(const struct ToriDraw_Scene* scene);

/** Live elements tagged `pool`. Walks the element list: not per frame. */
int
ToriDraw_ScenePoolCount(
    struct ToriDraw_Scene* scene,
    int pool);

/**
 * Withhold the renderer loads of every element tagged `pool` (-1: none).
 *
 * For a scene read beside the one on screen (the background rebuild's staging
 * pool, app_world_region.c): its elements are placed as any others, but no
 * MODEL_LOAD / ANIM_LOAD goes to a renderer and none is ticked by the animation
 * list until its zone arrives (THE STREAM). Never view 0's static pool. One at
 * a time.
 */
void
ToriDraw_SceneSetDeferredPool(
    struct ToriDraw_Scene* scene,
    int pool);

/**
 * The running renderer keeps what it is sent, and draws a window built in place
 * only once it has it whole (every GPU lane, at its init). Soft3D, which reads
 * the scene itself, never says so. A renderer switch (ToriDraw_SceneRendererGone)
 * takes it back until the next renderer says.
 */
void
ToriDraw_SceneSetRetained(
    struct ToriDraw_Scene* scene,
    bool retained);

/**
 * The window of zones view 0's static world is sent in: the scene's base tile
 * (a multiple of 8) and its side in tiles, at most
 * TORIDRAW_ZONE_WINDOW_MAX_SIDE zones. Set by whoever builds or swaps a scene
 * in (world_builder), whether or not a renderer reads it, so a renderer
 * switched to later finds it.
 *
 * Only view 0's static pool is zoned: a world-entity view's scenery (a boat's
 * deck) has its own scene base and goes element by element (MODEL_LOAD).
 */
void
ToriDraw_SceneSetZoneWindow(
    struct ToriDraw_Scene* scene,
    int base_tile_x,
    int base_tile_z,
    int size_tiles);

/**
 * The renderer's word that its presented window is on the replace path --
 * built in place, or presented before it was uploaded -- and is drawn by
 * nothing until it is whole: the app draws no world and shows "Loading -
 * please wait." meanwhile (trspk_bake). False again on the frame it is whole.
 */
void
ToriDraw_SceneSetWorldPending(
    struct ToriDraw_Scene* scene,
    bool pending);

/**
 * Whether the frame being built must draw no world: the renderer's word
 * above, OR a window queued for it that will put it on the replace path when
 * it takes it: a build in place's (a blocking rebuild's, a renderer's
 * replay); and while a stream has not its nearest zones. The app decides a
 * frame's blanking before the renderer takes that frame's events; without the
 * second half the first frame of every replace drew the entities on an empty
 * viewport (logs/taskq/rebuild_bake_review3, finding 2).
 */
bool
ToriDraw_SceneWorldPending(const struct ToriDraw_Scene* scene);

/** Whoever decides what is shown (src/worldstream) has not enough for a
 *  picture: another reason for ToriDraw_SceneWorldPending. */
void
ToriDraw_SceneSetWorldAwaited(
    struct ToriDraw_Scene* scene,
    bool awaited);

/** The renderer took the queued window (trspk_bake, at the present): its own
 *  word (ToriDraw_SceneSetWorldPending) is the answer from here. */
void
ToriDraw_SceneWorldReplaceTaken(struct ToriDraw_Scene* scene);

/** Whether a window keeps the zones the rules allow (on unless told:
 *  TORIRS_ZONE_REUSE=0 sends every window whole, for a comparison with the
 *  build before reuse). */
void
ToriDraw_SceneSetZoneReuse(
    struct ToriDraw_Scene* scene,
    bool on);

/** TORIRS_ZONE_REUSE_CHECK=1: every zone sent keeps a copy of what its adds
 *  bake from, and every keep the rules allow is compared, add for add,
 *  against what the window to come would have sent; a difference aborts,
 *  naming the zone, the record and the field (toridraw_zone_check.h). Slow
 *  and large; off by default, and nothing of it runs when off. Set before
 *  the first zone is sent. */
void
ToriDraw_SceneSetZoneReuseCheck(
    struct ToriDraw_Scene* scene,
    bool on);

/**
 * THE REUSE RULE: which zones of a window to come may keep the renderer's
 * zone at the same world coordinate, judged on what the two windows' builds
 * read -- the scene edge, the locs whose reach crosses zones, missing assets,
 * build options, instance templates -- not on what they made. Whoever builds
 * the scene registers it (the world builder: world_zone_facts.u.c) and
 * publishes each build's FACTS for the pool it built into, for the window it
 * built (ToriDraw_SceneSetZoneFacts; opaque bytes, copied). A window planned
 * takes its pool's facts (a stream at its Begin, a build in
 * place at its End; the drawn window's again when the same window is sent
 * again, a renderer's replay); with none -- or no rule -- nothing is kept.
 * The scene adds what only it knows: the renderer holds the drawn window's
 * zone there, every add of it delivered, nothing made it dirty since
 * (ToriDraw_SceneZoneMarkDirty), and the members now match its records one
 * for one by face count.
 */
void
ToriDraw_SceneSetZoneReuseRule(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneReuseRule rule);

void
ToriDraw_SceneSetZoneFacts(
    struct ToriDraw_Scene* scene,
    int pool,
    int base_tile_x,
    int base_tile_z,
    int size_tiles,
    const void* facts,
    size_t bytes);

/**
 * The zones sent at world zone (zone_x, zone_z) hold what a build of their
 * inputs would no longer make (a varp re-resolved a multiloc whose reach
 * touches them: the next build resolves it otherwise): never kept.
 */
void
ToriDraw_SceneZoneMarkDirty(
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z);

/** Of the window presented last, the zones the rules would have kept and
 *  were sent after all: their members did not match the held one's records
 *  (the sanity check). */
int
ToriDraw_SceneZoneKeepFallbacks(const struct ToriDraw_Scene* scene);

/** Of the window presented last, the zones held at its coordinates that the
 *  reuse rule refused (or that had no facts to judge by), and that were
 *  dirty or had lost an add. */
int
ToriDraw_SceneZoneRuleRefused(const struct ToriDraw_Scene* scene);

int
ToriDraw_SceneZoneDirtyRefused(const struct ToriDraw_Scene* scene);

/**
 * A ZONE_KEEP event's records (render/torirs_render.h), as of now: an entry
 * whose element went, or took another model, since the event was queued
 * names no element any more (-1). Good until ToriDraw_SceneFrameEnd.
 */
struct ToriDraw_ZoneKeepEntry*
ToriDraw_SceneZoneKeepEntries(
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_Event* event);

/**
 * A ZONE_MODEL_ADD of zone (x, z, tag) did not reach the renderer (its
 * element went before the event was read): that zone's records are not what
 * was sent, and it is never kept.
 */
void
ToriDraw_SceneZoneAddLost(
    struct ToriDraw_Scene* scene,
    int x,
    int z,
    uint32_t tag);

/**
 * The renderer is being replaced (a live renderer switch): the zones it held go
 * with it, the next one is sent the scene whole, and what of a stream has
 * arrived is shown.
 */
void
ToriDraw_SceneRendererGone(struct ToriDraw_Scene* scene);

/**
 * THE STREAM: view 0's static world swapped in before its elements have their
 * models, and shown a zone at a time as they get them.
 *
 * The caller has built the next scene's elements in a deferred pool -- every
 * one placed, none need have a model -- and made the live window theirs
 * (ToriDraw_SceneSetZoneWindow). ToriDraw_SceneStreamBegin moves the old
 * scene's elements by the base's change and keeps those that stand in;
 * ToriDraw_SceneStreamZoneArrived says a zone's elements are final; the
 * renderer that keeps zones says when it has one (ToriDraw_SceneStreamZoneUp);
 * ToriDraw_SceneStreamTurn, once a frame before anything is drawn, shows what
 * came and frees what it replaced.
 *
 * WHAT A ZONE SHOWS, asked of one function per element
 * (ToriDraw_SceneElementShown): the new element once its zone is shown, until
 * then the old one standing in for it, or nothing: a zone not in yet is black,
 * and that function is the place to change it. Nothing at all is drawn
 * (ToriDraw_SceneWorldPending) until the nine zones nearest the player can be,
 * new or old.
 *
 * There is no second scene: an old zone goes, with the memory of its models,
 * the moment its new version is shown; one the window left goes in the frames
 * after the swap. Extra at any moment is what has arrived and is not shown
 * (ToriDraw_SceneStreamZoneOnItsWay), which the caller bounds by holding zones back,
 * and the old edge zones, which are shown in one step so that no seam is seen
 * (toridraw_scene_stream.u.c, SEAMS).
 *
 * A stream begun while one is open takes over what that one showed. Clearing
 * view 0's static pool ends it, with every element still to arrive.
 */

/** Before Begin: the old scene's `old_element_id` is drawn for the new
 *  `element_id` until its zone is shown. At most one new element an old one.
 *  An old element that was itself still waiting gives what stood in for it. */
void
ToriDraw_SceneElementSetStandIn(
    struct ToriDraw_Scene* scene,
    int element_id,
    int old_element_id);

/** `pool`: the new elements'. `moved_tiles_x/z`: the new base less the old.
 *  `old_side`: the old window's side in zones. `same`: by window zone (dx + dz
 *  * side), 1 where the old window had the same zone of the same map; NULL:
 *  nowhere, nothing stands in. */
void
ToriDraw_SceneStreamBegin(
    struct ToriDraw_Scene* scene,
    int pool,
    int moved_tiles_x,
    int moved_tiles_z,
    int old_side,
    uint8_t const* same);

/** The elements of window zone `zone` (dx + dz * side) are final. Once each. */
void
ToriDraw_SceneStreamZoneArrived(
    struct ToriDraw_Scene* scene,
    int zone);

/**
 * Window zone `zone` is what the window before had there, when that is so: the
 * rule on what the two were built from allows it (ToriDraw_SceneSetZoneReuseRule),
 * the old zone was shown and nothing wrote to it, and each new element has an
 * old one. The new elements then take the old ones' models and sequences, where
 * those are in their play, the zone has arrived, and nothing is to be made for
 * it: returns true. False: nothing was done. Right after Begin.
 */
bool
ToriDraw_SceneStreamZoneCarry(
    struct ToriDraw_Scene* scene,
    int zone);

/** The new window's build facts as they are now (ToriDraw_SceneSetZoneFacts,
 *  the same bytes): a zone's are known when it is final. */
void
ToriDraw_SceneStreamFacts(
    struct ToriDraw_Scene* scene,
    void const* facts,
    size_t bytes);

/** The renderer's word: the zone it was sent under `tag` can be drawn. May
 *  come from the thread that draws, while no other touches the scene. */
void
ToriDraw_SceneStreamZoneUp(
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z,
    uint32_t tag);

/** Shows what is up, and frees at most `max_frees` of the old elements that
 *  stood in for nothing. (near_zone_x, near_zone_z): the player's, in window
 *  zones. Returns true when there is no stream, or it has just ended. */
bool
ToriDraw_SceneStreamTurn(
    struct ToriDraw_Scene* scene,
    int near_zone_x,
    int near_zone_z,
    int max_frees);

bool
ToriDraw_SceneStreamOpen(struct ToriDraw_Scene const* scene);

/** It has no element: nothing is to be made for it. */
bool
ToriDraw_SceneStreamZoneIsEmpty(
    struct ToriDraw_Scene const* scene,
    int zone);

/** An old zone from the old window's edge ring stands at `zone`, which is
 *  shown with the others of its kind. */
bool
ToriDraw_SceneStreamZoneIsEdge(
    struct ToriDraw_Scene const* scene,
    int zone);

/** The nearest zone that has not arrived; -1 when all have. */
int
ToriDraw_SceneStreamNextZone(struct ToriDraw_Scene const* scene);

/** A new element whose zone is not shown yet. */
bool
ToriDraw_SceneElementWaits(
    struct ToriDraw_Scene* scene,
    int element_id);

/** The nearest zones could be drawn, or no stream is open. */
bool
ToriDraw_SceneStreamRevealed(struct ToriDraw_Scene const* scene);

/** Zone `zone` has arrived and is not shown yet, and it does not wait for a
 *  seam: the memory a caller bounds by holding zones back. */
bool
ToriDraw_SceneStreamZoneOnItsWay(
    struct ToriDraw_Scene const* scene,
    int zone);

/** The open stream's figures, or the last one's. */
struct ToriDraw_StreamStats
ToriDraw_SceneStreamLast(struct ToriDraw_Scene const* scene);

/** The element to draw where `element_id` is: itself, the one standing in for
 *  it, or -1, nothing. */
int
ToriDraw_SceneElementShown(
    struct ToriDraw_Scene* scene,
    int element_id);

/** The element a drawn one was drawn for (a pick): itself, or the one it
 *  stands in for. */
int
ToriDraw_SceneElementStandsFor(
    struct ToriDraw_Scene* scene,
    int element_id);

int
ToriDraw_SceneElementRemove(
    struct ToriDraw_Scene* scene,
    int element_id);

struct ToriDraw_SceneElement*
ToriDraw_SceneElementGet(
    struct ToriDraw_Scene* scene,
    int element_id);

/*
 * Warm the caches for an element a caller is ABOUT to get, in two stages.
 *
 * An element is reached through the pool's node table and then the node's
 * data pointer: two dependent loads, and in painter order both are cold --
 * consecutive draws are neighbours in depth, not in memory. A frame that
 * walks two thousand of them spends its iterator waiting on exactly those
 * loads. The stages let a loop pipeline them: prefetch the NODE for the
 * command two ahead, and the DATA for the one ahead (whose node the previous
 * iteration fetched). Neither stalls, neither reads past what the list
 * holds, and an id that is not live is simply ignored.
 */
void
ToriDraw_SceneElementPrefetchNode(
    const struct ToriDraw_Scene* scene,
    int element_id);
void
ToriDraw_SceneElementPrefetchData(
    const struct ToriDraw_Scene* scene,
    int element_id);
/* The same, warming both cache lines of the element: the emit reads the model
 * handle near the front and pick_aabb at the very end. */
void
ToriDraw_SceneElementPrefetchDataBothLines(
    const struct ToriDraw_Scene* scene,
    int element_id);
/*
 * Warm the lines the cull and the projection read off the element's MODEL:
 * the leading struct (counts, vertex and face array pointers) and the bounds
 * cylinder. Reads the element data, so the element's own line must already
 * be warm -- issue this a step later in the pipeline than PrefetchData.
 */
void
ToriDraw_SceneElementPrefetchModel(
    const struct ToriDraw_Scene* scene,
    int element_id);
/*
 * One step later again: the first line of each vertex axis and face index
 * array, which the projection and the face sort read next. Reads the model
 * struct, so PrefetchModel must have gone out a step earlier.
 */
void
ToriDraw_SceneElementPrefetchArrays(
    const struct ToriDraw_Scene* scene,
    int element_id);

bool
ToriDraw_SceneElementIsLive(
    struct ToriDraw_Scene* scene,
    int element_id);

/**
 * Which allocation of `element_id` is live: element ids are recycled, the
 * serial is not, so (id, serial) names one element for the life of the scene.
 * 0 when the id is not live. A key held across a wait carries both.
 */
uint32_t
ToriDraw_SceneElementSerial(
    struct ToriDraw_Scene* scene,
    int element_id);

/**
 * Occlusion sample height above ground for a scene element — reference
 * Model.minY / bottomY (= max(-vertexY)). Returns 0 when the element is dead,
 * the handle is not a full model, or bounds are missing.
 */
static inline int
ToriDraw_SceneElementOcclusionHeight(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement* el;
    struct ToriDraw_Model* model;
    int h;

    assert(scene);
    if( element_id < 0 )
        return 0;
    if( !ToriDraw_SceneElementIsLive(scene, element_id) )
        return 0;
    el = ToriDraw_SceneElementGet(scene, element_id);
    if( !el || !ToriDraw_ModelKindIsFull(el->model.kind) )
        return 0;
    model = el->model.u.model.model;
    if( !model || !model->has_bounds_cylinder )
        return 0;
    h = -model->bounds_cylinder.min_y;
    return h > 0 ? h : 0;
}

/**
 * The element's horizontal (XZ) reach from its own origin, in scene fine units
 * — reference Model.radius, = max(|x|,|z|) over the posed vertices.
 *
 * What the painter's span gate needs and cannot get from a config: an entity
 * registers over the tiles its *declared* size covers, and a model whose
 * geometry reaches past that draws on tiles the gate never waited for. Returns
 * 0 when the element is dead, the handle is not a full model, or the model
 * carries no bounds — every one of which means "no claim", not "no reach".
 */
static inline int
ToriDraw_SceneElementModelRadius(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement* el;
    struct ToriDraw_Model* model;

    assert(scene);
    if( element_id < 0 )
        return 0;
    if( !ToriDraw_SceneElementIsLive(scene, element_id) )
        return 0;
    el = ToriDraw_SceneElementGet(scene, element_id);
    if( !el || !ToriDraw_ModelKindIsFull(el->model.kind) )
        return 0;
    model = el->model.u.model.model;
    if( !model || !model->has_bounds_cylinder )
        return 0;
    return model->bounds_cylinder.radius > 0 ? model->bounds_cylinder.radius : 0;
}

/**
 * The element's axis-aligned XZ reach from its own origin, in scene fine units
 * — max(|x|) and max(|z|) over the posed vertices, in MODEL space.
 *
 * The cylinder radius beside it is the CORNER diagonal, so a model that fills
 * its tiles exactly reports radius = half_extent * sqrt(2) and reads as a model
 * that overhangs by 41%. Reading a span decision off that number is how a
 * correctly-sized entity gets a footprint two tiles too wide. This is the
 * number a span wants, and the caller owes it the entity's yaw.
 *
 * O(vertex_count): this walks the model. Diagnostics and per-cycle registration
 * only — not a per-frame-per-element call on a hot path.
 */
static inline void
ToriDraw_SceneElementModelReachXZ(
    struct ToriDraw_Scene* scene,
    int element_id,
    int* out_reach_x,
    int* out_reach_z)
{
    struct ToriDraw_SceneElement* element;
    struct ToriDraw_Model* model;
    int reach_x = 0;
    int reach_z = 0;

    assert(scene);
    assert(out_reach_x);
    assert(out_reach_z);
    *out_reach_x = 0;
    *out_reach_z = 0;
    if( element_id < 0 )
        return;
    if( !ToriDraw_SceneElementIsLive(scene, element_id) )
        return;
    element = ToriDraw_SceneElementGet(scene, element_id);
    if( !element || !ToriDraw_ModelKindIsFull(element->model.kind) )
        return;
    model = element->model.u.model.model;
    if( !model || model->vertex_count <= 0 || !model->vertices_x || !model->vertices_z )
        return;
    for( int i = 0; i < model->vertex_count; i++ )
    {
        int vx = (int)model->vertices_x[i];
        int vz = (int)model->vertices_z[i];

        if( vx < 0 )
            vx = -vx;
        if( vz < 0 )
            vz = -vz;
        if( vx > reach_x )
            reach_x = vx;
        if( vz > reach_z )
            reach_z = vz;
    }
    *out_reach_x = reach_x;
    *out_reach_z = reach_z;
}

int
ToriDraw_SceneElementSlotCount(struct ToriDraw_Scene* scene);

/** Ids of elements carrying a non-external animation seq, so the per-cycle tick
 *  visits only those instead of scanning the (mostly static) element pool.
 *  Rebuilt lazily; the returned pointer is owned by the scene and is invalidated
 *  by the next call. Entries are a hint — callers must still re-check liveness
 *  and anim_seq_id. Returns NULL with *out_count 0 if the list cannot be built. */
int const*
ToriDraw_SceneAnimatedElements(
    struct ToriDraw_Scene* scene,
    int* out_count);

/** Its frames are stepped by the caller, not by the per-cycle tick. */
void
ToriDraw_SceneElementSetAnimExternal(
    struct ToriDraw_Scene* scene,
    int element_id,
    bool external);

/** Mark this element's sequence as looping — at the end of the frame list the
 *  frame wraps to 0 instead of terminating the sequence. Projectiles and map
 *  spotanims want this; DynamicObject locs do not. Survives a later
 *  SetAnimationSeq/SetAnimation bind, so it can be set at spawn while the
 *  sequence is still loading. */
void
ToriDraw_SceneElementSetAnimLoop(
    struct ToriDraw_Scene* scene,
    int element_id,
    bool loop);

/**
 * This element's model, made private first if other elements share it.
 *
 * The one door through which a placed model may be written. A loc that stands
 * in a scene hundreds of times holds ONE model (see
 * ToriDraw_Model::shared_owner), so editing it through
 * ToriDraw_SceneElementGet would edit every placement; ask here instead and
 * the element gets a copy of its own, which it then owns outright.
 *
 * Returns NULL when the element is dead or does not carry a full model -- both
 * are ordinary states for a caller that is chasing an element it did not
 * create. The returned pointer belongs to the element, not the caller.
 */
struct ToriDraw_Model*
ToriDraw_SceneElementModelForWrite(
    struct ToriDraw_Scene* scene,
    int element_id);

/**
 * The scene's shared-model store, created on the first ask.
 *
 * One per scene, and the only place a shared model may live: the models in it
 * are held by this scene's elements, so its lifetime is the scene's. Built
 * lazily because a scene that draws no world geometry -- a widget model view,
 * an icon raster -- never has two placements of anything and would otherwise
 * pay for a table it never reads. See toridraw_shared_model.h.
 */
struct ToriDraw_SharedModelStore*
ToriDraw_SceneSharedModels(struct ToriDraw_Scene* scene);

/** The scene's store of lendable face buffers, built on the first ask. Separate
 *  from the whole-model store because they hold different types with different
 *  lifetimes; see ToriDraw_SharedFacesStoreBorrow. */
struct ToriDraw_SharedFacesStore*
ToriDraw_SceneSharedFaces(struct ToriDraw_Scene* scene);

/** The scene's store of lent placements' lit colours, shared by content
 *  (ToriDraw_LitColoursIntern), built on the first ask -- outside any world
 *  arena's scope, like the two stores above. */
struct ToriDraw_LitColoursStore*
ToriDraw_SceneLitColours(struct ToriDraw_Scene* scene);

void
ToriDraw_SceneElementSetModel(
    struct ToriDraw_Scene* scene,
    int element_id,
    struct ToriDraw_ModelHandle model);

void
ToriDraw_SceneElementSetAnimation(
    struct ToriDraw_Scene* scene,
    int element_id,
    struct ToriDraw_Animation* animation,
    bool primary);

void
ToriDraw_SceneElementSetAnimationSeq(
    struct ToriDraw_Scene* scene,
    int element_id,
    int seq_id);

/* Secondary (walk) track for the walkmerge blend. seq_id <= 0 clears the
 * track (and the bound secondary animation). Bind the animation itself with
 * ToriDraw_SceneElementSetAnimation(..., primary=false). */
void
ToriDraw_SceneElementSetSecondaryAnimationSeq(
    struct ToriDraw_Scene* scene,
    int element_id,
    int seq_id);

/* Entity-driven frame state for both tracks (world sim stepping). */
void
ToriDraw_SceneElementSetAnimFrames(
    struct ToriDraw_Scene* scene,
    int element_id,
    int primary_frame,
    int secondary_frame);

/*
 * Forget the pose the element's model holds, so the next
 * ToriDraw_SceneElementApplyAnimation re-poses even for a frame it has
 * already produced. The scene's own mutators call this; it is public for the
 * caller that edits the element's model or animation fields directly.
 */
void
ToriDraw_SceneElementPoseInvalidate(
    struct ToriDraw_Scene* scene,
    int element_id);

/*
 * Pose the element's model for `frame` of its primary (or secondary) track.
 * A request identical to the pose the model already holds is skipped
 * (TORIDRAW_ANIM_SKIP_SAME=0 re-poses every time) -- see the posed_* fields
 * on ToriDraw_SceneElement for what "identical" means.
 */
/** Resolved element owner only; reuse follows the existing pose invalidation
 * contract. The caller must not publish/read the model until this returns. */
void ToriDraw_SceneElementApplyAnimationResolved(struct ToriDraw_SceneElement* element,
    int element_id, bool primary, int frame, bool reuse);
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
void ToriDraw_AnimCaptureBeginPass(void);
void ToriDraw_AnimCaptureEndPass(void);
#endif

void
ToriDraw_SceneElementApplyAnimation(
    struct ToriDraw_Scene* scene,
    int element_id,
    bool primary,
    int frame);

void
ToriDraw_SceneElementSetPosition(
    struct ToriDraw_Scene* scene,
    int element_id,
    int x,
    int y,
    int z,
    int yaw);

void
ToriDraw_SceneElementSetPositionPitchYaw(
    struct ToriDraw_Scene* scene,
    int element_id,
    int x,
    int y,
    int z,
    int pitch,
    int yaw);

/*
 * A BUILD IN PLACE of view 0's static world (a blocking rebuild, the first
 * build, an editor load): the drawn window's zones are dropped at the Begin;
 * every element of view 0's static pool given a model before the End is sent
 * with its zone at the End -- the window's zones (ToriDraw_SceneSetZoneWindow),
 * nearest its centre first, each element's tracks after them -- and the
 * window is presented. The renderer draws it once all of it is up (the
 * replace path; ToriDraw_SceneWorldPending meanwhile).
 */
void
ToriDraw_SceneWorldBegin(struct ToriDraw_Scene* scene);

void
ToriDraw_SceneWorldEnd(struct ToriDraw_Scene* scene);

/** True between ToriDraw_SceneWorldBegin and ToriDraw_SceneWorldEnd. */
bool
ToriDraw_SceneWorldBuilding(struct ToriDraw_Scene const* scene);

/* Events and frame lifecycle */

void
ToriDraw_SceneSpritesReemitLoads(struct ToriDraw_Scene* scene);

void
ToriDraw_SceneFontsReemitLoads(struct ToriDraw_Scene* scene);

/**
 * Queue the load events a retained renderer needs to draw the scene as it
 * stands: every texture, view 0's static pool as the zones of its window and
 * the present (a build in place's), and every other non-dynamic element's
 * model and animation tracks as a MODEL_LOAD. A scene whose world was never
 * built (no window set: the login screen) sends no zones.
 *
 * For a renderer started after those loads were first emitted -- a live
 * renderer switch. The queue should be empty first (ToriDraw_SceneFrameEnd),
 * or a load still queued from before is baked twice. Must not be called
 * during a build in place.
 */
void
ToriDraw_SceneReemitRendererLoads(struct ToriDraw_Scene* scene);

/**
 * Say whether a renderer that reads resource loads is running. Off: the
 * model, animation, texture and zone events are not queued and no zone is
 * planned (sprites, fonts, sounds and the scene reset still are). Set it ON
 * before ToriDraw_SceneReemitRendererLoads when a retained renderer comes up.
 */
void
ToriDraw_SceneSetRendererResources(
    struct ToriDraw_Scene* scene,
    bool on);

struct ToriDraw_EventQueue*
ToriDraw_SceneEvents(struct ToriDraw_Scene* scene);

void
ToriDraw_SceneFrameEnd(struct ToriDraw_Scene* scene);

#endif
