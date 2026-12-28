#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "cfgstore/cfgstore.h"
#include "modelfacts/modelfacts.h"
#include "asyncio.h"

#include "cs2vm2/cs2vm2_runtime.h"
#include "cs2vm2/cs2vm2_script.h"
#include "engine/torirs_db.h"
#include "engine/torirs_worldmap_from_rscache.h"

#include <assert.h>
#include <limits.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Initial map sizes, not ceilings: cache_provider_hmap_prepare_insert doubles
 * the buffer past 75% load, so a map that outgrows its number costs one rehash
 * and nothing else. Each is the next power of two above twice what a booted
 * osrs239 session actually holds, measured rather than guessed -- the old
 * uniform 4096s were paying 1.5 MB to hold 5.6k entries.
 */
#define CACHE_PROVIDER_MODEL_CAPACITY 4096
#define CACHE_PROVIDER_SPRITE_CAPACITY 2048
/* A session meets a handful of unlisted sprite ids; the map doubles past 75%. */
#define CACHE_PROVIDER_SPRITE_ABSENT_CAPACITY 64
#define CACHE_PROVIDER_OBJ_ABSENT_CAPACITY 64
/*
 * How much of each derived cache survives a trim (see
 * CacheProvider_TrimDerivedCaches). These are working-set sizes, not hard
 * capacities: the trim runs between builds, so a single build may hold far more
 * than this while it is preloading, and gets cut back before the next one.
 *
 * Sized well above what one scene needs — an osrs230 square preloads ~400
 * models — so that walking back and forth across a border keeps hitting the
 * cache instead of reloading, which is the same reason Client-TS gives
 * LocType.mc1 a capacity of 500 rather than a handful.
 *
 * Config caches (objtype/npctype/loctype/texture/sound/…) intentionally do not
 * evict within a session: they are decode-once tables the scripts and world
 * keep referring to by id, and a mid-session miss would re-decode (or worse,
 * return NULL) while CS2 still holds the id. Bound them by session lifetime;
 * TorirsModelInstCache covers the expensive drawable copies that do churn.
 */
#define CACHE_PROVIDER_MODEL_KEEP ((size_t)1536)
#define CACHE_PROVIDER_SPRITE_KEEP ((size_t)1024)
/*
 * Map squares (terrain + scenery) are trimmed at the same seam. A square is
 * ~200 KB of terrain plus its loc list, and a rebuild touches at most a 4x4
 * of them (a 104-tile scene straddling square borders), so 32 holds the
 * current scene, the previous one, and an entity-viewer view's squares
 * beside them. Squares were never evicted before this: every square walked
 * past stayed resident until shutdown.
 */
#define CACHE_PROVIDER_MAP_SQUARE_KEEP ((size_t)32)
#define CACHE_PROVIDER_FONT_CAPACITY 16
#define CACHE_PROVIDER_ENUM_CAPACITY 256
#define CACHE_PROVIDER_STRUCT_CAPACITY 128
#define CACHE_PROVIDER_PARAM_CAPACITY 128
#define CACHE_PROVIDER_INVTYPE_CAPACITY 16
#define CACHE_PROVIDER_COMPONENTPACK_CAPACITY 64
#define CACHE_PROVIDER_CLIENTSCRIPT_CAPACITY 2048
#define CACHE_PROVIDER_OBJTYPE_CAPACITY 512
#define CACHE_PROVIDER_NPCTYPE_CAPACITY 64
#define CACHE_PROVIDER_SPOTANIMTYPE_CAPACITY 16
#define CACHE_PROVIDER_SOUND_CAPACITY 16
#define CACHE_PROVIDER_IDK_CAPACITY 512
#define CACHE_PROVIDER_MAP_TERRAIN_CAPACITY 32
#define CACHE_PROVIDER_MAP_SCENERY_CAPACITY 32
#define CACHE_PROVIDER_LOCATION_CAPACITY 4096
#define CACHE_PROVIDER_FLOTYPE_CAPACITY 128
#define CACHE_PROVIDER_UNDERLAY_CAPACITY 64
#define CACHE_PROVIDER_TEXTURE_CAPACITY 128
#define CACHE_PROVIDER_SPRITE_NAME_CAPACITY 32
#define CACHE_PROVIDER_OBJTYPE_NAME_CAPACITY 64
#define CACHE_PROVIDER_MAPELEMENT_CAPACITY 64
#define CACHE_PROVIDER_DBROW_CAPACITY 2048
/* The renderer releases each region once baked, so only the in-flight ones sit
 * here — a map surface never has hundreds resident. */
#define CACHE_PROVIDER_WORLDMAP_GEOGRAPHY_CAPACITY 16
#define CACHE_PROVIDER_DBINDEX_CAPACITY 16
/* One record per table -- cache.osrs239 has 247 -- but they load on demand and a
 * session touches a couple. The map doubles itself past 75% load, so this is a
 * starting size, not a ceiling. */
#define CACHE_PROVIDER_DBTABLE_CAPACITY 16

static void
cache_provider_ui_assets_changed(struct CacheProvider* provider)
{
    assert(provider);
    provider->ui_asset_revision++;
    /* Zero is the never-mutated value and is useful in zeroed fixtures. */
    if( provider->ui_asset_revision == 0 )
        provider->ui_asset_revision++;
}

/* A resident objtype, model or texture is leaving or being replaced: whatever
 * was remembered about it (CacheProvider_AssetDropRevision) is stale. */
static void
cache_provider_assets_dropped(struct CacheProvider* provider)
{
    assert(provider);
    provider->asset_drop_revision++;
}

uint64_t
CacheProvider_UIAssetRevision(struct CacheProvider const* provider)
{
    assert(provider);
    return provider->ui_asset_revision;
}

/*
 * `last_used` is the LRU clock for the two caches that grow without bound over
 * a session: models and sprites. Both are *derived* — every reader converts
 * what it gets (ToriDraw_ModelFromToriRS and friends copy) and none of them
 * retain the pointer — so dropping an entry costs a reload, never a dangling
 * reference.
 *
 * Eviction is not triggered by the insert, though. A world build preloads its
 * whole model set and then consumes it synchronously, so a capacity trigger
 * during the preload would evict the models the build is about to read and the
 * scenery would silently go missing. Trimming therefore happens at one explicit
 * seam — the start of the next build, see CacheProvider_TrimDerivedCaches —
 * which is the same place Client-TS clears its LruCaches (Client.mapBuild).
 */
struct MapEntry_ProviderModel
{
    int id;
    struct ToriRS_Model* model;
    uint64_t last_used;
    /* Read by a world build (CacheProvider_ModelGetForBuild). */
    bool build_read;
    /* Read by something other than a world build (CacheProvider_ModelGet):
     * kept by CacheProvider_DropBuildOnlyModels. */
    bool other_use;
};

struct MapEntry_ProviderSprite
{
    int id;
    struct ToriRS_Sprite* sprite;
    uint64_t last_used;
};

struct MapEntry_ProviderSpriteAbsent
{
    int id;
};

struct MapEntry_ProviderObjAbsent
{
    int id;
};

struct MapEntry_ProviderSpriteName
{
    int name_hash;
    int sprite_id;
};

struct MapEntry_ProviderFont
{
    int id;
    struct ToriRS_Font* font;
};

struct MapEntry_ProviderEnum
{
    int id;
    struct ToriRS_Enum* e;
};

struct MapEntry_ProviderStruct
{
    int id;
    struct ToriRS_Struct* s;
};

struct MapEntry_ProviderParamType
{
    int id;
    struct ToriRS_ParamType* param;
};

struct MapEntry_ProviderInvtype
{
    int id;
    int size;
};

struct MapEntry_ProviderSound
{
    int id;
    struct ToriRS_Sound* sound;
};

struct MapEntry_ProviderMapElement
{
    int id;
    struct ToriRS_MapElement* element;
};

struct MapEntry_ProviderWorldMapGeography
{
    int id;
    struct RSCache_WorldMapGeography* geography;
};

struct MapEntry_ProviderComponentPack
{
    int id;
    struct ToriRS_ComponentPack* pack;
};

/* One prepared client script in the provider's LRU (clientscript_lru). */
struct CacheProvider_ScriptSlot
{
    struct TorirsLruNode node;
    struct CS2VM2_Script* script;
    /* What its decode and preparation took from ToriMem_Script. */
    size_t bytes;
};

struct MapEntry_ProviderObjtype
{
    int id;
    struct ToriRS_Objtype* objtype;
};

/* The resident objtype for `obj_id`: the index for the ids it covers, the map
 * for any other. No cert or placeholder patch (CacheProvider_ObjtypeGet). */
static struct ToriRS_Objtype*
cache_provider_objtype_resident(
    struct CacheProvider* provider,
    int obj_id)
{
    if( CacheProvider_ObjIndexCovers(obj_id) )
        return CacheProvider_ObjIndexGet(&provider->objtype_index, obj_id);
    struct MapEntry_ProviderObjtype* entry = (struct MapEntry_ProviderObjtype*)hmap_search(
        provider->objtype_cache, &obj_id, HMAP_FIND);
    return entry ? entry->objtype : NULL;
}

struct MapEntry_ProviderObjtypeName
{
    int name_hash;
    int obj_id;
};

struct MapEntry_ProviderNpctype
{
    int id;
    struct ToriRS_Npctype* npctype;
};

struct MapEntry_ProviderSpotanimtype
{
    int id;
    struct ToriRS_Spotanimtype* spotanimtype;
};

struct MapEntry_ProviderIdk
{
    int id;
    struct ToriRS_Idk* idk;
};

struct MapEntry_ProviderMapTerrain
{
    int id;
    struct ToriRS_MapTerrain* terrain;
    uint64_t last_used;
};

struct MapEntry_ProviderMapScenery
{
    int id;
    struct ToriRS_MapLocs* locs;
    uint64_t last_used;
};

struct MapEntry_ProviderLocation
{
    int id;
    struct ToriRS_Location* location;
    /* derived_clock at its last get or add; stamped only when the instance
     * bounds its locations (CacheProviderBudgets::location_keep is not
     * CACHE_PROVIDER_LOCATION_KEEP_ALL). */
    uint64_t last_used;
};

struct MapEntry_ProviderFlotype
{
    int id;
    struct ToriRS_Flotype* flotype;
};

struct MapEntry_ProviderTexture
{
    int id;
    struct ToriRS_Texture* texture;
};

struct MapEntry_ProviderDbRow
{
    int id;
    struct RSCache_Dat2ConfigDbRow* row;
};

struct MapEntry_ProviderDbTable
{
    int id;
    struct RSCache_Dat2ConfigDbTable* table;
};

struct MapEntry_ProviderDbIndex
{
    int id;
    struct ToriRS_DbTableIndex* index;
};

static size_t
cache_provider_hmap_buffer_bytes(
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
cache_provider_hmap_new(
    size_t entry_size,
    size_t capacity)
{
    size_t buffer_size = cache_provider_hmap_buffer_bytes(entry_size, capacity);
    void* buffer = ToriMem_Alloc(ToriMem_Assets(), buffer_size);
    assert(buffer);

    struct HashConfig config = {
        .key_size = sizeof(int),
        .entry_size = entry_size,
        .buffer = buffer,
        .buffer_size = buffer_size,
        .capacity = capacity,
    };
    struct HMap* map = hmap_new(&config, 0);
    assert(map);
    return map;
}

static void
cache_provider_hmap_free(struct HMap* map)
{
    if( !map )
        return;
    ToriMem_Free(ToriMem_Assets(), hmap_free(map));
}

static void
cache_provider_hmap_maybe_grow(struct HMap** map_out)
{
    struct HMap* map;
    size_t new_capacity;
    size_t buffer_size;
    void* new_buffer;
    void* old_buffer;

    assert(map_out);
    map = *map_out;
    assert(map);

    if( map->size * 4 <= map->capacity * 3 )
        return;

    new_capacity = map->capacity * 2;
    buffer_size = cache_provider_hmap_buffer_bytes(map->entry_size, new_capacity);
    new_buffer = ToriMem_Alloc(ToriMem_Assets(), buffer_size);
    assert(new_buffer);

    if( hmap_resize(*map_out, new_buffer, buffer_size, new_capacity, &old_buffer) != HMAP_OK )
    {
        ToriMem_Free(ToriMem_Assets(), new_buffer);
        return;
    }

    ToriMem_Free(ToriMem_Assets(), old_buffer);
}

static void
cache_provider_hmap_prepare_insert(struct HMap** map_out)
{
    assert(map_out);
    assert(*map_out);
    if( (*map_out)->capacity > 0 && (*map_out)->size * 4 >= (*map_out)->capacity * 3 )
        cache_provider_hmap_maybe_grow(map_out);
}

/*
 * Why every CacheProvider_*Add below releases the value it displaces.
 *
 * `hmap_search(..., HMAP_INSERT)` returns the EXISTING entry when the key is
 * already present -- only a fresh slot is memset, which hmap.h states as the
 * contract ("callers test value fields to decide whether to free"). So an Add
 * for an id the map already holds overwrites the stored pointer in place. The
 * maps are the sole owner of what they hold (every reader borrows; each
 * CacheProvider_*Cleanup is what finally frees them), so the displaced value is
 * this map's to release, and an Add that just assigns over it leaks it.
 *
 * It is not a rare path. The dat2/dat1 load tasks guard on CacheProvider_*Has()
 * when they are CREATED, and a second task for the same id can be created and
 * land before the first one's Add runs -- ordinary once a world load fans its
 * model/loc/texture loads out as siblings. Measured over a 98-rebuild walk of
 * the osrs239 surface, macOS `leaks` found ~1,300 unreachable objects rooted
 * here: 839 whole ToriRS_Models (4.3 MB, each dragging its bones tree), 1,079
 * loc configs, 185 client scripts, plus npctypes, sprites and sounds.
 *
 * The `!= incoming` half of each test is what keeps a caller that Gets a value
 * and Adds the same pointer back from freeing the thing it is installing.
 */

void
CacheProvider_SetProfile(
    struct CacheProvider* provider,
    const struct RSCache* profile)
{
    assert(provider);
    assert(profile);
    assert(RSCache_ProfileIsIdentified(profile));
    provider->profile = *profile;
}

void
CacheProvider_InitEngineCaches(struct CacheProvider* provider)
{
    assert(provider);

    provider->derived_clock = 0;
    provider->ui_asset_revision = 0;
    /* The game thread's budgets until the owner sets its own. */
    provider->budgets = CacheProvider_BudgetsDefault();
    provider->budget_mark = 0;
    provider->budget_overruns = 0;
    /* The load-time jit: on, with no platform cache, until the owner says
     * otherwise (CacheProvider_SetCS2Jit). Every provider a test builds thus
     * runs scripts with overlays built in memory. */
    provider->cs2jit_enabled = 1;
    provider->cs2jit = NULL;

    /* Unset until the boot path calls CacheProvider_SetProfile. Decoding through
     * CacheProvider_Profile before that asserts. */
    provider->profile = RSCache_ProfileZero();

    provider->model_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderModel), CACHE_PROVIDER_MODEL_CAPACITY);
    provider->sprite_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSprite), CACHE_PROVIDER_SPRITE_CAPACITY);
    provider->sprite_absent = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSpriteAbsent), CACHE_PROVIDER_SPRITE_ABSENT_CAPACITY);
    provider->obj_absent = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderObjAbsent), CACHE_PROVIDER_OBJ_ABSENT_CAPACITY);
    provider->font_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderFont), CACHE_PROVIDER_FONT_CAPACITY);
    provider->enum_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderEnum), CACHE_PROVIDER_ENUM_CAPACITY);
    provider->struct_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderStruct), CACHE_PROVIDER_STRUCT_CAPACITY);
    provider->param_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderParamType), CACHE_PROVIDER_PARAM_CAPACITY);
    provider->invtype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderInvtype), CACHE_PROVIDER_INVTYPE_CAPACITY);
    provider->componentpack_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderComponentPack), CACHE_PROVIDER_COMPONENTPACK_CAPACITY);
    (void)TorirsLru_Init(&provider->clientscript_lru, CACHE_PROVIDER_CLIENTSCRIPT_CAPACITY, 0);
    provider->clientscript_bound = 0;
    provider->objtype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderObjtype), CACHE_PROVIDER_OBJTYPE_CAPACITY);
    provider->npctype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderNpctype), CACHE_PROVIDER_NPCTYPE_CAPACITY);
    provider->spotanimtype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSpotanimtype), CACHE_PROVIDER_SPOTANIMTYPE_CAPACITY);
    provider->sound_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSound), CACHE_PROVIDER_SOUND_CAPACITY);
    provider->idk_cache =
        cache_provider_hmap_new(sizeof(struct MapEntry_ProviderIdk), CACHE_PROVIDER_IDK_CAPACITY);
    provider->idk_table_loaded = false;
    provider->map_terrain_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderMapTerrain), CACHE_PROVIDER_MAP_TERRAIN_CAPACITY);
    provider->map_scenery_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderMapScenery), CACHE_PROVIDER_MAP_SCENERY_CAPACITY);
    provider->location_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderLocation), CACHE_PROVIDER_LOCATION_CAPACITY);
    provider->flotype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderFlotype), CACHE_PROVIDER_FLOTYPE_CAPACITY);
    provider->underlay_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderFlotype), CACHE_PROVIDER_UNDERLAY_CAPACITY);
    provider->texture_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderTexture), CACHE_PROVIDER_TEXTURE_CAPACITY);
    provider->sprite_name_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSpriteName), CACHE_PROVIDER_SPRITE_NAME_CAPACITY);
    provider->objtype_name_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderObjtypeName), CACHE_PROVIDER_OBJTYPE_NAME_CAPACITY);
    provider->objtypes_all_loaded = false;
    provider->mapelement_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderMapElement), CACHE_PROVIDER_MAPELEMENT_CAPACITY);
    provider->dbrow_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderDbRow), CACHE_PROVIDER_DBROW_CAPACITY);
    provider->dbtable_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderDbTable), CACHE_PROVIDER_DBTABLE_CAPACITY);
    provider->dbindex_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderDbIndex), CACHE_PROVIDER_DBINDEX_CAPACITY);
    provider->worldmap_geography_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderWorldMapGeography),
        CACHE_PROVIDER_WORLDMAP_GEOGRAPHY_CAPACITY);
}

static void cache_provider_retired_free(struct CacheProvider* provider);

void
CacheProvider_FreeEngineCaches(struct CacheProvider* provider)
{
    assert(provider);
    CfgStore_Free(provider->cfgstore);
    provider->cfgstore = NULL;
    /* One block and no pointer in it: freed as one (ModelFacts_Free). */
    ToriMem_Free(ToriMem_Assets(), provider->model_facts);
    provider->model_facts = NULL;
    /* A gather still parked on the re-prime wakes before the trigger's
     * storage goes. */
    ToriRS_Trigger_Retire(&provider->maps_reprime);
    ToriRS_TriggerOwner_End(&provider->reprime_link, 0);

    /* TEMP census: occupancy vs capacity for every provider map, so the
     * CACHE_PROVIDER_*_CAPACITY constants can be set from what a session
     * actually holds instead of from a guess. Runs before the cleanups, which
     * empty the maps and rebuild them at the compiled capacity. */
    CacheProvider_ModelsCleanup(provider);
    CacheProvider_SpritesCleanup(provider);
    CacheProvider_FontsCleanup(provider);
    CacheProvider_EnumsCleanup(provider);
    ToriMem_Free(ToriMem_Assets(), provider->varclan_types.base_type);
    provider->varclan_types.base_type = NULL;
    provider->varclan_types.count = 0;
    CacheProvider_StructsCleanup(provider);
    CacheProvider_ParamsCleanup(provider);
    CacheProvider_InvtypesCleanup(provider);
    CacheProvider_ComponentPacksCleanup(provider);
    CacheProvider_ClientScriptsCleanup(provider);
    CacheProvider_ObjtypesCleanup(provider);
    CacheProvider_NpctypesCleanup(provider);
    CacheProvider_SpotanimtypesCleanup(provider);
    CacheProvider_SoundsCleanup(provider);
    CacheProvider_IdksCleanup(provider);
    CacheProvider_MapTerrainsCleanup(provider);
    CacheProvider_MapSceneryCleanup(provider);
    CacheProvider_LocationsCleanup(provider);
    CacheProvider_FlotypesCleanup(provider);
    CacheProvider_UnderlaysCleanup(provider);
    CacheProvider_TexturesCleanup(provider);
    CacheProvider_MapElementsCleanup(provider);
    CacheProvider_DbRowsCleanup(provider);
    CacheProvider_DbTablesCleanup(provider);
    CacheProvider_DbTableIndexesCleanup(provider);
    cache_provider_retired_free(provider);

    ToriRS_WorldMapAreasFree(provider->worldmap_areas);
    provider->worldmap_areas = NULL;

    cache_provider_hmap_free(provider->model_cache);
    provider->model_cache = NULL;
    ToriMem_Free(ToriMem_Assets(), provider->dropping.ids);
    provider->dropping.ids = NULL;
    cache_provider_hmap_free(provider->sprite_cache);
    provider->sprite_cache = NULL;
    cache_provider_hmap_free(provider->sprite_absent);
    provider->sprite_absent = NULL;
    cache_provider_hmap_free(provider->obj_absent);
    provider->obj_absent = NULL;
    cache_provider_hmap_free(provider->font_cache);
    provider->font_cache = NULL;
    cache_provider_hmap_free(provider->enum_cache);
    provider->enum_cache = NULL;
    cache_provider_hmap_free(provider->struct_cache);
    provider->struct_cache = NULL;
    cache_provider_hmap_free(provider->param_cache);
    provider->param_cache = NULL;
    cache_provider_hmap_free(provider->invtype_cache);
    provider->invtype_cache = NULL;
    cache_provider_hmap_free(provider->componentpack_cache);
    provider->componentpack_cache = NULL;
    CacheProvider_ClientScriptsCleanup(provider);
    TorirsLru_Free(&provider->clientscript_lru);
    cache_provider_hmap_free(provider->objtype_cache);
    provider->objtype_cache = NULL;
    CacheProvider_ObjIndexFree(&provider->objtype_index);
    cache_provider_hmap_free(provider->npctype_cache);
    provider->npctype_cache = NULL;
    cache_provider_hmap_free(provider->spotanimtype_cache);
    provider->spotanimtype_cache = NULL;
    cache_provider_hmap_free(provider->sound_cache);
    provider->sound_cache = NULL;
    cache_provider_hmap_free(provider->idk_cache);
    provider->idk_cache = NULL;
    cache_provider_hmap_free(provider->map_terrain_cache);
    provider->map_terrain_cache = NULL;
    cache_provider_hmap_free(provider->map_scenery_cache);
    provider->map_scenery_cache = NULL;
    cache_provider_hmap_free(provider->location_cache);
    provider->location_cache = NULL;
    cache_provider_hmap_free(provider->flotype_cache);
    provider->flotype_cache = NULL;
    cache_provider_hmap_free(provider->underlay_cache);
    provider->underlay_cache = NULL;
    cache_provider_hmap_free(provider->texture_cache);
    provider->texture_cache = NULL;
    cache_provider_hmap_free(provider->sprite_name_cache);
    provider->sprite_name_cache = NULL;
    cache_provider_hmap_free(provider->objtype_name_cache);
    provider->objtype_name_cache = NULL;
    cache_provider_hmap_free(provider->mapelement_cache);
    provider->mapelement_cache = NULL;
    cache_provider_hmap_free(provider->dbrow_cache);
    provider->dbrow_cache = NULL;
    cache_provider_hmap_free(provider->dbtable_cache);
    provider->dbtable_cache = NULL;
    cache_provider_hmap_free(provider->dbindex_cache);
    provider->dbindex_cache = NULL;

    /* Was missing: the map, and every geography it held, outlived teardown. */
    if( provider->worldmap_geography_cache )
    {
        struct HMapIter* iter = hmap_iter_new(provider->worldmap_geography_cache);
        struct MapEntry_ProviderWorldMapGeography* entry;
        while( (entry = (struct MapEntry_ProviderWorldMapGeography*)hmap_iter_next(iter)) )
        {
            if( !entry->geography )
                continue;
            RSCache_WorldMapGeographyFreeInplace(entry->geography);
            ToriMem_Free(ToriMem_Assets(), entry->geography);
            entry->geography = NULL;
        }
        hmap_iter_free(iter);
        cache_provider_hmap_free(provider->worldmap_geography_cache);
        provider->worldmap_geography_cache = NULL;
    }
}

static void
cache_provider_trim_models(
    struct CacheProvider* provider,
    size_t keep,
    uint64_t held_above);
static void
cache_provider_budget_insert(
    struct CacheProvider* provider,
    struct HMap* map,
    size_t insert_max,
    void (*trim)(struct CacheProvider*, size_t, uint64_t));

void
CacheProvider_ModelAdd(
    struct CacheProvider* provider,
    int model_id,
    struct ToriRS_Model* model)
{
    struct MapEntry_ProviderModel* entry;

    assert(provider);
    assert(model);

    cache_provider_hmap_prepare_insert(&provider->model_cache);
    entry = (struct MapEntry_ProviderModel*)hmap_search(
        provider->model_cache, &model_id, HMAP_INSERT);
    assert(entry && "Model must be inserted into hmap");

    /* A fresh entry has been read by nothing yet; a replaced one keeps its
     * readers. */
    if( entry->id != model_id || !entry->model )
    {
        entry->build_read = false;
        entry->other_use = false;
    }
    entry->id = model_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->model && entry->model != model )
    {
        ToriRS_ModelFree(entry->model);
        cache_provider_assets_dropped(provider);
    }
    entry->model = model;
    entry->last_used = ++provider->derived_clock;
    cache_provider_ui_assets_changed(provider);
    cache_provider_budget_insert(
        provider, provider->model_cache, provider->budgets.model_insert_max, cache_provider_trim_models);
}

struct ToriRS_Model*
CacheProvider_ModelGet(
    struct CacheProvider* provider,
    int model_id)
{
    struct MapEntry_ProviderModel* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderModel*)hmap_search(
        provider->model_cache, &model_id, HMAP_FIND);
    if( !entry )
    {
        return NULL;
    }
    entry->last_used = ++provider->derived_clock;
    entry->other_use = true;
    return entry->model;
}

/* The entry, its recency bumped, and nothing said about who read it. */
static struct MapEntry_ProviderModel*
cache_provider_model_find(
    struct CacheProvider* provider,
    int model_id)
{
    struct MapEntry_ProviderModel* entry;

    assert(provider);
    entry = (struct MapEntry_ProviderModel*)hmap_search(
        provider->model_cache, &model_id, HMAP_FIND);
    if( entry )
        entry->last_used = ++provider->derived_clock;
    return entry;
}

bool
CacheProvider_ModelFactsUnkept(struct CacheProvider const* provider)
{
    assert(provider);
    return provider->model_facts_name[0] && provider->model_facts &&
           provider->model_facts->known_count > provider->model_facts_kept;
}

struct ToriRS_Model*
CacheProvider_ModelGetForBuild(
    struct CacheProvider* provider,
    int model_id)
{
    struct MapEntry_ProviderModel* entry = cache_provider_model_find(provider, model_id);

    if( !entry )
        return NULL;
    entry->build_read = true;
    return entry->model;
}

bool
CacheProvider_ModelHas(
    struct CacheProvider* provider,
    int model_id)
{
    /* A presence test is not a read: the loaders and the assets table ask
     * it for every model, a build's and an entity's alike. */
    return cache_provider_model_find(provider, model_id) != NULL;
}

/* Is it one the drop under way takes? */
static bool
cache_provider_model_doomed(
    struct CacheProvider* provider,
    struct MapEntry_ProviderModel const* entry)
{
    uint8_t const* use;
    int use_count;

    if( provider->dropping.keep_use_mask == CACHE_PROVIDER_DROP_BUILD_ONLY )
        /* Only what a build read and nothing else did: a model loaded for a
         * loc change or an entity that has not read it yet stays. */
        return entry->build_read && !entry->other_use;
    /* Only a cache that records model use can say what to keep. */
    assert(provider->vtable->ModelUseFlags);
    use = provider->vtable->ModelUseFlags(provider, &use_count);
    /* The version list is a boot archive: resident by the first build. */
    assert(use);
    /* A model past the table has no use recorded: nothing keeps it. */
    if( entry->id < 0 || entry->id >= use_count )
        return true;
    return (use[entry->id] & provider->dropping.keep_use_mask) == 0;
}

void
CacheProvider_DropModelsBegin(
    struct CacheProvider* provider,
    int keep_use_mask)
{
    struct CacheProviderDropping* dropping;
    struct HMapIter* iter;
    struct MapEntry_ProviderModel* entry;

    assert(provider);
    assert(keep_use_mask >= CACHE_PROVIDER_DROP_BUILD_ONLY);
    assert(keep_use_mask <= 0xFF);
    /* A staged build still reads (CacheProvider_TrimHold): the drop waits for
     * the last release. */
    if( provider->trim_hold > 0 )
    {
        if( keep_use_mask == CACHE_PROVIDER_DROP_BUILD_ONLY )
            provider->build_models_drop_pending = true;
        else
            provider->scene_models_cleanup_pending = keep_use_mask + 1;
        return;
    }
    if( keep_use_mask == CACHE_PROVIDER_DROP_BUILD_ONLY )
        provider->build_models_drop_pending = false;
    else
        provider->scene_models_cleanup_pending = 0;
    dropping = &provider->dropping;
    ToriMem_Free(ToriMem_Assets(), dropping->ids);
    memset(dropping, 0, sizeof(*dropping));
    dropping->keep_use_mask = keep_use_mask;
    if( !provider->model_cache || provider->model_cache->size == 0 )
        return;
    dropping->ids = ToriMem_Alloc(
        ToriMem_Assets(), (size_t)provider->model_cache->size * sizeof(*dropping->ids));
    assert(dropping->ids);
    iter = hmap_iter_new(provider->model_cache);
    while( (entry = (struct MapEntry_ProviderModel*)hmap_iter_next(iter)) )
        if( cache_provider_model_doomed(provider, entry) )
            dropping->ids[dropping->count++] = entry->id;
    hmap_iter_free(iter);
}

int
CacheProvider_DropModelsSome(
    struct CacheProvider* provider,
    int most)
{
    struct CacheProviderDropping* dropping;
    int dropped = 0;

    assert(provider);
    assert(most > 0);
    dropping = &provider->dropping;
    for( ; most > 0 && dropping->next < dropping->count; most--, dropping->next++ )
    {
        struct MapEntry_ProviderModel* entry = (struct MapEntry_ProviderModel*)hmap_search(
            provider->model_cache, &dropping->ids[dropping->next], HMAP_FIND);

        /* It may have been read by another since it was listed, or be gone. */
        if( !entry || !cache_provider_model_doomed(provider, entry) )
            continue;
        entry = (struct MapEntry_ProviderModel*)hmap_search(
            provider->model_cache, &dropping->ids[dropping->next], HMAP_REMOVE);
        if( entry->model )
            ToriRS_ModelFree(entry->model);
        dropped++;
    }
    if( dropping->keep_use_mask == CACHE_PROVIDER_DROP_BUILD_ONLY )
        provider->build_models_dropped += dropped;
    else
        provider->scene_models_dropped += dropped;
    if( dropped > 0 )
        cache_provider_assets_dropped(provider);
    if( dropping->next < dropping->count )
        return dropping->count - dropping->next;
    ToriMem_Free(ToriMem_Assets(), dropping->ids);
    memset(dropping, 0, sizeof(*dropping));
    return 0;
}

void
CacheProvider_DropBuildOnlyModels(struct CacheProvider* provider)
{
    CacheProvider_DropModelsBegin(provider, CACHE_PROVIDER_DROP_BUILD_ONLY);
    (void)CacheProvider_DropModelsSome(provider, INT_MAX);
}

void
CacheProvider_CleanupSceneModels(
    struct CacheProvider* provider,
    int keep_use_mask)
{
    assert(keep_use_mask >= 0);
    CacheProvider_DropModelsBegin(provider, keep_use_mask);
    (void)CacheProvider_DropModelsSome(provider, INT_MAX);
}

/*
 * Evict the least recently used entries of one cache until `keep` remain.
 *
 * hmap has no ordered iteration, so this is a select-the-k-oldest pass: walk
 * once to find the last_used threshold that leaves `keep` entries above it,
 * then walk again removing everything at or below it. Both walks are over a
 * cache measured in thousands of entries and run once per world build, so the
 * two passes are cheaper than maintaining an intrusive list on every get.
 */
static int
cache_provider_cmp_u64(const void* lhs, const void* rhs)
{
    const uint64_t a = *(const uint64_t*)lhs;
    const uint64_t b = *(const uint64_t*)rhs;
    return (a > b) - (a < b);
}

static uint64_t
cache_provider_lru_threshold(
    struct HMap* map,
    size_t entry_size,
    size_t last_used_offset,
    size_t keep)
{
    struct HMapIter* iter;
    void* raw;
    uint64_t* stamps;
    size_t count = 0;
    uint64_t threshold;

    (void)entry_size;
    if( map->size <= keep )
        return 0;

    stamps = ToriMem_Alloc(ToriMem_Assets(), (size_t)map->size * sizeof(*stamps));
    assert(stamps);

    iter = hmap_iter_new(map);
    while( (raw = hmap_iter_next(iter)) && count < (size_t)map->size )
        stamps[count++] = *(uint64_t*)((char*)raw + last_used_offset);
    hmap_iter_free(iter);

    if( count <= keep )
    {
        ToriMem_Free(ToriMem_Assets(), stamps);
        return 0;
    }

    /* The (count - keep)th smallest stamp is the cutoff. */
    qsort(stamps, count, sizeof(*stamps), cache_provider_cmp_u64);
    threshold = stamps[count - keep - 1];
    ToriMem_Free(ToriMem_Assets(), stamps);
    return threshold;
}

static void
cache_provider_trim_models(
    struct CacheProvider* provider,
    size_t keep,
    uint64_t held_above)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderModel* entry;
    uint64_t threshold;
    int* doomed;
    int doomed_count = 0;

    if( !provider->model_cache || (size_t)provider->model_cache->size <= keep )
        return;

    threshold = cache_provider_lru_threshold(
        provider->model_cache,
        sizeof(*entry),
        offsetof(struct MapEntry_ProviderModel, last_used),
        keep);
    /* Nothing touched since the budget mark goes (CacheProvider_BudgetMark). */
    if( threshold > held_above )
        threshold = held_above;
    if( threshold == 0 )
        return;

    /* Removing during iteration would disturb the probe sequence, so collect
     * the keys first and delete afterwards. */
    doomed = ToriMem_Alloc(ToriMem_Assets(), (size_t)provider->model_cache->size * sizeof(*doomed));
    assert(doomed);

    iter = hmap_iter_new(provider->model_cache);
    while( (entry = (struct MapEntry_ProviderModel*)hmap_iter_next(iter)) )
    {
        if( entry->last_used <= threshold )
            doomed[doomed_count++] = entry->id;
    }
    hmap_iter_free(iter);

    for( int i = 0; i < doomed_count; i++ )
    {
        entry = (struct MapEntry_ProviderModel*)hmap_search(
            provider->model_cache, &doomed[i], HMAP_REMOVE);
        if( entry && entry->model )
            ToriRS_ModelFree(entry->model);
    }
    if( doomed_count > 0 )
    {
        cache_provider_ui_assets_changed(provider);
        cache_provider_assets_dropped(provider);
    }
    ToriMem_Free(ToriMem_Assets(), doomed);
}

static void
cache_provider_trim_sprites(
    struct CacheProvider* provider,
    size_t keep,
    uint64_t held_above)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderSprite* entry;
    uint64_t threshold;
    int* doomed;
    int doomed_count = 0;

    if( !provider->sprite_cache || (size_t)provider->sprite_cache->size <= keep )
        return;

    threshold = cache_provider_lru_threshold(
        provider->sprite_cache,
        sizeof(*entry),
        offsetof(struct MapEntry_ProviderSprite, last_used),
        keep);
    /* Nothing touched since the budget mark goes (CacheProvider_BudgetMark). */
    if( threshold > held_above )
        threshold = held_above;
    if( threshold == 0 )
        return;

    doomed =
        ToriMem_Alloc(ToriMem_Assets(), (size_t)provider->sprite_cache->size * sizeof(*doomed));
    assert(doomed);

    iter = hmap_iter_new(provider->sprite_cache);
    while( (entry = (struct MapEntry_ProviderSprite*)hmap_iter_next(iter)) )
    {
        if( entry->last_used <= threshold )
            doomed[doomed_count++] = entry->id;
    }
    hmap_iter_free(iter);

    for( int i = 0; i < doomed_count; i++ )
    {
        entry = (struct MapEntry_ProviderSprite*)hmap_search(
            provider->sprite_cache, &doomed[i], HMAP_REMOVE);
        if( entry && entry->sprite )
            ToriRS_SpriteFree(entry->sprite);
    }
    if( doomed_count > 0 )
        cache_provider_ui_assets_changed(provider);
    ToriMem_Free(ToriMem_Assets(), doomed);
}

static void
cache_provider_trim_map_terrain(
    struct CacheProvider* provider,
    size_t keep,
    uint64_t held_above)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderMapTerrain* entry;
    uint64_t threshold;
    int* doomed;
    int doomed_count = 0;

    if( !provider->map_terrain_cache || (size_t)provider->map_terrain_cache->size <= keep )
        return;

    threshold = cache_provider_lru_threshold(
        provider->map_terrain_cache,
        sizeof(*entry),
        offsetof(struct MapEntry_ProviderMapTerrain, last_used),
        keep);
    /* Nothing touched since the budget mark goes (CacheProvider_BudgetMark). */
    if( threshold > held_above )
        threshold = held_above;
    if( threshold == 0 )
        return;

    doomed = ToriMem_Alloc(
        ToriMem_Assets(), (size_t)provider->map_terrain_cache->size * sizeof(*doomed));
    assert(doomed);

    iter = hmap_iter_new(provider->map_terrain_cache);
    while( (entry = (struct MapEntry_ProviderMapTerrain*)hmap_iter_next(iter)) )
    {
        if( entry->last_used <= threshold )
            doomed[doomed_count++] = entry->id;
    }
    hmap_iter_free(iter);

    for( int i = 0; i < doomed_count; i++ )
    {
        entry = (struct MapEntry_ProviderMapTerrain*)hmap_search(
            provider->map_terrain_cache, &doomed[i], HMAP_REMOVE);
        if( entry && entry->terrain )
            ToriRS_MapTerrainFree(entry->terrain);
    }
    ToriMem_Free(ToriMem_Assets(), doomed);
}

static void
cache_provider_trim_map_scenery(
    struct CacheProvider* provider,
    size_t keep,
    uint64_t held_above)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderMapScenery* entry;
    uint64_t threshold;
    int* doomed;
    int doomed_count = 0;

    if( !provider->map_scenery_cache || (size_t)provider->map_scenery_cache->size <= keep )
        return;

    threshold = cache_provider_lru_threshold(
        provider->map_scenery_cache,
        sizeof(*entry),
        offsetof(struct MapEntry_ProviderMapScenery, last_used),
        keep);
    /* Nothing touched since the budget mark goes (CacheProvider_BudgetMark). */
    if( threshold > held_above )
        threshold = held_above;
    if( threshold == 0 )
        return;

    doomed = ToriMem_Alloc(
        ToriMem_Assets(), (size_t)provider->map_scenery_cache->size * sizeof(*doomed));
    assert(doomed);

    iter = hmap_iter_new(provider->map_scenery_cache);
    while( (entry = (struct MapEntry_ProviderMapScenery*)hmap_iter_next(iter)) )
    {
        if( entry->last_used <= threshold )
            doomed[doomed_count++] = entry->id;
    }
    hmap_iter_free(iter);

    for( int i = 0; i < doomed_count; i++ )
    {
        entry = (struct MapEntry_ProviderMapScenery*)hmap_search(
            provider->map_scenery_cache, &doomed[i], HMAP_REMOVE);
        if( entry && entry->locs )
            ToriRS_MapLocsFree(entry->locs);
    }
    ToriMem_Free(ToriMem_Assets(), doomed);
}

/* The location configs past `keep`, least recently used first (only an
 * instance that bounds them stamps them: CacheProviderBudgets::location_keep),
 * never one touched after `held_above`. */
static void
cache_provider_trim_locations(
    struct CacheProvider* provider,
    size_t keep,
    uint64_t held_above)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderLocation* entry;
    uint64_t threshold;
    int* doomed;
    int doomed_count = 0;

    assert(keep != CACHE_PROVIDER_LOCATION_KEEP_ALL);
    if( !provider->location_cache || (size_t)provider->location_cache->size <= keep )
        return;

    threshold = cache_provider_lru_threshold(
        provider->location_cache,
        sizeof(*entry),
        offsetof(struct MapEntry_ProviderLocation, last_used),
        keep);
    if( threshold > held_above )
        threshold = held_above;
    if( threshold == 0 )
        return;

    doomed = ToriMem_Alloc(ToriMem_Assets(), (size_t)provider->location_cache->size * sizeof(*doomed));
    assert(doomed);

    iter = hmap_iter_new(provider->location_cache);
    while( (entry = (struct MapEntry_ProviderLocation*)hmap_iter_next(iter)) )
    {
        if( entry->last_used <= threshold )
            doomed[doomed_count++] = entry->id;
    }
    hmap_iter_free(iter);

    for( int i = 0; i < doomed_count; i++ )
    {
        entry = (struct MapEntry_ProviderLocation*)hmap_search(
            provider->location_cache, &doomed[i], HMAP_REMOVE);
        if( entry && entry->location )
            ToriRS_LocationFree(entry->location);
    }
    ToriMem_Free(ToriMem_Assets(), doomed);
}

void
CacheProvider_TrimDerivedCaches(struct CacheProvider* provider)
{
    assert(provider);
    if( provider->trim_hold > 0 )
    {
        provider->trims_held++;
        return;
    }
    /* Between builds: nothing is held. */
    cache_provider_trim_models(provider, provider->budgets.model_keep, UINT64_MAX);
    cache_provider_trim_sprites(provider, provider->budgets.sprite_keep, UINT64_MAX);
    cache_provider_trim_map_terrain(provider, provider->budgets.map_square_keep, UINT64_MAX);
    cache_provider_trim_map_scenery(provider, provider->budgets.map_square_keep, UINT64_MAX);
    if( provider->budgets.location_keep != CACHE_PROVIDER_LOCATION_KEEP_ALL )
    {
        cache_provider_trim_locations(
            provider,
            provider->budgets.location_keep,
            provider->budgets.location_hold_last ? provider->location_mark : UINT64_MAX);
        provider->location_mark = provider->derived_clock;
    }
}

void
CacheProvider_TrimBuildInputs(struct CacheProvider* provider)
{
    assert(provider);
    if( provider->trim_hold > 0 )
    {
        provider->trims_held++;
        return;
    }
    cache_provider_trim_models(provider, provider->budgets.model_keep, UINT64_MAX);
    cache_provider_trim_map_terrain(provider, provider->budgets.map_square_keep, UINT64_MAX);
    cache_provider_trim_map_scenery(provider, provider->budgets.map_square_keep, UINT64_MAX);
}

/* ---- the instance's budgets (struct CacheProviderBudgets) ---------------- */

struct CacheProviderBudgets
CacheProvider_BudgetsDefault(void)
{
    struct CacheProviderBudgets b;

    memset(&b, 0, sizeof(b));
    b.model_keep = CACHE_PROVIDER_MODEL_KEEP;
    b.sprite_keep = CACHE_PROVIDER_SPRITE_KEEP;
    b.map_square_keep = CACHE_PROVIDER_MAP_SQUARE_KEEP;
    b.location_keep = CACHE_PROVIDER_LOCATION_KEEP_ALL;
    return b;
}

void
CacheProvider_SetBudgets(
    struct CacheProvider* provider,
    struct CacheProviderBudgets const* budgets)
{
    assert(provider);
    assert(budgets);
    assert(budgets->model_insert_max == 0 || budgets->model_insert_max >= budgets->model_keep);
    assert(budgets->sprite_insert_max == 0 || budgets->sprite_insert_max >= budgets->sprite_keep);
    assert(budgets->map_square_insert_max == 0 || budgets->map_square_insert_max >= budgets->map_square_keep);
    provider->budgets = *budgets;
}

void
CacheProvider_SetAudioLoads(
    struct CacheProvider* provider,
    struct CacheProviderAudioLoads const* loads)
{
    assert(provider);
    assert(loads);
    assert(!provider->audio_loads);
    provider->audio_loads = loads;
}

void
CacheProvider_SetBootMark(
    struct CacheProvider* provider,
    void (*fn)(void* user, char const* name),
    void* user)
{
    assert(provider);
    assert(fn);
    assert(!provider->boot_mark);
    provider->boot_mark = fn;
    provider->boot_mark_user = user;
}

void
CacheProvider_BootMark(
    struct CacheProvider* provider,
    char const* name)
{
    assert(provider);
    assert(name);
    if( provider->boot_mark )
        provider->boot_mark(provider->boot_mark_user, name);
}

void
CacheProvider_BudgetMark(struct CacheProvider* provider)
{
    assert(provider);
    provider->budget_mark = provider->derived_clock;
}

/* An insert took `map` to `size`: past a ceiling, evict what is not held down
 * to three quarters of it (so the next insert does not sort again), and count
 * an overrun when only held entries were left. */
static void
cache_provider_budget_insert(
    struct CacheProvider* provider,
    struct HMap* map,
    size_t insert_max,
    void (*trim)(struct CacheProvider*, size_t, uint64_t))
{
    assert(provider);
    assert(map);
    assert(trim);
    if( insert_max == 0 || (size_t)map->size <= insert_max )
        return;
    trim(provider, insert_max - insert_max / 4, provider->budget_mark);
    if( (size_t)map->size > insert_max )
        provider->budget_overruns++;
}

void
CacheProvider_TrimHold(struct CacheProvider* provider)
{
    assert(provider);
    provider->trim_hold++;
}

void
CacheProvider_TrimRelease(struct CacheProvider* provider)
{
    assert(provider);
    assert(provider->trim_hold > 0);
    provider->trim_hold--;
    if( provider->trim_hold == 0 && provider->build_models_drop_pending )
        CacheProvider_DropBuildOnlyModels(provider);
    if( provider->trim_hold == 0 && provider->scene_models_cleanup_pending )
        CacheProvider_CleanupSceneModels(provider, provider->scene_models_cleanup_pending - 1);
}

void
CacheProvider_ModelsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderModel* entry;
    bool changed;

    assert(provider);
    if( !provider->model_cache )
        return;
    changed = provider->model_cache->size > 0;

    iter = hmap_iter_new(provider->model_cache);
    while( (entry = (struct MapEntry_ProviderModel*)hmap_iter_next(iter)) )
    {
        if( entry->model )
            ToriRS_ModelFree(entry->model);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->model_cache);
    provider->model_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderModel), CACHE_PROVIDER_MODEL_CAPACITY);
    if( changed )
    {
        cache_provider_ui_assets_changed(provider);
        cache_provider_assets_dropped(provider);
    }
}

void
CacheProvider_SpriteAdd(
    struct CacheProvider* provider,
    int sprite_id,
    struct ToriRS_Sprite* sprite)
{
    struct MapEntry_ProviderSprite* entry;

    assert(provider);
    assert(sprite);

    cache_provider_hmap_prepare_insert(&provider->sprite_cache);
    entry = (struct MapEntry_ProviderSprite*)hmap_search(
        provider->sprite_cache, &sprite_id, HMAP_INSERT);
    assert(entry && "Sprite must be inserted into hmap");

    entry->id = sprite_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->sprite && entry->sprite != sprite )
        ToriRS_SpriteFree(entry->sprite);
    entry->sprite = sprite;
    entry->last_used = ++provider->derived_clock;
    cache_provider_ui_assets_changed(provider);
    cache_provider_budget_insert(
        provider, provider->sprite_cache, provider->budgets.sprite_insert_max, cache_provider_trim_sprites);
}

struct ToriRS_Sprite*
CacheProvider_SpriteGet(
    struct CacheProvider* provider,
    int sprite_id)
{
    struct MapEntry_ProviderSprite* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderSprite*)hmap_search(
        provider->sprite_cache, &sprite_id, HMAP_FIND);
    if( !entry )
    {
        return NULL;
    }
    entry->last_used = ++provider->derived_clock;
    return entry->sprite;
}

bool
CacheProvider_SpriteHas(
    struct CacheProvider* provider,
    int sprite_id)
{
    return CacheProvider_SpriteGet(provider, sprite_id) != NULL;
}

void
CacheProvider_SpriteMarkAbsent(
    struct CacheProvider* provider,
    int sprite_id)
{
    struct MapEntry_ProviderSpriteAbsent* entry;

    assert(provider);
    assert(provider->sprite_absent);
    cache_provider_hmap_prepare_insert(&provider->sprite_absent);
    entry = (struct MapEntry_ProviderSpriteAbsent*)hmap_search(
        provider->sprite_absent, &sprite_id, HMAP_INSERT);
    assert(entry && "Absent sprite id must be inserted into hmap");
    entry->id = sprite_id;
}

bool
CacheProvider_SpriteAbsent(
    struct CacheProvider* provider,
    int sprite_id)
{
    assert(provider);
    assert(provider->sprite_absent);
    return hmap_search(provider->sprite_absent, &sprite_id, HMAP_FIND) != NULL;
}

void
CacheProvider_ObjtypeMarkAbsent(
    struct CacheProvider* provider,
    int obj_id)
{
    struct MapEntry_ProviderObjAbsent* entry;

    assert(provider);
    assert(provider->obj_absent);
    cache_provider_hmap_prepare_insert(&provider->obj_absent);
    entry = (struct MapEntry_ProviderObjAbsent*)hmap_search(
        provider->obj_absent, &obj_id, HMAP_INSERT);
    assert(entry && "Absent obj id must be inserted into hmap");
    entry->id = obj_id;
}

bool
CacheProvider_ObjtypeAbsent(
    struct CacheProvider* provider,
    int obj_id)
{
    assert(provider);
    assert(provider->obj_absent);
    return hmap_search(provider->obj_absent, &obj_id, HMAP_FIND) != NULL;
}

static int
sprite_name_hash(char const* archive_name)
{
    char buf[64];
    size_t n;

    assert(archive_name);
    n = strlen(archive_name);
    if( n >= sizeof(buf) )
        n = sizeof(buf) - 1;
    memcpy(buf, archive_name, n);
    buf[n] = '\0';
    return RSCache_ArchiveNameHashDat2(buf);
}

void
CacheProvider_SpriteNameMapPut(
    struct CacheProvider* provider,
    char const* archive_name,
    int sprite_id)
{
    struct MapEntry_ProviderSpriteName* entry;
    int name_hash;

    assert(provider);
    assert(archive_name);
    assert(provider->sprite_name_cache);
    /* CACHE_PROVIDER_SPRITE_ABSENT is a recordable answer; -1 is not — it is
     * the lookup's own "never asked" and storing it would freeze that. */
    if( sprite_id < 0 && sprite_id != CACHE_PROVIDER_SPRITE_ABSENT )
        return;

    name_hash = sprite_name_hash(archive_name);
    cache_provider_hmap_prepare_insert(&provider->sprite_name_cache);
    entry = (struct MapEntry_ProviderSpriteName*)hmap_search(
        provider->sprite_name_cache, &name_hash, HMAP_INSERT);
    assert(entry && "Sprite name must be inserted into hmap");
    entry->name_hash = name_hash;
    entry->sprite_id = sprite_id;
}

int
CacheProvider_SpriteIdByName(
    struct CacheProvider* provider,
    char const* archive_name)
{
    struct MapEntry_ProviderSpriteName* entry;
    int name_hash;

    assert(provider);
    if( !provider->sprite_name_cache )
        return -1;
    assert(archive_name);
    name_hash = sprite_name_hash(archive_name);
    entry = (struct MapEntry_ProviderSpriteName*)hmap_search(
        provider->sprite_name_cache, &name_hash, HMAP_FIND);
    if( !entry )
        return -1;
    return entry->sprite_id;
}

void
CacheProvider_SpriteRemove(
    struct CacheProvider* provider,
    int sprite_id)
{
    struct MapEntry_ProviderSprite* entry;

    assert(provider);
    assert(sprite_id >= 0);
    assert(provider->sprite_cache);

    entry = (struct MapEntry_ProviderSprite*)hmap_search(
        provider->sprite_cache, &sprite_id, HMAP_REMOVE);
    if( !entry )
        return;
    if( entry->sprite )
        ToriRS_SpriteFree(entry->sprite);
    cache_provider_ui_assets_changed(provider);
}

void
CacheProvider_SpriteNameMapRemove(
    struct CacheProvider* provider,
    char const* archive_name)
{
    int name_hash;

    assert(provider);
    assert(archive_name);
    assert(provider->sprite_name_cache);

    name_hash = sprite_name_hash(archive_name);
    (void)hmap_search(provider->sprite_name_cache, &name_hash, HMAP_REMOVE);
}

void
CacheProvider_SpritesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderSprite* entry;
    bool changed;

    assert(provider);
    if( !provider->sprite_cache )
        return;
    changed = provider->sprite_cache->size > 0;

    iter = hmap_iter_new(provider->sprite_cache);
    while( (entry = (struct MapEntry_ProviderSprite*)hmap_iter_next(iter)) )
    {
        if( entry->sprite )
            ToriRS_SpriteFree(entry->sprite);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->sprite_cache);
    provider->sprite_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSprite), CACHE_PROVIDER_SPRITE_CAPACITY);
    if( changed )
        cache_provider_ui_assets_changed(provider);
}

void
CacheProvider_FontAdd(
    struct CacheProvider* provider,
    int font_id,
    struct ToriRS_Font* font)
{
    struct MapEntry_ProviderFont* entry;

    assert(provider);
    assert(font);

    cache_provider_hmap_prepare_insert(&provider->font_cache);
    entry =
        (struct MapEntry_ProviderFont*)hmap_search(provider->font_cache, &font_id, HMAP_INSERT);
    assert(entry && "Font must be inserted into hmap");

    entry->id = font_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->font && entry->font != font )
        ToriRS_FontFree(entry->font);
    entry->font = font;
    cache_provider_ui_assets_changed(provider);
}

struct ToriRS_Font*
CacheProvider_FontGet(
    struct CacheProvider* provider,
    int font_id)
{
    struct MapEntry_ProviderFont* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderFont*)hmap_search(provider->font_cache, &font_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->font;
}

bool
CacheProvider_FontHas(
    struct CacheProvider* provider,
    int font_id)
{
    return CacheProvider_FontGet(provider, font_id) != NULL;
}

void
CacheProvider_FontsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderFont* entry;
    bool changed;

    assert(provider);
    if( !provider->font_cache )
        return;
    changed = provider->font_cache->size > 0;

    iter = hmap_iter_new(provider->font_cache);
    while( (entry = (struct MapEntry_ProviderFont*)hmap_iter_next(iter)) )
    {
        if( entry->font )
            ToriRS_FontFree(entry->font);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->font_cache);
    provider->font_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderFont), CACHE_PROVIDER_FONT_CAPACITY);
    if( changed )
        cache_provider_ui_assets_changed(provider);
}

void
CacheProvider_EnumAdd(
    struct CacheProvider* provider,
    int enum_id,
    struct ToriRS_Enum* e)
{
    struct MapEntry_ProviderEnum* entry;

    assert(provider);
    assert(e);

    cache_provider_hmap_prepare_insert(&provider->enum_cache);
    entry =
        (struct MapEntry_ProviderEnum*)hmap_search(provider->enum_cache, &enum_id, HMAP_INSERT);
    assert(entry && "Enum must be inserted into hmap");

    entry->id = enum_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->e && entry->e != e )
        ToriRS_EnumFree(entry->e);
    entry->e = e;
}

struct ToriRS_Enum*
CacheProvider_EnumGet(
    struct CacheProvider* provider,
    int enum_id)
{
    struct MapEntry_ProviderEnum* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderEnum*)hmap_search(provider->enum_cache, &enum_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->e;
}

bool
CacheProvider_EnumHas(
    struct CacheProvider* provider,
    int enum_id)
{
    return CacheProvider_EnumGet(provider, enum_id) != NULL;
}

void
CacheProvider_EnumsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderEnum* entry;

    assert(provider);
    if( !provider->enum_cache )
        return;

    iter = hmap_iter_new(provider->enum_cache);
    while( (entry = (struct MapEntry_ProviderEnum*)hmap_iter_next(iter)) )
    {
        if( entry->e )
            ToriRS_EnumFree(entry->e);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->enum_cache);
    provider->enum_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderEnum), CACHE_PROVIDER_ENUM_CAPACITY);
}

void
CacheProvider_StructAdd(
    struct CacheProvider* provider,
    int struct_id,
    struct ToriRS_Struct* s)
{
    struct MapEntry_ProviderStruct* entry;

    assert(provider);
    assert(s);

    cache_provider_hmap_prepare_insert(&provider->struct_cache);
    entry = (struct MapEntry_ProviderStruct*)hmap_search(
        provider->struct_cache, &struct_id, HMAP_INSERT);
    assert(entry && "Struct must be inserted into hmap");

    entry->id = struct_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->s && entry->s != s )
        ToriRS_StructFree(entry->s);
    entry->s = s;
}

struct ToriRS_Struct*
CacheProvider_StructGet(
    struct CacheProvider* provider,
    int struct_id)
{
    struct MapEntry_ProviderStruct* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderStruct*)hmap_search(
        provider->struct_cache, &struct_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->s;
}

bool
CacheProvider_StructHas(
    struct CacheProvider* provider,
    int struct_id)
{
    return CacheProvider_StructGet(provider, struct_id) != NULL;
}

void
CacheProvider_StructsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderStruct* entry;

    assert(provider);
    if( !provider->struct_cache )
        return;

    iter = hmap_iter_new(provider->struct_cache);
    while( (entry = (struct MapEntry_ProviderStruct*)hmap_iter_next(iter)) )
    {
        if( entry->s )
            ToriRS_StructFree(entry->s);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->struct_cache);
    provider->struct_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderStruct), CACHE_PROVIDER_STRUCT_CAPACITY);
}

void
CacheProvider_ParamAdd(
    struct CacheProvider* provider,
    int param_id,
    struct ToriRS_ParamType* param)
{
    struct MapEntry_ProviderParamType* entry;

    assert(provider);
    assert(param);

    cache_provider_hmap_prepare_insert(&provider->param_cache);
    entry = (struct MapEntry_ProviderParamType*)hmap_search(
        provider->param_cache, &param_id, HMAP_INSERT);
    assert(entry && "Param must be inserted into hmap");

    entry->id = param_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->param && entry->param != param )
        ToriRS_ParamTypeFree(entry->param);
    entry->param = param;
}

struct ToriRS_ParamType*
CacheProvider_ParamGet(
    struct CacheProvider* provider,
    int param_id)
{
    struct MapEntry_ProviderParamType* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderParamType*)hmap_search(
        provider->param_cache, &param_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->param;
}

bool
CacheProvider_ParamHas(
    struct CacheProvider* provider,
    int param_id)
{
    return CacheProvider_ParamGet(provider, param_id) != NULL;
}

void
CacheProvider_ParamsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderParamType* entry;

    assert(provider);
    if( !provider->param_cache )
        return;

    iter = hmap_iter_new(provider->param_cache);
    while( (entry = (struct MapEntry_ProviderParamType*)hmap_iter_next(iter)) )
    {
        if( entry->param )
            ToriRS_ParamTypeFree(entry->param);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->param_cache);
    provider->param_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderParamType), CACHE_PROVIDER_PARAM_CAPACITY);
}

void
CacheProvider_InvtypeAdd(
    struct CacheProvider* provider,
    int inv_id,
    int size)
{
    struct MapEntry_ProviderInvtype* entry;

    assert(provider);
    assert(provider->invtype_cache);
    assert(inv_id >= 0);
    assert(size >= 0);

    cache_provider_hmap_prepare_insert(&provider->invtype_cache);
    entry = (struct MapEntry_ProviderInvtype*)hmap_search(
        provider->invtype_cache, &inv_id, HMAP_INSERT);
    assert(entry && "Inventory type must be inserted into hmap");

    entry->id = inv_id;
    entry->size = size;
}

bool
CacheProvider_InvtypeGet(
    struct CacheProvider* provider,
    int inv_id,
    int* out_size)
{
    struct MapEntry_ProviderInvtype* entry;

    assert(provider);
    assert(out_size);
    *out_size = 0;
    if( !provider->invtype_cache || inv_id < 0 )
        return false;

    entry = (struct MapEntry_ProviderInvtype*)hmap_search(
        provider->invtype_cache, &inv_id, HMAP_FIND);
    if( !entry )
        return false;
    *out_size = entry->size;
    return true;
}

void
CacheProvider_InvtypesCleanup(struct CacheProvider* provider)
{
    assert(provider);
    if( !provider->invtype_cache )
        return;

    cache_provider_hmap_free(provider->invtype_cache);
    provider->invtype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderInvtype), CACHE_PROVIDER_INVTYPE_CAPACITY);
}

void
CacheProvider_DbRowAdd(
    struct CacheProvider* provider,
    int row_id,
    struct RSCache_Dat2ConfigDbRow* row)
{
    struct MapEntry_ProviderDbRow* entry;

    assert(provider);
    assert(row);

    cache_provider_hmap_prepare_insert(&provider->dbrow_cache);
    entry =
        (struct MapEntry_ProviderDbRow*)hmap_search(provider->dbrow_cache, &row_id, HMAP_INSERT);
    assert(entry && "DbRow must be inserted into hmap");

    entry->id = row_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->row && entry->row != row )
        ToriRS_DbRowFree(entry->row);
    entry->row = row;
}

struct RSCache_Dat2ConfigDbRow*
CacheProvider_DbRowGet(
    struct CacheProvider* provider,
    int row_id)
{
    struct MapEntry_ProviderDbRow* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderDbRow*)hmap_search(provider->dbrow_cache, &row_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->row;
}

bool
CacheProvider_DbRowHas(
    struct CacheProvider* provider,
    int row_id)
{
    return CacheProvider_DbRowGet(provider, row_id) != NULL;
}

void
CacheProvider_DbRowsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderDbRow* entry;

    assert(provider);
    if( !provider->dbrow_cache )
        return;

    iter = hmap_iter_new(provider->dbrow_cache);
    while( (entry = (struct MapEntry_ProviderDbRow*)hmap_iter_next(iter)) )
    {
        if( entry->row )
            ToriRS_DbRowFree(entry->row);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->dbrow_cache);
    provider->dbrow_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderDbRow), CACHE_PROVIDER_DBROW_CAPACITY);
}

void
CacheProvider_DbTableAdd(
    struct CacheProvider* provider,
    int table_id,
    struct RSCache_Dat2ConfigDbTable* table)
{
    struct MapEntry_ProviderDbTable* entry;

    assert(provider);
    assert(table);

    cache_provider_hmap_prepare_insert(&provider->dbtable_cache);
    entry = (struct MapEntry_ProviderDbTable*)hmap_search(
        provider->dbtable_cache, &table_id, HMAP_INSERT);
    assert(entry && "DbTable must be inserted into hmap");

    entry->id = table_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->table && entry->table != table )
        ToriRS_DbTableFree(entry->table);
    entry->table = table;
}

struct RSCache_Dat2ConfigDbTable*
CacheProvider_DbTableGet(
    struct CacheProvider* provider,
    int table_id)
{
    struct MapEntry_ProviderDbTable* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderDbTable*)hmap_search(
        provider->dbtable_cache, &table_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->table;
}

bool
CacheProvider_DbTableHas(
    struct CacheProvider* provider,
    int table_id)
{
    return CacheProvider_DbTableGet(provider, table_id) != NULL;
}

void
CacheProvider_DbTablesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderDbTable* entry;

    assert(provider);
    if( !provider->dbtable_cache )
        return;

    iter = hmap_iter_new(provider->dbtable_cache);
    while( (entry = (struct MapEntry_ProviderDbTable*)hmap_iter_next(iter)) )
    {
        if( entry->table )
            ToriRS_DbTableFree(entry->table);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->dbtable_cache);
    provider->dbtable_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderDbTable), CACHE_PROVIDER_DBTABLE_CAPACITY);
}

void
CacheProvider_DbTableIndexAdd(
    struct CacheProvider* provider,
    int table_id,
    struct ToriRS_DbTableIndex* index)
{
    struct MapEntry_ProviderDbIndex* entry;

    assert(provider);
    assert(index);

    cache_provider_hmap_prepare_insert(&provider->dbindex_cache);
    entry = (struct MapEntry_ProviderDbIndex*)hmap_search(
        provider->dbindex_cache, &table_id, HMAP_INSERT);
    assert(entry && "DbTableIndex must be inserted into hmap");

    entry->id = table_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->index && entry->index != index )
        ToriRS_DbTableIndexFree(entry->index);
    entry->index = index;
}

struct ToriRS_DbTableIndex*
CacheProvider_DbTableIndexGet(
    struct CacheProvider* provider,
    int table_id)
{
    struct MapEntry_ProviderDbIndex* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderDbIndex*)hmap_search(
        provider->dbindex_cache, &table_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->index;
}

bool
CacheProvider_DbTableIndexHas(
    struct CacheProvider* provider,
    int table_id)
{
    return CacheProvider_DbTableIndexGet(provider, table_id) != NULL;
}

void
CacheProvider_DbTableIndexesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderDbIndex* entry;

    assert(provider);
    if( !provider->dbindex_cache )
        return;

    iter = hmap_iter_new(provider->dbindex_cache);
    while( (entry = (struct MapEntry_ProviderDbIndex*)hmap_iter_next(iter)) )
    {
        if( entry->index )
            ToriRS_DbTableIndexFree(entry->index);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->dbindex_cache);
    provider->dbindex_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderDbIndex), CACHE_PROVIDER_DBINDEX_CAPACITY);
}

void
CacheProvider_WorldMapSet(
    struct CacheProvider* provider,
    struct ToriRS_WorldMapAreas* areas)
{
    assert(provider);

    if( provider->worldmap_areas == areas )
        return;
    ToriRS_WorldMapAreasFree(provider->worldmap_areas);
    provider->worldmap_areas = areas;
}

struct ToriRS_WorldMapAreas*
CacheProvider_WorldMapGet(struct CacheProvider* provider)
{
    assert(provider);
    if( !provider->worldmap_areas || !provider->worldmap_areas->composite_loaded )
        return NULL;
    return provider->worldmap_areas;
}

struct ToriRS_WorldMapAreas*
CacheProvider_WorldMapAreasGet(struct CacheProvider* provider)
{
    assert(provider);
    return provider->worldmap_areas;
}

int
CacheProvider_WorldMapCompositePercent(struct CacheProvider* provider)
{
    assert(provider);
    if( provider->worldmap_areas && provider->worldmap_areas->composite_loaded )
        return 100;
    return provider->worldmap_composite_percent;
}

void
CacheProvider_WorldMapSetCompositePercent(
    struct CacheProvider* provider,
    int percent)
{
    assert(provider);
    assert(percent >= 0);
    assert(percent <= 100);
    provider->worldmap_composite_percent = percent;
}

void
CacheProvider_WorldMapGeographyAdd(
    struct CacheProvider* provider,
    int key,
    struct RSCache_WorldMapGeography* geography)
{
    struct MapEntry_ProviderWorldMapGeography* entry;

    assert(provider);
    assert(provider->worldmap_geography_cache);
    assert(geography);

    cache_provider_hmap_prepare_insert(&provider->worldmap_geography_cache);
    entry = (struct MapEntry_ProviderWorldMapGeography*)hmap_search(
        provider->worldmap_geography_cache, &key, HMAP_INSERT);
    assert(entry && "World map geography must be inserted into hmap");

    entry->id = key;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->geography && entry->geography != geography )
    {
        /* Two steps, as CacheProvider_WorldMapGeographyRemove does it: the
         * struct's interior is freed in place, then the struct itself. */
        RSCache_WorldMapGeographyFreeInplace(entry->geography);
        ToriMem_Free(ToriMem_Assets(), entry->geography);
    }
    entry->geography = geography;
}

struct RSCache_WorldMapGeography*
CacheProvider_WorldMapGeographyGet(
    struct CacheProvider* provider,
    int key)
{
    struct MapEntry_ProviderWorldMapGeography* entry;

    assert(provider);
    if( !provider->worldmap_geography_cache )
        return NULL;

    entry = (struct MapEntry_ProviderWorldMapGeography*)hmap_search(
        provider->worldmap_geography_cache, &key, HMAP_FIND);
    return entry ? entry->geography : NULL;
}

bool
CacheProvider_WorldMapGeographyHas(
    struct CacheProvider* provider,
    int key)
{
    return CacheProvider_WorldMapGeographyGet(provider, key) != NULL;
}

void
CacheProvider_WorldMapGeographyRelease(
    struct CacheProvider* provider,
    int key)
{
    struct MapEntry_ProviderWorldMapGeography* entry;

    assert(provider);
    if( !provider->worldmap_geography_cache )
        return;

    entry = (struct MapEntry_ProviderWorldMapGeography*)hmap_search(
        provider->worldmap_geography_cache, &key, HMAP_FIND);
    if( !entry )
        return;

    RSCache_WorldMapGeographyFreeInplace(entry->geography);
    ToriMem_Free(ToriMem_Assets(), entry->geography);
    entry->geography = NULL;
    hmap_search(provider->worldmap_geography_cache, &key, HMAP_REMOVE);
}

void
CacheProvider_MapElementAdd(
    struct CacheProvider* provider,
    int element_id,
    struct ToriRS_MapElement* element)
{
    struct MapEntry_ProviderMapElement* entry;

    assert(provider);
    assert(provider->mapelement_cache);
    assert(element);

    cache_provider_hmap_prepare_insert(&provider->mapelement_cache);
    entry = (struct MapEntry_ProviderMapElement*)hmap_search(
        provider->mapelement_cache, &element_id, HMAP_INSERT);
    assert(entry && "Map element must be inserted into hmap");

    entry->id = element_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->element && entry->element != element )
        ToriRS_MapElementFree(entry->element);
    entry->element = element;
}

struct ToriRS_MapElement*
CacheProvider_MapElementGet(
    struct CacheProvider* provider,
    int element_id)
{
    struct MapEntry_ProviderMapElement* entry;

    assert(provider);
    if( !provider->mapelement_cache )
        return NULL;

    entry = (struct MapEntry_ProviderMapElement*)hmap_search(
        provider->mapelement_cache, &element_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->element;
}

bool
CacheProvider_MapElementHas(
    struct CacheProvider* provider,
    int element_id)
{
    return CacheProvider_MapElementGet(provider, element_id) != NULL;
}

void
CacheProvider_MapElementsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderMapElement* entry;

    assert(provider);
    if( !provider->mapelement_cache )
        return;

    iter = hmap_iter_new(provider->mapelement_cache);
    while( (entry = (struct MapEntry_ProviderMapElement*)hmap_iter_next(iter)) )
    {
        if( entry->element )
            ToriRS_MapElementFree(entry->element);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->mapelement_cache);
    provider->mapelement_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderMapElement), CACHE_PROVIDER_MAPELEMENT_CAPACITY);
}

void
CacheProvider_ComponentPackAdd(
    struct CacheProvider* provider,
    int iface_id,
    struct ToriRS_ComponentPack* pack)
{
    struct MapEntry_ProviderComponentPack* entry;

    assert(provider);
    assert(pack);

    cache_provider_hmap_prepare_insert(&provider->componentpack_cache);
    entry = (struct MapEntry_ProviderComponentPack*)hmap_search(
        provider->componentpack_cache, &iface_id, HMAP_INSERT);
    assert(entry && "Component pack must be inserted into hmap");

    entry->id = iface_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->pack && entry->pack != pack )
        ToriRS_ComponentPackFree(entry->pack);
    entry->pack = pack;
}

struct ToriRS_ComponentPack*
CacheProvider_ComponentPackGet(
    struct CacheProvider* provider,
    int iface_id)
{
    struct MapEntry_ProviderComponentPack* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderComponentPack*)hmap_search(
        provider->componentpack_cache, &iface_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->pack;
}

bool
CacheProvider_ComponentPackHas(
    struct CacheProvider* provider,
    int iface_id)
{
    return CacheProvider_ComponentPackGet(provider, iface_id) != NULL;
}

/* Append `record` to a retired list (see CacheProvider.retired_locations). */
static void
cache_provider_retire(
    void*** list,
    int* count,
    int* capacity,
    void* record)
{
    if( *count == *capacity )
    {
        int grown = *capacity ? *capacity * 2 : 256;
        *list = ToriMem_Realloc(ToriMem_Assets(), *list, (size_t)grown * sizeof(**list));
        assert(*list);
        *capacity = grown;
    }
    (*list)[(*count)++] = record;
}

/* Every resident loctype goes to the retired list and the map starts empty.
 * Returns how many were resident. */
static int
cache_provider_evict_locations(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderLocation* entry;
    int evicted = 0;

    if( !provider->location_cache )
        return 0;
    iter = hmap_iter_new(provider->location_cache);
    while( (entry = (struct MapEntry_ProviderLocation*)hmap_iter_next(iter)) )
    {
        if( !entry->location )
            continue;
        cache_provider_retire((void***)&provider->retired_locations,
                              &provider->retired_location_count,
                              &provider->retired_location_capacity, entry->location);
        evicted++;
    }
    hmap_iter_free(iter);
    cache_provider_hmap_free(provider->location_cache);
    provider->location_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderLocation), CACHE_PROVIDER_LOCATION_CAPACITY);
    return evicted;
}

static int
cache_provider_evict_npctypes(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderNpctype* entry;
    int evicted = 0;

    if( !provider->npctype_cache )
        return 0;
    iter = hmap_iter_new(provider->npctype_cache);
    while( (entry = (struct MapEntry_ProviderNpctype*)hmap_iter_next(iter)) )
    {
        if( !entry->npctype )
            continue;
        cache_provider_retire((void***)&provider->retired_npctypes,
                              &provider->retired_npctype_count,
                              &provider->retired_npctype_capacity, entry->npctype);
        evicted++;
    }
    hmap_iter_free(iter);
    cache_provider_hmap_free(provider->npctype_cache);
    provider->npctype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderNpctype), CACHE_PROVIDER_NPCTYPE_CAPACITY);
    return evicted;
}

static int
cache_provider_evict_objtypes(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderObjtype* entry;
    int evicted = 0;

    if( !provider->objtype_cache )
        return 0;
    iter = hmap_iter_new(provider->objtype_cache);
    while( (entry = (struct MapEntry_ProviderObjtype*)hmap_iter_next(iter)) )
    {
        if( !entry->objtype )
            continue;
        cache_provider_retire((void***)&provider->retired_objtypes,
                              &provider->retired_objtype_count,
                              &provider->retired_objtype_capacity, entry->objtype);
        evicted++;
    }
    hmap_iter_free(iter);
    cache_provider_hmap_free(provider->objtype_cache);
    provider->objtype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderObjtype), CACHE_PROVIDER_OBJTYPE_CAPACITY);
    CacheProvider_ObjIndexReset(&provider->objtype_index);
    if( evicted > 0 )
        cache_provider_assets_dropped(provider);
    /* The name index holds ids into objtype_cache: reset in lockstep, as
     * CacheProvider_ObjtypesCleanup does. */
    if( provider->objtype_name_cache )
    {
        cache_provider_hmap_free(provider->objtype_name_cache);
        provider->objtype_name_cache = cache_provider_hmap_new(
            sizeof(struct MapEntry_ProviderObjtypeName), CACHE_PROVIDER_OBJTYPE_NAME_CAPACITY);
    }
    provider->objtypes_all_loaded = false;
    cache_provider_ui_assets_changed(provider);
    return evicted;
}

/* Every resident floor of one map (underlays or overlays) goes to the retired
 * list and the map starts empty. Returns how many were resident. */
static int
cache_provider_evict_flotypes(
    struct CacheProvider* provider,
    struct HMap** map,
    int capacity)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderFlotype* entry;
    int evicted = 0;

    if( !*map )
        return 0;
    iter = hmap_iter_new(*map);
    while( (entry = (struct MapEntry_ProviderFlotype*)hmap_iter_next(iter)) )
    {
        if( !entry->flotype )
            continue;
        cache_provider_retire((void***)&provider->retired_flotypes,
                              &provider->retired_flotype_count,
                              &provider->retired_flotype_capacity, entry->flotype);
        evicted++;
    }
    hmap_iter_free(iter);
    cache_provider_hmap_free(*map);
    *map = cache_provider_hmap_new(sizeof(struct MapEntry_ProviderFlotype), capacity);
    return evicted;
}

static int
cache_provider_evict_mapelements(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderMapElement* entry;
    int evicted = 0;

    if( !provider->mapelement_cache )
        return 0;
    iter = hmap_iter_new(provider->mapelement_cache);
    while( (entry = (struct MapEntry_ProviderMapElement*)hmap_iter_next(iter)) )
    {
        if( !entry->element )
            continue;
        cache_provider_retire((void***)&provider->retired_mapelements,
                              &provider->retired_mapelement_count,
                              &provider->retired_mapelement_capacity, entry->element);
        evicted++;
    }
    hmap_iter_free(iter);
    cache_provider_hmap_free(provider->mapelement_cache);
    provider->mapelement_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderMapElement), CACHE_PROVIDER_MAPELEMENT_CAPACITY);
    cache_provider_ui_assets_changed(provider);
    return evicted;
}

void
CacheProvider_SetAbsentRecordSource(
    struct CacheProvider* provider,
    int (*source)(void* user, int kind, int id),
    void* user)
{
    assert(provider);
    provider->absent_record_source = source;
    provider->absent_record_user = user;
}

void
CacheProvider_SetMissSink(
    struct CacheProvider* provider,
    void (*sink)(void* user, enum CacheProviderMissKind kind, int id),
    void* user)
{
    assert(provider);
    provider->miss_sink = sink;
    provider->miss_sink_user = sink ? user : NULL;
}

static void
cache_provider_missed(
    struct CacheProvider* provider,
    enum CacheProviderMissKind kind,
    int id)
{
    if( provider->miss_sink )
        provider->miss_sink(provider->miss_sink_user, kind, id);
}

bool
CacheProvider_ModelReady(
    struct CacheProvider* provider,
    int model_id)
{
    assert(provider);
    assert(model_id >= 0);
    if( CacheProvider_ModelHas(provider, model_id) )
        return true;
    cache_provider_missed(provider, CACHE_PROVIDER_MISS_MODEL, model_id);
    return false;
}

struct ToriRS_Idk*
CacheProvider_IdkReady(
    struct CacheProvider* provider,
    int idk_id)
{
    struct ToriRS_Idk* idk;

    assert(provider);
    assert(idk_id >= 0);
    idk = CacheProvider_IdkGet(provider, idk_id);
    if( !idk )
        cache_provider_missed(provider, CACHE_PROVIDER_MISS_IDK, idk_id);
    return idk;
}

struct ToriRS_Objtype*
CacheProvider_ObjtypeReady(
    struct CacheProvider* provider,
    int obj_id)
{
    struct ToriRS_Objtype* obj;

    assert(provider);
    assert(obj_id >= 0);
    obj = CacheProvider_ObjtypeGet(provider, obj_id);
    if( !obj )
        cache_provider_missed(provider, CACHE_PROVIDER_MISS_OBJ, obj_id);
    return obj;
}

struct ToriRS_Npctype*
CacheProvider_NpctypeReady(
    struct CacheProvider* provider,
    int npc_id)
{
    assert(provider);
    assert(npc_id >= 0);
    if( CacheProvider_NpctypeHas(provider, npc_id) )
        return CacheProvider_NpctypeGet(provider, npc_id);
    cache_provider_missed(provider, CACHE_PROVIDER_MISS_NPC, npc_id);
    return NULL;
}

int
CacheProvider_AbsentRecord(
    struct CacheProvider* provider,
    enum CacheProvider_CatalogKind kind,
    int id)
{
    assert(provider);
    if( !provider->absent_record_source )
        return 0;
    return provider->absent_record_source(provider->absent_record_user, (int)kind, id) != 0;
}

void
CacheProvider_LocationReplace(
    struct CacheProvider* provider,
    int loc_id,
    struct ToriRS_Location* location)
{
    struct MapEntry_ProviderLocation* entry;

    assert(provider);
    assert(location);
    entry = (struct MapEntry_ProviderLocation*)hmap_search(provider->location_cache, &loc_id, HMAP_FIND);
    if( entry && entry->location && entry->location != location )
    {
        cache_provider_retire((void***)&provider->retired_locations, &provider->retired_location_count,
            &provider->retired_location_capacity, entry->location);
        entry->location = NULL;
    }
    CacheProvider_LocationAdd(provider, loc_id, location);
}

void
CacheProvider_NpctypeReplace(
    struct CacheProvider* provider,
    int npc_id,
    struct ToriRS_Npctype* npctype)
{
    struct MapEntry_ProviderNpctype* entry;

    assert(provider);
    assert(npctype);
    entry = (struct MapEntry_ProviderNpctype*)hmap_search(provider->npctype_cache, &npc_id, HMAP_FIND);
    if( entry && entry->npctype && entry->npctype != npctype )
    {
        cache_provider_retire((void***)&provider->retired_npctypes, &provider->retired_npctype_count,
            &provider->retired_npctype_capacity, entry->npctype);
        entry->npctype = NULL;
    }
    CacheProvider_NpctypeAdd(provider, npc_id, npctype);
}

void
CacheProvider_ObjtypeReplace(
    struct CacheProvider* provider,
    int obj_id,
    struct ToriRS_Objtype* objtype)
{
    struct MapEntry_ProviderObjtype* entry;

    assert(provider);
    assert(objtype);
    entry = (struct MapEntry_ProviderObjtype*)hmap_search(provider->objtype_cache, &obj_id, HMAP_FIND);
    if( entry && entry->objtype && entry->objtype != objtype )
    {
        cache_provider_retire((void***)&provider->retired_objtypes, &provider->retired_objtype_count,
            &provider->retired_objtype_capacity, entry->objtype);
        entry->objtype = NULL;
        CacheProvider_ObjIndexDrop(&provider->objtype_index, obj_id);
        cache_provider_assets_dropped(provider);
    }
    /* Asked for before it existed (the loader's "not in this cache"): it
     * exists now, and the icon loader must ask again. */
    (void)hmap_search(provider->obj_absent, &obj_id, HMAP_REMOVE);
    CacheProvider_ObjtypeAdd(provider, obj_id, objtype);
}

int
CacheProvider_RecordRetire(
    struct CacheProvider* provider,
    enum CacheProvider_CatalogKind kind,
    int id)
{
    assert(provider);
    if( kind == CACHEPROVIDER_CATALOG_LOC )
    {
        struct MapEntry_ProviderLocation* entry =
            (struct MapEntry_ProviderLocation*)hmap_search(provider->location_cache, &id, HMAP_FIND);
        if( !entry || !entry->location )
            return 0;
        cache_provider_retire((void***)&provider->retired_locations, &provider->retired_location_count,
            &provider->retired_location_capacity, entry->location);
        entry->location = NULL;
        (void)hmap_search(provider->location_cache, &id, HMAP_REMOVE);
        return 1;
    }
    if( kind == CACHEPROVIDER_CATALOG_NPC )
    {
        struct MapEntry_ProviderNpctype* entry =
            (struct MapEntry_ProviderNpctype*)hmap_search(provider->npctype_cache, &id, HMAP_FIND);
        if( !entry || !entry->npctype )
            return 0;
        cache_provider_retire((void***)&provider->retired_npctypes, &provider->retired_npctype_count,
            &provider->retired_npctype_capacity, entry->npctype);
        entry->npctype = NULL;
        (void)hmap_search(provider->npctype_cache, &id, HMAP_REMOVE);
        return 1;
    }
    assert(kind == CACHEPROVIDER_CATALOG_OBJ);
    {
        struct MapEntry_ProviderObjtype* entry =
            (struct MapEntry_ProviderObjtype*)hmap_search(provider->objtype_cache, &id, HMAP_FIND);
        if( !entry || !entry->objtype )
            return 0;
        cache_provider_retire((void***)&provider->retired_objtypes, &provider->retired_objtype_count,
            &provider->retired_objtype_capacity, entry->objtype);
        entry->objtype = NULL;
        (void)hmap_search(provider->objtype_cache, &id, HMAP_REMOVE);
        CacheProvider_ObjIndexDrop(&provider->objtype_index, id);
        cache_provider_ui_assets_changed(provider);
        cache_provider_assets_dropped(provider);
        return 1;
    }
}

static void
cache_provider_retired_free(struct CacheProvider* provider)
{
    for( int i = 0; i < provider->retired_location_count; i++ )
        ToriRS_LocationFree(provider->retired_locations[i]);
    ToriMem_Free(ToriMem_Assets(), provider->retired_locations);
    provider->retired_locations = NULL;
    provider->retired_location_count = provider->retired_location_capacity = 0;
    for( int i = 0; i < provider->retired_npctype_count; i++ )
        ToriRS_NpctypeFree(provider->retired_npctypes[i]);
    ToriMem_Free(ToriMem_Assets(), provider->retired_npctypes);
    provider->retired_npctypes = NULL;
    provider->retired_npctype_count = provider->retired_npctype_capacity = 0;
    for( int i = 0; i < provider->retired_objtype_count; i++ )
        ToriRS_ObjtypeFree(provider->retired_objtypes[i]);
    ToriMem_Free(ToriMem_Assets(), provider->retired_objtypes);
    provider->retired_objtypes = NULL;
    provider->retired_objtype_count = provider->retired_objtype_capacity = 0;
    for( int i = 0; i < provider->retired_flotype_count; i++ )
        ToriRS_FlotypeFree(provider->retired_flotypes[i]);
    ToriMem_Free(ToriMem_Assets(), provider->retired_flotypes);
    provider->retired_flotypes = NULL;
    provider->retired_flotype_count = provider->retired_flotype_capacity = 0;
    for( int i = 0; i < provider->retired_mapelement_count; i++ )
        ToriRS_MapElementFree(provider->retired_mapelements[i]);
    ToriMem_Free(ToriMem_Assets(), provider->retired_mapelements);
    provider->retired_mapelements = NULL;
    provider->retired_mapelement_count = provider->retired_mapelement_capacity = 0;
}

void
CacheProvider_SetArchiveInvalidateHook(
    struct CacheProvider* provider,
    void (*hook)(void* user, int index, int archive),
    void* user)
{
    assert(provider);
    provider->archive_invalidate_hook = hook;
    provider->archive_invalidate_user = hook ? user : NULL;
}

void
CacheProvider_SetArchiveReprimeHook(
    struct CacheProvider* provider,
    int (*hook)(void* user, int index),
    void* user)
{
    assert(provider);
    provider->archive_reprime_hook = hook;
    provider->archive_reprime_user = hook ? user : NULL;
}

int
CacheProvider_ArchiveReprimePending(
    struct CacheProvider* provider,
    int index)
{
    assert(provider);
    return provider->archive_reprime_hook ? provider->archive_reprime_hook(provider->archive_reprime_user, index) : 0;
}

struct ToriRS_Trigger*
CacheProvider_MapsReprime(struct CacheProvider* provider)
{
    assert(provider);
    return &provider->maps_reprime;
}

void
CacheProvider_ArchiveReprimeTick(void* user)
{
    struct CacheProvider* provider = user;

    assert(provider);
    if( ToriRS_Trigger_Primed(&provider->maps_reprime) &&
        !CacheProvider_ArchiveReprimePending(provider, RSCACHE_DAT2_TABLE_MAPS) &&
        !CacheProvider_ArchiveReprimePending(provider, RSCACHE_DAT2_TABLE_CONFIGS) )
        ToriRS_Trigger_Fire(&provider->maps_reprime);
}

/* An invalidation of `index` whose new reference table is on its way over the
 * link: the re-prime trigger is primed (once) until the link says it landed
 * (CacheProvider_ArchiveReprimeTick). */
static void
cache_provider_reprime_prime(
    struct CacheProvider* provider,
    int index)
{
    if( ToriRS_Trigger_Primed(&provider->maps_reprime) ||
        !CacheProvider_ArchiveReprimePending(provider, index) )
        return;
    if( !provider->maps_reprime.name )
        ToriRS_Trigger_Init(&provider->maps_reprime, "the maps and configs indexes' re-prime");
    if( provider->reprime_link.kind == TORIRS_OWNER_NONE )
        ToriRS_TriggerOwner_Init(&provider->reprime_link, TORIRS_OWNER_EXTERNAL, "the cache link");
    ToriRS_Trigger_Prime(&provider->maps_reprime, &provider->reprime_link);
}

enum CacheProviderInvalidate
CacheProvider_InvalidateArchive(
    struct CacheProvider* provider,
    int index,
    int archive)
{
    assert(provider);
    assert(index >= 0);
    assert(archive >= 0);
    /* Index 3: one archive per interface, keyed by its id. */
    if( index == 3 )
    {
        struct MapEntry_ProviderComponentPack* entry;

        /* The resident interface data's copy of the group (the provider's
         * ComponentPackDecode reads it), whether or not a pack was decoded
         * from it: refreshed from the rebuilt bytes. */
        if( provider->vtable && provider->vtable->InvalidateArchive )
            provider->vtable->InvalidateArchive(provider, index, archive);
        if( !provider->componentpack_cache )
            return CACHE_PROVIDER_INVALIDATE_NONE;
        entry = (struct MapEntry_ProviderComponentPack*)hmap_search(
            provider->componentpack_cache, &archive, HMAP_REMOVE);
        if( !entry )
            return CACHE_PROVIDER_INVALIDATE_NONE;
        if( entry->pack )
            ToriRS_ComponentPackFree(entry->pack);
        entry->pack = NULL;
        return CACHE_PROVIDER_INVALIDATE_EVICTED;
    }
    /* Index 2: the loc, npc and obj config groups. Each group holds every
     * record of its kind, so every resident record of the kind goes. */
    if( index == RSCACHE_DAT2_TABLE_CONFIGS &&
        (archive == RSCACHE_DAT2_CONFIG_KIND_LOCS || archive == RSCACHE_DAT2_CONFIG_KIND_NPC ||
         archive == RSCACHE_DAT2_CONFIG_KIND_OBJECT) )
    {
        int evicted;

        if( archive == RSCACHE_DAT2_CONFIG_KIND_LOCS )
            evicted = cache_provider_evict_locations(provider);
        else if( archive == RSCACHE_DAT2_CONFIG_KIND_NPC )
            evicted = cache_provider_evict_npctypes(provider);
        else
            evicted = cache_provider_evict_objtypes(provider);
        /* What the provider's loaders and the IO layer keep of the archive
         * itself, so the re-decode reads the rebuilt bytes. */
        if( provider->vtable && provider->vtable->InvalidateArchive )
            provider->vtable->InvalidateArchive(provider, index, archive);
        if( provider->archive_invalidate_hook )
            provider->archive_invalidate_hook(provider->archive_invalidate_user, index, archive);
        /* A group that gained a record (Copy to new) is split by its file
         * count in the NEW reference table: read before that table lands,
         * the rebuilt bytes meet the old count ("malformed member table") and
         * every record of the kind fails to load. The REBUILD's load waits
         * for it, as it does for the maps table. */
        cache_provider_reprime_prime(provider, index);
        (void)evicted;
        return CACHE_PROVIDER_INVALIDATE_EVICTED;
    }
    /* Index 2: the floor groups (underlays, overlays) and the map elements.
     * Each group holds every record of its kind. The provider's own decoded
     * copy of a floor group (dat2's) goes in the vtable call. */
    if( index == RSCACHE_DAT2_TABLE_CONFIGS &&
        (archive == RSCACHE_DAT2_CONFIG_KIND_UNDERLAY || archive == RSCACHE_DAT2_CONFIG_KIND_OVERLAY ||
         archive == RSCACHE_DAT2_CONFIG_KIND_AREA) )
    {
        if( archive == RSCACHE_DAT2_CONFIG_KIND_UNDERLAY )
            (void)cache_provider_evict_flotypes(provider, &provider->underlay_cache,
                                                CACHE_PROVIDER_UNDERLAY_CAPACITY);
        else if( archive == RSCACHE_DAT2_CONFIG_KIND_OVERLAY )
            (void)cache_provider_evict_flotypes(provider, &provider->flotype_cache,
                                                CACHE_PROVIDER_FLOTYPE_CAPACITY);
        else
            (void)cache_provider_evict_mapelements(provider);
        if( provider->vtable && provider->vtable->InvalidateArchive )
            provider->vtable->InvalidateArchive(provider, index, archive);
        if( provider->archive_invalidate_hook )
            provider->archive_invalidate_hook(provider->archive_invalidate_user, index, archive);
        cache_provider_reprime_prime(provider, index);
        return CACHE_PROVIDER_INVALIDATE_EVICTED;
    }
    /* Index 18 / 20: a world map region's geography or ground, regenerated
     * from edited squares. The decoded regions the map holds go (the map
     * releases each one once baked, so only regions in flight are here); the
     * client's world map drops its bakes too (App_WorldMapForgetBakes), and
     * the regions on screen are read and baked again. */
    if( index == RSCACHE_DAT2_OSRS_TABLE_WORLDMAP_GEOGRAPHY || index == RSCACHE_DAT2_OSRS_TABLE_WORLDMAP_GROUND )
    {
        if( provider->worldmap_geography_cache )
        {
            struct HMapIter* iter = hmap_iter_new(provider->worldmap_geography_cache);
            struct MapEntry_ProviderWorldMapGeography* entry;

            while( (entry = (struct MapEntry_ProviderWorldMapGeography*)hmap_iter_next(iter)) )
            {
                if( !entry->geography )
                    continue;
                RSCache_WorldMapGeographyFreeInplace(entry->geography);
                ToriMem_Free(ToriMem_Assets(), entry->geography);
                entry->geography = NULL;
            }
            hmap_iter_free(iter);
            cache_provider_hmap_free(provider->worldmap_geography_cache);
            provider->worldmap_geography_cache = cache_provider_hmap_new(
                sizeof(struct MapEntry_ProviderWorldMapGeography), CACHE_PROVIDER_WORLDMAP_GEOGRAPHY_CAPACITY);
        }
        if( provider->vtable && provider->vtable->InvalidateArchive )
            provider->vtable->InvalidateArchive(provider, index, archive);
        if( provider->archive_invalidate_hook )
            provider->archive_invalidate_hook(provider->archive_invalidate_user, index, archive);
        return CACHE_PROVIDER_INVALIDATE_EVICTED;
    }
    /* Index 5: the map squares (an m<x>_<z> terrain or l<x>_<z> locs
     * archive). The REBUILD the server owes after a square reload re-reads
     * the squares through the IO layer, so every copy of the old bytes goes:
     * the split group, the IO layer's decompressed and stored copies (the JS5
     * re-prime fetches the rewritten group, and reads of the index wait for
     * it), and the decoded squares the provider keeps (owned by the cache
     * alone: its LRU trim frees them the same way). Without this a real
     * client rebuilt the scene from the square it already had. */
    if( index == RSCACHE_DAT2_TABLE_MAPS )
    {
        CacheProvider_MapTerrainsCleanup(provider);
        CacheProvider_MapSceneryCleanup(provider);
        if( provider->vtable && provider->vtable->InvalidateArchive )
            provider->vtable->InvalidateArchive(provider, index, archive);
        if( provider->archive_invalidate_hook )
            provider->archive_invalidate_hook(provider->archive_invalidate_user, index, archive);
        /* The new table is on its way over the link: the gather of the
         * REBUILD that follows waits for it (world_gather.c). The link
         * owns the trigger until it says the table landed. */
        cache_provider_reprime_prime(provider, index);
        return CACHE_PROVIDER_INVALIDATE_EVICTED;
    }
    return CACHE_PROVIDER_INVALIDATE_DEFERRED;
}

void
CacheProvider_ComponentPacksCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderComponentPack* entry;

    assert(provider);
    if( !provider->componentpack_cache )
        return;

    iter = hmap_iter_new(provider->componentpack_cache);
    while( (entry = (struct MapEntry_ProviderComponentPack*)hmap_iter_next(iter)) )
    {
        if( entry->pack )
            ToriRS_ComponentPackFree(entry->pack);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->componentpack_cache);
    provider->componentpack_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderComponentPack), CACHE_PROVIDER_COMPONENTPACK_CAPACITY);
}

struct ToriRS_Component*
CacheProvider_ComponentGet(
    struct CacheProvider* provider,
    int packed_id)
{
    int iface;
    int child;
    struct ToriRS_ComponentPack* pack;
    int i;

    assert(provider);

    iface = packed_id >> 16;
    child = packed_id & 0xFFFF;
    pack = CacheProvider_ComponentPackGet(provider, iface);
    if( !pack )
        return NULL;

    if( child >= 0 && child < pack->component_count )
    {
        struct ToriRS_Component* by_index = &pack->components[child];
        if( by_index->id == packed_id )
            return by_index;
    }

    for( i = 0; i < pack->component_count; i++ )
    {
        if( pack->components[i].id == packed_id )
            return &pack->components[i];
    }

    /* Fallback when id encoding differs: treat low 16 bits as child index. */
    if( child >= 0 && child < pack->component_count )
        return &pack->components[child];

    return NULL;
}

bool
CacheProvider_ComponentHas(
    struct CacheProvider* provider,
    int packed_id)
{
    return CacheProvider_ComponentGet(provider, packed_id) != NULL;
}

bool
CacheProvider_ComponentPackHasForComponent(
    struct CacheProvider* provider,
    int packed_id)
{
    assert(provider);
    return CacheProvider_ComponentPackHas(provider, packed_id >> 16);
}

void
CacheProvider_SetCS2Jit(
    struct CacheProvider* provider,
    int enabled,
    struct CS2JitCache* cache)
{
    assert(provider);
    provider->cs2jit_enabled = enabled ? 1 : 0;
    provider->cs2jit = cache;
}

/*
 * The LRU's counters: a TORIRS_CS2_SCRIPT_STATS build counts and times, any
 * other compiles each of these to nothing (owner 2026-11-25: profiling is
 * compiled out, one line per call site).
 */
#ifndef TORIRS_CS2_SCRIPT_STATS
#define TORIRS_CS2_SCRIPT_STATS 0
#endif
#if TORIRS_CS2_SCRIPT_STATS
#include <time.h>
static inline uint64_t
cs2_script_stats_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
#define CS2_SCRIPT_STAT(provider, field, n) ((provider)->clientscript_stats.field += (n))
#define CS2_SCRIPT_STAT_CLOCK() cs2_script_stats_now()
#else
#define CS2_SCRIPT_STAT(provider, field, n) ((void)0)
#define CS2_SCRIPT_STAT_CLOCK() ((uint64_t)0)
#endif

static void
cache_provider_script_slot_free(
    struct CacheProvider* provider,
    struct CacheProvider_ScriptSlot* slot)
{
    int const id = slot->script->script_id;
    struct CacheProvider_ScriptFront* front = &provider->clientscript_front[(unsigned)id & 255u];

    if( front->slot == slot )
        memset(front, 0, sizeof(*front));
#if TORIRS_CS2_SCRIPT_STATS
    provider->clientscript_stats.bytes_held -= slot->bytes;
#endif
    /* Everything the prepared form owns: arrays, jit overlay, callee table
     * (and every remembered callee anywhere goes stale with it). */
    CS2VM2_ScriptRetire(provider->clientscript_vms, slot->script);
    ToriMem_Free(ToriMem_Script(), slot->script);
    ToriMem_Free(ToriMem_Assets(), slot);
}

/*
 * Down to the bound, least recently asked-for first, never a script a VM has
 * on a call stack. Which scripts those are is asked once per trim
 * (CS2VM2_ScriptsInUseMark walks every live VM's frames), so nothing in the
 * call path pays for it; a trim happens only when a decode pushed the count
 * past the bound.
 */
static void
cache_provider_scripts_trim(struct CacheProvider* provider)
{
    struct TorirsLruNode* node;
    uint32_t stamp;

    if( provider->clientscript_bound == 0 ||
        provider->clientscript_lru.size <= provider->clientscript_bound )
        return;
    /* 0 is what a script no trim has marked carries. */
    stamp = ++provider->clientscript_stamp;
    if( stamp == 0 )
        stamp = ++provider->clientscript_stamp;
    if( provider->clientscript_vms )
        CS2VM2_ScriptsInUseMark(provider->clientscript_vms, stamp);
    node = provider->clientscript_lru.tail;
    while( node && provider->clientscript_lru.size > provider->clientscript_bound )
    {
        struct CacheProvider_ScriptSlot* slot = (struct CacheProvider_ScriptSlot*)node;
        struct TorirsLruNode* newer = node->prev;

        if( slot->script->in_use_stamp == stamp )
        {
            CS2_SCRIPT_STAT(provider, pinned_skips, 1);
            node = newer;
            continue;
        }
        TorirsLru_Remove(&provider->clientscript_lru, node);
        cache_provider_script_slot_free(provider, slot);
        CS2_SCRIPT_STAT(provider, evicted, 1);
        node = newer;
    }
}

/* File `script` (prepared, owned by the caller until now) as the most recent. */
static struct CacheProvider_ScriptSlot*
cache_provider_script_insert(
    struct CacheProvider* provider,
    int script_id,
    struct CS2VM2_Script* script,
    size_t bytes)
{
    struct CacheProvider_ScriptSlot* slot;

    slot = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*slot));
    assert(slot);
    slot->script = script;
    slot->bytes = bytes;
    TorirsLru_Insert(&provider->clientscript_lru, &slot->node, script_id, NULL);
#if TORIRS_CS2_SCRIPT_STATS
    provider->clientscript_stats.bytes_held += bytes;
    if( provider->clientscript_stats.bytes_held > provider->clientscript_stats.bytes_peak )
        provider->clientscript_stats.bytes_peak = provider->clientscript_stats.bytes_held;
    if( provider->clientscript_lru.size > provider->clientscript_stats.held_peak )
        provider->clientscript_stats.held_peak = provider->clientscript_lru.size;
#endif
    return slot;
}

void
CacheProvider_ClientScriptAdd(
    struct CacheProvider* provider,
    int script_id,
    struct CS2VM2_Script* script)
{
    struct TorirsLruNode* node;

    assert(provider);
    assert(script);

    /* Already kept: keep that one and drop the new decode. A running frame
     * may hold the kept script (CS2VM2_Frame::script), so replacing it would
     * free the bytecode under the VM. Both decodes are of the same script. */
    node = TorirsLru_Find(&provider->clientscript_lru, script_id);
    if( node )
    {
        if( ((struct CacheProvider_ScriptSlot*)node)->script != script )
        {
            CS2VM2_ScriptFree(script);
            ToriMem_Free(ToriMem_Script(), script);
        }
        return;
    }
    (void)cache_provider_script_insert(provider, script_id, script, 0);
    cache_provider_scripts_trim(provider);
}

struct CS2VM2_Script*
CacheProvider_ClientScriptGet(
    struct CacheProvider* provider,
    int script_id)
{
    struct CacheProvider_ScriptFront* front;
    struct TorirsLruNode* node;
    struct CacheProvider_ScriptSlot* slot;
    struct CS2VM2_Script* script;
    intptr_t before;
    uint64_t t0;

    assert(provider);
    CS2_SCRIPT_STAT(provider, asks, 1);
    if( script_id < 0 )
        return NULL;

    front = &provider->clientscript_front[(unsigned)script_id & 255u];
    if( front->id_plus1 == script_id + 1 )
    {
        TorirsLru_Touch(&provider->clientscript_lru, &front->slot->node);
        CS2_SCRIPT_STAT(provider, hits, 1);
        return front->slot->script;
    }

    node = TorirsLru_Find(&provider->clientscript_lru, script_id);
    if( node )
    {
        slot = (struct CacheProvider_ScriptSlot*)node;
        TorirsLru_Touch(&provider->clientscript_lru, node);
        CS2_SCRIPT_STAT(provider, hits, 1);
    }
    else
    {
        /* Not kept: decode and prepare it now, from the resident archive. */
        if( !provider->vtable || !provider->vtable->ClientScriptDecode )
            return NULL;
        t0 = CS2_SCRIPT_STAT_CLOCK();
        before = ToriMem_Script()->live_bytes;
        script = provider->vtable->ClientScriptDecode(provider, script_id);
        if( !script )
        {
            CS2_SCRIPT_STAT(provider, absent, 1);
            return NULL;
        }
        slot = cache_provider_script_insert(
            provider, script_id, script, (size_t)(ToriMem_Script()->live_bytes - before));
#if TORIRS_CS2_SCRIPT_STATS
        {
            uint64_t const ns = cs2_script_stats_now() - t0;
            provider->clientscript_stats.decoded++;
            provider->clientscript_stats.decode_ns_total += ns;
            if( ns > provider->clientscript_stats.decode_ns_max )
                provider->clientscript_stats.decode_ns_max = ns;
            if( ns > 1000000ull )
                fprintf(stderr, "cs2-scripts: slow decode script=%d us=%llu bytes=%zu\n",
                    script_id, (unsigned long long)(ns / 1000ull), slot->bytes);
            /* A line at 64, 128, 256... decodes: a page that never exits
             * (the browser) still says what its scripts cost. */
            if( provider->clientscript_stats.decoded >= 64 &&
                (provider->clientscript_stats.decoded & (provider->clientscript_stats.decoded - 1)) == 0 )
                CacheProvider_ClientScriptStatsReport(provider, "decoded");
        }
#else
        (void)t0;
#endif
        /* The new script is the most recent, so the trim never takes it. */
        cache_provider_scripts_trim(provider);
    }
    front->id_plus1 = script_id + 1;
    front->slot = slot;
    return slot->script;
}

bool
CacheProvider_ClientScriptHas(
    struct CacheProvider* provider,
    int script_id)
{
    return CacheProvider_ClientScriptGet(provider, script_id) != NULL;
}

struct CS2VM2_Script*
CacheProvider_ClientScriptPeek(
    struct CacheProvider const* provider,
    int script_id)
{
    struct TorirsLruNode* node;

    assert(provider);
    if( script_id < 0 )
        return NULL;
    node = TorirsLru_Find(&provider->clientscript_lru, script_id);
    return node ? ((struct CacheProvider_ScriptSlot*)node)->script : NULL;
}

void
CacheProvider_SetClientScriptBound(
    struct CacheProvider* provider,
    uint32_t bound)
{
    assert(provider);
    provider->clientscript_bound = bound;
    cache_provider_scripts_trim(provider);
}

uint32_t
CacheProvider_ClientScriptCount(struct CacheProvider const* provider)
{
    assert(provider);
    return provider->clientscript_lru.size;
}

void
CacheProvider_ClientScriptsCleanup(struct CacheProvider* provider)
{
    struct TorirsLruNode* node;

    assert(provider);
    while( (node = TorirsLru_EvictOldest(&provider->clientscript_lru)) )
        cache_provider_script_slot_free(provider, (struct CacheProvider_ScriptSlot*)node);
    /* Every script the front table names has just been freed. */
    memset(provider->clientscript_front, 0, sizeof(provider->clientscript_front));
}

void
CacheProvider_ClientScriptStatsReport(
    struct CacheProvider const* provider,
    char const* when)
{
    assert(provider);
    assert(when);
#if TORIRS_CS2_SCRIPT_STATS
    {
        struct CacheProvider_ScriptStats const* st = &provider->clientscript_stats;
        fprintf(stderr,
            "cs2-scripts: %s bound=%u held=%u held_peak=%u asks=%llu hits=%llu decoded=%llu "
            "absent=%llu evicted=%llu pinned_skips=%llu hit_rate=%.4f bytes_held=%llu "
            "bytes_peak=%llu bytes_per_script=%.0f decode_us_mean=%.1f decode_us_max=%.1f\n",
            when,
            provider->clientscript_bound,
            provider->clientscript_lru.size,
            st->held_peak,
            (unsigned long long)st->asks,
            (unsigned long long)st->hits,
            (unsigned long long)st->decoded,
            (unsigned long long)st->absent,
            (unsigned long long)st->evicted,
            (unsigned long long)st->pinned_skips,
            st->hits + st->decoded ? (double)st->hits / (double)(st->hits + st->decoded) : 0.0,
            (unsigned long long)st->bytes_held,
            (unsigned long long)st->bytes_peak,
            provider->clientscript_lru.size ? (double)st->bytes_held / provider->clientscript_lru.size : 0.0,
            st->decoded ? (double)st->decode_ns_total / (double)st->decoded / 1000.0 : 0.0,
            (double)st->decode_ns_max / 1000.0);
    }
#else
    (void)provider;
    (void)when;
#endif
}

struct ToriRS_ComponentPack*
CacheProvider_ComponentPackRequire(
    struct CacheProvider* provider,
    int iface_id)
{
    struct ToriRS_ComponentPack* pack;

    assert(provider);
    pack = CacheProvider_ComponentPackGet(provider, iface_id);
    if( pack || iface_id < 0 )
        return pack;
    if( !provider->vtable || !provider->vtable->ComponentPackDecode )
        return NULL;
    pack = provider->vtable->ComponentPackDecode(provider, iface_id);
    if( !pack )
        return NULL;
    CacheProvider_ComponentPackAdd(provider, iface_id, pack);
    return pack;
}

/* Lowercase `name` into `out` (NUL-terminated, capped at out_size) and return a
 * case-insensitive djb2 hash of the lowercased text. The item search matches on
 * the lowercased name (reference: obj.name.toLowerCase()), so indexing and
 * lookup share this one transform. */
static int
objtype_name_lower_hash(
    char const* name,
    char* out,
    size_t out_size)
{
    size_t i = 0;
    unsigned int hash = 5381u;

    assert(name);
    assert(out && out_size > 0);

    for( ; name[i] != '\0' && i + 1 < out_size; i++ )
    {
        char c = name[i];
        if( c >= 'A' && c <= 'Z' )
            c = (char)(c - 'A' + 'a');
        out[i] = c;
        hash = ((hash << 5) + hash) + (unsigned char)c;
    }
    out[i] = '\0';
    return (int)hash;
}

void
CacheProvider_ObjtypeAdd(
    struct CacheProvider* provider,
    int obj_id,
    struct ToriRS_Objtype* objtype)
{
    struct MapEntry_ProviderObjtype* entry;

    assert(provider);
    assert(objtype);

    cache_provider_hmap_prepare_insert(&provider->objtype_cache);
    entry = (struct MapEntry_ProviderObjtype*)hmap_search(
        provider->objtype_cache, &obj_id, HMAP_INSERT);
    assert(entry && "Objtype must be inserted into hmap");

    entry->id = obj_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->objtype && entry->objtype != objtype )
    {
        ToriRS_ObjtypeFree(entry->objtype);
        cache_provider_assets_dropped(provider);
    }
    entry->objtype = objtype;
    CacheProvider_ObjIndexPut(&provider->objtype_index, obj_id, objtype);

    /* Mirror the insert into the name index so CacheProvider_ObjtypeIdByName and
     * the OC_FIND search resolve by name. Skip nameless entries and the "null"
     * sentinel; on a duplicate name the later id wins (an exact-name index only
     * needs one representative, and the substring search reads objtype_cache). */
    if( provider->objtype_name_cache && objtype->name[0] != '\0' )
    {
        char lower[TORIRS_NAME_MAX];
        int name_hash = objtype_name_lower_hash(objtype->name, lower, sizeof(lower));
        if( strcmp(lower, "null") != 0 )
        {
            struct MapEntry_ProviderObjtypeName* name_entry;
            cache_provider_hmap_prepare_insert(&provider->objtype_name_cache);
            name_entry = (struct MapEntry_ProviderObjtypeName*)hmap_search(
                provider->objtype_name_cache, &name_hash, HMAP_INSERT);
            if( name_entry )
            {
                name_entry->name_hash = name_hash;
                name_entry->obj_id = obj_id;
            }
        }
    }
    cache_provider_ui_assets_changed(provider);
}

/*
 * "This record states no name of its own."
 *
 * The dat2 obj decoder's default name is the *literal* string `null`, not an
 * empty one (`RSCache_Dat2ConfigObjInit`), and a note or a bank placeholder is
 * exactly a record that keeps that default. Testing only for `""` therefore
 * never fired on a real cache record: every placeholder kept "null" as its
 * display name, which is what `bankmain_drawitem`'s
 * `cc_setopbase("<oc_name($obj0)>")` put in the menu.
 */
static bool
objtype_name_is_unset(char const* name)
{
    return name[0] == '\0' || strcmp(name, "null") == 0;
}

struct ToriRS_Objtype*
CacheProvider_ObjtypeGet(
    struct CacheProvider* provider,
    int obj_id)
{
    struct ToriRS_Objtype* objtype;
    bool changed = false;

    assert(provider);

    /* By id, not hashed (cache_provider_obj_index.h). */
    objtype = cache_provider_objtype_resident(provider, obj_id);
    if( !objtype )
        return NULL;

    /* Lazy genCert (reference ObjType.list runs genCert in the getter): a bank
     * note is always stackable and takes its display name from the cert_link
     * base item — the raw cache config carries neither. The link loads async
     * here (ObjModelLoad pulls it in), so patch whenever it has become
     * resident; a non-empty name marks the copy as already done. */
    if( objtype->cert_template > 0 )
    {
        if( !objtype->stackable )
        {
            objtype->stackable = 1;
            changed = true;
        }
        if( objtype_name_is_unset(objtype->name) && objtype->cert_link >= 0 )
        {
            struct ToriRS_Objtype const* link =
                cache_provider_objtype_resident(provider, objtype->cert_link);
            if( link && !objtype_name_is_unset(link->name) )
            {
                char const* link_name = link->name;
                memcpy(objtype->name, link_name, sizeof(objtype->name));
                /* genCert also synthesizes the examine (reference ObjType.genCert):
                 * "Swap this note at any bank for a/an <base item>.", the article
                 * chosen by the base name's first letter. */
                char first = link_name[0];
                if( first >= 'A' && first <= 'Z' )
                    first = (char)(first - 'A' + 'a');
                char const* article =
                    (first == 'a' || first == 'e' || first == 'i' || first == 'o' ||
                     first == 'u')
                        ? "an"
                        : "a";
                snprintf(objtype->desc, sizeof(objtype->desc),
                         "Swap this note at any bank for %s %s.", article, link_name);
                /* genCert copies the base item's members flag too. */
                objtype->members = link->members;
                changed = true;
            }
        }
    }

    /*
     * The same lazy patch for a bank placeholder, which is a note in every
     * structural respect (opcodes 148/149 against 97/98): a record with no name
     * of its own standing for one that has. Without this the bank's Examine and
     * its `<col=ff9040>` op-base both read empty on every placeholder cell,
     * because `bankmain_drawitem` sets `cc_setopbase("<oc_name($obj0)>")` from
     * this objtype and the cache stores none.
     *
     * No synthesized examine: OldSchool's placeholders keep the item's own.
     * Stackability is not forced either — a placeholder holds a count of 0 and
     * draws no number.
     */
    if( objtype->placeholder_template >= 0 &&
        objtype_name_is_unset(objtype->name) && objtype->placeholder_link >= 0 )
    {
        struct ToriRS_Objtype const* link =
            cache_provider_objtype_resident(provider, objtype->placeholder_link);
        if( link && !objtype_name_is_unset(link->name) )
        {
            memcpy(objtype->name, link->name, sizeof(objtype->name));
            memcpy(objtype->desc, link->desc, sizeof(objtype->desc));
            /* The reference's placeholder takes the item's members flag. */
            objtype->members = link->members;
            changed = true;
        }
    }
    if( changed )
        cache_provider_ui_assets_changed(provider);
    return objtype;
}

bool
CacheProvider_ObjtypeHas(
    struct CacheProvider* provider,
    int obj_id)
{
    return CacheProvider_ObjtypeGet(provider, obj_id) != NULL;
}

void
CacheProvider_ObjtypesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderObjtype* entry;
    bool changed;

    assert(provider);
    if( !provider->objtype_cache )
        return;
    changed = provider->objtype_cache->size > 0;

    iter = hmap_iter_new(provider->objtype_cache);
    while( (entry = (struct MapEntry_ProviderObjtype*)hmap_iter_next(iter)) )
    {
        if( entry->objtype )
            ToriRS_ObjtypeFree(entry->objtype);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->objtype_cache);
    provider->objtype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderObjtype), CACHE_PROVIDER_OBJTYPE_CAPACITY);
    CacheProvider_ObjIndexReset(&provider->objtype_index);
    if( changed )
        cache_provider_assets_dropped(provider);

    /* The name index only holds ids into objtype_cache, so it must be reset in
     * lockstep; the full-scan flag is likewise no longer true. */
    if( provider->objtype_name_cache )
    {
        cache_provider_hmap_free(provider->objtype_name_cache);
        provider->objtype_name_cache = cache_provider_hmap_new(
            sizeof(struct MapEntry_ProviderObjtypeName), CACHE_PROVIDER_OBJTYPE_NAME_CAPACITY);
    }
    provider->objtypes_all_loaded = false;
    if( changed )
        cache_provider_ui_assets_changed(provider);
}

int
CacheProvider_ObjtypeIdByName(
    struct CacheProvider* provider,
    char const* name)
{
    struct MapEntry_ProviderObjtypeName* entry;
    struct ToriRS_Objtype* obj;
    char lower[TORIRS_NAME_MAX];
    int name_hash;

    assert(provider);
    assert(name);
    if( !name[0] || !provider->objtype_name_cache )
        return -1;

    name_hash = objtype_name_lower_hash(name, lower, sizeof(lower));
    entry = (struct MapEntry_ProviderObjtypeName*)hmap_search(
        provider->objtype_name_cache, &name_hash, HMAP_FIND);
    if( !entry )
        return -1;

    /* Reject a hash collision that would hand back a different name. */
    obj = CacheProvider_ObjtypeGet(provider, entry->obj_id);
    if( obj )
    {
        char check[TORIRS_NAME_MAX];
        objtype_name_lower_hash(obj->name, check, sizeof(check));
        if( strcmp(check, lower) != 0 )
            return -1;
    }
    return entry->obj_id;
}

static int
objtype_id_cmp(const void* lhs, const void* rhs)
{
    int lid = *(const int*)lhs;
    int rid = *(const int*)rhs;
    return (lid > rid) - (lid < rid);
}

int
CacheProvider_ObjtypeSearchByName(
    struct CacheProvider* provider,
    char const* lower_query,
    bool ge_tradeable_only,
    struct ToriMem_Group* out_group,
    int** out_ids)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderObjtype* entry;
    int* ids = NULL;
    int count = 0;
    int cap = 0;

    if( out_ids )
        *out_ids = NULL;
    assert(provider);
    assert(lower_query);
    assert(out_group);
    if( !provider->objtype_cache || !lower_query[0] )
        return 0;

    iter = hmap_iter_new(provider->objtype_cache);
    while( (entry = (struct MapEntry_ProviderObjtype*)hmap_iter_next(iter)) )
    {
        struct ToriRS_Objtype* objtype = entry->objtype;
        char lower[TORIRS_NAME_MAX];

        if( !objtype || objtype->name[0] == '\0' )
            continue;
        objtype_name_lower_hash(objtype->name, lower, sizeof(lower));
        if( strcmp(lower, "null") == 0 )
            continue;
        if( ge_tradeable_only && !objtype->ge_tradeable )
            continue;
        if( !strstr(lower, lower_query) )
            continue;

        if( count == cap )
        {
            int new_cap = cap ? cap * 2 : 64;
            int* grown = ToriMem_Realloc(out_group, ids, (size_t)new_cap * sizeof(int));
            assert(grown);
            ids = grown;
            cap = new_cap;
        }
        ids[count++] = entry->id;
    }
    hmap_iter_free(iter);

    /* Ascending id order, matching the reference scan (0..65534). */
    if( count > 1 )
        qsort(ids, (size_t)count, sizeof(int), objtype_id_cmp);

    if( out_ids )
        *out_ids = ids;
    else
        ToriMem_Free(out_group, ids);
    return count;
}

int
CacheProvider_ObjtypeFindResident(
    struct CacheProvider* provider,
    bool (*match)(struct ToriRS_Objtype const* objtype, void* user),
    void* user)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderObjtype* entry;
    int found = -1;

    assert(provider);
    assert(match);
    if( !provider->objtype_cache )
        return -1;

    iter = hmap_iter_new(provider->objtype_cache);
    while( (entry = (struct MapEntry_ProviderObjtype*)hmap_iter_next(iter)) )
    {
        if( !entry->objtype )
            continue;
        if( !match(entry->objtype, user) )
            continue;
        found = entry->id;
        break;
    }
    hmap_iter_free(iter);
    return found;
}

void
CacheProvider_NpctypeAdd(
    struct CacheProvider* provider,
    int npc_id,
    struct ToriRS_Npctype* npctype)
{
    struct MapEntry_ProviderNpctype* entry;

    assert(provider);
    assert(npctype);

    cache_provider_hmap_prepare_insert(&provider->npctype_cache);
    entry = (struct MapEntry_ProviderNpctype*)hmap_search(
        provider->npctype_cache, &npc_id, HMAP_INSERT);
    assert(entry && "Npctype must be inserted into hmap");

    entry->id = npc_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->npctype && entry->npctype != npctype )
        ToriRS_NpctypeFree(entry->npctype);
    entry->npctype = npctype;
}

struct ToriRS_Npctype*
CacheProvider_NpctypeGet(
    struct CacheProvider* provider,
    int npc_id)
{
    struct MapEntry_ProviderNpctype* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderNpctype*)hmap_search(
        provider->npctype_cache, &npc_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->npctype;
}

bool
CacheProvider_NpctypeHas(
    struct CacheProvider* provider,
    int npc_id)
{
    return CacheProvider_NpctypeGet(provider, npc_id) != NULL;
}

void
CacheProvider_NpctypesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderNpctype* entry;

    assert(provider);
    if( !provider->npctype_cache )
        return;

    iter = hmap_iter_new(provider->npctype_cache);
    while( (entry = (struct MapEntry_ProviderNpctype*)hmap_iter_next(iter)) )
    {
        if( entry->npctype )
            ToriRS_NpctypeFree(entry->npctype);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->npctype_cache);
    provider->npctype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderNpctype), CACHE_PROVIDER_NPCTYPE_CAPACITY);
}

void
CacheProvider_SpotanimtypeAdd(
    struct CacheProvider* provider,
    int spotanim_id,
    struct ToriRS_Spotanimtype* spotanimtype)
{
    struct MapEntry_ProviderSpotanimtype* entry;

    assert(provider);
    assert(spotanimtype);

    cache_provider_hmap_prepare_insert(&provider->spotanimtype_cache);
    entry = (struct MapEntry_ProviderSpotanimtype*)hmap_search(
        provider->spotanimtype_cache, &spotanim_id, HMAP_INSERT);
    assert(entry && "Spotanimtype must be inserted into hmap");

    entry->id = spotanim_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->spotanimtype && entry->spotanimtype != spotanimtype )
        ToriRS_SpotanimtypeFree(entry->spotanimtype);
    entry->spotanimtype = spotanimtype;
}

struct ToriRS_Spotanimtype*
CacheProvider_SpotanimtypeGet(
    struct CacheProvider* provider,
    int spotanim_id)
{
    struct MapEntry_ProviderSpotanimtype* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderSpotanimtype*)hmap_search(
        provider->spotanimtype_cache, &spotanim_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->spotanimtype;
}

bool
CacheProvider_SpotanimtypeHas(
    struct CacheProvider* provider,
    int spotanim_id)
{
    return CacheProvider_SpotanimtypeGet(provider, spotanim_id) != NULL;
}

void
CacheProvider_SpotanimtypesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderSpotanimtype* entry;

    assert(provider);
    if( !provider->spotanimtype_cache )
        return;

    iter = hmap_iter_new(provider->spotanimtype_cache);
    while( (entry = (struct MapEntry_ProviderSpotanimtype*)hmap_iter_next(iter)) )
    {
        if( entry->spotanimtype )
            ToriRS_SpotanimtypeFree(entry->spotanimtype);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->spotanimtype_cache);
    provider->spotanimtype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSpotanimtype), CACHE_PROVIDER_SPOTANIMTYPE_CAPACITY);
}

/*
 * Sounds are cached as rendered PCM, one entry per effect id.
 *
 * Both eras load them differently — dat1 decodes the whole bank in one pass and
 * fills every id at once, dat2 loads one archive per id on demand — but both end
 * up here, so the game only ever asks the provider for a sound id.
 */
void
CacheProvider_SoundAdd(
    struct CacheProvider* provider,
    int sound_id,
    struct ToriRS_Sound* sound)
{
    struct MapEntry_ProviderSound* entry;

    assert(provider);
    assert(sound);

    cache_provider_hmap_prepare_insert(&provider->sound_cache);
    entry =
        (struct MapEntry_ProviderSound*)hmap_search(provider->sound_cache, &sound_id, HMAP_INSERT);
    assert(entry && "Sound must be inserted into hmap");

    entry->id = sound_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->sound && entry->sound != sound )
        ToriRS_SoundFree(entry->sound);
    entry->sound = sound;
}

struct ToriRS_Sound*
CacheProvider_SoundGet(
    struct CacheProvider* provider,
    int sound_id)
{
    struct MapEntry_ProviderSound* entry;

    assert(provider);

    entry =
        (struct MapEntry_ProviderSound*)hmap_search(provider->sound_cache, &sound_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->sound;
}

bool
CacheProvider_SoundHas(
    struct CacheProvider* provider,
    int sound_id)
{
    return CacheProvider_SoundGet(provider, sound_id) != NULL;
}

void
CacheProvider_SoundsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderSound* entry;

    assert(provider);
    if( !provider->sound_cache )
        return;

    iter = hmap_iter_new(provider->sound_cache);
    while( (entry = (struct MapEntry_ProviderSound*)hmap_iter_next(iter)) )
    {
        if( entry->sound )
            ToriRS_SoundFree(entry->sound);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->sound_cache);
    provider->sound_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderSound), CACHE_PROVIDER_SOUND_CAPACITY);
}

void
CacheProvider_IdkAdd(
    struct CacheProvider* provider,
    int idk_id,
    struct ToriRS_Idk* idk)
{
    struct MapEntry_ProviderIdk* entry;

    assert(provider);
    assert(idk);

    cache_provider_hmap_prepare_insert(&provider->idk_cache);
    entry = (struct MapEntry_ProviderIdk*)hmap_search(provider->idk_cache, &idk_id, HMAP_INSERT);
    assert(entry && "Idk must be inserted into hmap");

    entry->id = idk_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->idk && entry->idk != idk )
        ToriRS_IdkFree(entry->idk);
    entry->idk = idk;
}

struct ToriRS_Idk*
CacheProvider_IdkGet(
    struct CacheProvider* provider,
    int idk_id)
{
    struct MapEntry_ProviderIdk* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderIdk*)hmap_search(provider->idk_cache, &idk_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->idk;
}

bool
CacheProvider_IdkHas(
    struct CacheProvider* provider,
    int idk_id)
{
    return CacheProvider_IdkGet(provider, idk_id) != NULL;
}

void
CacheProvider_IdksCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderIdk* entry;

    assert(provider);
    if( !provider->idk_cache )
        return;

    iter = hmap_iter_new(provider->idk_cache);
    while( (entry = (struct MapEntry_ProviderIdk*)hmap_iter_next(iter)) )
    {
        if( entry->idk )
            ToriRS_IdkFree(entry->idk);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->idk_cache);
    /* Only the idk map. A pasted sound_cache line here replaced the live sound
     * map with an empty one, leaking the map and every sound it held. */
    provider->idk_cache =
        cache_provider_hmap_new(sizeof(struct MapEntry_ProviderIdk), CACHE_PROVIDER_IDK_CAPACITY);
    /* The kits are gone: the table is no longer loaded. */
    provider->idk_table_loaded = false;
}

void
CacheProvider_MapTerrainAdd(
    struct CacheProvider* provider,
    int map_id,
    struct ToriRS_MapTerrain* terrain)
{
    struct MapEntry_ProviderMapTerrain* entry;

    assert(provider);
    assert(terrain);

    cache_provider_hmap_prepare_insert(&provider->map_terrain_cache);
    entry = (struct MapEntry_ProviderMapTerrain*)hmap_search(
        provider->map_terrain_cache, &map_id, HMAP_INSERT);
    assert(entry && "Map terrain must be inserted into hmap");

    entry->id = map_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->terrain && entry->terrain != terrain )
        ToriRS_MapTerrainFree(entry->terrain);
    entry->terrain = terrain;
    entry->last_used = ++provider->derived_clock;
    cache_provider_budget_insert(
        provider,
        provider->map_terrain_cache,
        provider->budgets.map_square_insert_max,
        cache_provider_trim_map_terrain);
}

struct ToriRS_MapTerrain*
CacheProvider_MapTerrainGet(
    struct CacheProvider* provider,
    int map_id)
{
    struct MapEntry_ProviderMapTerrain* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderMapTerrain*)hmap_search(
        provider->map_terrain_cache, &map_id, HMAP_FIND);
    if( !entry )
        return NULL;
    entry->last_used = ++provider->derived_clock;
    return entry->terrain;
}

bool
CacheProvider_MapTerrainHas(
    struct CacheProvider* provider,
    int map_id)
{
    return CacheProvider_MapTerrainGet(provider, map_id) != NULL;
}

void
CacheProvider_MapTerrainsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderMapTerrain* entry;

    assert(provider);
    if( !provider->map_terrain_cache )
        return;

    iter = hmap_iter_new(provider->map_terrain_cache);
    while( (entry = (struct MapEntry_ProviderMapTerrain*)hmap_iter_next(iter)) )
    {
        if( entry->terrain )
            ToriRS_MapTerrainFree(entry->terrain);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->map_terrain_cache);
    provider->map_terrain_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderMapTerrain), CACHE_PROVIDER_MAP_TERRAIN_CAPACITY);
}

void
CacheProvider_MapSceneryAdd(
    struct CacheProvider* provider,
    int map_id,
    struct ToriRS_MapLocs* locs)
{
    struct MapEntry_ProviderMapScenery* entry;

    assert(provider);
    assert(locs);

    cache_provider_hmap_prepare_insert(&provider->map_scenery_cache);
    entry = (struct MapEntry_ProviderMapScenery*)hmap_search(
        provider->map_scenery_cache, &map_id, HMAP_INSERT);
    assert(entry && "Map scenery must be inserted into hmap");

    entry->id = map_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->locs && entry->locs != locs )
        ToriRS_MapLocsFree(entry->locs);
    entry->locs = locs;
    entry->last_used = ++provider->derived_clock;
    cache_provider_budget_insert(
        provider,
        provider->map_scenery_cache,
        provider->budgets.map_square_insert_max,
        cache_provider_trim_map_scenery);
}

struct ToriRS_MapLocs*
CacheProvider_MapSceneryGet(
    struct CacheProvider* provider,
    int map_id)
{
    struct MapEntry_ProviderMapScenery* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderMapScenery*)hmap_search(
        provider->map_scenery_cache, &map_id, HMAP_FIND);
    if( !entry )
        return NULL;
    entry->last_used = ++provider->derived_clock;
    return entry->locs;
}

bool
CacheProvider_MapSceneryHas(
    struct CacheProvider* provider,
    int map_id)
{
    return CacheProvider_MapSceneryGet(provider, map_id) != NULL;
}

void
CacheProvider_MapSceneryCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderMapScenery* entry;

    assert(provider);
    if( !provider->map_scenery_cache )
        return;

    iter = hmap_iter_new(provider->map_scenery_cache);
    while( (entry = (struct MapEntry_ProviderMapScenery*)hmap_iter_next(iter)) )
    {
        if( entry->locs )
            ToriRS_MapLocsFree(entry->locs);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->map_scenery_cache);
    provider->map_scenery_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderMapScenery), CACHE_PROVIDER_MAP_SCENERY_CAPACITY);
}

void
CacheProvider_LocationAdd(
    struct CacheProvider* provider,
    int loc_id,
    struct ToriRS_Location* location)
{
    struct MapEntry_ProviderLocation* entry;

    assert(provider);
    assert(location);

    cache_provider_hmap_prepare_insert(&provider->location_cache);
    entry = (struct MapEntry_ProviderLocation*)hmap_search(
        provider->location_cache, &loc_id, HMAP_INSERT);
    assert(entry && "Location must be inserted into hmap");

    entry->id = loc_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->location && entry->location != location )
        ToriRS_LocationFree(entry->location);
    entry->location = location;
    entry->last_used = provider->budgets.location_keep != CACHE_PROVIDER_LOCATION_KEEP_ALL
                           ? ++provider->derived_clock
                           : 0;
}

int
CacheProvider_VisitLoaded(
    struct CacheProvider* provider,
    enum CacheProvider_CatalogKind kind,
    CacheProvider_CatalogVisitFn visit,
    void* user)
{
    struct HMapIter* iter;
    void* raw;
    int count = 0;

    assert(provider);
    assert(visit);

    switch( kind )
    {
    case CACHEPROVIDER_CATALOG_LOC:
        iter = hmap_iter_new(provider->location_cache);
        while( (raw = hmap_iter_next(iter)) )
        {
            struct MapEntry_ProviderLocation const* e = raw;
            if( !e->location )
                continue;
            visit(user, e->id, e->location->name);
            count++;
        }
        hmap_iter_free(iter);
        return count;

    case CACHEPROVIDER_CATALOG_NPC:
        iter = hmap_iter_new(provider->npctype_cache);
        while( (raw = hmap_iter_next(iter)) )
        {
            struct MapEntry_ProviderNpctype const* e = raw;
            if( !e->npctype )
                continue;
            visit(user, e->id, e->npctype->name);
            count++;
        }
        hmap_iter_free(iter);
        return count;

    case CACHEPROVIDER_CATALOG_OBJ:
        iter = hmap_iter_new(provider->objtype_cache);
        while( (raw = hmap_iter_next(iter)) )
        {
            struct MapEntry_ProviderObjtype const* e = raw;
            if( !e->objtype )
                continue;
            visit(user, e->id, e->objtype->name);
            count++;
        }
        hmap_iter_free(iter);
        return count;
    }

    assert(0 && "unknown catalog kind");
    return 0;
}

struct ToriRS_Location*
CacheProvider_LocationGet(
    struct CacheProvider* provider,
    int loc_id)
{
    struct MapEntry_ProviderLocation* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderLocation*)hmap_search(
        provider->location_cache, &loc_id, HMAP_FIND);
    if( !entry )
        return NULL;
    if( provider->budgets.location_keep != CACHE_PROVIDER_LOCATION_KEEP_ALL )
        entry->last_used = ++provider->derived_clock;
    return entry->location;
}

bool
CacheProvider_LocationHas(
    struct CacheProvider* provider,
    int loc_id)
{
    return CacheProvider_LocationGet(provider, loc_id) != NULL;
}

void
CacheProvider_LocationsCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderLocation* entry;

    assert(provider);
    if( !provider->location_cache )
        return;

    iter = hmap_iter_new(provider->location_cache);
    while( (entry = (struct MapEntry_ProviderLocation*)hmap_iter_next(iter)) )
    {
        if( entry->location )
            ToriRS_LocationFree(entry->location);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->location_cache);
    provider->location_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderLocation), CACHE_PROVIDER_LOCATION_CAPACITY);
}

void
CacheProvider_FlotypeAdd(
    struct CacheProvider* provider,
    int flo_id,
    struct ToriRS_Flotype* flotype)
{
    struct MapEntry_ProviderFlotype* entry;

    assert(provider);
    assert(flotype);

    cache_provider_hmap_prepare_insert(&provider->flotype_cache);
    entry = (struct MapEntry_ProviderFlotype*)hmap_search(
        provider->flotype_cache, &flo_id, HMAP_INSERT);
    assert(entry && "Flotype must be inserted into hmap");

    entry->id = flo_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->flotype && entry->flotype != flotype )
        ToriRS_FlotypeFree(entry->flotype);
    entry->flotype = flotype;
}

struct ToriRS_Flotype*
CacheProvider_FlotypeGet(
    struct CacheProvider* provider,
    int flo_id)
{
    struct MapEntry_ProviderFlotype* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderFlotype*)hmap_search(
        provider->flotype_cache, &flo_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->flotype;
}

bool
CacheProvider_FlotypeHas(
    struct CacheProvider* provider,
    int flo_id)
{
    return CacheProvider_FlotypeGet(provider, flo_id) != NULL;
}

void
CacheProvider_FlotypesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderFlotype* entry;

    assert(provider);
    if( !provider->flotype_cache )
        return;

    iter = hmap_iter_new(provider->flotype_cache);
    while( (entry = (struct MapEntry_ProviderFlotype*)hmap_iter_next(iter)) )
    {
        if( entry->flotype )
            ToriRS_FlotypeFree(entry->flotype);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->flotype_cache);
    provider->flotype_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderFlotype), CACHE_PROVIDER_FLOTYPE_CAPACITY);
}

void
CacheProvider_UnderlayAdd(
    struct CacheProvider* provider,
    int underlay_id,
    struct ToriRS_Flotype* underlay)
{
    struct MapEntry_ProviderFlotype* entry;

    assert(provider);
    assert(underlay);

    cache_provider_hmap_prepare_insert(&provider->underlay_cache);
    entry = (struct MapEntry_ProviderFlotype*)hmap_search(
        provider->underlay_cache, &underlay_id, HMAP_INSERT);
    assert(entry && "Underlay must be inserted into hmap");

    entry->id = underlay_id;
    /* Replacing a cached value: the map owns the old one. */
    if( entry->flotype && entry->flotype != underlay )
        ToriRS_FlotypeFree(entry->flotype);
    entry->flotype = underlay;
}

struct ToriRS_Flotype*
CacheProvider_UnderlayGet(
    struct CacheProvider* provider,
    int underlay_id)
{
    struct MapEntry_ProviderFlotype* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderFlotype*)hmap_search(
        provider->underlay_cache, &underlay_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->flotype;
}

bool
CacheProvider_UnderlayHas(
    struct CacheProvider* provider,
    int underlay_id)
{
    return CacheProvider_UnderlayGet(provider, underlay_id) != NULL;
}

void
CacheProvider_UnderlaysCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderFlotype* entry;

    assert(provider);
    if( !provider->underlay_cache )
        return;

    iter = hmap_iter_new(provider->underlay_cache);
    while( (entry = (struct MapEntry_ProviderFlotype*)hmap_iter_next(iter)) )
    {
        if( entry->flotype )
            ToriRS_FlotypeFree(entry->flotype);
    }
    hmap_iter_free(iter);

    cache_provider_hmap_free(provider->underlay_cache);
    provider->underlay_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderFlotype), CACHE_PROVIDER_UNDERLAY_CAPACITY);
}

void
CacheProvider_TextureAdd(
    struct CacheProvider* provider,
    int texture_id,
    struct ToriRS_Texture* texture)
{
    struct MapEntry_ProviderTexture* entry;

    assert(provider);
    assert(texture);

    cache_provider_hmap_prepare_insert(&provider->texture_cache);
    entry = (struct MapEntry_ProviderTexture*)hmap_search(
        provider->texture_cache, &texture_id, HMAP_INSERT);
    assert(entry && "Texture must be inserted into hmap");

    entry->id = texture_id;
    /* A texture already resident STAYS: the scene borrows its texels for the
     * life of the provider (uitree_scene_bridge.c, bridge_texture_from_torirs),
     * so replacing it would free pixels a frame still samples and animates.
     * A second bake of the same texture -- two loads that overlapped, a
     * model's fan-out beside the assets table's loader -- is the same pixels,
     * and is the one freed. */
    if( entry->texture && entry->texture != texture )
    {
        ToriRS_TextureFree(texture);
        return;
    }
    entry->texture = texture;
}

struct ToriRS_Texture*
CacheProvider_TextureGet(
    struct CacheProvider* provider,
    int texture_id)
{
    struct MapEntry_ProviderTexture* entry;

    assert(provider);

    entry = (struct MapEntry_ProviderTexture*)hmap_search(
        provider->texture_cache, &texture_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->texture;
}

void
CacheProvider_SetAssets(
    struct CacheProvider* provider,
    struct Assets* assets)
{
    assert(provider);
    assert(assets);
    provider->assets = assets;
}

void
CacheProvider_SetAssetQueue(
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue)
{
    assert(provider);
    assert(queue);
    provider->asset_queue = queue;
}

struct ToriRS_TaskQueue*
CacheProvider_AssetLoadQueue(struct CacheProvider* provider)
{
    assert(provider);
    assert(provider->asset_queue);
    return provider->asset_queue;
}

void
CacheProvider_SetCoop(
    struct CacheProvider* provider,
    struct CoopBridge* coop)
{
    assert(provider);
    assert(coop);
    provider->coop = coop;
}

bool
CacheProvider_TextureHas(
    struct CacheProvider* provider,
    int texture_id)
{
    return CacheProvider_TextureGet(provider, texture_id) != NULL;
}

bool
CacheProvider_TextureIsSd(
    struct CacheProvider* provider,
    int texture_id)
{
    assert(provider);
    if( !provider->vtable->TextureIsSd )
        return true;
    return provider->vtable->TextureIsSd(provider, texture_id);
}

void
CacheProvider_TexturesCleanup(struct CacheProvider* provider)
{
    struct HMapIter* iter;
    struct MapEntry_ProviderTexture* entry;

    assert(provider);
    if( !provider->texture_cache )
        return;

    iter = hmap_iter_new(provider->texture_cache);
    while( (entry = (struct MapEntry_ProviderTexture*)hmap_iter_next(iter)) )
    {
        if( entry->texture )
            ToriRS_TextureFree(entry->texture);
    }
    hmap_iter_free(iter);

    bool const dropped = provider->texture_cache->size > 0;
    cache_provider_hmap_free(provider->texture_cache);
    provider->texture_cache = cache_provider_hmap_new(
        sizeof(struct MapEntry_ProviderTexture), CACHE_PROVIDER_TEXTURE_CAPACITY);
    if( dropped )
        cache_provider_assets_dropped(provider);
}

void
CacheProvider_SetCfgStore(
    struct CacheProvider* provider,
    struct CfgStore* store)
{
    assert(provider);
    assert(store);
    assert(!provider->cfgstore);
    provider->cfgstore = store;
}

bool
CacheProvider_FontWidthsResident(
    struct CacheProvider* provider,
    int font_id,
    int out_draw_width[256])
{
    assert(provider);
    assert(out_draw_width);
    if( font_id < 0 || !provider->vtable || !provider->vtable->FontWidthsDecode )
        return false;
    return provider->vtable->FontWidthsDecode(provider, font_id, out_draw_width);
}
