#ifndef UITREE_SCENE_BRIDGE_H
#define UITREE_SCENE_BRIDGE_H

#include "engine/static_sprites.h"
#include "engine/obj_icon_memo.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Scene;
struct CacheProvider;
struct ToriRS_Location;
struct HMap;

/** Who fills a scene id BindSprite reserved before its sprite was resident:
 *  told the cache id and the scene id, it makes the work that waits for the
 *  sprite and fills the id (the client's: one continuation per reservation,
 *  app/app_tasks_if_assets.c). @see UITreeSceneBridge_BindSprite. */
typedef void (*UITreeSceneBridgeSpriteBoundFn)(
    void* user,
    int cache_graphic_id,
    int scene_id);

/**
 * Uploads CacheProvider ToriRS assets into a ToriDraw_Scene and returns scene
 * element ids for UITree nodes (integers only on the tree).
 */
struct UITreeSceneBridge
{
    struct ToriDraw_Scene* scene;
    struct CacheProvider* provider;
    int next_scene_id;

    /** Monotonic version of scene-id bindings published by this bridge. */
    uint64_t asset_revision;

    /** The tier at or above the chrome's scale: 1, 2 or 3. Init leaves 0,
     *  read as 1; @see UITreeSceneBridge_SetChromeScaleQ. */
    int chrome_scale;
    /** The chrome's scale in quarters, 4..12 (6 is 1.5x): what the overlay's
     *  faces and skin resolve at. Init leaves 0, read as 4. */
    int chrome_scale_q;
    /** The q whose vector faces are registered under
     *  UITREE_SCENE_DEBUG_FONT_Q_ID (a fractional q, or a whole one under
     *  "smooth always"), or 0 for none; dropped when the scale moves off it
     *  or a whole q's text mode goes back to bitmap. */
    int chrome_faces_q;
    /** "Text rendering: smooth always": 1 draws the vector face at a whole q
     *  too. Init leaves 0 (bitmap tiers at 1x, 2x, 3x).
     *  @see UITreeSceneBridge_SetChromeTextSmooth. */
    int chrome_text_smooth;
    /** The q UITREE_SCENE_CHROME_SKIN_ID's pixels were built at, or 0 before
     *  the first EnsureChromeSkin. */
    int chrome_skin_q;
    /** The q whose UI faces (TORIRS_CHROME_FONT_UI and up) are registered
     *  under UITREE_SCENE_DEBUG_FONT_Q_ID, or 0 for none; dropped when the
     *  scale moves off it. Their own key and not `chrome_faces_q`: a UI face
     *  is drawn at every q and does not come or go with the text mode. */
    int chrome_ui_faces_q;
    /** The host's chrome wears a theme that names the UI faces
     *  (UITreeSceneBridge_SetChromeUiFonts): EnsureDebugFonts registers them.
     *  Init leaves 0: a session that never asks builds no UI atlas. */
    int chrome_ui_fonts;

    /** cache_graphic_id → scene_id */
    struct HMap* sprite_map;
    /** Told of every scene id BindSprite reserves (UITreeSceneBridge_
     *  SetSpriteFiller); NULL: nothing would fill one, so nothing is
     *  reserved. */
    UITreeSceneBridgeSpriteBoundFn sprite_bound;
    void* sprite_bound_user;
    /** cache_model_id → scene_id (usually same as cache id) */
    struct HMap* model_map;
    /** (obj_id, count) → scene_id for rasterized inventory icons */
    struct HMap* obj_icon_map;
    /** (obj_id, count) → scene_id for the white-outlined "Use"-selected variant */
    struct HMap* obj_icon_outline_map;
    /** (obj_id, count) → scene_id for the plain (no baked shadow) variant —
     * reference outlineRgb == -1; used when a component applies runtime
     * cc_setoutline / cc_setgraphicshadow on top of a SETOBJECT icon. */
    struct HMap* obj_icon_plain_map;
    /** (obj_id, count) → scene_id for cc_setoutline(1) without graphic_shadow:
     * plain raster + black border baked once (Soft3D SpriteNewGraphicOutline
     * equivalent). Collection-log / bank cell grids use this so Soft3D does
     * not re-outline every unique icon every frame. */
    struct HMap* obj_icon_border_map;
    /** "Everything this (obj, count) draws is resident and its obj_icon_map
     *  icon is baked", per item (engine/obj_icon_memo.h). Written and read by
     *  cc_setobject through UITreeSceneBridge_ObjIconRemember / _Remembered;
     *  stale once the provider's CacheProvider_AssetDropRevision moves. */
    struct ObjIconMemo obj_icon_memo;
    /** Some of the icons in these four maps were drawn at another brightness
     *  (UITreeSceneBridge_OutdateObjIcons, _RedrawObjIcons). */
    bool obj_icons_outdated;

    /**
     * Client-hardcoded sprites (compass, hitmarks, cross, scrollbar arrows, …)
     * keyed by StaticSpriteSlot; -1 until loaded. These have no owning tree
     * node, so emit/draw fetch them through the host.
     */
    int static_sprite_scene[STATIC_SPRITE_COUNT];

    /*
     * The human ready animation, from the profile's `[seq:human_readyanim]`.
     *
     * It lives beside the player composite because that is what it poses, and
     * because both paths that build a clientCode 327/328 preview -- the boot
     * bake and the runtime interface mount -- hold a bridge and neither holds
     * the other's manifest. -1 until the App states it, and -1 leaves the
     * preview at its bind pose rather than posing it with another cache's seq.
     */
    int player_idle_seq;

    /** Composited default player avatar model; -1 until first built. */
    int player_scene_id;

    /** Composited LIVE local-player model (real PLAYER_INFO appearance, worn
     * equipment included); -1 until first built. Distinct from player_scene_id,
     * which is the offline default avatar the design preview poses. */
    int local_player_scene_id;

    /** Composited local-player chathead model; -1 until first built. */
    int player_head_scene_id;

    /** npc_id → composited chathead scene model id (reference NpcType.getHead). */
    struct HMap* npc_head_map;

    /** The chatheads composited under a server customisation that are in the
     *  scene (UITreeSceneBridge_EnsureNpcHeadCustom), each released by
     *  UITreeSceneBridge_NpcHeadCustomSweep once nothing shows it. */
    struct UITreeSceneBridgeCustomHead* custom_heads;
    int custom_head_count;
    int custom_head_cap;

    /** obj_id → lit interface model scene id (reference IfType.getModel type 4,
     * set by IF_SETOBJECT — e.g. the combat-tab weapon model). */
    struct HMap* obj_model_map;

    /** Effective lighting behaviour after era + `[render:light]` merge.
     *  Copied from App at init so the bridge can light the player's head
     *  without an App* in hand. (An npc's head has one lighting.) */
    int player_head_light_ambient;
};

/* Reserved scene model id for the composited player avatar (out of cache range). */
#define UITREE_SCENE_PLAYER_MODEL_ID 0x40000000

/* Reserved scene sprite id for the baked world map the minimap blits from
 * (out of the bridge's next_scene_id range, which counts up from 1). */
#define UITREE_SCENE_WORLD_MAP_SPRITE_ID 0x40000001

/* Reserved scene sprite id for the world map's flash marker. Synthesised, not
 * decoded from the cache — see app_worldmap_flash_marker_scene. */
#define UITREE_SCENE_WORLD_MAP_FLASH_SPRITE_ID 0x40000004

/* SET_HEATMAP_ENABLED's image over the world map, replaced as it redraws. */
#define UITREE_SCENE_WORLD_MAP_HEATMAP_SPRITE_ID 0x400000FE

/* Reserved scene sprite id for the world map overview pane (clientCode 1401):
 * the current area's compositetexture PNG, replaced on area switch. */
#define UITREE_SCENE_WORLD_MAP_OVERVIEW_SPRITE_ID 0x40000005

/* Reserved scene model id for the composited local-player chathead. */
#define UITREE_SCENE_PLAYER_HEAD_ID 0x40000002

/* Reserved scene model id for the composited LIVE local-player body model
 * (clientCode 328 widgets). Separate from UITREE_SCENE_PLAYER_MODEL_ID so a
 * rebuild from the real appearance never clobbers the design preview's. */
#define UITREE_SCENE_LOCAL_PLAYER_MODEL_ID 0x40000003

/* Base of the reserved scene-model id range for composited NPC chatheads
 * (id = base | npc_id); distinct from cache model ids and the avatars above. */
#define UITREE_SCENE_NPC_HEAD_BASE 0x50000000

/* Composited chatheads under a server customisation (NPC_INFO HEAD_CUSTOM):
 * base | the override's serial (low 26 bits), above every npc id's head id
 * and below the obj models. Memoized in npc_head_map under -1 - serial, where
 * no npc id lands. */
#define UITREE_SCENE_NPC_HEAD_CUSTOM_BASE 0x54000000
#define UITREE_SCENE_NPC_HEAD_CUSTOM_MASK 0x03FFFFFFu

/** Obj interface models (IF_SETOBJECT: lit + recoloured inventory model bound
 * to a MODEL widget, e.g. the combat-tab weapon): scene ids are base | obj_id. */
#define UITREE_SCENE_OBJ_MODEL_BASE 0x58000000

/** Native widget model kind 8: loc shape 10, orientation 0. */
#define UITREE_SCENE_LOC_MODEL_BASE 0x59000000

/** Borrow the native shape-10 model list; zero means this loc has no preview. */
int
UITreeSceneBridge_LocModelIds(struct ToriRS_Location const* loc, int const** ids);

/** Build a resident loc's native interface model, including its transforms. */
int
UITreeSceneBridge_EnsureLocModel(struct UITreeSceneBridge* bridge, int loc_id);

/* Reserved scene font ids for the baked debug-overlay faces at 1x. Scene font
 * ids are cache font ids everywhere else (see EnsureFont), so these sit out of
 * that range alongside the reserved model/sprite ids above. */
#define UITREE_SCENE_DEBUG_FONT_SMALL_ID 0x40000006

#define UITREE_SCENE_DEBUG_FONT_MENU_ID 0x40000007
#define UITREE_SCENE_DEBUG_FONT_BODY_ID 0x40000008

/**
 * The same three faces at scale 2 and 3, one block of slots per scale.
 *
 * A separate block rather than an id arithmetic that runs on from the 1x ids:
 * the next id after BODY is already taken (the chrome skin, below), and a
 * scaled face silently landing on the skin's entry is the kind of collision
 * that shows up as a missing panel background three subsystems away. Scale 1
 * keeps its historic ids so nothing that already resolved one has to change.
 */
#define UITREE_SCENE_DEBUG_FONT_SCALED_BASE 0x40001000
/** @param slot enum ToriRSChromeFontSlot. @param scale >= 2. */
#define UITREE_SCENE_DEBUG_FONT_SCALED_ID(slot, scale)                                        \
    (UITREE_SCENE_DEBUG_FONT_SCALED_BASE + ((scale) - 2) * 16 + (slot))
/**
 * The three faces drawn from the synthesized VECTOR outline at quarter scale
 * q -- every FRACTIONAL q (5, 6, 7, 9, 10, 11), and a whole one (4, 8, 12)
 * under "smooth always": the bake's hinted atlases, one row of 16 per q. Their own block again, for the
 * SCALED_BASE reason, and one id per (slot, q) rather than one per slot
 * replaced in place, so a renderer that is late with an unload still cannot
 * draw one q's atlas under another's metrics. Only the bridge's own q is ever
 * registered (UITreeSceneBridge_SetChromeScaleQ drops the last one).
 */
#define UITREE_SCENE_DEBUG_FONT_Q_BASE 0x40002000
/** @param slot enum ToriRSChromeFontSlot. @param q a quarter scale, 4..12. */
#define UITREE_SCENE_DEBUG_FONT_Q_ID(slot, q) (UITREE_SCENE_DEBUG_FONT_Q_BASE + (q) * 16 + (slot))
/**
 * A UI face (TORIRS_CHROME_FONT_UI and up) pinned at 1x, whatever the chrome's
 * scale (UITreeSceneBridge_EnsureDebugFont1x). At the chrome's scale a UI
 * face is UITREE_SCENE_DEBUG_FONT_Q_ID(slot, q) at every q -- it has no
 * bitmap tier and so no historic 1x id -- and that entry is dropped when the
 * scale moves; this one is the row past the last q's (q = 12 ends at
 * 0x400020CF) and stays, as the game faces' 1x ids do.
 */
#define UITREE_SCENE_DEBUG_FONT_UI_1X_ID(slot) (UITREE_SCENE_DEBUG_FONT_Q_BASE + 0x100 + (slot))
/** The baked chrome skin at the chrome's scale: one scene entry, one atlas
 *  index per skin slot, each image ToriRSChromeBake_Skin at the bridge's q
 *  at its own size. @see UITreeSceneBridge_EnsureChromeSkin. */
#define UITREE_SCENE_CHROME_SKIN_ID 0x40000009
/** The editor catalog's model preview: one slot, re-rendered per pick. */
#define UITREE_SCENE_EDITOR_PREVIEW_ID 0x4000000A
/** The two title-screen braziers: one slot each, reuploaded every frame the
 *  fire advances. @see engine/title_flames.h. */
#define UITREE_SCENE_TITLE_FLAME_LEFT_ID 0x4000000B
#define UITREE_SCENE_TITLE_FLAME_RIGHT_ID 0x4000000C

/*
 * The touch marker's artwork -- every style and colour in ONE scene entry, so a
 * variant is an atlas index and switching one costs no upload. Same shape as
 * UITREE_SCENE_CHROME_SKIN_ID above, and for the same reason: the render
 * command already carries an atlas index, so nothing downstream needs a new
 * field to reach these.
 *
 * 0x0D because it is the next free one. It was first written as 0x40000007,
 * which is DEBUG_FONT_MENU's -- the exact collision the SCALED_BASE comment
 * above warns about, and it behaves exactly as that comment says it does:
 * whichever of the two uploads second owns the entry and the other draws the
 * wrong atlas, three subsystems away from anything that mentions an inkwell.
 * Keep this list contiguous and check it before adding to it.
 *
 * @see ui/torirs_chrome_inkwell.h for why the pixels are drawn rather than
 * baked out of a cache.
 */
#define UITREE_SCENE_INKWELL_ID 0x4000000D
/** The baked chrome skin at 1x whatever the chrome's scale, for art named in
 *  INTERFACE pixels (`[component:] sprite=chrome:<slot>`): the skin's twin of
 *  EnsureDebugFont1x. @see UITreeSceneBridge_EnsureChromeSkin1x. */
#define UITREE_SCENE_CHROME_SKIN_1X_ID 0x4000000E


/**
 * Base of the reserved scene-sprite range for PLUGIN IMAGES: art a plugin
 * shipped as its own asset file and decoded at runtime (scene id = base +
 * slot, one slot per resident image).
 *
 * A range rather than one multi-frame entry like the chrome skin's, because
 * these arrive one at a time and at sizes nothing knows in advance: a skin is
 * baked as a set and can be uploaded as a set, while a plugin loads an asset,
 * gets an answer some frames later, and loads another. Re-uploading a growing
 * atlas on each arrival would rebuild every sprite already in the scene.
 */
#define UITREE_SCENE_PLUGIN_IMAGE_BASE 0x48000000

/**
 * Slots in the plugin-image range: one per resident image across every plugin.
 *
 * It has to be at least the plugin host's TORIRS_PLUGIN_IMAGES_MAX, and it is
 * stated here rather than there because the SCENE is what runs out -- an image
 * the host handed a slot to and the bridge refused is an image that decodes
 * fine and draws nothing, reported as "would not decode". The two are held
 * together by a static assert in plugin/torirs_plugin_bridge.u.c, which is the
 * one file that sees both numbers. The range above it starts 0x08000000
 * higher, so there is no ceiling here worth economising against.
 */
#define UITREE_SCENE_PLUGIN_IMAGE_SLOTS 192

/**
 * The square picker's world map (editor/editor_worldmap.h): one scene sprite
 * per kept tile, base + slot, slot < EDITOR_UI_MAP_IMAGE_SLOTS (80). Every
 * picture put under one of these is the same size, so an atlas renderer
 * (GL3's 2D atlas is 2048 square, shared) overwrites its place in the sheet
 * instead of packing a new one.
 */
#define UITREE_SCENE_EDITOR_PICKER_MAP_BASE 0x4C000000
#define UITREE_SCENE_EDITOR_PICKER_MAP_SLOTS 80

/**
 * The quest board's screenshots (editor/panels/edpanel_quest.c): one scene
 * sprite per shot slot, base + slot, slot < EDITOR_UI_SHOT_SLOTS (4), each a
 * ledger row's PNG fitted to the board's MODELVIEW.
 */
#define UITREE_SCENE_EDITOR_SHOT_BASE 0x4D000000
#define UITREE_SCENE_EDITOR_SHOT_SLOTS 4

/**
 * The map editor's Minimap view (app/app_editor_minimap.c): one scene sprite
 * per 64-tile block of the loaded window, base + block, block <
 * EDITOR_MINIMAP_BLOCKS_MAX (36), each the same 256 px square so an atlas
 * renderer reuses its place.
 */
#define UITREE_SCENE_EDITOR_MINIMAP_BASE 0x4E000000
#define UITREE_SCENE_EDITOR_MINIMAP_SLOTS 36

void
UITreeSceneBridge_Init(
    struct UITreeSceneBridge* bridge,
    struct ToriDraw_Scene* scene,
    struct CacheProvider* provider);

void
UITreeSceneBridge_Free(struct UITreeSceneBridge* bridge);

/** Version of bridge-owned asset bindings observable by UITree host requests. */
uint64_t
UITreeSceneBridge_AssetRevision(struct UITreeSceneBridge const* bridge);

/** Ensure sprite in scene. Returns scene_id or -1. */
int
UITreeSceneBridge_EnsureSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id);

/**
 * A scene id for a sprite a tree node is being BOUND to -- a pack bake, an
 * interface open, cc_setgraphic -- whether or not the sprite is resident.
 *
 * EnsureSprite answers -1 for a sprite that is not in the provider, and a node
 * baked with -1 kept it for good: nodes hold scene ids, not cache ids, and
 * nothing bakes a mounted interface twice. So one read that came back empty
 * (a dropped JS5 socket, a browser storage error) blanked every slot, divider
 * and icon of the skills tab for the rest of the session. Here such a sprite
 * gets its scene id now, with nothing behind it yet -- every renderer draws an
 * empty scene id as nothing -- and the filler (UITreeSceneBridge_
 * SetSpriteFiller) is told of it: it waits for the sprite through the assets
 * table, asking again with a growing pause until it lands, and fills the id
 * (UITreeSceneBridge_FillSprite).
 *
 * -1 for a negative id, for an id the sprites table is known not to list, for
 * a provider with no numeric sprite loader and for a bridge with no filler,
 * where nothing would ever fill the reservation.
 */
int
UITreeSceneBridge_BindSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id);

/** True when `cache_graphic_id` has a scene id -- drawn, or reserved by
 *  BindSprite and filled when it lands. */
bool
UITreeSceneBridge_SpriteBound(
    struct UITreeSceneBridge const* bridge,
    int cache_graphic_id);

/** The filler of BindSprite's reservations (see there). `bound` NULL: none. */
void
UITreeSceneBridge_SetSpriteFiller(
    struct UITreeSceneBridge* bridge,
    UITreeSceneBridgeSpriteBoundFn bound,
    void* user);

/**
 * Fill the scene id BindSprite reserved for `cache_graphic_id` from the
 * provider. 1 when the reservation is settled -- filled, or the sprite is
 * resident but will not convert (EnsureSprite's -1 too: the id stays bound to
 * nothing, and asking again would convert it again) -- 0 while the sprite is
 * not resident.
 */
int
UITreeSceneBridge_FillSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id,
    int scene_id);

/**
 * Tell the filler again of every reservation not filled yet: for a client
 * whose fills were cancelled while the bridge -- which outlives a session --
 * still holds the reservations (a logout cancels every pending task). Walks
 * the sprite map: once per logout, never per frame.
 */
void
UITreeSceneBridge_RewantSprites(struct UITreeSceneBridge* bridge);

/**
 * Let go of the sprite `cache_graphic_id` was bound to: its scene entry is
 * removed -- freed, and unloaded from a GPU lane -- and the id is unbound, so
 * the next EnsureSprite or BindSprite uploads it again from the provider.
 *
 * For an asset its owner knows is finished with, and only once nothing drawn
 * still names the scene id: a tree node holds scene ids, so the tree that
 * baked them must be cleared before it is drawn again. The title scene's art
 * is released this way as the gameframe replaces the title tree
 * (app/app_scene.c). An id that is not bound is a no-op.
 */
void
UITreeSceneBridge_ReleaseSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id);

/** Reverse lookup: cache graphic id for a sprite scene_id, or -1 (debug dumps). */
int
UITreeSceneBridge_SpriteCacheIdForScene(
    struct UITreeSceneBridge const* bridge,
    int scene_id);

/**
 * Bind a client-hardcoded sprite from an already-loaded cache archive into its
 * slot (memoized). Returns scene_id or -1.
 */
int
UITreeSceneBridge_EnsureStaticSprite(
    struct UITreeSceneBridge* bridge,
    enum StaticSpriteSlot slot,
    int cache_graphic_id);

/** Scene id bound to a static sprite slot, or -1. */
/**
 * Upload the touch-marker frames if they are not already resident.
 *
 * @return UITREE_SCENE_INKWELL_ID, or -1 when the scene refused them.
 *
 * The atlas index for one frame is ToriRSInkwell_AtlasIndex(style, colour,
 * frame) -- every combination is present, so the profile can pick a style
 * without the bridge knowing which one it picked.
 */
int
UITreeSceneBridge_EnsureInkwell(struct UITreeSceneBridge* bridge);

/** How many mod icons the font table carries; the mod_icons pack has ~50. */
#define UITREE_BRIDGE_FONT_ICONS_MAX 128

/** Publish the mod_icons frames as the font module's `<img=N>` icons. */
void
UITreeSceneBridge_PublishFontIcons(struct UITreeSceneBridge* bridge);

int
UITreeSceneBridge_StaticSpriteSceneId(
    struct UITreeSceneBridge const* bridge,
    enum StaticSpriteSlot slot);

/** Scrollbar chrome (frames 0/1 = arrows) — STATIC_SPRITE_SCROLLBAR shorthand. */
int
UITreeSceneBridge_EnsureScrollbar(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id);

int
UITreeSceneBridge_ScrollbarSceneId(struct UITreeSceneBridge const* bridge);

/** Ensure font in scene keyed by cache_font_id. Returns font scene id or -1. */
int
UITreeSceneBridge_EnsureFont(
    struct UITreeSceneBridge* bridge,
    int cache_font_id);

/**
 * Register one of the two baked debug faces (enum ToriRSChromeFontSlot) in the scene
 * and return its reserved scene font id.
 *
 * Needs no cache and no provider: the faces are compiled in. They are also
 * `static`, and ToriDraw_SceneGraphShutdown frees every font it holds, so this
 * registers a deep copy (~4 KB of glyph alpha per face) rather than the baked
 * struct itself.
 */
/**
 * Upload the baked chrome skin (src/engine/torirs_chrome_skin_baked.h) at the
 * chrome's scale as one multi-frame scene sprite and return its scene id, or
 * -1 when the build has no skin baked in.
 *
 * Every slot is ToriRSChromeBake_Skin(slot, q) at its own size: at q = 4, 8,
 * 12 the baked tier's pixels exactly (the 1x bake at 4), between them the
 * tier above area-averaged down. So a chrome prim that asks for the image at
 * ToriRSChrome_ScalePx of its 1x size blits it 1:1, and a tiled fill steps by
 * the image's own size (the host sets skin_tile_w / _h from it). The id is
 * the same at every scale; SetChromeScaleQ replaces the pixels under it.
 * Idempotent at one scale. Registers deep copies, for the reason
 * EnsureDebugFont does: the scene frees what it holds.
 */
int
UITreeSceneBridge_EnsureChromeSkin(struct UITreeSceneBridge* bridge);

/**
 * The same skin pinned at 1x, under UITREE_SCENE_CHROME_SKIN_1X_ID: for a
 * component that names a chrome slot in interface pixels, which the
 * gameframe scales itself (EnsureDebugFont1x's reason).
 */
int
UITreeSceneBridge_EnsureChromeSkin1x(struct UITreeSceneBridge* bridge);

/**
 * Publish one plugin image at `slot` and return its scene id.
 *
 * `argb` is COPIED: the scene frees every sprite it holds, and the caller's
 * buffer is a decoded asset it goes on to free itself. A slot already holding
 * an image is replaced, which is what lets a plugin re-save an asset and see
 * the new pixels without a restart.
 *
 * @return the scene id, or -1 when the slot or the geometry is out of range.
 */
int
UITreeSceneBridge_PublishPluginImage(
    struct UITreeSceneBridge* bridge,
    int slot,
    int width,
    int height,
    uint32_t const* argb);

/**
 * Copy a published plugin image's pixels back into `out`, which holds `max`.
 *
 * The scene is where the pixels live -- the publish above deep-copies into it
 * and the caller's buffer is gone -- so this is the only place a plugin's own
 * art can be read back to compose something new out of.
 *
 * @return how many pixels were copied, or 0 when the slot holds nothing or the
 * buffer is too small for the whole image. Never a partial copy: half an image
 * is a torn picture, not a smaller one.
 */
int
UITreeSceneBridge_ReadPluginImage(
    struct UITreeSceneBridge* bridge,
    int slot,
    uint32_t* out,
    int max);

/** Drop a published plugin image, freeing its scene entry. */
void
UITreeSceneBridge_ReleasePluginImage(struct UITreeSceneBridge* bridge, int slot);

/**
 * Copy one FRAME of any scene sprite back into `out`, which holds `max`
 * pixels, and report the frame's size.
 *
 * The frame, not just the entry, because a cache sprite is an atlas: a widget
 * showing `options_icons,5` names entry and index together, and reading index
 * 0 there would hand back a different picture that is the right size. The
 * caller passes what the widget carries (`rs_graphic.scene_id` and
 * `atlas_index`) and gets what the widget draws.
 *
 * Written for the lane launcher, which copies the stone a cache button wears.
 * Nothing else may read a CACHE sprite's pixels back out of the scene, so this
 * is deliberately read-only and copies: the scene owns those pixels and frees
 * them, and a pointer into them outlives nothing.
 *
 * @return how many pixels were copied, or 0 when the entry, the frame or the
 * room is missing. Never a partial copy, for ReadPluginImage's reason.
 */
int
UITreeSceneBridge_ReadSpriteFrame(
    struct UITreeSceneBridge* bridge,
    int scene_id,
    int frame,
    uint32_t* out,
    int max,
    int* out_w,
    int* out_h);

/**
 * Which chrome scale the debug-overlay faces and skin resolve at, in quarters:
 * 4..12 (ToriRSChrome_SetScaleQ's q; 6 is 1.5x).
 *
 * Held here because this is where slot becomes scene font id, and the whole
 * requirement is that the size the chrome LAID OUT with is the size the
 * renderer DRAWS with. One value, read by every resolve, is what makes the two
 * unable to disagree.
 *
 * A move runs ToriRSChromeBake_Prepare(q) (once per q per process), drops the
 * vector faces of the q it leaves through the scene's unload events, and
 * re-uploads the skin entry if one was uploaded. Nothing here runs on a frame
 * the scale did not move. The host re-resolves the font ids after it
 * (EnsureDebugFont answers per q); the skin id does not change.
 */
void
UITreeSceneBridge_SetChromeScaleQ(struct UITreeSceneBridge* bridge, int q);

/** The bridge's quarter scale; 4 when it was never set. */
int
UITreeSceneBridge_ChromeScaleQ(struct UITreeSceneBridge const* bridge);

/**
 * "Text rendering" (the editor's View menu): 0 = bitmap at whole scales, 1 =
 * smooth always, the vector face at 1x, 2x and 3x too. Fractional scales draw
 * the vector face either way. A move at a whole q drops that q's vector faces
 * (off) or lets EnsureDebugFont register them (on, once per q: the bake
 * caches the raster); the host re-resolves the font ids after it, as after
 * SetChromeScaleQ. Nothing runs when the mode did not move.
 */
void
UITreeSceneBridge_SetChromeTextSmooth(struct UITreeSceneBridge* bridge, int smooth);

/** The mode SetChromeTextSmooth last set: 0 or 1. */
int
UITreeSceneBridge_ChromeTextSmooth(struct UITreeSceneBridge const* bridge);

/** SetChromeScaleQ(bridge, 4 * scale), for an integer tier 1..3. */
void
UITreeSceneBridge_SetChromeScale(struct UITreeSceneBridge* bridge, int scale);

/** The tier at or above the bridge's scale: 1, 2 or 3. */
int
UITreeSceneBridge_ChromeScale(struct UITreeSceneBridge const* bridge);

/**
 * The face `font_slot` at the bridge's scale, registered on first ask; its
 * scene font id.
 *
 * At q = 4, 8, 12 the baked tier (ToriRSChromeFont_Tier) under its historic
 * id. Between them -- and at a tier too under "smooth always"
 * (SetChromeTextSmooth) -- the vector face's atlas at q (ToriRSChromeBake_
 * FaceSmooth: the synthesized outline rasterised with vertical hinting, 3x
 * horizontal oversampling and stem darkening, ToriDraw_Font::coverage set)
 * under UITREE_SCENE_DEBUG_FONT_Q_ID -- its advances exactly the table
 * ToriRSChrome_MeasureTextQ sums.
 *
 * A UI face (TORIRS_CHROME_FONT_UI and up) is the bake's atlas of its
 * vendored outline (ToriRSChromeBake_Face) under
 * UITREE_SCENE_DEBUG_FONT_Q_ID at EVERY q, the whole ones and either text
 * mode included: it has no tier. Dropped when the scale moves off q.
 */
int
UITreeSceneBridge_EnsureDebugFont(
    struct UITreeSceneBridge* bridge,
    int font_slot);

/**
 * Say whether the host's chrome wears a theme that names the UI faces
 * (ToriRSChrome_ThemeUsesUiFonts): 1 lets EnsureDebugFonts register them, 0
 * (the Init default) has it answer -1 for each, so a session whose themes are
 * the game's builds and uploads none. Turning it off drops the ones that are
 * registered. The host re-resolves the font ids after a change, as after
 * SetChromeScaleQ.
 */
void
UITreeSceneBridge_SetChromeUiFonts(struct UITreeSceneBridge* bridge, int wanted);

/**
 * Every chrome font slot's face at the bridge's scale: `out_ids[slot]` for
 * each of the TORIRS_CHROME_FONT_SLOT_COUNT slots (ui/uitree_debug_overlay.h;
 * `out_ids` holds that many). A game face's is
 * UITreeSceneBridge_EnsureDebugFont(bridge, slot), as ever. A UI face's is
 * the same where the host said its theme uses them
 * (UITreeSceneBridge_SetChromeUiFonts), and -1 where it did not.
 *
 * What a host that draws a chrome's display list hands the drawer (the emit
 * descriptor's `debug_faces->font_id`): a text prim names a slot, and a slot whose
 * id is negative draws nothing. Every place that resolves the overlay's
 * fonts asks this, so they cannot disagree about which faces exist.
 */
void
UITreeSceneBridge_EnsureDebugFonts(
    struct UITreeSceneBridge* bridge,
    int* out_ids);

/**
 * The same baked faces, pinned at 1x whatever the chrome scale is.
 *
 * For text that lands in INTERFACE pixels rather than chrome pixels -- a
 * `[component:] font=chrome:<slot>`, which the gameframe lays out at its own
 * scale and the shell then scales again. EnsureDebugFont resolves at the
 * chrome's scale on purpose (the overlay measures and paints at the display's
 * density), and asking it for a component's face is the giant-text bug: a 2x
 * face drawn into 1x interface coordinates, doubled a second time on the way
 * to the window.
 *
 * A UI face at 1x is its q = 4 atlas under UITREE_SCENE_DEBUG_FONT_UI_1X_ID.
 *
 * @return the scene font id, or -1 for an unknown slot.
 */
int
UITreeSceneBridge_EnsureDebugFont1x(
    struct UITreeSceneBridge* bridge,
    int font_slot);

/** Ensure model in scene. Returns scene model id or -1. */
int
UITreeSceneBridge_EnsureModel(
    struct UITreeSceneBridge* bridge,
    int cache_model_id);

/**
 * Composite the default player avatar (IdentityKit body parts merged + recolored)
 * and register it in the scene. Requires the appearance idks + models already in
 * the provider (see CreateTask_PlayerAppearanceLoad). Built once, then cached.
 * Returns the scene model id or -1 if the kits/models are unavailable.
 */
int
UITreeSceneBridge_EnsurePlayerModel(struct UITreeSceneBridge* bridge);

/**
 * (Re)build the player-design composite from an explicit kit/colour/gender set
 * and register it under the same scene id as EnsurePlayerModel, replacing (and
 * freeing) whatever composite was there. This is the design screen's rebuild
 * path — the reference rebuilds on every idkDesignRedraw.
 *
 * `kits` is one IdentityKit id per design part (-1 = none) and `colours` is one
 * palette index per design colour. Models that are not resident are skipped, so
 * gate on UITreeSceneBridge_CollectPlayerDesignModelIds first (reference
 * IdkType.checkModel) or the composite comes out missing limbs.
 * Returns the scene model id, or -1 when nothing composited.
 */
int
UITreeSceneBridge_BuildPlayerDesignModel(
    struct UITreeSceneBridge* bridge,
    int const kits[7],
    int const colours[5],
    int gender);

/**
 * (Re)build the LIVE local-player model from their real PLAYER_INFO appearance
 * — the same slots/colours/gender the world entity is built from, so worn
 * equipment is on it — and register it under
 * UITREE_SCENE_LOCAL_PLAYER_MODEL_ID, freeing whatever composite was there.
 *
 * This is what a clientCode 328 model widget (the equipment-stats figure)
 * draws. Unlike the design preview it is not cached: the caller rebuilds it
 * whenever the appearance changes, which is what makes it live.
 *
 * `slots` is the 12-entry canonical appearance array (pkt_player_appearance.h:
 * empty, kit or obj).
 * Non-resident models are skipped, so a build attempted before the wear models
 * have loaded comes out incomplete — retry until it looks right, or gate on the
 * same loads the world entity does.
 * Returns the scene model id, or -1 when nothing composited.
 */
int
UITreeSceneBridge_BuildLocalPlayerModel(
    struct UITreeSceneBridge* bridge,
    int const slots[12],
    int const colours[5],
    int gender);

/** Build or replace an independently-owned interface player composition at
 *  `scene_id`. Unlike BuildLocalPlayerModel this never shares a reserved model
 *  with another widget, so incremental server setters cannot mutate siblings. */
int
UITreeSceneBridge_BuildInterfacePlayerModel(
    struct UITreeSceneBridge* bridge,
    int scene_id,
    int const slots[12],
    int const colours[5],
    int gender);

/* Per-widget composition models live outside cache ids and the other reserved
 * composites. App assigns monotonically increasing ids from this base. */
#define UITREE_SCENE_IF_PLAYER_MODEL_BASE 0x60000000

/**
 * List the cache model ids a design kit set references, so the caller can await
 * the loads before rebuilding. Returns the count written (capped at cap).
 */
int
UITreeSceneBridge_CollectPlayerDesignModelIds(
    struct UITreeSceneBridge* bridge,
    int const kits[7],
    int gender,
    int* out_ids,
    int cap);

/**
 * Composite an NPC's chathead (NpcType.heads merged + npc recolours) and register
 * it in the scene, keyed/memoized by npc_id. Requires the npctype + its head
 * models already in the provider. Returns the scene model id or -1.
 * Reference: NpcType.getHead (Client-TS) / npc_head_model (v0 entity_scenebuild).
 */
/**
 * The chathead of npc type `npc_id` under a server customisation (deob
 * class405.method9172 -> Statics.method9224): `models` replace the type's
 * heads (NULL: the type's own), and each of the type's source colours and
 * textures goes to the override's value at its index where it sent one, else
 * the type's. Keyed and memoized by the override's `serial` (> 0). Every part
 * resident, or -1.
 */
/** `recolour_all`: what the override says of the recolour-all -- a colour,
 *  -1 none (it sent 65535: the per-colour list applies), or
 *  UITREE_NPC_HEAD_RECOLOUR_ALL_TYPE when it sent none and the type's (npc
 *  config opcode 42) applies (rev-242 deob class454.method10217). */
#define UITREE_NPC_HEAD_RECOLOUR_ALL_TYPE (-2)
int
UITreeSceneBridge_EnsureNpcHeadCustom(
    struct UITreeSceneBridge* bridge,
    int npc_id,
    uint32_t serial,
    int const* models,
    int model_count,
    int const* recolours,
    int recolour_count,
    int const* retextures,
    int retexture_count,
    int recolour_all);

/** One composited customised chathead: its override's serial and scene id.
 *  `doomed`: the last sweep found it unused. */
struct UITreeSceneBridgeCustomHead
{
    uint32_t serial;
    int scene_id;
    uint8_t doomed;
};

/** How many customised chatheads are in the scene. */
int
UITreeSceneBridge_NpcHeadCustomCount(struct UITreeSceneBridge const* bridge);

/**
 * Release the customised chatheads nothing uses any more. `in_use` answers for
 * one (its override's serial and scene id): a head that names the serial, or a
 * widget that still draws the scene id. One found unused twice running -- two
 * sweeps, a frame apart -- leaves the scene and is freed, with its memo: a
 * frame built before it went unused never draws a freed model. Each override
 * change used to add a composite for the rest of the session (the reference
 * keeps its chatheads in an LRU, class304.field3984).
 */
void
UITreeSceneBridge_NpcHeadCustomSweep(
    struct UITreeSceneBridge* bridge,
    bool (*in_use)(void* user, uint32_t serial, int scene_id),
    void* user);

int
UITreeSceneBridge_EnsureNpcHead(
    struct UITreeSceneBridge* bridge,
    int npc_id);

/**
 * Composite the local player's chathead from their real PLAYER_INFO appearance
 * (identity-kit head parts merged + design-recoloured) and register it in the
 * scene. Requires the appearance's idk head models already resident. Cached
 * after the first successful build. Returns the scene model id or -1 (nothing
 * resolved yet — the caller retries). Reference: ClientPlayer.getHeadModel.
 */
int
UITreeSceneBridge_EnsurePlayerHead(
    struct UITreeSceneBridge* bridge,
    int const slots[12],
    int const colors[5],
    int gender);

/**
 * Register an obj's lit + recoloured inventory model as a scene MODEL
 * (reference IfType.getModel type 4 / ObjType 3D interface model, driven by
 * IF_SETOBJECT — e.g. the combat-tab weapon). Requires objtype + inventory
 * model already in CacheProvider. Returns scene model id or -1.
 */
int
UITreeSceneBridge_EnsureObjModel(
    struct UITreeSceneBridge* bridge,
    int obj_id);

/**
 * Rasterize an inventory/obj icon into the scene (32x32).
 * Requires objtype + inventory model already in CacheProvider.
 * Returns scene sprite id or -1.
 */
int
UITreeSceneBridge_EnsureObjIcon(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count);

/** The brightness is another one, and the scene's textures follow it already
 *  (ToriDraw_SceneApplyBrightness): the item icons are to be drawn again. */
void
UITreeSceneBridge_OutdateObjIcons(struct UITreeSceneBridge* bridge);

/** Draws up to `max` of those again, each in its place. False: there was none. */
bool
UITreeSceneBridge_RedrawObjIcons(
    struct UITreeSceneBridge* bridge,
    int max);

/**
 * The shadow icon UITreeSceneBridge_EnsureObjIcon(obj_id, count) returned when
 * a caller last said, with UITreeSceneBridge_ObjIconRemember, that everything
 * the item draws was resident -- or 0 when nothing is remembered or something
 * the item reads has since left the provider (engine/obj_icon_memo.h).
 */
int
UITreeSceneBridge_ObjIconRemembered(
    struct UITreeSceneBridge const* bridge,
    int obj_id,
    int count);

/**
 * Remember (obj_id, count) as ready with icon `scene_id` (> 0), as of the
 * provider's asset drop revision `revision` -- read BEFORE the readiness test
 * that established it, so a drop during the test leaves the entry stale.
 */
void
UITreeSceneBridge_ObjIconRemember(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count,
    uint64_t revision,
    int scene_id);

/**
 * Rasterize the white-outlined variant of an obj icon (reference
 * ObjType.getSprite with outlineRgb = 0xFFFFFF) for the item armed for "Use".
 * Cached separately from the plain icon; requires the same model residency, so
 * it only succeeds once EnsureObjIcon would. Returns scene sprite id or -1.
 */
int
UITreeSceneBridge_EnsureObjIconSelected(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count);

/**
 * Rasterize the plain (no baked drop-shadow) variant of an obj icon (reference
 * ObjType.getSprite with outlineRgb = -1). Used when the component's
 * cc_setoutline / cc_setgraphicshadow will apply the post-process at draw time
 * — stacking that pass on a SHADOW-baked icon doubles the shadow. Returns
 * scene sprite id or -1.
 */
int
UITreeSceneBridge_EnsureObjIconPlain(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count);

/**
 * Rasterize a plain icon with Soft3D-equivalent black border (cc_setoutline(1)
 * and no graphic_shadow) baked into the pixels. Prefer this over draw-time
 * SpriteNewGraphicOutline for dense item grids. Returns scene sprite id or -1.
 */
int
UITreeSceneBridge_EnsureObjIconBordered(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count);

/**
 * Collect texture ids referenced by scene model faces that are not yet in the
 * scene texture map (and not marked failed). Returns the number written to
 * out_ids. The host loads these via CreateTask_TextureLoad, then calls
 * UITreeSceneBridge_PublishTextures; while missing, the raster skips the face
 * (reference parity: textures pop in once loaded).
 *
 * O(every live element × its faces) — a whole world's geometry. The host does
 * not need it per tick: model construction reports the ids it wants (see
 * ToriDraw_ModelTextureWantsTake). Kept for one-shot audits of a built scene.
 */
int
UITreeSceneBridge_CollectMissingTextures(
    struct UITreeSceneBridge* bridge,
    int* out_ids,
    int max_ids);

/** Is this texture id already in the scene's texture map? */
int
UITreeSceneBridge_TextureResident(
    struct UITreeSceneBridge const* bridge,
    int texture_id);

/**
 * Upload provider textures into the scene texture map for each id in ids;
 * ids the provider still lacks are marked failed so they are never
 * re-requested. Returns the number uploaded.
 */
int
UITreeSceneBridge_PublishTextures(
    struct UITreeSceneBridge* bridge,
    const int* ids,
    int id_count);

#endif
