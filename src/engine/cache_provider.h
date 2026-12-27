#ifndef CACHE_PROVIDER_H
#define CACHE_PROVIDER_H

#include "task_trigger.h"
#include "torirs_types.h"
#include "engine/cache_provider_obj_index.h"
#include "engine/torirs_lru.h"

#include <assert.h>
#include <hmap.h>
#include <rscache.h>
#include <stdbool.h>

struct Assets;
struct CS2VM2_Script;
struct CacheProviderVTable;
struct ToriMem_Group;
struct ToriRS_MusicPlayer;
struct ToriDraw_Scene;
struct ToriRS_Sprite;
struct ToriRS_Font;
struct ToriRS_Enum;
struct ToriRS_Struct;
struct ToriRS_ParamType;
struct ToriRS_DbTableIndex;
struct RSCache_Dat2ConfigDbRow;
struct RSCache_Dat2ConfigDbTable;
struct RSCache_WorldMapGeography;
struct CS2JitCache;
struct ToriRS_WorldMapRegionSource;
struct TaskWorker_Service;

/* The most sound renders in flight on the compute queue at once (one per
 * distinct sound being loaded). */
#define CACHE_PROVIDER_SOUND_RENDERS_MAX 256

/* What a readiness check found missing (CacheProvider_SetMissSink). */
enum CacheProviderMissKind
{
    CACHE_PROVIDER_MISS_MODEL,
    CACHE_PROVIDER_MISS_IDK,
    CACHE_PROVIDER_MISS_OBJ,
    CACHE_PROVIDER_MISS_NPC,
};

struct CfgStore;
struct ModelFacts;
struct CacheProvider;

/*
 * THE AUDIO LOADS, supplied by the provider's OWNER (CacheProvider_SetAudioLoads),
 * not named by the provider's vtable: today's sound and music loads are
 * clients of a worker conversation (taskworker/taskworker_sound_render.h,
 * taskworker_sample_decode.h), and a provider that named them could not be
 * built where there is no TaskWorker service -- in a worker program, whose
 * provider is a second instance of this one (logs/taskq/worker_loading_path).
 * The game thread's owner (cache_mounts.c) installs its cache family's
 * (Dat2_AudioLoadsThreaded, Dat1_AudioLoadsThreaded). A provider given none
 * loads no audio: CreateTask_SoundLoad and CreateTask_MusicLoad answer NULL,
 * as they did for a vtable without the entry.
 */
struct CacheProviderAudioLoads
{
    /**
     * Make sound effect `sound_id` resident as rendered PCM.
     *
     * dat1 ignores the id and decodes the whole `sounds.dat` bank in one pass —
     * it is a single blob, so there is nothing cheaper to do, and the reference
     * unpacks it at load time for the same reason. dat2 loads just that id's
     * archive. Either way the caller awaits the task and then asks
     * CacheProvider_SoundGet.
     */
    struct ToriRS_Task* (*Task_SoundLoad)(
        struct CacheProvider* provider,
        int sound_id);

    /**
     * Load a music track (or jingle) and everything it needs to play.
     *
     * dat2 only: the music tables (6, 11, 14, 15) do not exist in a dat1 cache,
     * whose era had no streamed soundbank. NULL there rather than an empty task,
     * so the caller can tell "this cache has no music" from "the load failed".
     */
    struct ToriRS_Task* (*Task_MusicLoad)(
        struct CacheProvider* provider,
        struct ToriRS_MusicPlayer* player,
        int song_id,
        int source);
};

/*
 * THE INSTANCE'S CACHE BUDGETS (CacheProvider_SetBudgets): parameters of one
 * provider, set by its owner. The game thread's are CacheProvider_BudgetsDefault
 * (what a trim keeps, and no ceiling on insert). A worker's provider sets
 * ceilings that fit its heap.
 *
 *   *_keep        what CacheProvider_TrimDerivedCaches keeps (least recently
 *                 used first out), at the seam between builds.
 *   *_insert_max  0: no ceiling between trims. Otherwise an insert that takes
 *                 the cache past it evicts, least recently used first, down to
 *                 three quarters of it -- but never an entry touched since the
 *                 last CacheProvider_BudgetMark: a build in progress marks at
 *                 its start, and everything it has read or added since is
 *                 what it still needs. When only such entries are left the
 *                 cache stays over its ceiling (CacheProvider::budget_overruns
 *                 counts it) rather than lose a record under a build.
 *
 *   location_keep the location configs CacheProvider_TrimDerivedCaches keeps,
 *                 least recently used first out; CACHE_PROVIDER_LOCATION_KEEP_ALL
 *                 (the default): never trimmed. A long session of rebuilds
 *                 otherwise keeps every loc it ever placed (OSRS: ~7,400
 *                 types, 6 MB, over one teleport sweep). Every reader looks a
 *                 loc up by id when it needs it and loads it on a miss, so a
 *                 dropped one costs a config decode, not a wrong answer. The
 *                 other config caches a build reads (underlays, flotypes) are
 *                 bounded by their tables (a few hundred records).
 *
 *   location_hold_last  1: a trim never drops a loc touched since the
 *                 previous trim, whatever location_keep says -- the game
 *                 thread's, whose drawn scene (its menus, its varp remorphs,
 *                 an open world map) reads its locs between builds; keep then
 *                 adds the most recent of what older scenes left. 0: a worker's, whose
 *                 trim follows its own build and keeps location_keep alone.
 *
 * Entry counts, not bytes: the provider does not know what a decoded record
 * occupies.
 */
struct CacheProviderBudgets
{
    size_t model_keep;
    size_t sprite_keep;
    size_t map_square_keep;
    size_t model_insert_max;
    size_t sprite_insert_max;
    size_t map_square_insert_max;
    size_t location_keep;
    int location_hold_last;
};

/** CacheProviderBudgets::location_keep: never trim the location configs. */
#define CACHE_PROVIDER_LOCATION_KEEP_ALL SIZE_MAX

struct CacheProvider
{
    // This MUST be the very first member of the struct.
    struct CacheProviderVTable* vtable;

    /** Recency counter behind CacheProvider_TrimDerivedCaches. Bumped by every
     *  get/add on model_cache and sprite_cache, which are the two that grow for
     *  as long as a session runs. */
    uint64_t derived_clock;

    /** CacheProvider_TrimHold count. While nonzero CacheProvider_TrimDerivedCaches
     *  evicts nothing; `trims_held` counts the trims that were skipped. */
    int trim_hold;
    int trims_held;
    /** CacheProvider_DropBuildOnlyModels asked while a trim was held: run at
     *  the last release. */
    bool build_models_drop_pending;
    /** Models dropped by CacheProvider_DropBuildOnlyModels, for the census. */
    int build_models_dropped;
    /** CacheProvider_CleanupSceneModels asked while a trim was held: its
     *  keep mask + 1, run at the last release; 0 = none pending. */
    int scene_models_cleanup_pending;
    /** Models dropped by CacheProvider_CleanupSceneModels, for the census. */
    int scene_models_dropped;

    /** Monotonic version of provider assets which can change a UITree host
     *  answer before the asset has been published through UITreeSceneBridge.
     *  This deliberately covers only models, sprites, fonts and objtypes: a
     *  broader cache-wide counter would make unrelated config/network traffic
     *  defeat retained UI emission. */
    uint64_t ui_asset_revision;
    /** Bumped when a resident objtype, model or texture LEAVES the provider
     *  or is replaced by another: retired, evicted, trimmed, cleaned up. An
     *  arrival does not move it. What a caller remembers about "everything
     *  this item draws is resident" (the bridge's ObjIconMemo) stays true
     *  until it moves; CacheProvider_AssetDropRevision reads it. */
    uint64_t asset_drop_revision;
    /** objtype_cache by id, without hashing (engine/cache_provider_obj_index.h);
     *  written everywhere the map's objtype pointers are. */
    struct CacheProvider_ObjIndex objtype_index;

    /** Recent answers of CacheProvider_ClientScriptGet, in front of the LRU:
     *  a script calls other scripts by id thousands of times in one
     *  interface build (10,000 on a bank open) and they are the same hundred
     *  scripts. Direct-mapped on the id's low bits; id + 1 is stored, so a
     *  zeroed slot holds none. An entry names a slot of the LRU below and is
     *  cleared when that slot is evicted, and every entry when the whole
     *  script cache is dropped. */
    struct CacheProvider_ScriptFront
    {
        int id_plus1;
        struct CacheProvider_ScriptSlot* slot;
    } clientscript_front[256];

    /*
     * THE PREPARED CLIENT SCRIPTS, an LRU (owner 2026-12-01: "Use an LRU cache
     * for loaded scripts").
     *
     * A script is decoded and prepared (CS2VM2_ScriptPrepare and the load-time
     * jit) on the calling thread the first time it is asked for, from the
     * clientscript archive the boot made resident (engine/dat2/dat2_resident.h;
     * the provider's ClientScriptDecode), and kept here; nobody waits for one.
     * The reference does the same with a 128-entry cache (deob class64.field477
     * = class284(128), filled by Statics.method6974).
     *
     * `clientscript_bound` is how many are kept (CacheProvider_SetClientScriptBound;
     * 0 keeps every one). Past it the least recently asked-for one goes, freed
     * whole (CS2VM2_ScriptFree: its arrays, its jit overlay, its callee table) --
     * unless a VM has it on a call stack (CS2VM2_ScriptsInUseMark), which is
     * never evicted: the cache then runs over its bound until the next insert.
     */
    struct TorirsLru clientscript_lru;
    uint32_t clientscript_bound;
    struct CacheProvider_ScriptStats
    {
        /* Counted only in a TORIRS_CS2_SCRIPT_STATS build (cache_provider.c). */
        uint64_t asks;
        uint64_t hits;
        uint64_t decoded;
        uint64_t absent;
        uint64_t evicted;
        uint64_t pinned_skips;
        uint64_t decode_ns_total;
        uint64_t decode_ns_max;
        uint64_t bytes_held;
        uint64_t bytes_peak;
        uint32_t held_peak;
    } clientscript_stats;

    struct HMap* model_cache;
    struct HMap* sprite_cache;
    /** Sprite ids the sprites table does not list (CacheProvider_SpriteMarkAbsent).
     *  Separate from sprite_cache so an answer never counts against its LRU. */
    struct HMap* sprite_absent;
    /** Obj ids the objtype group does not list (CacheProvider_ObjtypeMarkAbsent). */
    struct HMap* obj_absent;
    struct HMap* font_cache;
    struct HMap* enum_cache;
    struct HMap* struct_cache;
    struct HMap* param_cache;
    /** Inventory type capacity by inv id. Entries are scalar values rather
     *  than pointers so a cached zero can represent an absent config record. */
    struct HMap* invtype_cache;
    struct HMap* componentpack_cache;
    struct HMap* objtype_cache;
    struct HMap* npctype_cache;
    struct HMap* spotanimtype_cache;
    /** Rendered sound effects (ToriRS_Sound) by effect id. */
    struct HMap* sound_cache;
    struct HMap* idk_cache;
    struct HMap* map_terrain_cache;
    struct HMap* map_scenery_cache;
    struct HMap* location_cache;
    struct HMap* flotype_cache;
    struct HMap* underlay_cache;
    struct HMap* texture_cache;
    struct HMap* mapelement_cache;
    /** name_hash (ArchiveNameHashDat2) → sprite archive id */
    struct HMap* sprite_name_cache;
    /** Lowercased-objtype-name hash → obj id, populated alongside objtype_cache
     *  in CacheProvider_ObjtypeAdd. Backs CacheProvider_ObjtypeIdByName and the
     *  OC_FIND item-name search (see CacheProvider_ObjtypeSearchByName). */
    struct HMap* objtype_name_cache;
    /** Set once every objtype in the config group has been decoded into
     *  objtype_cache (CacheProvider_ObjtypeLoadAll / Task_ObjLoadAll). The
     *  OC_FIND scan needs all names resident; this lets it load them exactly
     *  once instead of on every search. */
    bool objtypes_all_loaded;
    /** Set once every kit of the idk table -- 0 up to the first id the cache
     *  does not hold -- is in idk_cache (Task_IdkTableLoad): what a scan of
     *  the table waits for (ASSET_CONFIG_IDK_TABLE). */
    bool idk_table_loaded;
    /** Every VarClanType's base type (config group 47), loaded at boot; count 0
     *  until then and on a cache without the group. */
    struct ToriRS_VarClanTypes varclan_types;
    /** Every group config (config group 75), loaded at boot; empty until
     *  then and on a cache without the group. */
    struct ToriRS_GroupTypes group_types;
    /** The obj config group's id space, last file id + 1, known once the
     *  load-all above has run; 0 until then. OC_BYID bounds an id with it, as
     *  the client bounds it with the group's file count. */
    int objtype_count;
    /*
     * THE CS2 CONFIG STORE (cfgstore/cfgstore.h): every value a client script
     * reads out of a config -- an enum value, an obj's name, a struct or db
     * field -- resident and answered synchronously, as the reference answers
     * them from its resident config archive (logs/taskq/cs2_store/DESIGN.md).
     * Built once by the boot under the loading bar (app/app_boot.c), before
     * any script can run; freed with the provider. NULL before then, and on a
     * cache with no client scripts (dat1).
     */
    struct CfgStore* cfgstore;
    /* What a world build knows of models it need not hold
     * (modelfacts/modelfacts.h). NULL: nothing yet. One block, ours. */
    struct ModelFacts* model_facts;
    /* Their record's name ("" until the cache has said which models it has)
     * and how many of them it holds (task_dat2_model_facts.c). */
    char model_facts_name[64];
    int model_facts_kept;
    /** Every world map area, loaded as one object (cache table 19) in two
     *  halves (struct ToriRS_WorldMapAreas). NULL until the areas load, and on
     *  caches that have no world map at all. */
    struct ToriRS_WorldMapAreas* worldmap_areas;
    /** How far the composite half's load has got, 0..100: the reference's
     *  loader percent (class655), drawn as the map's loading bar. */
    int worldmap_composite_percent;
    /** DBROW config (kind 38) keyed by row id; the decoded rscache struct is
     *  owned directly. Backs DB_GETROW / DB_GETFIELD / DB_GETROWTABLE. */
    struct HMap* dbrow_cache;
    /** DBTABLE config (kind 39) keyed by table id. Holds every column's types
     *  and, where the table declares them, its default values — the only source
     *  for a column a DBROW does not list. Backs DB_GETFIELD's fallback. */
    struct HMap* dbtable_cache;
    /** DBTABLEINDEX (cache table 21) keyed by table id; one bundle of index
     *  files per table. Backs DB_FIND / DB_FINDALL. */
    struct HMap* dbindex_cache;
    /** World map geography (cache table 18) keyed by
     *  CacheProvider_WorldMapGeographyKey — the tiles of one map surface
     *  region, decoded on demand and dropped once the renderer has baked it. */
    struct HMap* worldmap_geography_cache;

    /**
     * Which cache this provider is reading: game, epoch, revision and quirks,
     * in the one value rscache's decoders take.
     *
     * Set once at boot from the manifest (see CacheProvider_SetProfile) and read
     * wherever a decoder needs to know the era. Before this existed, era information
     * reached decoders as a bare `int revision` lifted from whichever JS5 archive the
     * record came from — a per-archive counter whose *units* changed between eras —
     * or as a raw flag constant written out at the call site.
     *
     * Unset until CacheProvider_SetProfile. CacheProvider_Profile asserts the
     * identity is stated, so a provider used before SetProfile crashes instead of
     * decoding as the wrong branch.
     */
    struct RSCache profile;

    /**
     * Where the ASSETS TABLE's loads go: every loader's `start` queues its
     * load task on the queue CacheProvider_AssetLoadQueue returns, which is
     * this -- the one place the table's queue is chosen. Today the parallel
     * frame queue (App's `frame_runner`), whoever asked.
     *
     * Nothing else reads it to queue work: a loader's own siblings (an
     * interface's sprites, a texture's layers, a song's patches) go where the
     * loader is, by Task_Spawn. A test harness that names no queue here gets
     * none of the fan-outs that ask whether one is set (the preload opens its
     * indices inline then, task_dat2_preload.c).
     */
    struct ToriRS_TaskQueue* asset_queue;

    /**
     * The assets table every load goes through (engine/asset_requests.h):
     * one entry per asset that is wanted and not here, one load in flight
     * for it. A task that needs a record, a composite loader that needs its
     * parts, awaits the record's key here (Assets_Await) rather than running
     * the cache's load itself. Borrowed; set with CacheProvider_SetAssets.
     */
    struct Assets* assets;

    /**
     * Where a loader puts the work it has to COMPUTE once its reads are in,
     * when that is more than a frame's worth: the background queue (App's
     * `background_runner`), which is given time and time-sliced, where the
     * asset queue is drained. The frame contract's split: reads on the asset
     * queue, CPU-heavy decoding here. A loader that hands work here joins it
     * like any fan-out (Task_SpawnOn / a join), and asserts this is set. The loaders that do: music (task_dat2_music_load.c,
     * the track's unpack and the sample decode), dat2 and dat1 sound effects
     * (task_dat2_sound_load.c, the render's detached client and a rev-727 sample's Vorbis
     * decode; task_dat1_sound_load.c, the render) and the world map
     * (task_dat2_worldmap_load.c, the decode). (The dat1 ComponentPack's
     * jagfile decode is not here: the boot's preload does it,
     * task_dat1_preload.c.) NULL until named.
     */
    struct ToriRS_TaskQueue* compute_queue;

    /**
     * The sound renders in flight, by sound id, each from its open to its end
     * (CacheProvider_SoundRenderBegin / _End, from the dat1 and dat2 render
     * clients): the client task and its TaskWorker_SoundRender conversation,
     * which the owner of an effect's deadline finishes on the spot when it is
     * an inline render under way (CacheProvider_SoundRenderFinish) rather than
     * let our own scheduling lose the effect. Full is an assert.
     */
    struct
    {
        int sound_id;
        struct ToriRS_Task* task;
        struct TaskWorker_Client* client;
    } sound_renders[CACHE_PROVIDER_SOUND_RENDERS_MAX];
    int sound_render_count;

    /**
     * Told of every archive a CACHE_INVALIDATE evicts (CacheProvider_SetArchiveInvalidateHook):
     * the IO layer's half -- its decompressed-archive LRU and the JS5 client's
     * reference table (Js5ClientInvalidateArchive) -- which the provider cannot
     * reach. NULL: nothing below the provider is told.
     */
    void (*archive_invalidate_hook)(void* user, int index, int archive);
    void* archive_invalidate_user;
    /** Whether that invalidation's new reference table is still on its way
     *  (CacheProvider_SetArchiveReprimeHook). NULL: never. */
    int (*archive_reprime_hook)(void* user, int index);
    void* archive_reprime_user;
    /**
     * The maps index's re-prime after a CACHE_INVALIDATE of a square: primed
     * by `reprime_link` -- the IO's link, an outside owner -- from the
     * invalidation while its new reference table is on its way
     * (CacheProvider_ArchiveReprimePending), fired when the IO says it has
     * landed (CacheProvider_ArchiveReprimeTick). The world gather waits on it
     * before it reads which squares exist.
     */
    struct ToriRS_Trigger maps_reprime;
    struct ToriRS_TriggerOwner reprime_link;

    /**
     * Records a CACHE_INVALIDATE evicted, kept alive until the provider is
     * freed: an entity, a scene element or a parked task may still hold the
     * pointer it was handed (task_entity_assets.c, the CS2 host), and an
     * evicted record must stay readable for it. Bounded by the records that
     * were resident at each live reload; a dev lane's cost, never a player's.
     */
    struct ToriRS_Location** retired_locations;
    int retired_location_count;
    int retired_location_capacity;
    struct ToriRS_Npctype** retired_npctypes;
    int retired_npctype_count;
    int retired_npctype_capacity;
    struct ToriRS_Objtype** retired_objtypes;
    int retired_objtype_count;
    int retired_objtype_capacity;
    /** Floors (underlays and overlays share struct ToriRS_Flotype) and map
     *  elements, the same way: a scene build or an icon drawn this frame may
     *  hold the pointer it was handed. */
    struct ToriRS_Flotype** retired_flotypes;
    int retired_flotype_count;
    int retired_flotype_capacity;
    struct ToriRS_MapElement** retired_mapelements;
    int retired_mapelement_count;
    int retired_mapelement_capacity;

    /** Who defines a loc / npc / obj this cache does not hold
     *  (CacheProvider_SetAbsentRecordSource). NULL: nobody, and the load
     *  fails as it always did. */
    int (*absent_record_source)(void* user, int kind, int id);
    void* absent_record_user;

    /** Who loads what a readiness check found missing
     *  (CacheProvider_SetMissSink). NULL: nobody, and the *Ready checks are
     *  plain lookups. */
    void (*miss_sink)(void* user, enum CacheProviderMissKind kind, int id);
    void* miss_sink_user;

    /**
     * The CS2 load-time jit (docs/archive/2026-11/CS2_JIT.md 4.10), read by the load-site
     * dispatch CacheProvider_ClientScriptJit (engine/cs2_jit_cache.h) as each
     * clientscript is decoded. `cs2jit_enabled` 0 builds no overlay at all
     * (TORIRS_CS2_JIT=0); 1 (CacheProvider_InitEngineCaches' default) builds
     * one, from `cs2jit`'s pack when there is one, in memory otherwise.
     * `cs2jit` is borrowed: the App owns the platform cache and frees it
     * after the provider. Set with CacheProvider_SetCS2Jit.
     */
    int cs2jit_enabled;
    struct CS2JitCache* cs2jit;

    /** The audio loads its owner supplied (see struct CacheProviderAudioLoads);
     *  NULL: this provider loads no audio. Borrowed, static storage. */
    struct CacheProviderAudioLoads const* audio_loads;

    /** Where the boot's loads report their marks (CacheProvider_SetBootMark):
     *  the game thread's boot telemetry. NULL: nobody is told. The provider
     *  holds no clock and no report of its own. */
    void (*boot_mark)(void* user, char const* name);
    void* boot_mark_user;

    /** The instance's cache budgets (struct CacheProviderBudgets). */
    struct CacheProviderBudgets budgets;
    /** The largest texture a load bakes, in texels a side: 128, or 64 for the
     *  reference's low-memory mode (Pix3D.lowMemory: every texture at 64x64,
     *  a quarter of the bytes; a 128 texture is sampled down, and the renderer
     *  takes its u/v shift per texture). 64 only under RevConfig [memory]
     *  lowmem=1; 0 = 128. */
    int texture_size_max;
    /** RevConfig [memory] lowmem: the reference's low-memory mode. Under it
     *  the dat1 preload bakes the whole textures archive and releases it
     *  (Dat1_TexturesBakeAllAndRelease). */
    int lowmem;
    /** [lowmem] sound=0 (ToriRS_LowMem::no_sound): the dat1 preload discards
     *  the sound-effect archive (Client.load skips JagFX.init) -- nothing
     *  will play an effect (RS_Audio::lowmem_no_sound). */
    int no_sound;
    /** [lowmem] texture_anim=0 (ToriRS_LowMem::texture_anim_off): a dat1
     *  texture is baked with no scroll (Client.textureRunAnims returns). */
    int texture_anim_off;
    /** derived_clock at the last CacheProvider_BudgetMark: an entry whose
     *  last_used is above it is held against an insert's eviction. */
    uint64_t budget_mark;
    /** derived_clock at the last location trim: with
     *  CacheProviderBudgets::location_hold_last, a loc whose last_used is above
     *  it is held against the next one. */
    uint64_t location_mark;
    /** Inserts that left a cache over its ceiling because every entry left
     *  was held (struct CacheProviderBudgets). */
    uint64_t budget_overruns;
};

/** Install the audio loads (struct CacheProviderAudioLoads). Once. */
void
CacheProvider_SetAudioLoads(
    struct CacheProvider* provider,
    struct CacheProviderAudioLoads const* loads);

/** Tell `fn(user, name)` of each boot mark the provider's loads make. Once. */
void
CacheProvider_SetBootMark(
    struct CacheProvider* provider,
    void (*fn)(void* user, char const* name),
    void* user);

/** A boot load reached `name` (the hook copies what it keeps): told to the
 *  owner's hook, if any. */
void
CacheProvider_BootMark(
    struct CacheProvider* provider,
    char const* name);

/** The game thread's budgets: what a trim keeps today, no insert ceiling. */
struct CacheProviderBudgets
CacheProvider_BudgetsDefault(void);

/** Set this instance's budgets (struct CacheProviderBudgets). A ceiling, when
 *  set, is at least its keep. */
void
CacheProvider_SetBudgets(
    struct CacheProvider* provider,
    struct CacheProviderBudgets const* budgets);

/** From here, every entry read or added is held against an insert's eviction
 *  until the next mark: a build calls it at its start. */
void
CacheProvider_BudgetMark(struct CacheProvider* provider);

/** The assets table loads go through. See `assets`. */
void
CacheProvider_SetAssets(
    struct CacheProvider* provider,
    struct Assets* assets);

/** Name the queue the assets table's loads go on. See `asset_queue`. */
void
CacheProvider_SetAssetQueue(
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue);

/** THE ONE PLACE the assets table chooses the queue a load goes on: every
 *  loader's `start` (asset_cache_loaders.c, app_assets.c, the reference
 *  table's, the entity composites') queues its task here. Asserts one was
 *  named (CacheProvider_SetAssetQueue). */
struct ToriRS_TaskQueue*
CacheProvider_AssetLoadQueue(struct CacheProvider* provider);

/** Name the queue loaders hand their decoding to. See `compute_queue`. */
void
CacheProvider_SetComputeQueue(
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue);

/** Record which cache this provider reads. Call once, before any load task runs. */
void
CacheProvider_SetProfile(
    struct CacheProvider* provider,
    const struct RSCache* profile);

/** The cache profile. Asserts identity is set. */
static inline const struct RSCache*
CacheProvider_Profile(const struct CacheProvider* provider)
{
    assert(provider);
    assert(RSCache_ProfileIsIdentified(&provider->profile));
    return &provider->profile;
}

/** The CS2 config store. Asserts it was built: a script op that reads a
 *  value runs only after the boot has built it. */
static inline const struct CfgStore*
CacheProvider_CfgStore(const struct CacheProvider* provider)
{
    assert(provider);
    assert(provider->cfgstore);
    return provider->cfgstore;
}

/** Font `font_id`'s text widths from the resident metrics, decoded now (the
 *  provider's FontWidthsDecode). False when the font is not in the cache or
 *  the provider keeps no resident metrics (dat1, a test provider). */
bool
CacheProvider_FontWidthsResident(
    struct CacheProvider* provider,
    int font_id,
    int out_draw_width[256]);

/** Whether the boot has built the store yet. */
static inline bool
CacheProvider_HasCfgStore(const struct CacheProvider* provider)
{
    assert(provider);
    return provider->cfgstore != NULL;
}

/** Where the models' facts are kept: a build reads them and adds to them. */
static inline struct ModelFacts**
CacheProvider_ModelFacts(struct CacheProvider* provider)
{
    assert(provider);
    return &provider->model_facts;
}

/** Whether facts were learned that no record holds, and there is one to hold
 *  them. */
bool
CacheProvider_ModelFactsUnkept(struct CacheProvider const* provider);

/** Hand the provider the store the boot built; the provider frees it. Once. */
void
CacheProvider_SetCfgStore(
    struct CacheProvider* provider,
    struct CfgStore* store);

/** World-builder map key: encodes a map square (map_x, map_z) into a single int. */
static inline int
CacheProvider_MapId(
    int map_x,
    int map_z)
{
    return (map_x << 16) | (map_z & 0xFFFF);
}

/**
 * Descriptor for a name-keyed dat1 media-jagfile sprite load (from a RevConfig
 * [sprite:] section). Neutral so cache_provider stays decoupled from
 * uitree_builder_manifest. All pointers borrowed for the CreateTask call only —
 * the task deep-copies.
 */
struct CacheProviderSpriteSource
{
    char const* name;           /* registry key, e.g. "sideicons" */
    char const* format;         /* "pix8" | "pix32" */
    char const* data_filename;  /* "sideicons.dat" */
    char const* index_filename; /* "index.dat" */
    /** revconfig `archive=`: "title" reads the title-and-fonts jagfile, which
     *  is where the login screen's art lives. NULL/anything else means the
     *  media jagfile, where every other dat1 sprite is. */
    char const* archive;
    int atlas_index;
    int atlas_count; /* <= 0: single frame at atlas_index */
    int crop_x;
    int crop_y;
    int crop_width;
    int crop_height;
    char const (*transform)[64]; /* "flip_h"/"flip_v" entries */
    int transform_count;
};

struct CacheProviderVTable
{
    struct ToriRS_Task* (*Task_ModelLoad)(
        struct CacheProvider* provider,
        int model_id);
    /**
     * Each model's use flags, by model id (the dat1 version list's
     * "model_index": 0x01 tutorial island, 0x02 dynamic, 0x04 npc and mapped
     * scenery, 0x08/0x10 worn items, 0x20/0x40 inventory items, 0x80 player
     * chatheads), and their count in *out_count. NULL on a provider that
     * records none (dat2, test providers). What
     * CacheProvider_CleanupSceneModels reads.
     */
    uint8_t const* (*ModelUseFlags)(
        struct CacheProvider* provider,
        int* out_count);
    struct ToriRS_Task* (*Task_ComponentPackLoad)(
        struct CacheProvider* provider,
        int iface_id);
    struct ToriRS_Task* (*Task_ClientScriptLoad)(
        struct CacheProvider* provider,
        int script_id);
    /**
     * Client script `script_id` decoded and prepared NOW, from the archive the
     * boot made resident: no IO and no wait. NULL when the cache has no such
     * script (or the provider holds no resident archive: dat1, and a test
     * provider, whose scripts are put in by hand). The caller owns the script
     * (CacheProvider_ClientScriptGet files it in the LRU).
     */
    struct CS2VM2_Script* (*ClientScriptDecode)(
        struct CacheProvider* provider,
        int script_id);
    /**
     * Interface group `iface_id`'s ComponentPack decoded NOW from resident
     * interface data (dat2: the archive the boot made resident; dat1: the
     * interfaces list its preload decoded). NULL when the cache has no such
     * group. The caller owns it (CacheProvider_ComponentPackRequire files it).
     */
    struct ToriRS_ComponentPack* (*ComponentPackDecode)(
        struct CacheProvider* provider,
        int iface_id);
    /**
     * Font `font_id`'s text widths (ToriRS_Font::draw_width) decoded NOW from
     * the font metrics the boot made resident (dat2: the fonts table): what
     * parawidth / paraheight measure with when the full font, glyph sprites
     * and all, is not loaded yet. False when the cache has no such font. NULL
     * on a provider with no resident metrics (dat1, test providers).
     */
    bool (*FontWidthsDecode)(
        struct CacheProvider* provider,
        int font_id,
        int out_draw_width[256]);
    /**
     * Load the clientscript index's reference table, so the trigger lookup
     * below can answer. NULL on providers with no such table (dat1 has no
     * named clientscript groups and so no client triggers at all).
     */
    struct ToriRS_Task* (*Task_ClientScriptTableLoad)(
        struct CacheProvider* provider);
    /**
     * The clientscript whose GROUP NAME hashes to `name_hash`, or -1.
     *
     * The cache addresses trigger scripts by name, not by id: a script bound to
     * "npc 3317 spawned" lives in the group NAMED "849187" -- the decimal
     * string of `3317 * 256 + 35`. See game/rs_client_trigger.h for the three
     * hash forms and what they mean.
     *
     * -1 also covers "the table is not loaded yet", which is why the caller
     * must not treat it as "this cache has no such script": a trigger that
     * fired during boot is one the App re-fires once the table arrives.
     */
    int (*ClientScriptIdByNameHash)(
        struct CacheProvider* provider,
        int name_hash);
    struct ToriRS_Task* (*Task_ObjLoad)(
        struct CacheProvider* provider,
        int obj_id);
    /** Decode every objtype in the config group into objtype_cache in one pass
     * (the whole group is one archive read). Backs the OC_FIND item-name
     * search. NULL on providers that cannot enumerate the obj group. */
    struct ToriRS_Task* (*Task_ObjLoadAll)(
        struct CacheProvider* provider);
    struct ToriRS_Task* (*Task_NpcLoad)(
        struct CacheProvider* provider,
        int npc_id);
    struct ToriRS_Task* (*Task_SpotanimLoad)(
        struct CacheProvider* provider,
        int spotanim_id);
    struct ToriRS_Task* (*Task_IdkLoad)(
        struct CacheProvider* provider,
        int idk_id);
    /** Every kit of the idk table, from 0 up to the first id the cache does
     * not hold, in one task (the table is one config group, decoded whole);
     * sets idk_table_loaded. NULL when it is already loaded, or on a provider
     * that cannot enumerate its kits. */
    struct ToriRS_Task* (*Task_IdkTableLoad)(
        struct CacheProvider* provider);
    struct ToriRS_Task* (*Task_MapTerrainLoad)(
        struct CacheProvider* provider,
        int map_x,
        int map_z);
    struct ToriRS_Task* (*Task_MapSceneryLoad)(
        struct CacheProvider* provider,
        int map_x,
        int map_z);
    struct ToriRS_Task* (*Task_LocLoad)(
        struct CacheProvider* provider,
        int loc_id);
    struct ToriRS_Task* (*Task_FlotypeLoad)(
        struct CacheProvider* provider,
        int flo_id);
    struct ToriRS_Task* (*Task_UnderlayLoad)(
        struct CacheProvider* provider,
        int underlay_id);
    struct ToriRS_Task* (*Task_TextureLoad)(
        struct CacheProvider* provider,
        int texture_id);
    /** Build the scene animation for a sequence id (frames + framemap/base are
     * cache-format specific). NULL on providers without animation data. */
    struct ToriRS_Task* (*Task_SequenceLoad)(
        struct CacheProvider* provider,
        struct ToriDraw_Scene* scene,
        int seq_id);
    struct ToriRS_Task* (*Task_SpriteLoad)(
        struct CacheProvider* provider,
        int sprite_id);
    /** Resolve + load a sprites-table archive by name (e.g. "scrollbar"). */
    struct ToriRS_Task* (*Task_SpriteLoadByName)(
        struct CacheProvider* provider,
        char const* archive_name);
    /**
     * Resolve + load a graphic-defaults sprite by SLOT, out of the defaults
     * table, the way the client does. NULL for a cache format that has no such
     * table -- dat1 among them -- in which case the slot stays unbound, exactly
     * as an era-absent archive does on the name path.
     */
    struct ToriRS_Task* (*Task_DefaultsSpriteLoad)(
        struct CacheProvider* provider,
        int slot,
        char const* name);
    /** Dat1: load a named media-jagfile sprite; id assigned + name-mapped. NULL for dat2. */
    struct ToriRS_Task* (*Task_SpriteLoadFromSource)(
        struct CacheProvider* provider,
        struct CacheProviderSpriteSource const* source);
    struct ToriRS_Task* (*Task_FontLoad)(
        struct CacheProvider* provider,
        int font_id);
    /** Dat1: load a title-jagfile font (e.g. "b12") into slot cache_font_id. NULL for dat2. */
    struct ToriRS_Task* (*Task_FontLoadByName)(
        struct CacheProvider* provider,
        char const* font_name,
        int cache_font_id);
    struct ToriRS_Task* (*Task_EnumLoad)(
        struct CacheProvider* provider,
        int enum_id);
    struct ToriRS_Task* (*Task_StructLoad)(
        struct CacheProvider* provider,
        int struct_id);
    struct ToriRS_Task* (*Task_ParamLoad)(
        struct CacheProvider* provider,
        int param_id);
    /** Load one inventory type's capacity. Missing records are cached as zero
     *  so a script does not yield and re-read config group 5 forever. */
    struct ToriRS_Task* (*Task_InvtypeLoad)(
        struct CacheProvider* provider,
        int inv_id);
    /** Decode DBROW config (kind 38) for a row id into dbrow_cache. */
    struct ToriRS_Task* (*Task_DbRowLoad)(
        struct CacheProvider* provider,
        int row_id);
    /** Decode DBTABLE config (kind 39) for a table id into dbtable_cache. */
    struct ToriRS_Task* (*Task_DbTableLoad)(
        struct CacheProvider* provider,
        int table_id);
    /** Decode a table's DBTABLEINDEX (cache table 21) into dbindex_cache. */
    struct ToriRS_Task* (*Task_DbTableIndexLoad)(
        struct CacheProvider* provider,
        int table_id);
    struct ToriRS_Task* (*Task_ComponentLoad)(
        struct CacheProvider* provider,
        int packed_component_id);
    /** The whole world map: the areas (when the boot has not loaded them) and
     *  then the composite half, filled into them. NULL on caches without one. */
    struct ToriRS_Task* (*Task_WorldMapLoad)(struct CacheProvider* provider);
    /** The world map's areas only ("details"), decoded inline: the boot's
     *  load (struct ToriRS_WorldMapAreas). NULL on caches without one. */
    struct ToriRS_Task* (*Task_WorldMapAreasLoad)(struct CacheProvider* provider);
    struct ToriRS_Task* (*Task_MapElementLoad)(
        struct CacheProvider* provider,
        int element_id);
    /**
     * Decode one map surface region's geography into worldmap_geography_cache.
     * `sources` are that region's compositemap records (one for a whole region,
     * several for a chunk-assembled one); the task loads every file they name.
     */
    struct ToriRS_Task* (*Task_WorldMapGeographyLoad)(
        struct CacheProvider* provider,
        int key,
        struct ToriRS_WorldMapRegionSource const* sources,
        int source_count);
    /**
     * Is `texture_id` drawable by the SD renderer? rs-map-viewer's TextureLoader.isSd.
     *
     * The RS2 procedural system marks most materials HD-only — 880 of cache.643's 1164 —
     * and the SD client draws faces and overlays that name one as PLAIN COLOUR, not as a
     * missing texture: ModelData.light() nulls the face texture and SceneBuilder falls back
     * to the overlay's own HSL. Skipping the face instead (our missing-texture behaviour)
     * or texturing it anyway (what we did before this existed) are both visibly wrong, the
     * second spectacularly: every pebble/rubble decor in 643 is an HD-only material over a
     * dark recoloured base, so the whole desert rendered as glaring white gravel.
     *
     * NULL slot means every texture is SD (sprite-backed systems, dat1) — the reference's
     * SpriteTextureLoader.isSd is a constant true.
     */
    bool (*TextureIsSd)(
        struct CacheProvider* provider,
        int texture_id);
    /**
     * A live reload rewrote archive `archive` of index `index`: drop what the
     * provider's own loaders keep derived from it (dat2: the split group in
     * its group LRU), so the next record read re-reads the archive. NULL on a
     * provider that keeps nothing (dat1).
     */
    void (*InvalidateArchive)(
        struct CacheProvider* provider,
        int index,
        int archive);
};

void
CacheProvider_InitEngineCaches(struct CacheProvider* provider);

void
CacheProvider_FreeEngineCaches(struct CacheProvider* provider);

/** Version of provider-resident assets observable by UITree host requests. */
uint64_t
CacheProvider_UIAssetRevision(struct CacheProvider const* provider);

/** Moves when a resident objtype, model or texture leaves or is replaced
 *  (CacheProvider::asset_drop_revision). Never 0 once anything has left. */
static inline uint64_t
CacheProvider_AssetDropRevision(struct CacheProvider const* provider)
{
    assert(provider);
    return provider->asset_drop_revision;
}

void
CacheProvider_ModelAdd(
    struct CacheProvider* provider,
    int model_id,
    struct ToriRS_Model* model);

struct ToriRS_Model*
CacheProvider_ModelGet(
    struct CacheProvider* provider,
    int model_id);

bool
CacheProvider_ModelHas(
    struct CacheProvider* provider,
    int model_id);

/*
 * A world build's read of a model: CacheProvider_ModelGet without marking the
 * entry as used by anything but builds. ModelGet marks it (an entity, an
 * interface, the editor); ModelHas does not.
 */
struct ToriRS_Model*
CacheProvider_ModelGetForBuild(
    struct CacheProvider* provider,
    int model_id);

/*
 * Drop every model a world build read and nothing else has (a model loaded and
 * not read yet -- a loc change's, waiting for the rebuild -- is not a build's
 * and stays). The scene keeps no pointer into a source model (each placement
 * converted its own), so these are build input. A model an entity or an
 * interface read stays. Mechanism only: the game asks for it when a build has
 * landed (App_WorldBuildCachesCleanup, the reference's `LocType.mc1.clear()`).
 * While a trim is held (a staged build still reading) it runs at the last
 * CacheProvider_TrimRelease. A later build, a loc change or an edit loads what
 * it needs again through the assets table, which asks this cache.
 */
void
CacheProvider_DropBuildOnlyModels(struct CacheProvider* provider);

/*
 * Drop every resident model whose use flags (CacheProviderVTable::ModelUseFlags)
 * share no bit with `keep_use_mask` (0..255); a model past the table counts as
 * used by nothing. The reference's low-memory unload after a map build
 * (Client.mapBuild: `(onDemand.getModelUse(i) & 0x79) == 0` -> Model.unload).
 * Mechanism only, asked by the game (App_WorldBuildCachesCleanup). The
 * provider must record model use (asserted). While a trim is held it runs at
 * the last CacheProvider_TrimRelease. Whatever is dropped loads again on its
 * next ask, as the reference's Model.get refetches.
 */
void
CacheProvider_CleanupSceneModels(
    struct CacheProvider* provider,
    int keep_use_mask);

void
CacheProvider_ModelsCleanup(struct CacheProvider* provider);

/*
 * Drop the least recently used models, sprites and map squares (terrain and
 * scenery), keeping a working set of each.
 *
 * All of these caches are derived and nothing retains what it gets out of them
 * — every reader converts into its own object, and a square is only read while
 * the builder meshes it — so an eviction costs a reload and nothing else. What is *not* safe is evicting at an arbitrary moment: a world
 * build preloads its models and then consumes them synchronously, so this must
 * be called between builds rather than from the insert path. Task_WorldLoad
 * calls it before it starts preloading, which is where Client-TS clears its
 * model/sprite LruCaches too (Client.mapBuild -> clearCaches).
 */
void
CacheProvider_TrimDerivedCaches(struct CacheProvider* provider);

/*
 * Keep every derived record resident until the matching CacheProvider_TrimRelease.
 *
 * TrimDerivedCaches is safe "between builds", and a build stepped across frames
 * (the background rebuild, app_world_job.c) is between nothing: each unit
 * re-reads its maps, loc configs and models here, and another load's trim in
 * the meantime -- a boat deck's Task_WorldLoad -- would evict a record the
 * next unit reads as absent, silently. A held trim is skipped, not deferred:
 * the next build's own trim catches up. Counted, so holds nest.
 */
void
CacheProvider_TrimHold(struct CacheProvider* provider);

void
CacheProvider_TrimRelease(struct CacheProvider* provider);

void
CacheProvider_SpriteAdd(
    struct CacheProvider* provider,
    int sprite_id,
    struct ToriRS_Sprite* sprite);

struct ToriRS_Sprite*
CacheProvider_SpriteGet(
    struct CacheProvider* provider,
    int sprite_id);

bool
CacheProvider_SpriteHas(
    struct CacheProvider* provider,
    int sprite_id);

/**
 * Record that the sprites table has no archive `sprite_id` -- an answer, not a
 * failed read. A loader marks it when its read came back empty for an id the
 * table does not list; a read of a LISTED id that came back empty is a failure
 * and is never marked, because the next attempt may well succeed. What reads
 * it: the bridge's pending sprites (UITreeSceneBridge_BindSprite), which stop
 * asking for an id that can never arrive.
 */
void
CacheProvider_SpriteMarkAbsent(
    struct CacheProvider* provider,
    int sprite_id);

bool
CacheProvider_SpriteAbsent(
    struct CacheProvider* provider,
    int sprite_id);

/**
 * Record that the objtype config group has no record `obj_id` -- a recording
 * of a newer revision names objs this cache never had. An answer, like
 * CacheProvider_SpriteMarkAbsent: the group was read and does not list it. A
 * group read that failed marks nothing. What reads it: ObjModelLoad_NeedsWork,
 * so the icon loaders stop asking for an obj that can never arrive.
 */
void
CacheProvider_ObjtypeMarkAbsent(
    struct CacheProvider* provider,
    int obj_id);

bool
CacheProvider_ObjtypeAbsent(
    struct CacheProvider* provider,
    int obj_id);

/**
 * Record / look up a sprites-table archive id by cache-native name
 * (e.g. "scrollbar"). Returns -1 if unknown.
 *
 * `CACHE_PROVIDER_SPRITE_ABSENT` may be recorded in place of an id: "the
 * sprites table has been consulted and has no archive of this name". It is
 * negative, so every `>= 0` caller already treats it as not-found; what it adds
 * is that a by-name load can tell a name it has never tried from one that can
 * never resolve, instead of re-walking the table (and re-logging the failure)
 * on every interface open. -1 itself is rejected — it would be
 * indistinguishable from the lookup's own "unknown".
 */
#define CACHE_PROVIDER_SPRITE_ABSENT (-2)

/*
 * Ids for sprites the CLIENT builds rather than decodes.
 *
 * A dat2 sprite is keyed by its own archive id, so anything synthesised has to
 * live outside that range or it silently takes some real archive's slot -- the
 * title panel is assembled from a BINARY-table image, whose id 0 is a
 * perfectly ordinary sprite archive id as well.
 */
#define CACHE_PROVIDER_SPRITE_SYNTHETIC_BASE 0x40010000
/** The composited title backdrop. @see engine/title_panel.h. */
#define CACHE_PROVIDER_SPRITE_TITLE_PANEL (CACHE_PROVIDER_SPRITE_SYNTHETIC_BASE + 0)

void
CacheProvider_SpriteNameMapPut(
    struct CacheProvider* provider,
    char const* archive_name,
    int sprite_id);

int
CacheProvider_SpriteIdByName(
    struct CacheProvider* provider,
    char const* archive_name);

/**
 * Release one resident sprite: freed, and no longer resident, so the next
 * load of it decodes it again. Not resident is not a mistake -- the LRU may
 * already have taken it -- and is a no-op.
 *
 * For an owner that knows a sprite has no further use: the title's own art
 * when the client leaves the title scene (app/app_scene.c). The bridge's
 * scene copy is the bridge's to release (UITreeSceneBridge_ReleaseSprite).
 */
void
CacheProvider_SpriteRemove(
    struct CacheProvider* provider,
    int sprite_id);

/**
 * Forget what `archive_name` resolved to, so a by-name load resolves and
 * loads it afresh. The partner of CacheProvider_SpriteRemove for a sprite
 * whose loader keys its "already loaded" on the name (the title panel's).
 * An unknown name is a no-op.
 */
void
CacheProvider_SpriteNameMapRemove(
    struct CacheProvider* provider,
    char const* archive_name);

void
CacheProvider_SpritesCleanup(struct CacheProvider* provider);

void
CacheProvider_FontAdd(
    struct CacheProvider* provider,
    int font_id,
    struct ToriRS_Font* font);

struct ToriRS_Font*
CacheProvider_FontGet(
    struct CacheProvider* provider,
    int font_id);

bool
CacheProvider_FontHas(
    struct CacheProvider* provider,
    int font_id);

void
CacheProvider_FontsCleanup(struct CacheProvider* provider);

void
CacheProvider_EnumAdd(
    struct CacheProvider* provider,
    int enum_id,
    struct ToriRS_Enum* e);

struct ToriRS_Enum*
CacheProvider_EnumGet(
    struct CacheProvider* provider,
    int enum_id);

bool
CacheProvider_EnumHas(
    struct CacheProvider* provider,
    int enum_id);

void
CacheProvider_EnumsCleanup(struct CacheProvider* provider);

void
CacheProvider_StructAdd(
    struct CacheProvider* provider,
    int struct_id,
    struct ToriRS_Struct* s);

struct ToriRS_Struct*
CacheProvider_StructGet(
    struct CacheProvider* provider,
    int struct_id);

bool
CacheProvider_StructHas(
    struct CacheProvider* provider,
    int struct_id);

void
CacheProvider_StructsCleanup(struct CacheProvider* provider);

void
CacheProvider_ParamAdd(
    struct CacheProvider* provider,
    int param_id,
    struct ToriRS_ParamType* param);

struct ToriRS_ParamType*
CacheProvider_ParamGet(
    struct CacheProvider* provider,
    int param_id);

bool
CacheProvider_ParamHas(
    struct CacheProvider* provider,
    int param_id);

void
CacheProvider_ParamsCleanup(struct CacheProvider* provider);

/** Cache one inventory type capacity. A size of zero is a cached answer. */
void
CacheProvider_InvtypeAdd(
    struct CacheProvider* provider,
    int inv_id,
    int size);

/**
 * Look up an inventory type capacity.
 *
 * Returns true when the id has been cached and writes its capacity to
 * `out_size`. The presence return is deliberately separate from the value:
 * zero is the cached default for an absent inventory type, while false means
 * the provider has not attempted to load this id yet.
 */
bool
CacheProvider_InvtypeGet(
    struct CacheProvider* provider,
    int inv_id,
    int* out_size);

void
CacheProvider_InvtypesCleanup(struct CacheProvider* provider);

void
CacheProvider_DbRowAdd(
    struct CacheProvider* provider,
    int row_id,
    struct RSCache_Dat2ConfigDbRow* row);

struct RSCache_Dat2ConfigDbRow*
CacheProvider_DbRowGet(
    struct CacheProvider* provider,
    int row_id);

bool
CacheProvider_DbRowHas(
    struct CacheProvider* provider,
    int row_id);

void
CacheProvider_DbRowsCleanup(struct CacheProvider* provider);

void
CacheProvider_DbTableAdd(
    struct CacheProvider* provider,
    int table_id,
    struct RSCache_Dat2ConfigDbTable* table);

struct RSCache_Dat2ConfigDbTable*
CacheProvider_DbTableGet(
    struct CacheProvider* provider,
    int table_id);

bool
CacheProvider_DbTableHas(
    struct CacheProvider* provider,
    int table_id);

void
CacheProvider_DbTablesCleanup(struct CacheProvider* provider);

void
CacheProvider_DbTableIndexAdd(
    struct CacheProvider* provider,
    int table_id,
    struct ToriRS_DbTableIndex* index);

struct ToriRS_DbTableIndex*
CacheProvider_DbTableIndexGet(
    struct CacheProvider* provider,
    int table_id);

bool
CacheProvider_DbTableIndexHas(
    struct CacheProvider* provider,
    int table_id);

void
CacheProvider_DbTableIndexesCleanup(struct CacheProvider* provider);

/**
 * World map areas are one object for the whole cache, so there is no id: the
 * provider owns whatever the load tasks decoded, and NULL means "not loaded yet
 * or this cache has no world map".
 */
void
CacheProvider_WorldMapSet(
    struct CacheProvider* provider,
    struct ToriRS_WorldMapAreas* areas);

/** The whole map: the areas with their composite half filled in, or NULL. */
struct ToriRS_WorldMapAreas*
CacheProvider_WorldMapGet(struct CacheProvider* provider);

/** The areas, whether or not their composite half is in yet, or NULL. */
struct ToriRS_WorldMapAreas*
CacheProvider_WorldMapAreasGet(struct CacheProvider* provider);

/** The composite half's load progress, 0..100 (the loading bar). */
int
CacheProvider_WorldMapCompositePercent(struct CacheProvider* provider);

void
CacheProvider_WorldMapSetCompositePercent(
    struct CacheProvider* provider,
    int percent);

/** Cache key for one map surface region of one area. */
static inline int
CacheProvider_WorldMapGeographyKey(
    int area_id,
    int region_x,
    int region_y)
{
    return ((area_id & 0xFF) << 24) | ((region_x & 0xFFF) << 12) | (region_y & 0xFFF);
}

void
CacheProvider_WorldMapGeographyAdd(
    struct CacheProvider* provider,
    int key,
    struct RSCache_WorldMapGeography* geography);

struct RSCache_WorldMapGeography*
CacheProvider_WorldMapGeographyGet(
    struct CacheProvider* provider,
    int key);

bool
CacheProvider_WorldMapGeographyHas(
    struct CacheProvider* provider,
    int key);

/** Free the decoded tiles and drop the entry; the renderer calls this once it
 *  has baked the region, so the tile arrays are not held for every region. */
void
CacheProvider_WorldMapGeographyRelease(
    struct CacheProvider* provider,
    int key);

void
CacheProvider_MapElementAdd(
    struct CacheProvider* provider,
    int element_id,
    struct ToriRS_MapElement* element);

struct ToriRS_MapElement*
CacheProvider_MapElementGet(
    struct CacheProvider* provider,
    int element_id);

bool
CacheProvider_MapElementHas(
    struct CacheProvider* provider,
    int element_id);

void
CacheProvider_MapElementsCleanup(struct CacheProvider* provider);

void
CacheProvider_ComponentPackAdd(
    struct CacheProvider* provider,
    int iface_id,
    struct ToriRS_ComponentPack* pack);

struct ToriRS_ComponentPack*
CacheProvider_ComponentPackGet(
    struct CacheProvider* provider,
    int iface_id);

bool
CacheProvider_ComponentPackHas(
    struct CacheProvider* provider,
    int iface_id);

void
CacheProvider_ComponentPacksCleanup(struct CacheProvider* provider);

/* What CacheProvider_InvalidateArchive did with one archive. */
enum CacheProviderInvalidate
{
    /** Nothing decoded from it was resident: the next read fetches it. */
    CACHE_PROVIDER_INVALIDATE_NONE = 0,
    /** Its decoded records were dropped. */
    CACHE_PROVIDER_INVALIDATE_EVICTED = 1,
    /** Records of this index are held by live state (a running CS2 frame, an
     *  entity's type) and are not dropped under it: the change shows at the
     *  next login. */
    CACHE_PROVIDER_INVALIDATE_DEFERRED = 2,
};

/**
 * CACHE_INVALIDATE (the live reload): drop what was decoded from archive
 * `archive` of cache index `index`, so the next use reads the rebuilt one.
 *
 *   index 3 (interfaces): the interface's pack -- replacing a mounted
 *     interface's pack is the same operation the interface editor's live mount
 *     already performs.
 *   index 2, archive 6 / 9 / 10 (the loc, npc and obj config groups): every
 *     resident loctype / npctype / objtype (the group holds every record of
 *     the kind). Evicted records are RETIRED, not freed (see
 *     `retired_locations`), so a holder of an old pointer reads stale data,
 *     never freed memory; the next CacheProvider_*Get misses and the loader
 *     decodes the rebuilt group.
 *   index 2, archive 1 / 4 (underlays, overlays): every resident floor, and
 *     the dat2 provider's decoded copy of the group; the scene build that
 *     follows (the server owes a REBUILD) bakes the rebuilt colours into the
 *     terrain and the minimap. Retired the same way.
 *   index 2, archive 35 (map elements): every resident element; the minimap
 *     and the world map resolve an icon's element when they draw it, so the
 *     next frame asks for the rebuilt one. Retired the same way.
 *
 * For the evicted archives the provider's own derived copy (vtable
 * InvalidateArchive: dat2's split-group LRU) and the IO layer
 * (`archive_invalidate_hook`) are told too. Every other archive answers
 * DEFERRED: its records are held by live state (config tables the VMs and
 * varp layout read, client scripts under a running CS2 frame) and show at the
 * next login.
 */
enum CacheProviderInvalidate
CacheProvider_InvalidateArchive(
    struct CacheProvider* provider,
    int index,
    int archive);

/**
 * Who owns the IO below the provider registers here to hear every archive
 * CacheProvider_InvalidateArchive evicts (index, archive), and must drop its
 * own copies of it: a decompressed-archive LRU, and the JS5 client's reference
 * table for the index (Js5ClientInvalidateArchive), so the next read fetches
 * the rebuilt archive instead of re-serving the stored one. NULL unregisters.
 */
void
CacheProvider_SetArchiveInvalidateHook(
    struct CacheProvider* provider,
    void (*hook)(void* user, int index, int archive),
    void* user);

/**
 * Who owns the JS5 client answers whether an invalidated index's new reference
 * table is still on its way: until it lands, an archive the reload just ADDED
 * reads as absent. NULL unregisters.
 */
void
CacheProvider_SetArchiveReprimeHook(
    struct CacheProvider* provider,
    int (*hook)(void* user, int index),
    void* user);

int
CacheProvider_ArchiveReprimePending(
    struct CacheProvider* provider,
    int index);

/** The maps index's re-prime trigger (`maps_reprime`). */
struct ToriRS_Trigger*
CacheProvider_MapsReprime(struct CacheProvider* provider);

/**
 * The IO's link moved (a JS5 tick): if the maps index's re-prime is primed
 * and its table is no longer on its way -- landed, or the link died -- fire
 * it. `user` is the provider. The IO calls it after every tick of its link
 * (PlatformX_IO_SetReprimeTickHook); it is the link telling the client its
 * answer came, as a read's answer clears its item.
 */
void
CacheProvider_ArchiveReprimeTick(void* user);

/** packed_id = (iface_id << 16) | (child & 0xFFFF). Resolves into pack cache. */
struct ToriRS_Component*
CacheProvider_ComponentGet(
    struct CacheProvider* provider,
    int packed_id);

bool
CacheProvider_ComponentHas(
    struct CacheProvider* provider,
    int packed_id);

/** True if the iface pack containing packed_id is loaded. */
bool
CacheProvider_ComponentPackHasForComponent(
    struct CacheProvider* provider,
    int packed_id);

/** The load-time jit's switch and platform cache (see `cs2jit_enabled`).
 *  `cache` may be NULL: overlays are then built in memory every time. */
void
CacheProvider_SetCS2Jit(
    struct CacheProvider* provider,
    int enabled,
    struct CS2JitCache* cache);

void
CacheProvider_ClientScriptAdd(
    struct CacheProvider* provider,
    int script_id,
    struct CS2VM2_Script* script);

/**
 * Client script `script_id`, prepared: from the LRU, else decoded and prepared
 * now from the resident archive (the provider's ClientScriptDecode) and filed.
 * Never waits. NULL only when the cache has no such script. The pointer is good
 * while the script is on a call stack, or until the next call that can decode
 * (an eviction may free any script no VM is running).
 */
struct CS2VM2_Script*
CacheProvider_ClientScriptGet(
    struct CacheProvider* provider,
    int script_id);

/** Whether the cache has script `script_id`: CacheProvider_ClientScriptGet's
 *  answer, so it decodes on a miss. */
bool
CacheProvider_ClientScriptHas(
    struct CacheProvider* provider,
    int script_id);

/** The script if it is prepared and kept now, else NULL: no decode, no
 *  change to the LRU's order (a debug dump, the jit pack's planner). */
struct CS2VM2_Script*
CacheProvider_ClientScriptPeek(
    struct CacheProvider const* provider,
    int script_id);

/** How many prepared scripts the LRU keeps (0: every one). Evicts down to it. */
void
CacheProvider_SetClientScriptBound(
    struct CacheProvider* provider,
    uint32_t bound);

/** Prepared scripts kept now. */
uint32_t
CacheProvider_ClientScriptCount(struct CacheProvider const* provider);

void
CacheProvider_ClientScriptsCleanup(struct CacheProvider* provider);

/** One `cs2-scripts:` line of the LRU's counters (a TORIRS_CS2_SCRIPT_STATS
 *  build; nothing in any other). */
void
CacheProvider_ClientScriptStatsReport(
    struct CacheProvider const* provider,
    char const* when);

/**
 * Interface group `iface_id`'s ComponentPack: resident, else decoded now from
 * resident interface data (the provider's ComponentPackDecode) and filed.
 * Never waits. NULL when the cache has no such group, or the provider has no
 * resident interface data and the pack is not loaded.
 */
struct ToriRS_ComponentPack*
CacheProvider_ComponentPackRequire(
    struct CacheProvider* provider,
    int iface_id);

void
CacheProvider_ObjtypeAdd(
    struct CacheProvider* provider,
    int obj_id,
    struct ToriRS_Objtype* objtype);

struct ToriRS_Objtype*
CacheProvider_ObjtypeGet(
    struct CacheProvider* provider,
    int obj_id);

bool
CacheProvider_ObjtypeHas(
    struct CacheProvider* provider,
    int obj_id);

void
CacheProvider_ObjtypesCleanup(struct CacheProvider* provider);

/** Exact-name lookup via objtype_name_cache: returns the obj id whose name
 *  (case-insensitively) equals `name`, or -1 if none is resident. */
int
CacheProvider_ObjtypeIdByName(
    struct CacheProvider* provider,
    char const* name);

/** OC_FIND item-name search: scans every resident objtype and collects the ids
 *  whose name is present, is not "null", and (lowercased) contains
 *  `lower_query` (which the caller must already have lowercased), and -- when
 *  `ge_tradeable_only` -- which are Grand Exchange tradeable. On a match it
 *  allocates an ascending-sorted id array in `out_group` into *out_ids (the
 *  caller frees it from that group) and returns the count; returns 0 (and
 *  *out_ids = NULL) when nothing matches. */
int
CacheProvider_ObjtypeSearchByName(
    struct CacheProvider* provider,
    char const* lower_query,
    bool ge_tradeable_only,
    struct ToriMem_Group* out_group,
    int** out_ids);

/** The id of the first RESIDENT objtype `match` accepts, or -1 when none does.
 *
 *  Residency is the whole point: this asks what the cache HAS ALREADY LOADED,
 *  never starting IO of its own, so a caller wanting to know whether this
 *  cache's records carry some field asks it of the records in hand. Iteration
 *  order is the hash map's, so with several matches the id is any one of
 *  them -- callers use it as a predicate, not a lookup. */
int
CacheProvider_ObjtypeFindResident(
    struct CacheProvider* provider,
    bool (*match)(struct ToriRS_Objtype const* objtype, void* user),
    void* user);

void
CacheProvider_NpctypeAdd(
    struct CacheProvider* provider,
    int npc_id,
    struct ToriRS_Npctype* npctype);

struct ToriRS_Npctype*
CacheProvider_NpctypeGet(
    struct CacheProvider* provider,
    int npc_id);

bool
CacheProvider_NpctypeHas(
    struct CacheProvider* provider,
    int npc_id);

void
CacheProvider_NpctypesCleanup(struct CacheProvider* provider);

void
CacheProvider_SpotanimtypeAdd(
    struct CacheProvider* provider,
    int spotanim_id,
    struct ToriRS_Spotanimtype* spotanimtype);

struct ToriRS_Spotanimtype*
CacheProvider_SpotanimtypeGet(
    struct CacheProvider* provider,
    int spotanim_id);

bool
CacheProvider_SpotanimtypeHas(
    struct CacheProvider* provider,
    int spotanim_id);

void
CacheProvider_SpotanimtypesCleanup(struct CacheProvider* provider);

void
CacheProvider_SoundAdd(
    struct CacheProvider* provider,
    int sound_id,
    struct ToriRS_Sound* sound);

struct ToriRS_Sound*
CacheProvider_SoundGet(
    struct CacheProvider* provider,
    int sound_id);

bool
CacheProvider_SoundHas(
    struct CacheProvider* provider,
    int sound_id);

void
CacheProvider_SoundsCleanup(struct CacheProvider* provider);

/* The sound renders in flight (Begin / End / Finish) are the audio loads'
 * seam with the worker service: defined in engine/cache_provider_audio.c, so
 * the provider itself names no service. */

/** The render client `task` opened `client`, the render of `sound_id`. */
void
CacheProvider_SoundRenderBegin(
    struct CacheProvider* provider,
    int sound_id,
    struct ToriRS_Task* task,
    struct TaskWorker_Client* client);

/** `task` (a render client) has no render out any more, ended or freed.
 *  Accepts a task that never began one. */
void
CacheProvider_SoundRenderEnd(
    struct CacheProvider* provider,
    struct ToriRS_Task* task);

/*
 * The sound `sound_id` is needed NOW (the audio tick, at the last tick an
 * effect may still be played) and its render is in flight. An INLINE render
 * under way (TaskWorker_Inline_SoundRender with its record in hand, its client
 * a task on a queue) is finished here: its client is run once outside any
 * slice, which renders to the end and installs -- a job with a deadline
 * finished by its owner (the frame contract, app.h), as the render job was
 * before it was a pair. A render on a worker thread is never waited for: the
 * sound is made here by the direct code from the persisted store when it
 * answers at once (a disk: TaskWorker_SoundRender_RenderNow), and the thread's
 * answer finds it resident. One that cannot be had now (an inline render still
 * waiting on its record's read; the browser's database) is dropped, as the
 * reference drops a clip it cannot have. True when the sound is resident
 * afterwards.
 */
bool
CacheProvider_SoundRenderFinish(
    struct CacheProvider* provider,
    int sound_id);

void
CacheProvider_IdkAdd(
    struct CacheProvider* provider,
    int idk_id,
    struct ToriRS_Idk* idk);

struct ToriRS_Idk*
CacheProvider_IdkGet(
    struct CacheProvider* provider,
    int idk_id);

bool
CacheProvider_IdkHas(
    struct CacheProvider* provider,
    int idk_id);

void
CacheProvider_IdksCleanup(struct CacheProvider* provider);

void
CacheProvider_MapTerrainAdd(
    struct CacheProvider* provider,
    int map_id,
    struct ToriRS_MapTerrain* terrain);

struct ToriRS_MapTerrain*
CacheProvider_MapTerrainGet(
    struct CacheProvider* provider,
    int map_id);

bool
CacheProvider_MapTerrainHas(
    struct CacheProvider* provider,
    int map_id);

void
CacheProvider_MapTerrainsCleanup(struct CacheProvider* provider);

void
CacheProvider_MapSceneryAdd(
    struct CacheProvider* provider,
    int map_id,
    struct ToriRS_MapLocs* locs);

struct ToriRS_MapLocs*
CacheProvider_MapSceneryGet(
    struct CacheProvider* provider,
    int map_id);

bool
CacheProvider_MapSceneryHas(
    struct CacheProvider* provider,
    int map_id);

void
CacheProvider_MapSceneryCleanup(struct CacheProvider* provider);

void
CacheProvider_LocationAdd(
    struct CacheProvider* provider,
    int loc_id,
    struct ToriRS_Location* location);

struct ToriRS_Location*
CacheProvider_LocationGet(
    struct CacheProvider* provider,
    int loc_id);

bool
CacheProvider_LocationHas(
    struct CacheProvider* provider,
    int loc_id);

void
CacheProvider_LocationsCleanup(struct CacheProvider* provider);

/* ---- catalog enumeration -------------------------------------------------
 *
 * What is ALREADY DECODED, not what the cache contains.
 *
 * There is deliberately no "list every loc in the cache" here. Config records
 * load one at a time through the task system, and a sweep that pulled all of
 * them to build a list would decode tens of thousands of records in a frame --
 * the same trap the entity viewer hit walking npcs by id. What a map editor
 * actually wants is the set in front of it: after a world load the location
 * cache holds every loc in the loaded squares, which is exactly the palette
 * you place more of.
 *
 * A record reaches these by being loaded for some other reason. To put a
 * specific absent id in the list, load it first (the *Load task) and it
 * appears.
 */

enum CacheProvider_CatalogKind
{
    CACHEPROVIDER_CATALOG_LOC = 0,
    CACHEPROVIDER_CATALOG_NPC,
    CACHEPROVIDER_CATALOG_OBJ
};

/** Called once per loaded record. `name` is never NULL, but may be empty. */
typedef void (*CacheProvider_CatalogVisitFn)(void* user, int id, char const* name);

/**
 * Visit every loaded record of `kind`, in unspecified order.
 *
 * @return how many were visited. The entry layout stays private to the
 *         provider -- callers get ids and names, not the records, because a
 *         catalog needs nothing else and handing out the pointers would make
 *         cache trimming a use-after-free.
 */
int
CacheProvider_VisitLoaded(
    struct CacheProvider* provider,
    enum CacheProvider_CatalogKind kind,
    CacheProvider_CatalogVisitFn visit,
    void* user);

/**
 * A source for records the cache does NOT hold: the map editor's session, whose
 * "Copy to new" makes a loc / npc / obj that exists as text in the content
 * tree long before any cache is built with it (editor/editor_sessionrecs.h).
 *
 * The record loaders call CacheProvider_AbsentRecord when the cache's group
 * was read and does not list the id. The source answers 1 after ADDING the
 * record itself (CacheProvider_LocationReplace and its siblings), 0 when it
 * has none either -- and must remember its own misses: a ghost asks for its
 * record every frame. `kind` is an enum CacheProvider_CatalogKind. One
 * source; NULL unregisters. A game client registers none.
 */
void
CacheProvider_SetAbsentRecordSource(
    struct CacheProvider* provider,
    int (*source)(void* user, int kind, int id),
    void* user);

/*
 * Readiness checks that ask for what they find missing.
 *
 * The reference's "is this part ready?" is the request: IdkType's and
 * ObjType's checks call the models archive's tryLoadFile, which reads the
 * disk or queues the js5 fetch on a miss (rev 239 class372.java:122-140,
 * Statics.java:32573-32625, class532.java:703), and the player, npc and loc
 * model builds ask them on every draw. So a part that left memory -- a trim,
 * a reload, a fetch that never came -- is asked for again by whatever needs
 * it next, and nothing has to know what is "in use".
 *
 * These are that check: the plain lookup (CacheProvider_ModelHas,
 * CacheProvider_IdkGet, ...) and, on a miss, the record handed to the miss
 * sink, which loads it (the App: Assets_Want, one load however many ask, a
 * failure remembered). For the gates that decide "can this be built now" --
 * a body, a head, an npc, a widget model -- and never for a loader deciding
 * what to fetch. Each answers like its lookup.
 */
bool
CacheProvider_ModelReady(
    struct CacheProvider* provider,
    int model_id);

struct ToriRS_Idk*
CacheProvider_IdkReady(
    struct CacheProvider* provider,
    int idk_id);

struct ToriRS_Objtype*
CacheProvider_ObjtypeReady(
    struct CacheProvider* provider,
    int obj_id);

struct ToriRS_Npctype*
CacheProvider_NpctypeReady(
    struct CacheProvider* provider,
    int npc_id);

/** Who loads a *Ready miss: `id` of `kind`. One sink; NULL unregisters. */
void
CacheProvider_SetMissSink(
    struct CacheProvider* provider,
    void (*sink)(void* user, enum CacheProviderMissKind kind, int id),
    void* user);

/** 1 when the registered source defined record (`kind`, `id`). */
int
CacheProvider_AbsentRecord(
    struct CacheProvider* provider,
    enum CacheProvider_CatalogKind kind,
    int id);

/**
 * Add `record` as `id`, RETIRING the record it replaces instead of freeing
 * it (see `retired_locations`): a definition edited while the world shows it
 * may still be held by a scene element, a ghost or a panel for the rest of
 * the frame. Otherwise what CacheProvider_*Add does. ObjtypeReplace also
 * forgets that the id was once answered "not in this cache".
 */
void
CacheProvider_LocationReplace(
    struct CacheProvider* provider,
    int loc_id,
    struct ToriRS_Location* location);

void
CacheProvider_NpctypeReplace(
    struct CacheProvider* provider,
    int npc_id,
    struct ToriRS_Npctype* npctype);

void
CacheProvider_ObjtypeReplace(
    struct CacheProvider* provider,
    int obj_id,
    struct ToriRS_Objtype* objtype);

/** Take record (`kind`, `id`) out, retired like a replaced one: the record
 *  no longer exists (the copy that made it was undone). 1 when one was
 *  resident. */
int
CacheProvider_RecordRetire(
    struct CacheProvider* provider,
    enum CacheProvider_CatalogKind kind,
    int id);

void
CacheProvider_FlotypeAdd(
    struct CacheProvider* provider,
    int flo_id,
    struct ToriRS_Flotype* flotype);

struct ToriRS_Flotype*
CacheProvider_FlotypeGet(
    struct CacheProvider* provider,
    int flo_id);

bool
CacheProvider_FlotypeHas(
    struct CacheProvider* provider,
    int flo_id);

void
CacheProvider_FlotypesCleanup(struct CacheProvider* provider);

void
CacheProvider_UnderlayAdd(
    struct CacheProvider* provider,
    int underlay_id,
    struct ToriRS_Flotype* underlay);

struct ToriRS_Flotype*
CacheProvider_UnderlayGet(
    struct CacheProvider* provider,
    int underlay_id);

bool
CacheProvider_UnderlayHas(
    struct CacheProvider* provider,
    int underlay_id);

void
CacheProvider_UnderlaysCleanup(struct CacheProvider* provider);

void
CacheProvider_TextureAdd(
    struct CacheProvider* provider,
    int texture_id,
    struct ToriRS_Texture* texture);

struct ToriRS_Texture*
CacheProvider_TextureGet(
    struct CacheProvider* provider,
    int texture_id);

bool
CacheProvider_TextureHas(
    struct CacheProvider* provider,
    int texture_id);

/** TextureIsSd through the vtable; an unset slot answers true. See the slot's comment. */
bool
CacheProvider_TextureIsSd(
    struct CacheProvider* provider,
    int texture_id);

void
CacheProvider_TexturesCleanup(struct CacheProvider* provider);

/*
 * Every CreateTask_* below returns NULL when the provider leaves that vtable
 * slot unset: cache formats differ in what they can serve at all (a dat1 cache
 * has no world map table; a dat2 cache has no name-keyed media sprites), and
 * callers already treat NULL as "nothing to await". Degrading to "asset absent"
 * is the only safe behaviour — calling through the slot would jump to NULL.
 */
static inline struct ToriRS_Task*
CreateTask_ModelLoad(
    struct CacheProvider* provider,
    int model_id)
{
    if( !provider->vtable->Task_ModelLoad )
        return NULL;
    return provider->vtable->Task_ModelLoad(provider, model_id);
}

static inline struct ToriRS_Task*
CreateTask_ComponentPackLoad(
    struct CacheProvider* provider,
    int iface_id)
{
    if( !provider->vtable->Task_ComponentPackLoad )
        return NULL;
    return provider->vtable->Task_ComponentPackLoad(provider, iface_id);
}

static inline struct ToriRS_Task*
CreateTask_ClientScriptLoad(
    struct CacheProvider* provider,
    int script_id)
{
    if( !provider->vtable->Task_ClientScriptLoad )
        return NULL;
    return provider->vtable->Task_ClientScriptLoad(provider, script_id);
}

static inline struct ToriRS_Task*
CreateTask_ClientScriptTableLoad(struct CacheProvider* provider)
{
    if( !provider->vtable->Task_ClientScriptTableLoad )
        return NULL;
    return provider->vtable->Task_ClientScriptTableLoad(provider);
}

/** See the vtable slot. -1 for "no such script" AND for "not loaded yet". */
static inline int
CacheProvider_ClientScriptIdByNameHash(
    struct CacheProvider* provider,
    int name_hash)
{
    if( !provider->vtable->ClientScriptIdByNameHash )
        return -1;
    return provider->vtable->ClientScriptIdByNameHash(provider, name_hash);
}

static inline struct ToriRS_Task*
CreateTask_ObjLoad(
    struct CacheProvider* provider,
    int obj_id)
{
    if( !provider->vtable->Task_ObjLoad )
        return NULL;
    return provider->vtable->Task_ObjLoad(provider, obj_id);
}

static inline struct ToriRS_Task*
CreateTask_ObjLoadAll(struct CacheProvider* provider)
{
    if( !provider->vtable->Task_ObjLoadAll )
        return NULL;
    return provider->vtable->Task_ObjLoadAll(provider);
}

static inline struct ToriRS_Task*
CreateTask_NpcLoad(
    struct CacheProvider* provider,
    int npc_id)
{
    if( !provider->vtable->Task_NpcLoad )
        return NULL;
    return provider->vtable->Task_NpcLoad(provider, npc_id);
}

static inline struct ToriRS_Task*
CreateTask_SpotanimLoad(
    struct CacheProvider* provider,
    int spotanim_id)
{
    if( !provider->vtable->Task_SpotanimLoad )
        return NULL;
    return provider->vtable->Task_SpotanimLoad(provider, spotanim_id);
}

static inline struct ToriRS_Task*
CreateTask_SoundLoad(
    struct CacheProvider* provider,
    int sound_id)
{
    assert(provider);
    if( !provider->audio_loads || !provider->audio_loads->Task_SoundLoad )
        return NULL;
    return provider->audio_loads->Task_SoundLoad(provider, sound_id);
}

/** Music track/jingle load. NULL when the cache has no music tables. */
static inline struct ToriRS_Task*
CreateTask_MusicLoad(
    struct CacheProvider* provider,
    struct ToriRS_MusicPlayer* player,
    int song_id,
    int source)
{
    assert(provider);
    if( !provider->audio_loads || !provider->audio_loads->Task_MusicLoad )
        return NULL;
    return provider->audio_loads->Task_MusicLoad(provider, player, song_id, source);
}

static inline struct ToriRS_Task*
CreateTask_IdkLoad(
    struct CacheProvider* provider,
    int idk_id)
{
    if( !provider->vtable->Task_IdkLoad )
        return NULL;
    return provider->vtable->Task_IdkLoad(provider, idk_id);
}

static inline struct ToriRS_Task*
CreateTask_IdkTableLoad(struct CacheProvider* provider)
{
    assert(provider);
    if( !provider->vtable->Task_IdkTableLoad )
        return NULL;
    return provider->vtable->Task_IdkTableLoad(provider);
}

static inline struct ToriRS_Task*
CreateTask_MapTerrainLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z)
{
    if( !provider->vtable->Task_MapTerrainLoad )
        return NULL;
    return provider->vtable->Task_MapTerrainLoad(provider, map_x, map_z);
}

static inline struct ToriRS_Task*
CreateTask_MapSceneryLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z)
{
    if( !provider->vtable->Task_MapSceneryLoad )
        return NULL;
    return provider->vtable->Task_MapSceneryLoad(provider, map_x, map_z);
}

static inline struct ToriRS_Task*
CreateTask_LocLoad(
    struct CacheProvider* provider,
    int loc_id)
{
    if( !provider->vtable->Task_LocLoad )
        return NULL;
    return provider->vtable->Task_LocLoad(provider, loc_id);
}

static inline struct ToriRS_Task*
CreateTask_FlotypeLoad(
    struct CacheProvider* provider,
    int flo_id)
{
    if( !provider->vtable->Task_FlotypeLoad )
        return NULL;
    return provider->vtable->Task_FlotypeLoad(provider, flo_id);
}

static inline struct ToriRS_Task*
CreateTask_UnderlayLoad(
    struct CacheProvider* provider,
    int underlay_id)
{
    if( !provider->vtable->Task_UnderlayLoad )
        return NULL;
    return provider->vtable->Task_UnderlayLoad(provider, underlay_id);
}

static inline struct ToriRS_Task*
CreateTask_TextureLoad(
    struct CacheProvider* provider,
    int texture_id)
{
    if( !provider->vtable->Task_TextureLoad )
        return NULL;
    return provider->vtable->Task_TextureLoad(provider, texture_id);
}

/** Decode sequence `seq_id` into scene animation `seq_id` (no-op when already
 * registered). The frame/framemap layout is cache-format specific, so this goes
 * through the provider rather than a dat2 entry point. */
static inline struct ToriRS_Task*
CreateTask_SequenceLoad(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int seq_id)
{
    if( !provider->vtable->Task_SequenceLoad )
        return NULL;
    return provider->vtable->Task_SequenceLoad(provider, scene, seq_id);
}

static inline struct ToriRS_Task*
CreateTask_SpriteLoad(
    struct CacheProvider* provider,
    int sprite_id)
{
    if( !provider->vtable->Task_SpriteLoad )
        return NULL;
    return provider->vtable->Task_SpriteLoad(provider, sprite_id);
}

static inline struct ToriRS_Task*
CreateTask_SpriteLoadByName(
    struct CacheProvider* provider,
    char const* archive_name)
{
    assert(provider);
    if( !provider->vtable || !provider->vtable->Task_SpriteLoadByName )
        return NULL;
    return provider->vtable->Task_SpriteLoadByName(provider, archive_name);
}

static inline struct ToriRS_Task*
CreateTask_DefaultsSpriteLoad(
    struct CacheProvider* provider,
    int slot,
    char const* name)
{
    assert(provider);
    assert(name);
    if( !provider->vtable || !provider->vtable->Task_DefaultsSpriteLoad )
        return NULL;
    return provider->vtable->Task_DefaultsSpriteLoad(provider, slot, name);
}

static inline struct ToriRS_Task*
CreateTask_SpriteLoadFromSource(
    struct CacheProvider* provider,
    struct CacheProviderSpriteSource const* source)
{
    assert(provider);
    if( !provider->vtable || !provider->vtable->Task_SpriteLoadFromSource )
        return NULL;
    return provider->vtable->Task_SpriteLoadFromSource(provider, source);
}

static inline struct ToriRS_Task*
CreateTask_FontLoad(
    struct CacheProvider* provider,
    int font_id)
{
    if( !provider->vtable->Task_FontLoad )
        return NULL;
    return provider->vtable->Task_FontLoad(provider, font_id);
}

static inline struct ToriRS_Task*
CreateTask_FontLoadByName(
    struct CacheProvider* provider,
    char const* font_name,
    int cache_font_id)
{
    assert(provider);
    if( !provider->vtable || !provider->vtable->Task_FontLoadByName )
        return NULL;
    return provider->vtable->Task_FontLoadByName(provider, font_name, cache_font_id);
}

static inline struct ToriRS_Task*
CreateTask_EnumLoad(
    struct CacheProvider* provider,
    int enum_id)
{
    if( !provider->vtable->Task_EnumLoad )
        return NULL;
    return provider->vtable->Task_EnumLoad(provider, enum_id);
}

static inline struct ToriRS_Task*
CreateTask_StructLoad(
    struct CacheProvider* provider,
    int struct_id)
{
    if( !provider->vtable->Task_StructLoad )
        return NULL;
    return provider->vtable->Task_StructLoad(provider, struct_id);
}

static inline struct ToriRS_Task*
CreateTask_ParamLoad(
    struct CacheProvider* provider,
    int param_id)
{
    if( !provider->vtable->Task_ParamLoad )
        return NULL;
    return provider->vtable->Task_ParamLoad(provider, param_id);
}

static inline struct ToriRS_Task*
CreateTask_InvtypeLoad(
    struct CacheProvider* provider,
    int inv_id)
{
    if( !provider->vtable->Task_InvtypeLoad )
        return NULL;
    return provider->vtable->Task_InvtypeLoad(provider, inv_id);
}

static inline struct ToriRS_Task*
CreateTask_DbRowLoad(
    struct CacheProvider* provider,
    int row_id)
{
    if( !provider->vtable->Task_DbRowLoad )
        return NULL;
    return provider->vtable->Task_DbRowLoad(provider, row_id);
}

static inline struct ToriRS_Task*
CreateTask_DbTableLoad(
    struct CacheProvider* provider,
    int table_id)
{
    if( !provider->vtable->Task_DbTableLoad )
        return NULL;
    return provider->vtable->Task_DbTableLoad(provider, table_id);
}

static inline struct ToriRS_Task*
CreateTask_DbTableIndexLoad(
    struct CacheProvider* provider,
    int table_id)
{
    if( !provider->vtable->Task_DbTableIndexLoad )
        return NULL;
    return provider->vtable->Task_DbTableIndexLoad(provider, table_id);
}

static inline struct ToriRS_Task*
CreateTask_ComponentLoad(
    struct CacheProvider* provider,
    int packed_component_id)
{
    if( !provider->vtable->Task_ComponentLoad )
        return NULL;
    return provider->vtable->Task_ComponentLoad(provider, packed_component_id);
}

static inline struct ToriRS_Task*
CreateTask_WorldMapLoad(struct CacheProvider* provider)
{
    if( !provider->vtable->Task_WorldMapLoad )
        return NULL;
    return provider->vtable->Task_WorldMapLoad(provider);
}

static inline struct ToriRS_Task*
CreateTask_WorldMapAreasLoad(struct CacheProvider* provider)
{
    if( !provider->vtable->Task_WorldMapAreasLoad )
        return NULL;
    return provider->vtable->Task_WorldMapAreasLoad(provider);
}

static inline struct ToriRS_Task*
CreateTask_MapElementLoad(
    struct CacheProvider* provider,
    int element_id)
{
    if( !provider->vtable->Task_MapElementLoad )
        return NULL;
    return provider->vtable->Task_MapElementLoad(provider, element_id);
}

static inline struct ToriRS_Task*
CreateTask_WorldMapGeographyLoad(
    struct CacheProvider* provider,
    int key,
    struct ToriRS_WorldMapRegionSource const* sources,
    int source_count)
{
    if( !provider->vtable->Task_WorldMapGeographyLoad )
        return NULL;
    return provider->vtable->Task_WorldMapGeographyLoad(provider, key, sources, source_count);
}

#endif
