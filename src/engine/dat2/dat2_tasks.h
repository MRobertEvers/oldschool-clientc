#ifndef DAT2_TASKS_H
#define DAT2_TASKS_H

#include "engine/cache_provider.h"

struct Assets;
struct Dat2BuildCache;

struct ToriRS_Task*
CreateTask_Dat2ComponentPackLoad(
    struct CacheProvider* provider,
    int iface_id);

struct ToriRS_Task*
CreateTask_Dat2ClientScriptTableLoad(struct CacheProvider* provider);

/* The boot step that makes the clientscripts and the interfaces resident
 * (task_dat2_resident_load.c); NULL once both are. */
struct ToriRS_Task*
CreateTask_Dat2ResidentLoad(struct CacheProvider* provider);

/* What is known of the cache's models (modelfacts/modelfacts.h), between runs:
 * reads what an earlier one kept, once, then keeps what has been learned
 * since. Detached; nothing waits for it. */
struct ToriRS_Task*
CreateTask_Dat2ModelFacts(struct CacheProvider* provider);

/* The containers the CS2 config store is built from (cfgstore/cfgstore.h):
 * the config groups it reads and the db table index, gathered into `out`
 * (CfgStore_ContainersInit'd here; the caller frees it after the build). */
struct CfgStore_Containers;
struct ToriRS_Task*
CreateTask_Dat2CfgStoreGather(
    struct CacheProvider* provider,
    struct CfgStore_Containers* out);

/* A live reload rebuilt group `group` of resident table `table_id`: forget
 * its bytes and gather the new ones, detached. */
void
Dat2Resident_Refresh(
    struct CacheProvider* provider,
    int table_id,
    int group);

/* The provider's ClientScriptDecode / ComponentPackDecode (cache_provider.h):
 * one group decoded now from the resident archive (dat2_resident.h). */
bool
Dat2_FontWidthsDecodeResident(
    struct CacheProvider* provider,
    int font_id,
    int out_draw_width[256]);

struct CS2VM2_Script*
Dat2_ClientScriptDecodeResident(
    struct CacheProvider* provider,
    int script_id);
struct ToriRS_ComponentPack*
Dat2_ComponentPackDecodeResident(
    struct CacheProvider* provider,
    int iface_id);

struct RS_PreloadTable;
struct RS_LoginReplyTable;
/**
 * Open the cache indices the profile's [preload:] list names, showing the
 * bar move as each lands.
 *
 * NULL when the profile names no indices -- an absent list is a revision
 * that does not preload, not an error.
 */
struct ToriRS_Task*
CreateTask_Dat2Preload(
    struct CacheProvider* provider,
    struct RS_PreloadTable const* steps,
    struct RS_LoginReplyTable const* strings);

/** The clientscript group whose name hashes to `name_hash`, or -1 (which also
 *  covers "the reference table has not landed yet"). */
int
dat2_clientscript_id_by_name_hash(struct CacheProvider* provider, int name_hash);

struct ToriRS_Task*
CreateTask_Dat2ClientScriptLoad(
    struct CacheProvider* provider,
    int script_id);

struct ToriRS_Task*
CreateTask_Dat2ObjLoad(
    struct CacheProvider* provider,
    int obj_id);

struct ToriRS_Task*
CreateTask_Dat2ObjLoadAll(struct CacheProvider* provider);

struct ToriRS_Task*
CreateTask_Dat2NpcLoad(
    struct CacheProvider* provider,
    int npc_id);

/* The login's config groups (loc, seq, npc, obj): group `which` (0..3) read
 * and split into the provider's parsed-group cache, by the boot behind its
 * loading bar (task_dat2_config_warm.c). Holds nothing itself. NULL when the
 * cache shards that record type (no one group). Its read may be
 * decompressed on the worker thread (IOItem_Cache::off_thread_ok). */
#define DAT2_CONFIG_WARM_GROUPS 4

struct ToriRS_Task*
CreateTask_Dat2ConfigWarm(
    struct CacheProvider* provider,
    int which);

/* Group `which` is split in the provider's parsed-group cache now. */
int
Dat2_ConfigWarmIsResident(
    struct CacheProvider* provider,
    int which);

struct ToriRS_Task*
CreateTask_Dat2SpotanimLoad(
    struct CacheProvider* provider,
    int spotanim_id);

struct ToriRS_Task*
CreateTask_Dat2SoundLoad(
    struct CacheProvider* provider,
    int sound_id);

/** The dat2 audio loads whose render and decode are worker conversations
 *  (the sound and music loads here): what the game thread's owner installs
 *  (CacheProvider_SetAudioLoads, cache_mounts.c). Not the provider's vtable:
 *  a provider in a worker program has no service to converse on. */
struct CacheProviderAudioLoads const*
Dat2_AudioLoadsThreaded(void);

struct ToriRS_Task*
CreateTask_Dat2IdkLoad(
    struct CacheProvider* provider,
    int idk_id);

/** Every kit of the identkit table in one task (Task_IdkTableLoad). */
struct ToriRS_Task*
CreateTask_Dat2IdkTableLoad(struct CacheProvider* provider);

/**
 * Use `assets` for this cache's shared prerequisites: register the
 * ASSET_KIND_REF_TABLE loader (a reference table fetched and decoded once
 * while every task that needs it awaits it) and keep the table for the
 * loaders that await it.
 */
void
Dat2BuildCache_AttachAssets(
    struct Dat2BuildCache* bc,
    struct Assets* assets);

struct ToriRS_Task*
CreateTask_Dat2MapTerrainLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z);

struct ToriRS_Task*
CreateTask_Dat2MapSceneryLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z);

struct ToriRS_Task*
CreateTask_Dat2LocLoad(
    struct CacheProvider* provider,
    int loc_id);

struct ToriRS_Task*
CreateTask_Dat2FlotypeLoad(
    struct CacheProvider* provider,
    int flo_id);

struct ToriRS_Task*
CreateTask_Dat2UnderlayLoad(
    struct CacheProvider* provider,
    int underlay_id);

struct ToriRS_Task*
CreateTask_Dat2TextureLoad(
    struct CacheProvider* provider,
    int texture_id);

struct ToriRS_Task*
CreateTask_Dat2SpriteLoad(
    struct CacheProvider* provider,
    int sprite_id);

/**
 * Make one group of a dat2 table resident and keep nothing.
 *
 * The whole point is the side effect: on a streamed cache the executor
 * writes the container it fetched into the browser's store before this task
 * ever sees it, so a later read of the same group is local. The decoded
 * archive is released as soon as it arrives. Queued in joined waves by the
 * preload task for a `[preload:] groups=all` step; never on its own.
 */
struct ToriRS_Task*
CreateTask_Dat2GroupTouch(
    struct CacheProvider* provider,
    int table_id,
    int group_id);

/**
 * The title backdrop, from the BINARY table's `archive_name`.
 *
 * OldSchool keeps the title image there rather than in a jagfile, which is the
 * one difference from the dat1 path; the half-and-mirror composite itself is
 * shared. Registered under `sprite_name`. NULL when already loaded.
 */
struct ToriRS_Task*
CreateTask_Dat2TitlePanelLoad(
    struct CacheProvider* provider,
    char const* archive_name,
    char const* sprite_name);

/**
 * The wide title backdrop (`titlewide.png`), from the BINARY table: the same
 * half-and-mirror at the half's own width. @see ToriRS_TitleWidePanelFromPng.
 * Registered under `sprite_name`. NULL when already loaded.
 */
struct ToriRS_Task*
CreateTask_Dat2TitleWidePanelLoad(
    struct CacheProvider* provider,
    char const* archive_name,
    char const* sprite_name);

struct ToriRS_Task*
CreateTask_Dat2SpriteLoadByName(
    struct CacheProvider* provider,
    char const* archive_name);

/**
 * Resolve a graphic-defaults sprite by SLOT, out of the defaults table, the way
 * the client does — rather than by hashing a name and walking index 8.
 *
 * `name` is the profile's section name, which the resolved id is bound to so
 * later lookups can keep using the one spelling C knows. See the task's own
 * file for why both paths exist and when they disagree.
 */
struct ToriRS_Task*
CreateTask_Dat2DefaultsSpriteLoad(
    struct CacheProvider* provider,
    int slot,
    char const* name);

struct ToriRS_Task*
CreateTask_Dat2FontLoad(
    struct CacheProvider* provider,
    int font_id);

struct ToriRS_Task*
CreateTask_Dat2EnumLoad(
    struct CacheProvider* provider,
    int enum_id);

struct ToriRS_Task*
CreateTask_Dat2StructLoad(
    struct CacheProvider* provider,
    int struct_id);

/**
 * Load every varbit type into `varps`, once, at boot.
 *
 * Whole-group and eager, unlike the per-id lazy loaders around it:
 * VarPManager_SetVarbitTypes takes the whole table at once, and a varbit read happens
 * deep inside script execution where there is nowhere to yield to a load.
 */
struct VarPManager;
struct ToriRS_Task*
CreateTask_Dat2VarbitLoad(
    struct CacheProvider* provider,
    struct VarPManager* varps);

/**
 * Load every varplayer type into `varps`, once, at boot.
 *
 * The client reads exactly one field off these records — `clientcode`, which
 * marks a varp as driving built-in client behaviour (sound volume, the Controls
 * panel's Attack options). Without the table every clientcode reads 0 and none
 * of that behaviour can fire. Must run BEFORE CreateTask_Dat2VarbitLoad's
 * install, since SetVarpTypes reallocates the var value arrays.
 */
struct ToriRS_Task*
CreateTask_Dat2VarpLoad(
    struct CacheProvider* provider,
    struct VarPManager* varps);

/*
 * Hitsplat types (config group 32), whole-group and eager.
 *
 * At OldSchool revisions the splat graphic is a plain sprite id held in a
 * hitsplat config record, not a frame of a named "hitmarks" archive — so
 * without this the overlay draws the damage number with nothing behind it.
 */
struct RS_Hitsplats;
struct ToriRS_Task*
CreateTask_Dat2HitsplatLoad(
    struct CacheProvider* provider,
    struct RS_Hitsplats* hitsplats);

/*
 * WorldEntityConfig types (config group 72 — sailing boats, deob class387),
 * whole-group and eager. OldSchool 239+ only; an absent group leaves the
 * table empty, which is the pre-sailing world rather than an error.
 */
struct WevConfigTable;
/** Every VarClanType's base type into provider->varclan_types (config group
 *  47), at boot. */
struct ToriRS_Task*
CreateTask_Dat2VarClanTypeLoad(struct CacheProvider* provider);
/** Every group config into provider->group_types (config group 75), at boot. */
struct ToriRS_Task*
CreateTask_Dat2GroupTypeLoad(struct CacheProvider* provider);
/** ScriptVarType id -> base type: 0 int, 1 long, 2 string, -1 not a type. */
int
torirs_script_var_base_type(int type_id);

struct ToriRS_Task*
CreateTask_Dat2WevConfigLoad(
    struct CacheProvider* provider,
    struct WevConfigTable* table);

/*
 * Healthbar types (config group 33), whole-group and eager.
 *
 * The overhead bar's pixel width, its fill denominator and its fade are all in
 * this record; without it every bar falls back to the reference constructor's
 * 30-wide rectangle, which is right only for the standard bar.
 */
struct RS_Healthbars;
struct ToriRS_Task*
CreateTask_Dat2HealthbarLoad(
    struct CacheProvider* provider,
    struct RS_Healthbars* healthbars);

/*
 * Ambient soundscapes (config group 15), whole-group and eager.
 *
 * An OldSchool 231+ type; a cache without the group leaves the table empty,
 * which the audio layer reads as "AMBIENTSOUND_START ids are sound-effect ids
 * on this revision".
 */
struct RS_Soundscapes;
struct ToriRS_Task*
CreateTask_Dat2SoundscapeLoad(
    struct CacheProvider* provider,
    struct RS_Soundscapes* soundscapes);

struct ToriRS_Task*
CreateTask_Dat2ParamLoad(
    struct CacheProvider* provider,
    int param_id);

/** Load one inventory type capacity from config group 5. An absent record is
 *  installed as a cached size of zero. */
struct ToriRS_Task*
CreateTask_Dat2InvtypeLoad(
    struct CacheProvider* provider,
    int inv_id);

struct ToriRS_Task*
CreateTask_Dat2DbRowLoad(
    struct CacheProvider* provider,
    int row_id);

struct ToriRS_Task*
CreateTask_Dat2DbTableLoad(
    struct CacheProvider* provider,
    int table_id);

struct ToriRS_Task*
CreateTask_Dat2DbTableIndexLoad(
    struct CacheProvider* provider,
    int table_id);

struct ToriRS_Task*
CreateTask_Dat2ComponentLoad(
    struct CacheProvider* provider,
    int packed_component_id);

struct ToriRS_Task*
CreateTask_Dat2WorldMapLoad(struct CacheProvider* provider);

struct ToriRS_Task*
CreateTask_Dat2WorldMapAreasLoad(struct CacheProvider* provider);

struct ToriRS_Task*
CreateTask_Dat2WorldMapGeographyLoad(
    struct CacheProvider* provider,
    int key,
    struct ToriRS_WorldMapRegionSource const* sources,
    int source_count);

/* The matrices of the registered skeletal sequence `seq_id`, put into the scene
 * (task_dat2_skeletal_load.c); NULL: it has them. */
struct ToriRS_Task*
CreateTask_Dat2SkeletalLoad(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int seq_id);

struct ToriRS_Task*
CreateTask_Dat2MapElementLoad(
    struct CacheProvider* provider,
    int element_id);

/**
 * Load a music track (or jingle) and everything it needs to play: the packed
 * MIDI, the instrument patches its manifest names, and the samples those
 * patches' used notes reference. See task_dat2_music_load.c.
 */
struct ToriRS_Task*
CreateTask_Dat2MusicLoad(
    struct CacheProvider* provider,
    struct ToriRS_MusicPlayer* player,
    int song_id,
    int source);

#endif
