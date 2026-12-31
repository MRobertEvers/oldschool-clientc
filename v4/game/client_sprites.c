/* The sprites that the client itself draws with. They are the cache's, but no interface names them:
 * the cache has a list of eleven for this, by place. Revconfig's [sprite:] sections say the same
 * (table=defaults slot=N). */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "game/core.h"
#include "game/minimap_part.h"
#include "mem/torirs_mem.h"
#include "scene/scene.h"

#include <assert.h>
#include <stdio.h>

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
    PLACES = (int)(sizeof(k_places) / sizeof(k_places[0]))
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
take_drawings(struct GameCore* core)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    int const graphic = core->map.graphics[STATIC_SPRITE_MAPSCENE];
    struct ToriRS_Sprite* const from =
        graphic >= 0 ? CacheProvider_SpriteGet(provider, graphic) : NULL;
    int count;

    if( !from )
        return;
    MiniMap_SetDrawings(&core->minimap, ToriDraw_SpritesFromToriRS(from, &count), count);
    CacheProvider_SpriteRemove(provider, graphic); /* its pixels are gone from it */
}

static enum ToriRS_TaskStep
sprites_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ClientSprites* const self = (struct Task_ClientSprites*)task;
    struct MapPart* const map = &self->core->map;
    struct CacheProvider* const provider = Configs_Provider(self->core->configs);

    PT_BEGIN(&self->pt);
    for( int i = 0; i < STATIC_SPRITE_COUNT; i++ )
        map->graphics[i] = -1;
    for( int at = 0; at < PLACES; at++ )
        (void)Task_Spawn(
            task,
            CreateTask_DefaultsSpriteLoad(provider, at, StaticSprite_SlotName(k_places[at])),
            &self->pending);
    TASK_AWAIT_TASKS(self, self->pending);
    for( int at = 0; at < PLACES; at++ )
        map->graphics[k_places[at]] =
            CacheProvider_SpriteIdByName(provider, StaticSprite_SlotName(k_places[at]));
    take_drawings(self->core);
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

static SceneId
keep(
    struct GameCore* core,
    enum SceneKind kind,
    int cache_id)
{
    struct MapPart* const map = &core->map;

    for( int i = 0; i < map->kept_count; i++ )
        if( map->kept[i].cache_id == cache_id && map->kept[i].kind == kind )
            return map->kept[i].id;
    if( map->kept_count == map->kept_cap )
    {
        map->kept_cap = map->kept_cap ? map->kept_cap * 2 : 64;
        map->kept =
            ToriMem_Realloc(ToriMem_Ui(), map->kept, (size_t)map->kept_cap * sizeof(*map->kept));
        assert(map->kept);
    }
    map->kept[map->kept_count] =
        (struct KeptAsset){ kind, cache_id, Scene_Lock(core->scene, kind, cache_id) };
    return map->kept[map->kept_count++].id;
}

SceneId
GameCore_KeepGraphic(
    struct GameCore* core,
    int graphic)
{
    return graphic < 0 ? 0 : keep(core, SCENE_SPRITE, graphic);
}

SceneId
GameCore_KeepFont(
    struct GameCore* core,
    int font)
{
    assert(font >= 0);
    return keep(core, SCENE_FONT, font);
}

SceneId
GameCore_ClientSprite(
    struct GameCore* core,
    enum StaticSpriteSlot slot)
{
    assert(core);
    assert(slot >= 0 && slot < STATIC_SPRITE_COUNT);
    return GameCore_KeepGraphic(core, core->map.graphics[slot]);
}
