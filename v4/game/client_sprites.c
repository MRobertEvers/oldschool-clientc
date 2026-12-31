/* The sprites that the client itself draws with. They are the cache's, but no interface names them:
 * the cache has a list of eleven for this, by place. Revconfig's [sprite:] sections say the same
 * (table=defaults slot=N). */
#include "game/client_sprites.h"

#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "game/core.h"
#include "mem/torirs_mem.h"
#include "scene/scene.h"
#include "toridraw_font.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static enum StaticSpriteSlot const k_places[] = {
    STATIC_SPRITE_COMPASS,          STATIC_SPRITE_MAPEDGE,
    STATIC_SPRITE_MAPSCENE,         STATIC_SPRITE_HEADICONS_PK,
    STATIC_SPRITE_HEADICONS_PRAYER, STATIC_SPRITE_HEADICONS_HINT,
    STATIC_SPRITE_MAPMARKER,        STATIC_SPRITE_CROSS,
    STATIC_SPRITE_MAPDOTS,          STATIC_SPRITE_SCROLLBAR,
    STATIC_SPRITE_MOD_ICONS,
};
enum
{
    CLIENT_SPRITE_COUNT = (int)(sizeof(k_places) / sizeof(k_places[0])),
    MAX_FONT_ICONS = 128
};

struct Task_ClientSprites
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int pending;
};

/* The things on the map are drawn into its picture: nobody but the map needs them. */
static void
install_minimap_loc_sprites(struct GameCore* core)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    int const graphic = core->client_sprites.cache_ids[STATIC_SPRITE_MAPSCENE];
    struct ToriRS_Sprite* const from =
        graphic >= 0 ? CacheProvider_SpriteGet(provider, graphic) : NULL;
    struct ToriDraw_Sprite** drawings;
    int count = 0;

    if( !from )
        return;
    drawings = ToriDraw_SpritesFromToriRS(from, &count);
    MiniMap_SetLocSprites(&core->minimap, drawings, count);
    CacheProvider_SpriteRemove(provider, graphic); /* its pixels are gone from it */
}

static enum ToriRS_TaskStep
sprites_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ClientSprites* const self = (struct Task_ClientSprites*)task;
    struct ClientSprites* const own = &self->core->client_sprites;
    struct CacheProvider* const provider = Configs_Provider(self->core->configs);

    PT_BEGIN(&self->pt);
    for( int at = 0; at < CLIENT_SPRITE_COUNT; at++ )
        (void)Task_Spawn(
            task,
            CreateTask_DefaultsSpriteLoad(provider, at, StaticSprite_SlotName(k_places[at])),
            &self->pending);
    TASK_AWAIT_TASKS(self, self->pending);
    /* A cache of 2004 has no such list: there RevConfig named them all, and they are here. */
    for( int i = 0; i < STATIC_SPRITE_COUNT; i++ )
        own->cache_ids[i] =
            CacheProvider_SpriteIdByName(provider, StaticSprite_SlotName((enum StaticSpriteSlot)i));
    install_minimap_loc_sprites(self->core);
    PT_END(&self->pt);
}

static void
sprites_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_sprites = { .step = sprites_step, .free = sprites_free };

struct ToriRS_Task*
CreateTask_ClientSprites(struct GameCore* core)
{
    struct Task_ClientSprites* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    assert(core);
    self->task.vtable = &k_sprites;
    snprintf(self->task.name, sizeof(self->task.name), "ClientSprites");
    self->core = core;
    PT_INIT(&self->pt);
    return &self->task;
}

struct ToriRS_Task*
CreateTask_NamedSprite(
    struct GameCore* core,
    struct UIBuilderSpriteReq const* wanted)
{
    struct CacheProviderSpriteSource const source = {
        .name = wanted->name,
        .format = wanted->format,
        .data_filename = wanted->data_filename,
        .index_filename = wanted->index_filename,
        .archive = wanted->archive,
        .atlas_index = wanted->atlas_index,
        .atlas_count = wanted->atlas_count,
        .crop_x = wanted->crop_x,
        .crop_y = wanted->crop_y,
        .crop_width = wanted->crop_width,
        .crop_height = wanted->crop_height,
        .transform = wanted->transform,
        .transform_count = wanted->transform_count,
    };

    assert(core);
    return CreateTask_SpriteLoadFromSource(Configs_Provider(core->configs), &source);
}

static SceneId
lock_for_good(
    struct GameCore* core,
    enum SceneKind kind,
    int cache_id)
{
    struct ClientSprites* const own = &core->client_sprites;

    for( int i = 0; i < own->locked_asset_count; i++ )
        if( own->locked_assets[i].cache_id == cache_id && own->locked_assets[i].kind == kind )
            return own->locked_assets[i].id;
    if( own->locked_asset_count == own->locked_asset_capacity )
    {
        own->locked_asset_capacity =
            own->locked_asset_capacity ? own->locked_asset_capacity * 2 : 64;
        own->locked_assets = ToriMem_Realloc(
            ToriMem_Ui(),
            own->locked_assets,
            (size_t)own->locked_asset_capacity * sizeof(*own->locked_assets));
        assert(own->locked_assets);
    }
    own->locked_assets[own->locked_asset_count] =
        (struct KeptAsset){ kind, cache_id, Scene_LockAsset(core->scene, kind, cache_id) };
    return own->locked_assets[own->locked_asset_count++].id;
}

SceneId
GameCore_LoadSprite(
    struct GameCore* core,
    int graphic)
{
    return graphic < 0 ? 0 : lock_for_good(core, SCENE_SPRITE, graphic);
}

static SceneId
lock_chrome_sprite(
    struct GameCore* core,
    int slot)
{
    struct ToriRSChromeSkin_Sprite const* const from = ToriRSChromeSkin_ForSlot(slot);
    size_t size;
    uint32_t* pixels;
    struct ToriDraw_Sprite* sprite;

    assert(from);
    size = (size_t)from->w * (size_t)from->h * sizeof(*pixels);
    pixels = TORIDRAW_MALLOC(size);
    assert(pixels);
    memcpy(pixels, from->argb, size);
    sprite = ToriDraw_SpriteNewFromArgbOwned(pixels, from->w, from->h);
    sprite->alpha_channel = 1; /* soft edges */
    return Scene_AddLockedSprite(core->scene, sprite);
}

SceneId
GameCore_LoadChromeSprite(
    struct GameCore* core,
    int slot)
{
    assert(core);
    assert(slot >= 0 && slot < TORIRS_CHROME_SKIN_SLOT_COUNT);
    if( !core->chrome_sprites[slot] )
        core->chrome_sprites[slot] = lock_chrome_sprite(core, slot);
    return core->chrome_sprites[slot];
}

SceneId
GameCore_LoadFont(
    struct GameCore* core,
    int font)
{
    assert(font >= 0);
    return lock_for_good(core, SCENE_FONT, font);
}

SceneId
GameCore_GetClientSprite(
    struct GameCore* core,
    enum StaticSpriteSlot slot)
{
    assert(core);
    assert(slot >= 0 && slot < STATIC_SPRITE_COUNT);
    return GameCore_LoadSprite(core, core->client_sprites.cache_ids[slot]);
}

/* A picture of 2004 has no alpha: what is black there is clear. The fonts want one. */
static void
add_alpha_to_icons(
    struct GameCore* core,
    struct ToriDraw_FontIcon* icons,
    int count)
{
    size_t total = 0;
    uint32_t* to;

    for( int i = 0; i < count; i++ )
        total += (size_t)icons[i].width * (size_t)icons[i].height;
    for( int i = 0; i < count; i++ )
        for( int at = 0; at < icons[i].width * icons[i].height; at++ )
            if( icons[i].pixels[at] >> 24 )
                return; /* a newer one */
    if( total == 0 )
        return;
    to = ToriMem_Alloc(ToriMem_Ui(), total * sizeof(*to));
    assert(to);
    core->client_sprites.icons_with_alpha = to;
    for( int i = 0; i < count; i++ )
    {
        uint32_t const* const from = icons[i].pixels;
        int const size = icons[i].width * icons[i].height;

        for( int at = 0; at < size; at++ )
            to[at] = from[at] ? from[at] | 0xff000000u : 0;
        icons[i].pixels = to;
        to += size;
    }
}

/* `<img=N>` in any text is the N-th of these. */
void
GameCore_InstallFontIcons(struct GameCore* core)
{
    struct ToriDraw_FontIcon icons[MAX_FONT_ICONS];
    SceneId const id = GameCore_GetClientSprite(core, STATIC_SPRITE_MOD_ICONS);
    union SceneData const* const data = id ? Scene_GetAsset(core->scene, id) : NULL;
    int const count = !data                                 ? 0
                      : data->sprite.count < MAX_FONT_ICONS ? data->sprite.count
                                                            : MAX_FONT_ICONS;

    if( core->client_sprites.has_font_icons )
        return;
    for( int i = 0; i < count; i++ )
        icons[i] = (struct ToriDraw_FontIcon){ .width = data->sprite.frames[i]->width,
                                               .height = data->sprite.frames[i]->height,
                                               .pixels = data->sprite.frames[i]->pixels_argb,
                                               .scene_id = id,
                                               .frame = i };
    add_alpha_to_icons(core, icons, count);
    ToriDraw_FontSetIcons(icons, count);
    core->client_sprites.has_font_icons = count > 0;
}

void
GameCore_FreeClientSprites(struct GameCore* core)
{
    ToriDraw_FontSetIcons(NULL, 0);
    ToriMem_Free(ToriMem_Ui(), core->client_sprites.locked_assets);
    ToriMem_Free(ToriMem_Ui(), core->client_sprites.icons_with_alpha);
}
