#include "mem/torirs_mem.h"
#include "torirs_env.h"
#include "mem/torimem_toridraw.h"
#include "uitree_scene_bridge.h"

#include "task/asyncio.h"

#include "engine/cache_provider.h"
#include "engine/entity_model_build.h"
#include "engine/player_appearance.h"
#include "net/rev/packets/pkt_player_appearance.h" /* the slot vocabulary */
#include "engine/toridraw_font_from_torirs.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "engine/torirs_chrome_skin_baked.h"
#include "ui/torirs_chrome_bake.h"
#include "ui/torirs_chrome_inkwell.h"
#include "engine/torirs_chrome_font_tier.h"
#include "engine/torirs_debug_font_baked.h"
#include "engine/torirs_types.h"
#include "hmap.h"
#include "ui/uitree_debug_overlay.h"
#include "toridraw_brightness.h"
#include "toridraw_font.h"
#include "toridraw_light_model.h"
#include "toridraw_model.h"
#include "toridraw_model_sprite.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"
#include "toridraw_types.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/* #region agent log — texture publish trace, defined in app.c. */
int
app_tex_trace_enabled(void);
/* #endregion */

/*
 * Initial sizes, not ceilings -- the map doubles itself past 75% load. Sprites
 * are the only channel a boot fills (517 of them); the model and icon maps hold
 * what the open interfaces happen to show, which is tens, not thousands. All
 * three used to reserve 4096 slots apiece across eight maps -- 1 MB to hold 559
 * entries.
 */
#define BRIDGE_SPRITE_MAP_CAP 2048
#define BRIDGE_MODEL_MAP_CAP 256
/*
 * NOT tens. tournament_supplies (interface 100) builds an icon per PvP-world
 * supply item and blew straight through 256 — hmap_search(HMAP_INSERT)
 * answered NULL and the entry write was a null store, which the OPT build's
 * disabled assert turned into a segfault instead of a message. The pvp_arena
 * supply interfaces (757, 758) die the same way. Sized for the largest icon
 * roster an interface actually opens, with slack for the map's load factor.
 */
#define BRIDGE_OBJ_ICON_MAP_CAP 2048

static struct ToriDraw_Texture*
bridge_texture_from_torirs(const struct ToriRS_Texture* rs);

/* Upload provider textures referenced by rs_model's faces into the scene
 * texture map; the raster reads only the scene map. Ids the provider lacks
 * are left alone (raster skips those faces). */
static void
bridge_publish_model_textures(
    struct UITreeSceneBridge* bridge,
    const struct ToriRS_Model* rs_model)
{
    struct ToriDraw_TextureState* tex_state;

    assert(rs_model);
    if( !rs_model->face_textures )
        return;
    tex_state = ToriDraw_SceneTexState(bridge->scene);
    if( !tex_state )
        return;

    for( int f = 0; f < rs_model->face_count; f++ )
    {
        int texture_id = (int)rs_model->face_textures[f];
        struct ToriRS_Texture* rs;
        struct ToriDraw_Texture* texture;

        if( texture_id < 0 || texture_id >= 2048 )
            continue;
        if( tex_state->texture_map.textures[texture_id] )
            continue;

        rs = CacheProvider_TextureGet(bridge->provider, texture_id);
        if( !rs )
            continue;
        texture = bridge_texture_from_torirs(rs);
        if( !texture )
            continue;
        ToriDraw_SceneSetTexture(bridge->scene, texture_id, texture);
    }
}

struct MapEntry_BridgeId
{
    int cache_id;
    int scene_id;
};

struct MapEntry_ObjIcon
{
    int obj_id;
    int count;
    int scene_id;
    int brightness; /* it was drawn at (ToriDraw_GetBrightness) */
};

static size_t
bridge_hmap_buffer_bytes(
    size_t entry_size,
    size_t capacity)
{
    const size_t align = 16;
    size_t entry_offset = align;
    size_t raw_stride = entry_offset + entry_size;
    size_t stride = (raw_stride + align - 1) & ~(align - 1);
    return align + stride * capacity;
}

static struct HMap*
bridge_hmap_new_keyed(
    size_t key_size,
    size_t entry_size,
    size_t capacity)
{
    size_t buffer_size = bridge_hmap_buffer_bytes(entry_size, capacity);
    void* buffer = ToriMem_Alloc(ToriMem_Ui(), buffer_size);
    assert(buffer);
    struct HashConfig config = {
        .key_size = key_size,
        .entry_size = entry_size,
        .buffer = buffer,
        .buffer_size = buffer_size,
        .capacity = capacity,
    };
    struct HMap* map = hmap_new(&config, 0);
    assert(map);
    return map;
}

static struct HMap*
bridge_hmap_new(
    size_t entry_size,
    size_t capacity)
{
    return bridge_hmap_new_keyed(sizeof(int), entry_size, capacity);
}

static void
bridge_hmap_free(struct HMap* map)
{
    if( !map )
        return;
    ToriMem_Free(ToriMem_Ui(), hmap_free(map));
}

/*
 * Make room for one more entry: double the map once it is 75% full. Called
 * before every HMAP_INSERT, never after -- the resize moves every entry, so a
 * pointer taken from the old buffer would dangle.
 *
 * The caps above are where a map starts, not a ceiling. Without this an
 * insert into a full map answers NULL and the entry write is a null store:
 * the 256th distinct interface model (Enlightened Journey's balloon grid
 * shown through ::ejmodels, 2026-10-02) segfaulted the OPT client in
 * UITreeSceneBridge_EnsureModel, whose disabled assert said nothing.
 */
static void
bridge_hmap_reserve_one(struct HMap* map)
{
    size_t capacity;
    size_t new_capacity;
    size_t new_buffer_size;
    void* new_buffer;
    void* old_buffer = NULL;
    int status;

    assert(map);
    capacity = map->capacity;
    if( (map->size + 1) * 4 <= capacity * 3 )
        return;

    new_capacity = capacity * 2;
    new_buffer_size = bridge_hmap_buffer_bytes(map->entry_size, new_capacity);
    new_buffer = ToriMem_Alloc(ToriMem_Ui(), new_buffer_size);
    assert(new_buffer);
    status = hmap_resize(map, new_buffer, new_buffer_size, new_capacity, &old_buffer);
    assert(status == HMAP_OK);
    (void)status;
    ToriMem_Free(ToriMem_Ui(), old_buffer);
}

static void
bridge_assets_changed(struct UITreeSceneBridge* bridge)
{
    assert(bridge);
    bridge->asset_revision++;
    if( bridge->asset_revision == 0 )
        bridge->asset_revision++;
}

static void
bridge_set_scene_id(
    struct UITreeSceneBridge* bridge,
    int* slot,
    int scene_id)
{
    assert(bridge);
    assert(slot);
    if( *slot == scene_id )
        return;
    *slot = scene_id;
    bridge_assets_changed(bridge);
}

uint64_t
UITreeSceneBridge_AssetRevision(struct UITreeSceneBridge const* bridge)
{
    assert(bridge);
    return bridge->asset_revision;
}

void
UITreeSceneBridge_Init(
    struct UITreeSceneBridge* bridge,
    struct ToriDraw_Scene* scene,
    struct CacheProvider* provider)
{
    assert(bridge);
    assert(scene);
    assert(provider);
    memset(bridge, 0, sizeof(*bridge));
    bridge->scene = scene;
    bridge->provider = provider;
    bridge->next_scene_id = 1;
    bridge->sprite_map = bridge_hmap_new(sizeof(struct MapEntry_BridgeId), BRIDGE_SPRITE_MAP_CAP);
    bridge->model_map = bridge_hmap_new(sizeof(struct MapEntry_BridgeId), BRIDGE_MODEL_MAP_CAP);
    bridge->obj_icon_map = bridge_hmap_new_keyed(
        sizeof(int) * 2, sizeof(struct MapEntry_ObjIcon), BRIDGE_OBJ_ICON_MAP_CAP);
    bridge->obj_icon_outline_map = bridge_hmap_new_keyed(
        sizeof(int) * 2, sizeof(struct MapEntry_ObjIcon), BRIDGE_OBJ_ICON_MAP_CAP);
    bridge->obj_icon_plain_map = bridge_hmap_new_keyed(
        sizeof(int) * 2, sizeof(struct MapEntry_ObjIcon), BRIDGE_OBJ_ICON_MAP_CAP);
    bridge->obj_icon_border_map = bridge_hmap_new_keyed(
        sizeof(int) * 2, sizeof(struct MapEntry_ObjIcon), BRIDGE_OBJ_ICON_MAP_CAP);
    bridge->npc_head_map = bridge_hmap_new(sizeof(struct MapEntry_BridgeId), BRIDGE_MODEL_MAP_CAP);
    bridge->obj_model_map = bridge_hmap_new(sizeof(struct MapEntry_BridgeId), BRIDGE_MODEL_MAP_CAP);
    for( int slot = 0; slot < STATIC_SPRITE_COUNT; slot++ )
        bridge->static_sprite_scene[slot] = -1;
    /* 0 is a real seq id; -1 is "the profile has not said". */
    bridge->player_idle_seq = -1;
    bridge->player_scene_id = -1;
    bridge->local_player_scene_id = -1;
    bridge->player_head_scene_id = -1;
    assert(bridge->sprite_map && bridge->model_map && bridge->obj_icon_map &&
           bridge->obj_icon_outline_map && bridge->obj_icon_plain_map &&
           bridge->obj_icon_border_map && bridge->npc_head_map && bridge->obj_model_map);
}

void
UITreeSceneBridge_Free(struct UITreeSceneBridge* bridge)
{
    if( !bridge )
        return;
    bridge_hmap_free(bridge->sprite_map);
    bridge_hmap_free(bridge->model_map);
    bridge_hmap_free(bridge->obj_icon_map);
    bridge_hmap_free(bridge->obj_icon_outline_map);
    bridge_hmap_free(bridge->obj_icon_plain_map);
    bridge_hmap_free(bridge->obj_icon_border_map);
    bridge_hmap_free(bridge->npc_head_map);
    bridge_hmap_free(bridge->obj_model_map);
    ObjIconMemo_Free(&bridge->obj_icon_memo);
    /* Their models are the scene's, and go with it. */
    ToriMem_Free(ToriMem_Ui(), bridge->custom_heads);
    /* The icons' pixels are the scene's, and go with it. */
    ToriDraw_FontSetIcons(NULL, 0);
    memset(bridge, 0, sizeof(*bridge));
}

static int
bridge_map_get(
    struct HMap* map,
    int cache_id)
{
    struct MapEntry_BridgeId* entry;
    if( cache_id < 0 )
        return -1;
    assert(map);
    entry = (struct MapEntry_BridgeId*)hmap_search(map, &cache_id, HMAP_FIND);
    if( !entry )
        return -1;
    return entry->scene_id;
}

static void
bridge_map_put(
    struct UITreeSceneBridge* bridge,
    struct HMap* map,
    int cache_id,
    int scene_id)
{
    struct MapEntry_BridgeId* entry;
    assert(bridge);
    assert(map);
    entry = (struct MapEntry_BridgeId*)hmap_search(map, &cache_id, HMAP_FIND);
    if( entry )
    {
        if( entry->scene_id == scene_id )
            return;
        entry->scene_id = scene_id;
        bridge_assets_changed(bridge);
        return;
    }
    bridge_hmap_reserve_one(map);
    entry = (struct MapEntry_BridgeId*)hmap_search(map, &cache_id, HMAP_INSERT);
    assert(entry);
    entry->cache_id = cache_id;
    entry->scene_id = scene_id;
    bridge_assets_changed(bridge);
}

int
UITreeSceneBridge_SpriteCacheIdForScene(
    struct UITreeSceneBridge const* bridge,
    int scene_id)
{
    struct HMapIter* iter;
    struct MapEntry_BridgeId* entry;
    int cache_id = -1;

    assert(bridge);
    if( !bridge->sprite_map || scene_id < 0 )
        return -1;

    iter = hmap_iter_new(bridge->sprite_map);
    while( (entry = (struct MapEntry_BridgeId*)hmap_iter_next(iter)) )
    {
        if( entry->scene_id == scene_id )
        {
            cache_id = entry->cache_id;
            break;
        }
    }
    hmap_iter_free(iter);
    return cache_id;
}

int
UITreeSceneBridge_EnsureSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id)
{
    int scene_id;
    struct ToriRS_Sprite* rs;
    struct ToriDraw_Sprite** sprites;
    int count = 0;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->provider);

    /* -1 is the only "no sprite" (deob class308.getSprite); sprite 0 is real.
     * Refusing it blanked Wind Strike's 40px icon, param_599 = 0, in a
     * filtered spellbook. */
    if( cache_graphic_id < 0 )
        return -1;

    scene_id = bridge_map_get(bridge->sprite_map, cache_graphic_id);
    if( scene_id > 0 )
        return scene_id;

    if( !CacheProvider_SpriteHas(bridge->provider, cache_graphic_id) )
        return -1;

    rs = CacheProvider_SpriteGet(bridge->provider, cache_graphic_id);
    if( !rs )
        return -1;

    sprites = ToriDraw_SpritesFromToriRS(rs, &count);
    if( !sprites || count <= 0 )
        return -1;

    scene_id = bridge->next_scene_id++;
    ToriDraw_SceneSpriteAdd(bridge->scene, scene_id, sprites, count);
    bridge_map_put(bridge, bridge->sprite_map, cache_graphic_id, scene_id);
    return scene_id;
}

void
UITreeSceneBridge_ReleaseSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id)
{
    int scene_id;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->sprite_map);
    assert(cache_graphic_id >= 0);

    scene_id = bridge_map_get(bridge->sprite_map, cache_graphic_id);
    if( scene_id < 0 )
        return;
    /* A reservation (BindSprite) may have nothing in the scene yet; the
     * remove is then a no-op and only the binding goes. */
    ToriDraw_SceneSpriteRemove(bridge->scene, scene_id);
    (void)hmap_search(bridge->sprite_map, &cache_graphic_id, HMAP_REMOVE);
    bridge_assets_changed(bridge);
}

bool
UITreeSceneBridge_SpriteBound(
    struct UITreeSceneBridge const* bridge,
    int cache_graphic_id)
{
    assert(bridge);
    return bridge_map_get(bridge->sprite_map, cache_graphic_id) > 0;
}

void
UITreeSceneBridge_SetSpriteFiller(
    struct UITreeSceneBridge* bridge,
    UITreeSceneBridgeSpriteBoundFn bound,
    void* user)
{
    assert(bridge);
    bridge->sprite_bound = bound;
    bridge->sprite_bound_user = user;
}

int
UITreeSceneBridge_BindSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id)
{
    int scene_id;

    assert(bridge);
    assert(bridge->provider);

    scene_id = UITreeSceneBridge_EnsureSprite(bridge, cache_graphic_id);
    if( scene_id > 0 || cache_graphic_id < 0 )
        return scene_id;
    if( CacheProvider_SpriteAbsent(bridge->provider, cache_graphic_id) )
        return -1;
    if( !bridge->provider->vtable || !bridge->provider->vtable->Task_SpriteLoad )
        return -1;
    if( !bridge->sprite_bound )
        return -1;

    scene_id = bridge->next_scene_id++;
    bridge_map_put(bridge, bridge->sprite_map, cache_graphic_id, scene_id);
    bridge->sprite_bound(bridge->sprite_bound_user, cache_graphic_id, scene_id);
    return scene_id;
}

int
UITreeSceneBridge_FillSprite(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id,
    int scene_id)
{
    struct ToriRS_Sprite* rs;
    struct ToriDraw_Sprite** sprites;
    int count = 0;

    assert(bridge);
    assert(bridge->provider);
    assert(cache_graphic_id >= 0);
    assert(scene_id > 0);
    if( !CacheProvider_SpriteHas(bridge->provider, cache_graphic_id) )
        return 0;
    rs = CacheProvider_SpriteGet(bridge->provider, cache_graphic_id);
    sprites = ToriDraw_SpritesFromToriRS(rs, &count);
    if( sprites && count > 0 )
    {
        ToriDraw_SceneSpriteAdd(bridge->scene, scene_id, sprites, count);
        bridge_assets_changed(bridge);
    }
    return 1;
}

void
UITreeSceneBridge_RewantSprites(struct UITreeSceneBridge* bridge)
{
    struct HMapIter* iter;
    struct MapEntry_BridgeId* entry;

    assert(bridge);
    if( !bridge->sprite_bound )
        return;
    iter = hmap_iter_new(bridge->sprite_map);
    while( (entry = (struct MapEntry_BridgeId*)hmap_iter_next(iter)) )
    {
        if( entry->scene_id > 0 && !ToriDraw_SceneSpriteHas(bridge->scene, entry->scene_id) &&
            !CacheProvider_SpriteAbsent(bridge->provider, entry->cache_id) )
            bridge->sprite_bound(bridge->sprite_bound_user, entry->cache_id, entry->scene_id);
    }
    hmap_iter_free(iter);
}

int
UITreeSceneBridge_EnsureStaticSprite(
    struct UITreeSceneBridge* bridge,
    enum StaticSpriteSlot slot,
    int cache_graphic_id)
{
    int scene_id;

    assert(bridge);
    assert(slot >= 0 && slot < STATIC_SPRITE_COUNT);
    if( bridge->static_sprite_scene[slot] > 0 )
        return bridge->static_sprite_scene[slot];

    /* Bound: the slot is set once and drawn from for the session, so a sprite
     * whose read failed has to fill in behind it (BindSprite). */
    scene_id = UITreeSceneBridge_BindSprite(bridge, cache_graphic_id);
    if( scene_id > 0 )
        bridge_set_scene_id(bridge, &bridge->static_sprite_scene[slot], scene_id);
    return scene_id;
}

/*
 * `<img=N>` draws mod icon N (deob Statics.field7115): every frame of the
 * mod_icons pack, published to the font module, which every text path reads.
 * A profile with no mod_icons pack publishes none, and the tags take no room.
 */
void
UITreeSceneBridge_PublishFontIcons(struct UITreeSceneBridge* bridge)
{
    struct ToriDraw_FontIcon icons[UITREE_BRIDGE_FONT_ICONS_MAX];
    struct ToriDraw_Sprite** frames;
    int scene_id;
    int count = 0;

    assert(bridge);
    scene_id = bridge->static_sprite_scene[STATIC_SPRITE_MOD_ICONS];
    if( scene_id <= 0 || !ToriDraw_SceneSpriteHas(bridge->scene, scene_id) )
    {
        ToriDraw_FontSetIcons(NULL, 0);
        return;
    }
    frames = ToriDraw_SceneSpriteGet(bridge->scene, scene_id, &count);
    if( count > UITREE_BRIDGE_FONT_ICONS_MAX )
        count = UITREE_BRIDGE_FONT_ICONS_MAX;
    for( int i = 0; i < count; i++ )
    {
        icons[i].width = frames[i] ? frames[i]->width : 0;
        icons[i].height = frames[i] ? frames[i]->height : 0;
        icons[i].pixels = frames[i] ? frames[i]->pixels_argb : NULL;
        icons[i].scene_id = scene_id;
        icons[i].frame = i;
    }
    ToriDraw_FontSetIcons(icons, count);
}

int
UITreeSceneBridge_StaticSpriteSceneId(
    struct UITreeSceneBridge const* bridge,
    enum StaticSpriteSlot slot)
{
    assert(bridge);
    assert(slot >= 0 && slot < STATIC_SPRITE_COUNT);
    return bridge->static_sprite_scene[slot];
}

int
UITreeSceneBridge_EnsureScrollbar(
    struct UITreeSceneBridge* bridge,
    int cache_graphic_id)
{
    return UITreeSceneBridge_EnsureStaticSprite(
        bridge, STATIC_SPRITE_SCROLLBAR, cache_graphic_id);
}

int
UITreeSceneBridge_ScrollbarSceneId(struct UITreeSceneBridge const* bridge)
{
    return UITreeSceneBridge_StaticSpriteSceneId(bridge, STATIC_SPRITE_SCROLLBAR);
}

int
UITreeSceneBridge_EnsureFont(
    struct UITreeSceneBridge* bridge,
    int cache_font_id)
{
    struct ToriRS_Font* rs;
    struct ToriDraw_Font* font;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->provider);

    if( cache_font_id < 0 )
        return -1;

    if( ToriDraw_SceneFontHas(bridge->scene, cache_font_id) )
        return cache_font_id;

    if( !CacheProvider_FontHas(bridge->provider, cache_font_id) )
        return -1;

    rs = CacheProvider_FontGet(bridge->provider, cache_font_id);
    if( !rs )
        return -1;

    font = ToriDraw_FontFromToriRS(rs);
    if( !font )
        return -1;

    ToriDraw_SceneFontAdd(bridge->scene, cache_font_id, font);
    return cache_font_id;
}

/* Forward: SetChromeScaleQ re-uploads the chrome-scale skin and drops the
 * vector faces of the q it moved off. */
static void
bridge_upload_chrome_skin(struct UITreeSceneBridge* bridge);
static void
bridge_release_q_faces(struct UITreeSceneBridge* bridge);
static void
bridge_release_ui_faces(struct UITreeSceneBridge* bridge);

void
UITreeSceneBridge_SetChromeScale(struct UITreeSceneBridge* bridge, int scale)
{
    assert(bridge);
    assert(scale >= TORIRS_CHROME_SCALE_MIN);
    assert(scale <= TORIRS_CHROME_SCALE_MAX);
    UITreeSceneBridge_SetChromeScaleQ(bridge, scale * TORIRS_CHROME_SCALE_Q_ONE);
}

void
UITreeSceneBridge_SetChromeScaleQ(struct UITreeSceneBridge* bridge, int q)
{
    assert(bridge);
    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    if( UITreeSceneBridge_ChromeScaleQ(bridge) == q )
        return;

    bridge->chrome_scale_q = q;
    /* The integer scale is the tier at or above q: what ToriRSChrome_Scale
     * answers for the same chrome, so the two never disagree. */
    bridge->chrome_scale = (q + TORIRS_CHROME_SCALE_Q_ONE - 1) / TORIRS_CHROME_SCALE_Q_ONE;
    /* Once per q for the life of the process: a scale already visited is a
     * lookup. This is where the bake runs in the client. */
    ToriRSChromeBake_Prepare(q);

    /* A q's vector faces (every fractional q, and a whole one under "smooth
     * always") are dropped when the chrome leaves it -- the scene's unload
     * events are how a GPU renderer frees their atlases -- and copied again
     * from the bake's cache if it comes back. The integer tiers'
     * faces stay, as they always have: EnsureDebugFont1x resolves the 1x ones,
     * they cost a few tens of KB, and a display that changed scale once can
     * change back. */
    if( bridge->chrome_faces_q != 0 && bridge->chrome_faces_q != q )
        bridge_release_q_faces(bridge);
    /* The UI faces are an atlas per q at every q: the ones of the q it leaves
     * go the same way, and EnsureDebugFont registers the new q's when asked. */
    if( bridge->chrome_ui_faces_q != 0 && bridge->chrome_ui_faces_q != q )
        bridge_release_ui_faces(bridge);
    /* The skin is one entry whose pixels follow the scale: replaced in place
     * (the scene unloads the old images and loads the new), so the id every
     * overlay already holds stays right. Only once something asked for it. */
    if( bridge->chrome_skin_q != 0 && bridge->chrome_skin_q != q )
        bridge_upload_chrome_skin(bridge);
}

int
UITreeSceneBridge_ChromeScale(struct UITreeSceneBridge const* bridge)
{
    assert(bridge);
    /* Init memsets the bridge, so an unset scale reads as 0. Report the native
     * size for that: a 0 would multiply every chrome metric to nothing. */
    return bridge->chrome_scale > 0 ? bridge->chrome_scale : 1;
}

int
UITreeSceneBridge_ChromeScaleQ(struct UITreeSceneBridge const* bridge)
{
    assert(bridge);
    /* Unset is 1x, as ChromeScale says. */
    return bridge->chrome_scale_q > 0 ? bridge->chrome_scale_q : TORIRS_CHROME_SCALE_Q_ONE;
}

void
UITreeSceneBridge_SetChromeTextSmooth(struct UITreeSceneBridge* bridge, int smooth)
{
    int q;

    assert(bridge);
    smooth = smooth ? 1 : 0;
    if( bridge->chrome_text_smooth == smooth )
        return;
    bridge->chrome_text_smooth = smooth;
    q = UITreeSceneBridge_ChromeScaleQ(bridge);
    /* At a fractional q the vector face is drawn either way, so what is
     * registered stays. At a whole q the faces registered under the q block
     * are the smooth ones: turning smooth off drops them (the tiers answer
     * again under their historic ids); turning it on registers them on the
     * next EnsureDebugFont, built once per q by the bake. */
    if( q % TORIRS_CHROME_SCALE_Q_ONE == 0 && bridge->chrome_faces_q != 0 )
        bridge_release_q_faces(bridge);
}

int
UITreeSceneBridge_ChromeTextSmooth(struct UITreeSceneBridge const* bridge)
{
    assert(bridge);
    return bridge->chrome_text_smooth;
}

/* The font tier accessor numbers its faces as the chrome numbers its font
 * slots; this file sees both, so it pins them. */
_Static_assert(ToriRSChromeFont_FACE_SMALL == TORIRS_CHROME_FONT_SMALL, "Small face slot");
_Static_assert(ToriRSChromeFont_FACE_MENU == TORIRS_CHROME_FONT_MENU, "Menu face slot");
_Static_assert(ToriRSChromeFont_FACE_BODY == TORIRS_CHROME_FONT_BODY, "Body face slot");
/* The fractional faces' id block holds one row of slots per quarter scale. */
_Static_assert(
    TORIRS_CHROME_FONT_SLOT_COUNT <= 16, "UITREE_SCENE_DEBUG_FONT_Q_ID's row is 16 slots");

/* Deep copy, because the scene owns every font it holds and frees it with
 * TORIDRAW_FREE, and neither source may be freed so: a baked tier is static
 * and its glyph_alpha rows point into a const blob (see
 * torirs_debug_font_baked.h), and the bake keeps its fractional atlases for
 * the life of the process. */
static struct ToriDraw_Font*
bridge_font_copy(struct ToriDraw_Font const* src)
{
    struct ToriDraw_Font* copy;

    assert(src);
    copy = TORIDRAW_MALLOC(sizeof(*copy));
    assert(copy);
    memcpy(copy, src, sizeof(*copy));
    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        size_t bytes;
        copy->glyph_alpha[i] = NULL;
        if( !src->glyph_alpha[i] )
            continue;
        bytes = (size_t)src->glyph_width[i] * (size_t)src->glyph_height[i];
        if( bytes == 0 )
            continue;
        copy->glyph_alpha[i] = TORIDRAW_MALLOC(bytes);
        assert(copy->glyph_alpha[i]);
        memcpy(copy->glyph_alpha[i], src->glyph_alpha[i], bytes);
    }
    return copy;
}

static int
bridge_ensure_debug_font_at(
    struct UITreeSceneBridge* bridge,
    int font_slot,
    int scale)
{
    struct ToriDraw_Font const* baked;
    int scene_id;

    assert(bridge);
    assert(bridge->scene);

    /* One switch over (slot, scale), because the two must not be resolvable
     * apart: the advance table the overlay measured with and the glyphs drawn
     * here come from the same bake at the same size, or text lays out to one
     * width and paints at another. The glyphs come through the tier accessor,
     * which is where a hand-tuned tier would be selected (and what
     * ToriRSChromeBake_Face reads at a tier); its advances are the derived
     * tier's, so the overlay's tables still measure it. */
    switch( font_slot )
    {
    case TORIRS_CHROME_FONT_SMALL:
        baked = ToriRSChromeFont_Tier(ToriRSChromeFont_FACE_SMALL, scale);
        scene_id = scale == 1 ? UITREE_SCENE_DEBUG_FONT_SMALL_ID
                              : UITREE_SCENE_DEBUG_FONT_SCALED_ID(TORIRS_CHROME_FONT_SMALL, scale);
        break;
    case TORIRS_CHROME_FONT_MENU:
        baked = ToriRSChromeFont_Tier(ToriRSChromeFont_FACE_MENU, scale);
        scene_id = scale == 1 ? UITREE_SCENE_DEBUG_FONT_MENU_ID
                              : UITREE_SCENE_DEBUG_FONT_SCALED_ID(TORIRS_CHROME_FONT_MENU, scale);
        break;
    case TORIRS_CHROME_FONT_BODY:
        baked = ToriRSChromeFont_Tier(ToriRSChromeFont_FACE_BODY, scale);
        scene_id = scale == 1 ? UITREE_SCENE_DEBUG_FONT_BODY_ID
                              : UITREE_SCENE_DEBUG_FONT_SCALED_ID(TORIRS_CHROME_FONT_BODY, scale);
        break;
    default:
        assert(0 && "unknown debug font slot");
        return -1;
    }

    if( ToriDraw_SceneFontHas(bridge->scene, scene_id) )
        return scene_id;
    ToriDraw_SceneFontAdd(bridge->scene, scene_id, bridge_font_copy(baked));
    return scene_id;
}

/*
 * A face drawn from the synthesized VECTOR outline at quarter scale q: every
 * fractional q, and a whole one under "smooth always". The bake's atlas
 * (ToriRSChromeGlyphs_Rasterise(slot, q, 1), through ToriRSChromeBake_
 * FaceSmooth -- at a fractional q the very atlas ToriRSChromeBake_Face hands
 * out), under its own id per (slot, q). Built once per q -- the bake caches
 * the raster, and the scene entry is found by id after that -- and dropped by
 * SetChromeScaleQ when the chrome moves off q, or by SetChromeTextSmooth when
 * a whole q goes back to its bitmap tier.
 */
static int
bridge_ensure_debug_font_vector(
    struct UITreeSceneBridge* bridge,
    int font_slot,
    int q)
{
    int scene_id;

    assert(bridge);
    assert(bridge->scene);
    assert(font_slot >= 0);
    /* A game face: a UI face has no vector twin (bridge_ensure_debug_font_ui). */
    assert(font_slot < TORIRS_CHROME_FONT_GAME_COUNT);
    /* Only the scale the bridge holds: the release tracks one q. */
    assert(q == UITreeSceneBridge_ChromeScaleQ(bridge));

    scene_id = UITREE_SCENE_DEBUG_FONT_Q_ID(font_slot, q);
    if( ToriDraw_SceneFontHas(bridge->scene, scene_id) )
        return scene_id;
    ToriRSChromeBake_Prepare(q);
    ToriRSChromeBake_PrepareSmooth(q);
    ToriDraw_SceneFontAdd(
        bridge->scene, scene_id, bridge_font_copy(ToriRSChromeBake_FaceSmooth(font_slot, q)));
    bridge->chrome_faces_q = q;
    return scene_id;
}

static void
bridge_release_q_faces(struct UITreeSceneBridge* bridge)
{
    assert(bridge);
    assert(bridge->scene);
    assert(bridge->chrome_faces_q != 0);
    /* The game faces' vector atlases. The UI faces share the q's row of ids
     * and are not this function's: they stay through a change of text mode
     * (bridge_release_ui_faces drops them, when the scale moves). */
    for( int slot = 0; slot < TORIRS_CHROME_FONT_GAME_COUNT; slot++ )
        ToriDraw_SceneFontRemove(
            bridge->scene, UITREE_SCENE_DEBUG_FONT_Q_ID(slot, bridge->chrome_faces_q));
    bridge->chrome_faces_q = 0;
}

/** Is `font_slot` one of the UI faces? */
static int
bridge_slot_is_ui(int font_slot)
{
    return font_slot >= TORIRS_CHROME_FONT_GAME_COUNT && font_slot < TORIRS_CHROME_FONT_SLOT_COUNT;
}

/*
 * A UI face at quarter scale q: the bake's atlas of its vendored outline
 * (ToriRSChromeBake_Face, built once per (slot, q) for the process), under
 * UITREE_SCENE_DEBUG_FONT_Q_ID(slot, q) at every q -- there is no tier to
 * prefer at a whole one and no second drawing under "smooth always". Dropped
 * by SetChromeScaleQ when the chrome moves off q.
 */
static int
bridge_ensure_debug_font_ui(
    struct UITreeSceneBridge* bridge,
    int font_slot,
    int q)
{
    int scene_id;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge_slot_is_ui(font_slot));
    /* Only the scale the bridge holds: the release tracks one q. */
    assert(q == UITreeSceneBridge_ChromeScaleQ(bridge));

    scene_id = UITREE_SCENE_DEBUG_FONT_Q_ID(font_slot, q);
    if( ToriDraw_SceneFontHas(bridge->scene, scene_id) )
        return scene_id;
    ToriDraw_SceneFontAdd(
        bridge->scene, scene_id, bridge_font_copy(ToriRSChromeBake_Face(font_slot, q)));
    bridge->chrome_ui_faces_q = q;
    return scene_id;
}

static void
bridge_release_ui_faces(struct UITreeSceneBridge* bridge)
{
    assert(bridge);
    assert(bridge->scene);
    assert(bridge->chrome_ui_faces_q != 0);
    /* A slot never asked for has no entry, and removing none is nothing. */
    for( int slot = TORIRS_CHROME_FONT_GAME_COUNT; slot < TORIRS_CHROME_FONT_SLOT_COUNT; slot++ )
        ToriDraw_SceneFontRemove(
            bridge->scene, UITREE_SCENE_DEBUG_FONT_Q_ID(slot, bridge->chrome_ui_faces_q));
    bridge->chrome_ui_faces_q = 0;
}

int
UITreeSceneBridge_EnsureDebugFont(
    struct UITreeSceneBridge* bridge,
    int font_slot)
{
    int q;

    assert(bridge);
    q = UITreeSceneBridge_ChromeScaleQ(bridge);
    if( bridge_slot_is_ui(font_slot) )
        return bridge_ensure_debug_font_ui(bridge, font_slot, q);
    /* A tier is the tier's own face under its historic id: the very pixels
     * ToriRSChromeBake_Face hands out at that q. Between the tiers, and at a
     * tier under "smooth always", the vector face. */
    if( q % TORIRS_CHROME_SCALE_Q_ONE == 0 && !bridge->chrome_text_smooth )
        return bridge_ensure_debug_font_at(bridge, font_slot, q / TORIRS_CHROME_SCALE_Q_ONE);
    return bridge_ensure_debug_font_vector(bridge, font_slot, q);
}

void
UITreeSceneBridge_SetChromeUiFonts(struct UITreeSceneBridge* bridge, int wanted)
{
    assert(bridge);
    wanted = wanted ? 1 : 0;
    if( bridge->chrome_ui_fonts == wanted )
        return;
    bridge->chrome_ui_fonts = wanted;
    /* No longer wanted: the atlases a renderer holds for them go with the
     * scene's unload events. */
    if( !wanted && bridge->chrome_ui_faces_q != 0 )
        bridge_release_ui_faces(bridge);
}

void
UITreeSceneBridge_EnsureDebugFonts(
    struct UITreeSceneBridge* bridge,
    int* out_ids)
{
    assert(bridge);
    assert(out_ids);
    for( int slot = 0; slot < TORIRS_CHROME_FONT_SLOT_COUNT; slot++ )
        out_ids[slot] = !bridge_slot_is_ui(slot) || bridge->chrome_ui_fonts
                            ? UITreeSceneBridge_EnsureDebugFont(bridge, slot)
                            : -1;
}

int
UITreeSceneBridge_EnsureDebugFont1x(
    struct UITreeSceneBridge* bridge,
    int font_slot)
{
    assert(bridge);
    if( bridge_slot_is_ui(font_slot) )
    {
        /* The q = 4 atlas under an id of its own, which no change of scale
         * drops: what is asked for at 1x is laid out in interface pixels and
         * outlives the chrome's scale, as the game faces' 1x ids do. */
        int const scene_id = UITREE_SCENE_DEBUG_FONT_UI_1X_ID(font_slot);

        assert(bridge->scene);
        if( !ToriDraw_SceneFontHas(bridge->scene, scene_id) )
            ToriDraw_SceneFontAdd(
                bridge->scene, scene_id,
                bridge_font_copy(ToriRSChromeBake_Face(font_slot, TORIRS_CHROME_SCALE_Q_ONE)));
        return scene_id;
    }
    return bridge_ensure_debug_font_at(bridge, font_slot, 1);
}

/* One skin image as a scene sprite, its pixels copied: the scene frees every
 * sprite it holds, and these are `static const` or the bake's cache. */
static struct ToriDraw_Sprite*
bridge_skin_sprite(int w, int h, uint32_t const* argb)
{
    struct ToriDraw_Sprite* spr;
    size_t const bytes = (size_t)w * (size_t)h * sizeof(uint32_t);

    assert(argb);
    assert(w > 0);
    assert(h > 0);
    spr = TORIDRAW_CALLOC(1, sizeof(*spr));
    assert(spr);
    spr->width = w;
    spr->height = h;
    spr->crop_width = w;
    spr->crop_height = h;
    spr->trim_width = w;
    spr->trim_height = h;
    /* Baked chrome art carries real coverage (rounded corners, soft
     * shadows). @see ToriDraw_Sprite::alpha_channel. */
    spr->alpha_channel = 1;
    spr->pixels_argb = TORIDRAW_MALLOC(bytes);
    assert(spr->pixels_argb);
    memcpy(spr->pixels_argb, argb, bytes);
    return spr;
}

/* The skin slots one entry holds: every slot the build baked, in enum order,
 * so a chrome slot is its own atlas index. */
static int
bridge_skin_count(void)
{
    int const count = ToriRSChromeSkin_Count();
    return count < TORIRS_CHROME_SKIN_SLOT_COUNT ? count : TORIRS_CHROME_SKIN_SLOT_COUNT;
}

/*
 * (Re)upload UITREE_SCENE_CHROME_SKIN_ID at the bridge's scale: every slot's
 * ToriRSChromeBake_Skin at q, at its own size -- the tier itself at q = 4, 8,
 * 12 (at 4 the 1x bake, so 1x draws what it always drew), the area-averaged
 * image between. Adding over the entry is the scene's unload of the previous
 * scale's images.
 */
static void
bridge_upload_chrome_skin(struct UITreeSceneBridge* bridge)
{
    struct ToriDraw_Sprite** sprites;
    int const count = bridge_skin_count();
    int q;

    assert(bridge);
    assert(bridge->scene);
    assert(count > 0);
    q = UITreeSceneBridge_ChromeScaleQ(bridge);
    ToriRSChromeBake_Prepare(q);
    sprites = TORIDRAW_CALLOC((size_t)count, sizeof(*sprites));
    assert(sprites);
    for( int i = 0; i < count; i++ )
    {
        struct ToriRSChromeBakeImage const* img = ToriRSChromeBake_Skin(i, q);
        /* The bake has art for every slot the skin module carries. */
        assert(img);
        sprites[i] = bridge_skin_sprite(img->w, img->h, img->argb);
    }
    ToriDraw_SceneSpriteAdd(bridge->scene, UITREE_SCENE_CHROME_SKIN_ID, sprites, count);
    bridge->chrome_skin_q = q;
}

int
UITreeSceneBridge_EnsureChromeSkin(struct UITreeSceneBridge* bridge)
{
    assert(bridge);
    assert(bridge->scene);

    if( bridge_skin_count() <= 0 )
        return -1;
    /* One scene entry holding every skin image, so a chrome slot is just an
     * atlas index into it -- the same shape a multi-frame cache sprite already
     * has, which is why the render command needs no new field to reach these.
     * Its pixels are the bridge's scale's; SetChromeScaleQ keeps them so. */
    if( bridge->chrome_skin_q == UITreeSceneBridge_ChromeScaleQ(bridge) &&
        ToriDraw_SceneSpriteHas(bridge->scene, UITREE_SCENE_CHROME_SKIN_ID) )
        return UITREE_SCENE_CHROME_SKIN_ID;
    bridge_upload_chrome_skin(bridge);
    return UITREE_SCENE_CHROME_SKIN_ID;
}

int
UITreeSceneBridge_EnsureChromeSkin1x(struct UITreeSceneBridge* bridge)
{
    struct ToriDraw_Sprite** sprites;
    int const count = bridge_skin_count();

    assert(bridge);
    assert(bridge->scene);

    if( count <= 0 )
        return -1;
    if( ToriDraw_SceneSpriteHas(bridge->scene, UITREE_SCENE_CHROME_SKIN_1X_ID) )
        return UITREE_SCENE_CHROME_SKIN_1X_ID;
    sprites = TORIDRAW_CALLOC((size_t)count, sizeof(*sprites));
    assert(sprites);
    for( int i = 0; i < count; i++ )
    {
        struct ToriRSChromeSkin_Sprite const* baked = ToriRSChromeSkin_Get(i);
        sprites[i] = bridge_skin_sprite(baked->w, baked->h, baked->argb);
    }
    ToriDraw_SceneSpriteAdd(bridge->scene, UITREE_SCENE_CHROME_SKIN_1X_ID, sprites, count);
    return UITREE_SCENE_CHROME_SKIN_1X_ID;
}

int
UITreeSceneBridge_EnsureInkwell(struct UITreeSceneBridge* bridge)
{
    struct ToriDraw_Sprite** sprites;
    int const count = TORIRS_INKWELL_ATLAS_COUNT;
    /* The density's square, asked for once: the upload below and the emit that
     * places the marker must agree, and the generator is the one that knows. */
    int const size = ToriRSInkwell_Size();
    int at = 0;

    assert(bridge);
    assert(bridge->scene);

    if( ToriDraw_SceneSpriteHas(bridge->scene, UITREE_SCENE_INKWELL_ID) )
        return UITREE_SCENE_INKWELL_ID;

    /*
     * Every style and colour in one entry. 48 frames of a fingertip-sized
     * square is a few hundred KB, which buys the profile the freedom to name
     * any style -- and a touch the freedom to pick a colour -- without either
     * causing an upload mid-frame.
     */
    sprites = TORIDRAW_CALLOC((size_t)count, sizeof(*sprites));
    assert(sprites);
    for( int style = 0; style < TORIRS_INKWELL_STYLE_COUNT; style++ )
    {
        for( int colour = 0; colour < TORIRS_INKWELL_COLOUR_COUNT; colour++ )
        {
            for( int frame = 0; frame < TORIRS_INKWELL_FRAMES; frame++, at++ )
            {
                struct ToriDraw_Sprite* spr = TORIDRAW_CALLOC(1, sizeof(*spr));
                size_t const bytes = (size_t)size * (size_t)size * sizeof(uint32_t);

                assert(spr);
                spr->width = size;
                spr->height = size;
                spr->crop_width = size;
                spr->crop_height = size;
                spr->trim_width = size;
                spr->trim_height = size;
                /* The frames carry real coverage -- soft edges, and coloured
                 * pixels under alpha 0 where the baker padded -- so a consumer
                 * must read the alpha byte, never derive one from the colour.
                 * @see ToriDraw_Sprite::alpha_channel. */
                spr->alpha_channel = 1;
                /* Deep copy: the scene frees every sprite it holds, and the
                 * generator hands back a pointer into its own static table. */
                spr->pixels_argb = TORIDRAW_MALLOC(bytes);
                assert(spr->pixels_argb);
                memcpy(spr->pixels_argb,
                       ToriRSInkwell_Frame(style, colour, frame), bytes);
                assert(at == ToriRSInkwell_AtlasIndex(style, colour, frame));
                sprites[at] = spr;
            }
        }
    }

    ToriDraw_SceneSpriteAdd(bridge->scene, UITREE_SCENE_INKWELL_ID, sprites, count);
    return UITREE_SCENE_INKWELL_ID;
}

/** @see UITREE_SCENE_PLUGIN_IMAGE_SLOTS, which the header states so that the
 *  plugin host's ceiling can be checked against it. */
#define BRIDGE_PLUGIN_IMAGE_SLOTS UITREE_SCENE_PLUGIN_IMAGE_SLOTS

/* One ARGB picture with a real alpha channel, deep-copied into the scene at
 * `scene_id`, replacing whatever that id held. */
static void
bridge_publish_argb(
    struct UITreeSceneBridge* bridge,
    int scene_id,
    int width,
    int height,
    uint32_t const* argb)
{
    struct ToriDraw_Sprite** sprites;
    struct ToriDraw_Sprite* sprite;
    size_t bytes;

    assert(bridge);
    assert(bridge->scene);
    assert(argb);
    assert(width > 0);
    assert(height > 0);

    bytes = (size_t)width * (size_t)height * sizeof(uint32_t);

    sprite = TORIDRAW_CALLOC(1, sizeof(*sprite));
    assert(sprite);
    sprite->width = width;
    sprite->height = height;
    sprite->crop_width = width;
    sprite->crop_height = height;
    sprite->trim_width = width;
    sprite->trim_height = height;
    /* A plugin image is a decoded PNG: alpha is a channel, and a plugin that
     * drew a transparent coloured pixel meant it. @see
     * ToriDraw_Sprite::alpha_channel. */
    sprite->alpha_channel = 1;
    /* Deep copy, for the reason the skin path above deep-copies: the scene
     * frees every sprite it holds, and these pixels belong to the decode the
     * caller is about to free. */
    sprite->pixels_argb = TORIDRAW_MALLOC(bytes);
    assert(sprite->pixels_argb);
    memcpy(sprite->pixels_argb, argb, bytes);

    sprites = TORIDRAW_CALLOC(1, sizeof(*sprites));
    assert(sprites);
    sprites[0] = sprite;

    /* Add over an occupied id frees what was there, which is what a re-saved
     * asset wants. */
    ToriDraw_SceneSpriteAdd(bridge->scene, scene_id, sprites, 1);
}

int
UITreeSceneBridge_PublishPluginImage(
    struct UITreeSceneBridge* bridge,
    int slot,
    int width,
    int height,
    uint32_t const* argb)
{
    int scene_id;

    assert(bridge);
    assert(argb);

    if( slot < 0 || slot >= BRIDGE_PLUGIN_IMAGE_SLOTS )
        return -1;
    /* Geometry comes off a decoded FILE, so a wrong one is bad input rather
     * than a caller's bug: refuse it and let the plugin hear that its asset
     * did not become an image. */
    if( width <= 0 || height <= 0 || width > 4096 || height > 4096 )
        return -1;

    scene_id = UITREE_SCENE_PLUGIN_IMAGE_BASE + slot;
    bridge_publish_argb(bridge, scene_id, width, height, argb);
    return scene_id;
}

int
UITreeSceneBridge_ReadPluginImage(
    struct UITreeSceneBridge* bridge,
    int slot,
    uint32_t* out,
    int max)
{
    struct ToriDraw_Sprite** sprites;
    struct ToriDraw_Sprite const* sprite;
    int count = 0;
    int pixels;

    assert(bridge);
    assert(bridge->scene);
    assert(out);

    if( slot < 0 || slot >= BRIDGE_PLUGIN_IMAGE_SLOTS )
        return 0;
    sprites = ToriDraw_SceneSpriteGet(bridge->scene, UITREE_SCENE_PLUGIN_IMAGE_BASE + slot, &count);
    if( !sprites || count <= 0 )
        return 0;
    sprite = sprites[0];
    if( !sprite || !sprite->pixels_argb )
        return 0;
    pixels = sprite->width * sprite->height;
    if( pixels <= 0 || pixels > max )
        return 0;
    memcpy(out, sprite->pixels_argb, (size_t)pixels * sizeof(uint32_t));
    return pixels;
}

int
UITreeSceneBridge_ReadSpriteFrame(
    struct UITreeSceneBridge* bridge,
    int scene_id,
    int frame,
    uint32_t* out,
    int max,
    int* out_w,
    int* out_h)
{
    struct ToriDraw_Sprite** sprites;
    struct ToriDraw_Sprite const* sprite;
    int count = 0;
    int pixels;

    assert(bridge);
    assert(bridge->scene);
    assert(out);
    assert(out_w);
    assert(out_h);

    /* A widget's scene id and atlas index are live tree state, not a promise:
     * a node mid-rebuild carries -1 and an atlas that shrank carries an index
     * past its end. Both are "no picture", which is what the caller asked. */
    if( scene_id <= 0 || frame < 0 )
        return 0;
    sprites = ToriDraw_SceneSpriteGet(bridge->scene, scene_id, &count);
    if( !sprites || frame >= count )
        return 0;
    sprite = sprites[frame];
    if( !sprite || !sprite->pixels_argb )
        return 0;
    pixels = sprite->width * sprite->height;
    if( pixels <= 0 || pixels > max )
        return 0;
    memcpy(out, sprite->pixels_argb, (size_t)pixels * sizeof(uint32_t));
    *out_w = sprite->width;
    *out_h = sprite->height;
    return pixels;
}

void
UITreeSceneBridge_ReleasePluginImage(struct UITreeSceneBridge* bridge, int slot)
{
    assert(bridge);
    assert(bridge->scene);

    if( slot < 0 || slot >= BRIDGE_PLUGIN_IMAGE_SLOTS )
        return;
    ToriDraw_SceneSpriteRemove(bridge->scene, UITREE_SCENE_PLUGIN_IMAGE_BASE + slot);
}

int
UITreeSceneBridge_LocModelIds(struct ToriRS_Location const* loc, int const** ids)
{
    assert(loc);
    assert(ids);
    *ids = NULL;
    if( !loc->models || !loc->lengths || loc->shapes_and_model_count <= 0 )
        return 0;
    for( int group = 0; group < loc->shapes_and_model_count; group++ )
    {
        if( loc->shapes && loc->shapes[group] != 10 )
            continue;
        *ids = loc->models[group];
        return loc->lengths[group];
    }
    return 0;
}

int
UITreeSceneBridge_EnsureLocModel(struct UITreeSceneBridge* bridge, int loc_id)
{
    struct ToriRS_Location* loc;
    struct ToriDraw_Model** parts;
    struct ToriDraw_Model* model;
    struct ToriDraw_ModelHandle handle;
    int const* ids;
    int count;
    int scene_id;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->provider);
    if( loc_id < 0 )
        return -1;
    scene_id = UITREE_SCENE_LOC_MODEL_BASE | loc_id;
    if( ToriDraw_SceneModelHas(bridge->scene, scene_id) )
        return scene_id;
    if( !CacheProvider_LocationHas(bridge->provider, loc_id) )
        return -1;
    loc = CacheProvider_LocationGet(bridge->provider, loc_id);
    count = UITreeSceneBridge_LocModelIds(loc, &ids);
    if( count <= 0 )
        return -1;
    {
        int ready = 1;
        /* Each missing part asked for (CacheProvider_ModelReady). */
        for( int i = 0; i < count; i++ )
            if( !CacheProvider_ModelReady(bridge->provider, ids[i]) )
                ready = 0;
        if( !ready )
            return -1;
    }
    parts = ToriMem_Calloc(ToriMem_Ui(), (size_t)count, sizeof(*parts));
    assert(parts);
    for( int i = 0; i < count; i++ )
    {
        struct ToriRS_Model* source = CacheProvider_ModelGet(bridge->provider, ids[i]);
        assert(source);
        parts[i] = ToriDraw_ModelFromToriRS(source);
        assert(parts[i]);
    }
    model = count == 1 ? parts[0] : ToriDraw_ModelMerge(parts, count);
    assert(model);
    if( count > 1 )
        for( int i = 0; i < count; i++ )
            ToriDraw_ModelFree(parts[i]);
    ToriMem_Free(ToriMem_Ui(), parts);

    /* rev239 class37.method607 -> LocType.getModel(10, 0, null terrain).
     * Unlike a placed multiloc, this uses the supplied config directly: CS2
     * chooses the preview override. No terrain contour or world translation. */
    if( loc->mirrored )
        ToriDraw_ModelMirror(model);
    for( int i = 0; i < loc->recolor_count; i++ )
        ToriDraw_ModelRecolor(model, loc->recolors_from[i], loc->recolors_to[i]);
    for( int i = 0; i < loc->retexture_count; i++ )
        ToriDraw_ModelRetexture(model, loc->retextures_from[i], loc->retextures_to[i]);
    if( loc->resize_x != 128 || loc->resize_height != 128 || loc->resize_z != 128 )
        ToriDraw_ModelScale(model, loc->resize_x, loc->resize_z, loc->resize_height);
    if( loc->offset_x || loc->offset_y || loc->offset_z )
        ToriDraw_ModelTranslate(model, loc->offset_x, loc->offset_y, loc->offset_z);
    ToriDraw_ModelDropNonSdTextures(bridge->provider, model);
    ToriDraw_ModelNoteTextureWants(model);
    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = model;
    ToriDraw_LightModelScene(handle, loc->contrast, loc->ambient);
    ToriDraw_ModelSetBoundsCylinder(model);
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_SceneModelAdd(bridge->scene, scene_id, handle);
    bridge_assets_changed(bridge);
    return scene_id;
}

int
UITreeSceneBridge_EnsureModel(
    struct UITreeSceneBridge* bridge,
    int cache_model_id)
{
    int scene_id;
    struct ToriRS_Model* rs;
    struct ToriDraw_Model* model;
    struct ToriDraw_ModelHandle hnd;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->provider);

    if( cache_model_id < 0 )
        return -1;

    scene_id = bridge_map_get(bridge->model_map, cache_model_id);
    if( scene_id > 0 )
        return scene_id;

    if( ToriDraw_SceneModelHas(bridge->scene, cache_model_id) )
    {
        bridge_map_put(bridge, bridge->model_map, cache_model_id, cache_model_id);
        return cache_model_id;
    }

    if( !CacheProvider_ModelReady(bridge->provider, cache_model_id) )
        return -1;

    rs = CacheProvider_ModelGet(bridge->provider, cache_model_id);
    if( !rs )
        return -1;

    model = ToriDraw_ModelFromToriRS(rs);
    if( !model )
        return -1;

    /* HD-only textures off before lighting — ModelData.light()'s isSd gate. */
    ToriDraw_ModelDropNonSdTextures(bridge->provider, model);
    /* Interface archive models use the same asynchronously-published texture
     * map as world models.  Register their surviving SD material ids before
     * lighting so App's normal texture pump loads them; otherwise every
     * textured face is skipped and only untextured extremities remain. */
    ToriDraw_ModelNoteTextureWants(model);
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = model;
    ToriDraw_LightModelScene(hnd, 0, 0);
    /* Rest-pose snapshot enables IF/CC_SETMODELANIM sequence playback on widgets. */
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_SceneModelAdd(bridge->scene, cache_model_id, hnd);
    bridge_map_put(bridge, bridge->model_map, cache_model_id, cache_model_id);
    return cache_model_id;
}

/* The design's seven body parts as a PLAYER_INFO appearance: each is an
 * identity-kit slot, and the compositor merges in slot order — which is design
 * part order, matching the reference's combineForAnim(models, count). */
static void
bridge_design_slots(
    int const kits[PLAYER_APPEARANCE_PARTS],
    int slots[APPEARANCE_SLOT_COUNT])
{
    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
        slots[i] = 0;
    for( int p = 0; p < PLAYER_APPEARANCE_PARTS; p++ )
        slots[p] = (kits && kits[p] >= 0) ? Appearance_PackKit(kits[p]) : 0;
}

int
UITreeSceneBridge_CollectPlayerDesignModelIds(
    struct UITreeSceneBridge* bridge,
    int const kits[PLAYER_APPEARANCE_PARTS],
    int gender,
    int* out_ids,
    int cap)
{
    int slots[12];
    assert(bridge && bridge->provider);
    bridge_design_slots(kits, slots);
    return PlayerModel_CollectAppearanceModelIds(
        bridge->provider, slots, gender, out_ids, cap);
}

int
UITreeSceneBridge_BuildPlayerDesignModel(
    struct UITreeSceneBridge* bridge,
    int const kits[PLAYER_APPEARANCE_PARTS],
    int const colours[PLAYER_APPEARANCE_COLORS],
    int gender)
{
    int slots[12];
    struct ToriDraw_Model* merged;
    struct ToriDraw_ModelHandle hnd;

    assert(bridge && bridge->scene && bridge->provider);

    bridge_design_slots(kits, slots);
    merged = PlayerModel_BuildFromAppearance(bridge->provider, slots, colours, gender);
    if( !merged )
        return -1;

    /* PlayerModel_BuildFromAppearance already lights with the actor regime
     * (64, 850, -30, -50, -30). Re-lighting is safe — ApplyLighting always
     * reads the unlit face_colors — but unnecessary now that the builder
     * matches the design-preview constants. */
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = merged;

    /* SceneModelAdd overwrites the slot without freeing what was there, so
     * drop the superseded composite (a design edit rebuilds every change). */
    {
        struct ToriDraw_ModelHandle old =
            ToriDraw_SceneModelGet(bridge->scene, UITREE_SCENE_PLAYER_MODEL_ID);
        if( ToriDraw_ModelKindIsFull(old.kind) && old.u.model.model &&
            old.u.model.model != merged )
            ToriDraw_ModelFree(old.u.model.model);
    }

    ToriDraw_SceneModelAdd(bridge->scene, UITREE_SCENE_PLAYER_MODEL_ID, hnd);
    bridge_set_scene_id(bridge, &bridge->player_scene_id, UITREE_SCENE_PLAYER_MODEL_ID);
    return bridge->player_scene_id;
}

int
UITreeSceneBridge_EnsurePlayerModel(struct UITreeSceneBridge* bridge)
{
    struct PlayerAppearance app;

    assert(bridge && bridge->scene && bridge->provider);

    if( bridge->player_scene_id > 0 )
        return bridge->player_scene_id;
    if( ToriDraw_SceneModelHas(bridge->scene, UITREE_SCENE_PLAYER_MODEL_ID) )
    {
        bridge_set_scene_id(bridge, &bridge->player_scene_id, UITREE_SCENE_PLAYER_MODEL_ID);
        return bridge->player_scene_id;
    }

    {
        int resolved = PlayerAppearance_ResolveDefaultMale(bridge->provider, &app);
        if( torirs_env_anim_debug() )
            TORIRS_LOG("EnsurePlayerModel: resolved=%d kits=[%d,%d,%d,%d,%d,%d,%d]\n",
                resolved, app.kits[0], app.kits[1], app.kits[2], app.kits[3],
                app.kits[4], app.kits[5], app.kits[6]);
        if( resolved <= 0 )
            return -1;
    }

    return UITreeSceneBridge_BuildPlayerDesignModel(bridge, app.kits, app.colors, app.gender);
}

int
UITreeSceneBridge_BuildLocalPlayerModel(
    struct UITreeSceneBridge* bridge,
    int const slots[12],
    int const colours[5],
    int gender)
{
    struct ToriDraw_Model* merged;
    struct ToriDraw_ModelHandle hnd;

    assert(bridge && bridge->scene && bridge->provider && slots);

    /* Identical compositor to the world entity's own model (worn objs merge in
     * slot order over the identity kits), so the figure on the widget and the
     * figure in the viewport cannot disagree. Both light with the actor regime. */
    merged = PlayerModel_BuildFromAppearance(bridge->provider, slots, colours, gender);
    if( !merged )
        return -1;

    /* SceneModelAdd overwrites the slot without freeing what was there, so drop
     * the superseded composite — this rebuilds on every appearance change. */
    {
        struct ToriDraw_ModelHandle old =
            ToriDraw_SceneModelGet(bridge->scene, UITREE_SCENE_LOCAL_PLAYER_MODEL_ID);
        if( ToriDraw_ModelKindIsFull(old.kind) && old.u.model.model && old.u.model.model != merged )
            ToriDraw_ModelFree(old.u.model.model);
    }

    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = merged;
    ToriDraw_SceneModelAdd(bridge->scene, UITREE_SCENE_LOCAL_PLAYER_MODEL_ID, hnd);
    bridge_set_scene_id(
        bridge, &bridge->local_player_scene_id, UITREE_SCENE_LOCAL_PLAYER_MODEL_ID);
    return bridge->local_player_scene_id;
}

int
UITreeSceneBridge_BuildInterfacePlayerModel(
    struct UITreeSceneBridge* bridge,
    int scene_id,
    int const slots[12],
    int const colours[5],
    int gender)
{
    struct ToriDraw_Model* merged;
    struct ToriDraw_ModelHandle hnd;
    struct ToriDraw_ModelHandle old;

    assert(bridge && bridge->scene && bridge->provider && slots);
    assert(scene_id >= UITREE_SCENE_IF_PLAYER_MODEL_BASE);
    merged = PlayerModel_BuildFromAppearance(bridge->provider, slots, colours, gender);
    if( !merged )
        return -1;

    old = ToriDraw_SceneModelGet(bridge->scene, scene_id);
    if( ToriDraw_ModelKindIsFull(old.kind) && old.u.model.model && old.u.model.model != merged )
        ToriDraw_ModelFree(old.u.model.model);

    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = merged;
    ToriDraw_SceneModelAdd(bridge->scene, scene_id, hnd);
    return scene_id;
}

#define BRIDGE_NPC_HEAD_PARTS_MAX 16

/*
 * An npc's head in an interface is lit as every interface model is: ambient 64,
 * contrast 768, from (-50, -10, -50), whatever its type's own ambient and
 * contrast are (deob class308.method7279, kinds 2 and 6; rev 242 class350 the
 * same). Those two are the BODY's, which the world lights from (-30, -50, -30)
 * (class405.method9245).
 *
 * Lit as the body, the faces under the jaw were near black where the reference
 * draws them in the skin's own shade, and the few pixels of them that show
 * along the jaw's edge read as a crack between the head and the neck.
 */
static void
bridge_light_npc_head(struct ToriDraw_ModelHandle hnd)
{
    ToriDraw_LightModelScene(hnd, 0, 0);
}

int
UITreeSceneBridge_EnsureNpcHead(
    struct UITreeSceneBridge* bridge,
    int npc_id)
{
    struct ToriRS_Npctype* npc;
    struct ToriDraw_Model* parts[BRIDGE_NPC_HEAD_PARTS_MAX];
    struct ToriDraw_Model* merged;
    struct ToriDraw_ModelHandle hnd;
    int part_count = 0;
    int scene_id;

    assert(bridge && bridge->scene && bridge->provider);
    if( npc_id < 0 )
        return -1;

    scene_id = bridge_map_get(bridge->npc_head_map, npc_id);
    if( scene_id > 0 )
        return scene_id;

    npc = CacheProvider_NpctypeReady(bridge->provider, npc_id);
    if( !npc || npc->heads_count <= 0 || !npc->heads )
        return -1;

    /*
     * EVERY declared part, or none of it. Reference NpcType.getHead runs the
     * same two passes: requestDownload over the whole head list first, return
     * null if one of them is still coming, and only then load and combine.
     *
     * Composing whatever happened to be resident is worse than waiting, because
     * the result is cached in npc_head_map for the rest of the session: Luthas
     * (heads 14337 head / 11188 beard / 15000) lost whichever parts had not
     * landed on the one frame the composite beat its own loads, and no later
     * dialogue could ever get them back. app_if_head_poll calls this on every
     * redraw from the frame the head request is stored, so that frame is the
     * common case, not a rare one. -1 is the retry the poll already honours.
     */
    {
        int ready = 1;
        for( int i = 0; i < npc->heads_count; i++ )
        {
            if( npc->heads[i] < 0 )
                continue; /* reference getHead ignores a -1 slot */
            if( !CacheProvider_ModelReady(bridge->provider, npc->heads[i]) )
                ready = 0;
        }
        if( !ready )
            return -1;
    }

    /* Merge the head models (reference NpcType.getHead / v0 npc_head_model). */
    for( int i = 0; i < npc->heads_count; i++ )
    {
        struct ToriRS_Model* rs;
        struct ToriDraw_Model* model;
        int mid = npc->heads[i];
        if( mid < 0 )
            continue;
        rs = CacheProvider_ModelGet(bridge->provider, mid);
        assert(rs); /* the residency pass above already said yes */
        model = ToriDraw_ModelFromToriRS(rs);
        assert(model);
        if( part_count < BRIDGE_NPC_HEAD_PARTS_MAX )
            parts[part_count++] = model;
        else
            ToriDraw_ModelFree(model);
    }
    if( part_count == 0 )
        return -1;

    merged = ToriDraw_ModelNewMerge(parts, part_count);
    for( int i = 0; i < part_count; i++ )
        ToriDraw_ModelFree(parts[i]);
    if( !merged )
        return -1;

    /* The type's recolour-all (npc config opcode 42) in place of the
     * per-colour list (rev-242 deob class454.method10217). */
    if( npc->has_recolor_all )
        ToriDraw_ModelSetAllFaceColors(merged, (hsl16_t)npc->recolor_all);
    else
        for( int r = 0; r < npc->recolor_count; r++ )
            ToriDraw_ModelRecolor(merged, npc->recolors_from[r], npc->recolors_to[r]);
    /* OSRS deob getHead (class195.method3617): recol then retex before light. */
    for( int r = 0; r < npc->retexture_count; r++ )
        ToriDraw_ModelRetexture(merged, npc->retextures_from[r], npc->retextures_to[r]);

    ToriDraw_ModelSetBoundsCylinder(merged);
    ToriDraw_ModelCaptureOriginalVertices(merged);

    /* HD-only textures off before lighting — ModelData.light()'s isSd gate. */
    ToriDraw_ModelDropNonSdTextures(bridge->provider, merged);
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = merged;
    bridge_light_npc_head(hnd);

    scene_id = (int)(UITREE_SCENE_NPC_HEAD_BASE | (unsigned)npc_id);
    ToriDraw_SceneModelAdd(bridge->scene, scene_id, hnd);
    bridge_map_put(bridge, bridge->npc_head_map, npc_id, scene_id);
    return scene_id;
}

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
    int recolour_all)
{
    struct ToriRS_Npctype* npc;
    struct ToriDraw_Model** parts;
    struct ToriDraw_Model* merged;
    struct ToriDraw_ModelHandle hnd;
    int const key = -1 - (int)(serial & UITREE_SCENE_NPC_HEAD_CUSTOM_MASK);
    int part_count = 0;
    int scene_id;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->provider);
    assert(serial > 0);
    assert(model_count >= 0);
    assert(recolour_count >= 0);
    assert(retexture_count >= 0);
    assert(recolour_all >= UITREE_NPC_HEAD_RECOLOUR_ALL_TYPE);
    if( npc_id < 0 )
        return -1;
    scene_id = bridge_map_get(bridge->npc_head_map, key);
    if( scene_id > 0 )
        return scene_id;
    npc = CacheProvider_NpctypeReady(bridge->provider, npc_id);
    if( !npc )
        return -1;
    if( !models )
    {
        models = npc->heads;
        model_count = npc->heads ? npc->heads_count : 0;
    }
    /* Every part or none, as EnsureNpcHead (NpcType.getHead's two passes). */
    {
        int ready = 1;
        for( int i = 0; i < model_count; i++ )
            if( models[i] >= 0 && !CacheProvider_ModelReady(bridge->provider, models[i]) )
                ready = 0;
        if( !ready )
            return -1;
    }
    if( model_count == 0 )
        return -1;
    /* As many parts as the override sent (a byte's worth): sized from it. */
    parts = ToriMem_Alloc(ToriMem_Frame(), (size_t)model_count * sizeof(*parts));
    assert(parts);
    for( int i = 0; i < model_count; i++ )
    {
        struct ToriRS_Model* rs;

        if( models[i] < 0 )
            continue;
        rs = CacheProvider_ModelGet(bridge->provider, models[i]);
        assert(rs);
        parts[part_count] = ToriDraw_ModelFromToriRS(rs);
        assert(parts[part_count]);
        part_count++;
    }
    merged = part_count > 0 ? ToriDraw_ModelNewMerge(parts, part_count) : NULL;
    for( int i = 0; i < part_count; i++ )
        ToriDraw_ModelFree(parts[i]);
    ToriMem_Free(ToriMem_Frame(), parts);
    if( !merged )
        return -1;
    /* A recolour-all, the override's or else the type's, in place of the
     * per-colour list (rev-242 deob class454.method10217); without one,
     * Statics.method9224: the type's source colours, each to the override's
     * value at that index where it sent one, else the type's own. */
    if( recolour_all == UITREE_NPC_HEAD_RECOLOUR_ALL_TYPE )
        recolour_all = npc->has_recolor_all ? npc->recolor_all : -1;
    if( recolour_all >= 0 )
        ToriDraw_ModelSetAllFaceColors(merged, (hsl16_t)recolour_all);
    else
        for( int r = 0; r < npc->recolor_count; r++ )
            ToriDraw_ModelRecolor(
                merged, npc->recolors_from[r], r < recolour_count ? recolours[r] : npc->recolors_to[r]);
    for( int r = 0; r < npc->retexture_count; r++ )
        ToriDraw_ModelRetexture(
            merged, npc->retextures_from[r], r < retexture_count ? retextures[r] : npc->retextures_to[r]);
    ToriDraw_ModelSetBoundsCylinder(merged);
    ToriDraw_ModelCaptureOriginalVertices(merged);
    ToriDraw_ModelDropNonSdTextures(bridge->provider, merged);
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = merged;
    bridge_light_npc_head(hnd);
    scene_id = (int)(UITREE_SCENE_NPC_HEAD_CUSTOM_BASE | (serial & UITREE_SCENE_NPC_HEAD_CUSTOM_MASK));
    ToriDraw_SceneModelAdd(bridge->scene, scene_id, hnd);
    bridge_map_put(bridge, bridge->npc_head_map, key, scene_id);
    if( bridge->custom_head_count == bridge->custom_head_cap )
    {
        int cap = bridge->custom_head_cap ? bridge->custom_head_cap * 2 : 8;

        bridge->custom_heads = ToriMem_Realloc(
            ToriMem_Ui(), bridge->custom_heads, (size_t)cap * sizeof(*bridge->custom_heads));
        assert(bridge->custom_heads);
        bridge->custom_head_cap = cap;
    }
    bridge->custom_heads[bridge->custom_head_count++] =
        (struct UITreeSceneBridgeCustomHead){ .serial = serial, .scene_id = scene_id, .doomed = 0 };
    return scene_id;
}

int
UITreeSceneBridge_NpcHeadCustomCount(struct UITreeSceneBridge const* bridge)
{
    assert(bridge);
    return bridge->custom_head_count;
}

void
UITreeSceneBridge_NpcHeadCustomSweep(
    struct UITreeSceneBridge* bridge,
    bool (*in_use)(void* user, uint32_t serial, int scene_id),
    void* user)
{
    assert(bridge);
    assert(in_use);
    for( int i = 0; i < bridge->custom_head_count; )
    {
        struct UITreeSceneBridgeCustomHead* c = &bridge->custom_heads[i];
        int key;
        struct ToriDraw_ModelHandle gone;

        if( in_use(user, c->serial, c->scene_id) )
        {
            c->doomed = 0;
            i++;
            continue;
        }
        if( !c->doomed )
        {
            c->doomed = 1;
            i++;
            continue;
        }
        key = -1 - (int)(c->serial & UITREE_SCENE_NPC_HEAD_CUSTOM_MASK);
        (void)hmap_search(bridge->npc_head_map, &key, HMAP_REMOVE);
        gone = ToriDraw_SceneModelRemove(bridge->scene, c->scene_id);
        ToriDraw_ModelHandleFree(gone);
        bridge_assets_changed(bridge);
        *c = bridge->custom_heads[--bridge->custom_head_count];
    }
}

int
UITreeSceneBridge_EnsurePlayerHead(
    struct UITreeSceneBridge* bridge,
    int const slots[12],
    int const colors[5],
    int gender)
{
    struct ToriDraw_Model* merged;
    struct ToriDraw_ModelHandle hnd;

    assert(bridge && bridge->scene && bridge->provider);

    if( bridge->player_head_scene_id > 0 )
        return bridge->player_head_scene_id;
    if( ToriDraw_SceneModelHas(bridge->scene, UITREE_SCENE_PLAYER_HEAD_ID) )
    {
        bridge_set_scene_id(bridge, &bridge->player_head_scene_id, UITREE_SCENE_PLAYER_HEAD_ID);
        return bridge->player_head_scene_id;
    }

    /* null-sentinel: NULL slots: the existing head only */
    if( !slots )
        return -1;

    /* Real appearance head (reference ClientPlayer.getHeadModel): the idk head
     * models of the head-bearing slots, design-recoloured. Returns NULL while
     * the head models are not yet resident — the caller retries next frame. */
    merged = PlayerHeadModel_BuildFromAppearance(bridge->provider, slots, colors, gender);
    if( !merged )
        return -1;

    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = merged;
    /* Client-TS getTempModel lights IF heads with the scene regime; xrsps
     * PlayerChatheadFactory uses absolute ambient 128 + actor dir/atten.
     * player_head_light_ambient is that absolute value when non-zero. */
    if( bridge->player_head_light_ambient != 0 )
    {
        struct ToriDraw_LightProfile const* p = ToriDraw_LightActorProfile();
        ToriDraw_LightModelParams(
            hnd,
            bridge->player_head_light_ambient,
            p->attenuation,
            p->src_x,
            p->src_y,
            p->src_z);
    }
    else
    {
        ToriDraw_LightModelScene(hnd, 0, 0);
    }
    ToriDraw_SceneModelAdd(bridge->scene, UITREE_SCENE_PLAYER_HEAD_ID, hnd);
    bridge_set_scene_id(bridge, &bridge->player_head_scene_id, UITREE_SCENE_PLAYER_HEAD_ID);
    return bridge->player_head_scene_id;
}

/* Count-variant resolution only (reference getSprite countobj loop). Returns
 * the objtype whose model should render for this (obj, count). Does NOT apply
 * the bank-note redirect — EnsureObjIcon composites the note itself so it can
 * draw the base item on top of the template paper. */
static struct ToriRS_Objtype*
bridge_resolve_count_variant(
    struct CacheProvider* provider,
    int obj_id,
    int count)
{
    struct ToriRS_Objtype* obj;
    int i;
    int countobj_id = -1;

    if( obj_id < 0 ) /* obj 0 is a real item */
        return NULL;
    assert(provider);
    obj = CacheProvider_ObjtypeGet(provider, obj_id);
    if( !obj )
        return NULL;

    if( count > 1 )
    {
        for( i = 0; i < 10; i++ )
        {
            if( count >= obj->count_co[i] && obj->count_co[i] != 0 )
                countobj_id = obj->count_obj[i];
        }
        if( countobj_id > 0 )
        {
            struct ToriRS_Objtype* variant = CacheProvider_ObjtypeGet(provider, countobj_id);
            if( variant )
                obj = variant;
        }
    }
    return obj;
}

/* The quantity a bank note's base item is drawn at (reference
 * getItemSprite(noteLink, 10, ...)), so a stack-variant item shows its pile. */
#define BRIDGE_CERT_BASE_COUNT 10

/* Which post-process border the rasterized obj icon gets. NONE is a bare
 * raster (cc_setoutline(0) model widgets); SHADOW is the
 * normal inventory icon (outlineRgb == 0: value-1 edge + drop shadow); WHITE is
 * the "Use"-selected highlight (outlineRgb > 0: value-1 edge + white ring, and
 * a 1.04x zoom so the ring stays inside the tile); BLACK is Soft3D's
 * SpriteNewGraphicOutline(1) on a plain raster (cc_setoutline(1), no shadow),
 * which is also the reference's border 1 on a bank note's base item. */
enum BridgeObjIconOutline
{
    BRIDGE_ICON_OUTLINE_NONE = 0,
    BRIDGE_ICON_OUTLINE_SHADOW,
    BRIDGE_ICON_OUTLINE_WHITE,
    BRIDGE_ICON_OUTLINE_BLACK,
};

/* Rasterize one objtype's inventory model into a 36x32 obj-icon sprite at the
 * given zoom (reference getSprite model.objRender). Returns NULL when the
 * model is not resident; ownership of the sprite passes to the caller. */
static struct ToriDraw_Sprite*
bridge_rasterize_obj_icon(
    struct UITreeSceneBridge* bridge,
    struct ToriRS_Objtype* obj,
    int zoom,
    enum BridgeObjIconOutline outline)
{
    struct ToriRS_Model* rs_model;
    struct ToriDraw_Model* model;
    struct ToriDraw_ModelHandle hnd;
    struct ToriDraw_Sprite* sprite;
    int render_zoom;
    int i;

    assert(obj);
    if( obj->inventory_model_id <= 0 )
        return NULL;
    if( !CacheProvider_ModelReady(bridge->provider, obj->inventory_model_id) )
        return NULL;

    rs_model = CacheProvider_ModelGet(bridge->provider, obj->inventory_model_id);
    assert(rs_model != NULL && "ModelGet failed");


    bridge_publish_model_textures(bridge, rs_model);

    model = ToriDraw_ModelFromToriRS(rs_model);
    assert(model != NULL && "ModelFromToriRS failed");

    /* ObjModelLoader resizes before recolouring; 128 == 1.0. */
    if( obj->resize_x != 128 || obj->resize_y != 128 || obj->resize_z != 128 )
        ToriDraw_ModelScale(model, obj->resize_x, obj->resize_z, obj->resize_y);

    for( i = 0; i < obj->recolor_count; i++ )
        ToriDraw_ModelRecolor(model, obj->recolors_from[i], obj->recolors_to[i]);

    ToriDraw_ModelSetBoundsCylinder(model);

    /* HD-only textures off before lighting — ModelData.light()'s isSd gate. */
    ToriDraw_ModelDropNonSdTextures(bridge->provider, model);
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = model;
    ToriDraw_LightModelScene(hnd, obj->contrast, obj->ambient);

    render_zoom = zoom > 0 ? zoom : 2000;
    /* Reference: outlineRgb > 0 renders at (zoom * 1.04)|0 so the white ring has
     * room. A larger zoom pushes the camera back → a slightly smaller icon. */
    if( outline == BRIDGE_ICON_OUTLINE_WHITE )
        render_zoom = render_zoom * 104 / 100;

    /* Reference icon raster is 36x32 with the 3D projection center at (16,16)
     * (ItemIconRenderer.OSRS_SPRITE_W/H); rasterizing 32x32 shifts every icon
     * ~2px and clips the right edge. The built-in postprocess bakes the SHADOW
     * variant; WHITE is applied below on the raw raster (the reference runs the
     * white pass in place of the shadow, not on top of it). */
    sprite = ToriDraw_SpriteNewFromObjIconRaster(
        bridge->scene,
        hnd,
        render_zoom,
        obj->xan2d,
        obj->yan2d,
        obj->zan2d,
        obj->offset_x2d,
        obj->offset_y2d,
        36,
        32,
        outline == BRIDGE_ICON_OUTLINE_SHADOW);
    ToriDraw_ModelFree(model);

    if( sprite && outline == BRIDGE_ICON_OUTLINE_WHITE )
        ToriDraw_SpritePostprocessObjIconOutlineColor(
            sprite->pixels_argb, sprite->width, sprite->height, 0xFFFFFFFFu);

    /* Match Soft3D's draw-time outline=1: in-place black neighbour dilate
     * (deob method9420). Bake once so dense grids skip per-frame outline. */
    if( sprite && outline == BRIDGE_ICON_OUTLINE_BLACK )
    {
        int ow = 0;
        int oh = 0;
        uint32_t* outlined = ToriDraw_SpriteNewGraphicOutline(
            sprite->pixels_argb, sprite->width, sprite->height, 1, &ow, &oh);
        ToriDraw_SpriteFree(sprite);
        sprite = NULL;
        if( !outlined )
        {
            return NULL;
        }
        sprite = ToriDraw_SpriteNewFromArgbOwned(outlined, ow, oh);
        if( !sprite )
        {
            TORIDRAW_FREE(outlined);
            return NULL;
        }
    }

    return sprite;
}

/* Overlay src's opaque pixels onto dst in place (reference Pix32.plotSprite:
 * non-zero source pixels are copied, zero/transparent skipped). Both sprites
 * must share dimensions or nothing is composited. */
static void
bridge_composite_over(
    struct ToriDraw_Sprite* dst,
    struct ToriDraw_Sprite const* src)
{
    int pixel_count;

    assert(dst);
    assert(src);
    if( !dst->pixels_argb || !src->pixels_argb )
        return;
    if( dst->width != src->width || dst->height != src->height )
        return;

    pixel_count = dst->width * dst->height;
    for( int idx = 0; idx < pixel_count; idx++ )
    {
        if( src->pixels_argb[idx] & 0x00FFFFFFu )
            dst->pixels_argb[idx] = src->pixels_argb[idx];
    }
}

/* The icon of so many of an obj. NULL while something it is made of is not here. */
static struct ToriDraw_Sprite*
bridge_draw_obj_icon(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count,
    enum BridgeObjIconOutline outline)
{
    struct ToriRS_Objtype* obj;
    struct ToriDraw_Sprite* sprite;

    obj = bridge_resolve_count_variant(bridge->provider, obj_id, count);
    if( !obj )
        return NULL;

    /*
     * A bank placeholder draws as the item it stands for, full stop.
     *
     * Unlike a note it has no template of its own to composite onto — the
     * reference's item-sprite builder takes the `placeholderId` branch, renders
     * that item's sprite and blits it at 0,0 with nothing underneath — so the
     * whole of the difference is resolving to the linked objtype here and
     * letting the ordinary path below run. The faded look is the interface's:
     * `bankmain_drawitem` sets `cc_settrans(120)` on a placeholder cell.
     */
    if( obj->inventory_model_id <= 0 && obj->placeholder_template >= 0 &&
        obj->placeholder_link >= 0 )
    {
        struct ToriRS_Objtype* linked =
            CacheProvider_ObjtypeGet(bridge->provider, obj->placeholder_link);

        if( !linked )
            return NULL;
        obj = linked;
    }

    if( obj->inventory_model_id <= 0 && obj->cert_template > 0 )
    {
        /* Bank note (reference ObjType.genCert + the item-sprite builder's
         * noteTemplate branch): the note's own model is the cert-template
         * paper; the base item (cert_link) is drawn on top as
         * getItemSprite(noteLink, 10, 1, 0, 0, true) — the count-10 variant,
         * border 1 (the value-1 black edge, no shadow), zoom * 1.5. Client-TS
         * passed outlineRgb -1 there (no edge), which left the item bleeding
         * into the paper. The reference returns null (draws nothing) when the
         * base item cannot render, so the note is withheld rather than shown as
         * blank paper until both are resident. The note's own outline (white or
         * shadow) applies to the template paper only. */
        struct ToriRS_Objtype* tmpl =
            CacheProvider_ObjtypeGet(bridge->provider, obj->cert_template);
        struct ToriRS_Objtype* base = bridge_resolve_count_variant(
            bridge->provider, obj->cert_link, BRIDGE_CERT_BASE_COUNT);
        struct ToriDraw_Sprite* base_sprite;

        if( !tmpl )
            return NULL;
        base_sprite = base ? bridge_rasterize_obj_icon(
                                 bridge,
                                 base,
                                 (base->zoom2d > 0 ? base->zoom2d : 2000) * 3 / 2,
                                 BRIDGE_ICON_OUTLINE_BLACK)
                           : NULL;
        if( !base_sprite )
            return NULL;

        sprite = bridge_rasterize_obj_icon(
            bridge, tmpl, tmpl->zoom2d > 0 ? tmpl->zoom2d : 2000, outline);
        if( !sprite )
        {
            ToriDraw_SpriteFree(base_sprite);
            return NULL;
        }
        bridge_composite_over(sprite, base_sprite);
        ToriDraw_SpriteFree(base_sprite);
    }
    else
    {
        if( obj->inventory_model_id <= 0 )
            return NULL;
        sprite = bridge_rasterize_obj_icon(
            bridge, obj, obj->zoom2d > 0 ? obj->zoom2d : 2000, outline);
    }
    return sprite;
}

/* Into the scene under this id, in place of what it has there. */
static void
bridge_set_obj_icon(
    struct UITreeSceneBridge* bridge,
    int scene_id,
    struct ToriDraw_Sprite* sprite)
{
    struct ToriDraw_Sprite** const frames = TORIDRAW_MALLOC(sizeof(*frames));

    assert(frames);
    frames[0] = sprite;
    ToriDraw_SceneSpriteAdd(bridge->scene, scene_id, frames, 1);
}

/* Shared body for the plain (SHADOW) and "Use"-selected (WHITE) obj icons: the
 * two differ only in the border passed to the raster and which cache map holds
 * the result. */
static int
bridge_ensure_obj_icon(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count,
    enum BridgeObjIconOutline outline,
    struct HMap* map)
{
    struct MapEntry_ObjIcon* entry;
    int key[2];
    struct ToriDraw_Sprite* sprite;
    int scene_id;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->provider);
    assert(map);

    if( obj_id < 0 ) /* obj 0 is a real item */
        return -1;
    if( count < 0 )
        count = 0;

    key[0] = obj_id;
    key[1] = count;
    entry = (struct MapEntry_ObjIcon*)hmap_search(map, key, HMAP_FIND);
    if( entry )
        return entry->scene_id;

    sprite = bridge_draw_obj_icon(bridge, obj_id, count, outline);
    if( !sprite )
        return -1;

    scene_id = bridge->next_scene_id++;
    bridge_set_obj_icon(bridge, scene_id, sprite);

    bridge_hmap_reserve_one(map);
    entry = (struct MapEntry_ObjIcon*)hmap_search(map, key, HMAP_INSERT);
    assert(entry);
    entry->obj_id = obj_id;
    entry->count = count;
    entry->scene_id = scene_id;
    entry->brightness = ToriDraw_GetBrightness();
    bridge_assets_changed(bridge);
    return scene_id;
}

void
UITreeSceneBridge_OutdateObjIcons(struct UITreeSceneBridge* bridge)
{
    assert(bridge);
    bridge->obj_icons_outdated = true;
}

bool
UITreeSceneBridge_RedrawObjIcons(
    struct UITreeSceneBridge* bridge,
    int max)
{
    struct
    {
        struct HMap* map;
        enum BridgeObjIconOutline outline;
    } const kinds[] = {
        { bridge->obj_icon_map, BRIDGE_ICON_OUTLINE_SHADOW },
        { bridge->obj_icon_outline_map, BRIDGE_ICON_OUTLINE_WHITE },
        { bridge->obj_icon_plain_map, BRIDGE_ICON_OUTLINE_NONE },
        { bridge->obj_icon_border_map, BRIDGE_ICON_OUTLINE_BLACK },
    };
    int const brightness = ToriDraw_GetBrightness();
    int drawn = 0;

    assert(max > 0);
    if( !bridge->obj_icons_outdated )
        return false;
    for( size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]) && drawn < max; k++ )
    {
        struct HMapIter* const iter = hmap_iter_new(kinds[k].map);
        struct MapEntry_ObjIcon* entry;

        while( drawn < max && (entry = (struct MapEntry_ObjIcon*)hmap_iter_next(iter)) )
        {
            struct ToriDraw_Sprite* sprite;

            if( entry->brightness == brightness )
                continue;
            entry->brightness = brightness;
            /* NULL: its model has been dropped meanwhile. The old one stays. */
            sprite = bridge_draw_obj_icon(
                bridge, entry->obj_id, entry->count, kinds[k].outline);
            if( sprite )
                bridge_set_obj_icon(bridge, entry->scene_id, sprite);
            drawn++;
        }
        hmap_iter_free(iter);
    }
    bridge->obj_icons_outdated = drawn == max;
    return drawn > 0;
}

int
UITreeSceneBridge_EnsureObjModel(
    struct UITreeSceneBridge* bridge,
    int obj_id)
{
    struct ToriRS_Objtype* obj;
    struct ToriRS_Model* rs_model;
    struct ToriDraw_Model* model;
    struct ToriDraw_ModelHandle hnd;
    int scene_id;

    assert(bridge && bridge->scene && bridge->provider);
    if( obj_id < 0 ) /* obj 0 is a real item */
        return -1;

    scene_id = bridge_map_get(bridge->obj_model_map, obj_id);
    if( scene_id > 0 )
        return scene_id;

    obj = CacheProvider_ObjtypeReady(bridge->provider, obj_id);
    if( !obj || obj->inventory_model_id <= 0 )
        return -1;
    if( !CacheProvider_ModelReady(bridge->provider, obj->inventory_model_id) )
        return -1;
    rs_model = CacheProvider_ModelGet(bridge->provider, obj->inventory_model_id);
    if( !rs_model )
        return -1;

    bridge_publish_model_textures(bridge, rs_model);

    model = ToriDraw_ModelFromToriRS(rs_model);
    if( !model )
        return -1;

    /* ObjModelLoader resizes before recolouring; 128 == 1.0. */
    if( obj->resize_x != 128 || obj->resize_y != 128 || obj->resize_z != 128 )
        ToriDraw_ModelScale(model, obj->resize_x, obj->resize_z, obj->resize_y);

    for( int i = 0; i < obj->recolor_count; i++ )
        ToriDraw_ModelRecolor(model, obj->recolors_from[i], obj->recolors_to[i]);

    ToriDraw_ModelSetBoundsCylinder(model);
    ToriDraw_ModelCaptureOriginalVertices(model);

    /* HD-only textures off before lighting — ModelData.light()'s isSd gate. */
    ToriDraw_ModelDropNonSdTextures(bridge->provider, model);
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = model;
    ToriDraw_LightModelScene(hnd, obj->contrast, obj->ambient);

    scene_id = (int)(UITREE_SCENE_OBJ_MODEL_BASE | (unsigned)obj_id);
    ToriDraw_SceneModelAdd(bridge->scene, scene_id, hnd);
    bridge_map_put(bridge, bridge->obj_model_map, obj_id, scene_id);
    return scene_id;
}

int
UITreeSceneBridge_EnsureObjIcon(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count)
{
    return bridge_ensure_obj_icon(
        bridge, obj_id, count, BRIDGE_ICON_OUTLINE_SHADOW, bridge->obj_icon_map);
}

int
UITreeSceneBridge_ObjIconRemembered(
    struct UITreeSceneBridge const* bridge,
    int obj_id,
    int count)
{
    assert(bridge);
    return ObjIconMemo_Get(
        &bridge->obj_icon_memo, obj_id, count, CacheProvider_AssetDropRevision(bridge->provider));
}

void
UITreeSceneBridge_ObjIconRemember(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count,
    uint64_t revision,
    int scene_id)
{
    assert(bridge);
    assert(scene_id > 0);
    ObjIconMemo_Put(&bridge->obj_icon_memo, obj_id, count, revision, scene_id);
}

int
UITreeSceneBridge_EnsureObjIconSelected(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count)
{
    return bridge_ensure_obj_icon(
        bridge, obj_id, count, BRIDGE_ICON_OUTLINE_WHITE, bridge->obj_icon_outline_map);
}

int
UITreeSceneBridge_EnsureObjIconPlain(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count)
{
    return bridge_ensure_obj_icon(
        bridge, obj_id, count, BRIDGE_ICON_OUTLINE_NONE, bridge->obj_icon_plain_map);
}

int
UITreeSceneBridge_EnsureObjIconBordered(
    struct UITreeSceneBridge* bridge,
    int obj_id,
    int count)
{
    return bridge_ensure_obj_icon(
        bridge, obj_id, count, BRIDGE_ICON_OUTLINE_BLACK, bridge->obj_icon_border_map);
}

int
UITreeSceneBridge_TextureResident(
    struct UITreeSceneBridge const* bridge,
    int texture_id)
{
    struct ToriDraw_TextureState* tex_state;

    assert(bridge);
    if( texture_id < 0 || texture_id >= 2048 || !bridge->scene )
        return 0;
    tex_state = ToriDraw_SceneTexState(bridge->scene);
    return tex_state && tex_state->texture_map.textures[texture_id] ? 1 : 0;
}

int
UITreeSceneBridge_CollectMissingTextures(
    struct UITreeSceneBridge* bridge,
    int* out_ids,
    int max_ids)
{
    unsigned char seen[2048] = { 0 };
    struct ToriDraw_TextureState* tex_state;
    int count = 0;
    int slot_count;

    assert(bridge);
    assert(bridge->scene);
    assert(out_ids);

    tex_state = ToriDraw_SceneTexState(bridge->scene);
    if( !tex_state )
        return 0;

    slot_count = ToriDraw_SceneElementSlotCount(bridge->scene);
    for( int element_id = 0; element_id < slot_count; element_id++ )
    {
        struct ToriDraw_SceneElement* el;
        struct ToriDraw_Model* model;

        if( !ToriDraw_SceneElementIsLive(bridge->scene, element_id) )
            continue;
        el = ToriDraw_SceneElementGet(bridge->scene, element_id);
        if( !el || !ToriDraw_ModelKindIsFull(el->model.kind) || !el->model.u.model.model )
            continue;
        model = el->model.u.model.model;
        if( !model->face_textures )
            continue;
        for( int f = 0; f < model->face_count && count < max_ids; f++ )
        {
            int texture_id = (int)model->face_textures[f];
            if( texture_id < 0 || texture_id >= 2048 )
                continue;
            if( seen[texture_id] )
                continue;
            seen[texture_id] = 1;
            if( tex_state->texture_map.textures[texture_id] )
                continue;
            out_ids[count++] = texture_id;
        }
    }
    return count;
}

/*
 * The scene's view of a cached material, pointing at the cache's pixels.
 *
 * The texels are not copied. `rs` comes from CacheProvider_TextureGet, whose
 * table holds every texture it has ever baked for the life of the provider --
 * it has no eviction and CacheProvider_TextureCacheClear has no callers -- and
 * the provider outlives every scene built against it, so the borrow cannot
 * dangle. Nothing downstream writes through the pointer either: the raster
 * only samples it, and no other consumer of CacheProvider_TextureGet reads
 * `texels` at all. Copying cost 1.75 MB of duplicate atlases at peak.
 */
static struct ToriDraw_Texture*
bridge_texture_from_torirs(const struct ToriRS_Texture* rs)
{
    struct ToriDraw_Texture* texture;

    assert(rs);
    if( !rs->texels || rs->width <= 0 || rs->height <= 0 )
        return NULL;

    texture = TORIDRAW_CALLOC(1, sizeof(*texture));
    assert(texture);

    texture->texels = rs->texels;
    texture->borrowed_texels = true;
    texture->width = rs->width;
    texture->height = rs->height;
    texture->opaque = rs->opaque;
    texture->animation_direction = rs->animation_direction;
    texture->animation_speed = rs->animation_speed;
    return texture;
}

int
UITreeSceneBridge_PublishTextures(
    struct UITreeSceneBridge* bridge,
    const int* ids,
    int id_count)
{
    int published = 0;

    assert(bridge);
    assert(bridge->scene);
    assert(bridge->provider);

    for( int i = 0; i < id_count; i++ )
    {
        int texture_id = ids[i];
        struct ToriRS_Texture* rs;
        struct ToriDraw_Texture* texture;

        if( texture_id < 0 || texture_id >= 2048 )
        {
            if( app_tex_trace_enabled() )
                TORIRS_ERR("tex_trace: publish id=%d -> rejected (out of range)\n", texture_id);
            continue;
        }

        rs = CacheProvider_TextureGet(bridge->provider, texture_id);
        if( !rs )
        {
            if( app_tex_trace_enabled() )
                TORIRS_ERR("tex_trace: publish id=%d -> FAILED (no provider entry)\n", texture_id);
            continue;
        }

        texture = bridge_texture_from_torirs(rs);
        if( !texture )
        {
            if( app_tex_trace_enabled() )
                TORIRS_ERR("tex_trace: publish id=%d -> FAILED (convert: texels=%p %dx%d)\n",
                    texture_id,
                    (void*)rs->texels,
                    rs->width,
                    rs->height);
            continue;
        }

        ToriDraw_SceneSetTexture(bridge->scene, texture_id, texture);
        if( app_tex_trace_enabled() )
            TORIRS_LOG("tex_trace: publish id=%d -> %s (%dx%d opaque=%d)\n",
                texture_id,
                UITreeSceneBridge_TextureResident(bridge, texture_id) ? "resident"
                                                                      : "SET BUT NOT RESIDENT",
                texture->width,
                texture->height,
                texture->opaque);
        published++;
    }
    return published;
}
