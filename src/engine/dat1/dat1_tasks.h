#ifndef DAT1_TASKS_H
#define DAT1_TASKS_H

#include "engine/cache_provider.h"

/**
 * Load every varbit type into `varps`, once, at boot — the dat1 counterpart of
 * CreateTask_Dat2VarbitLoad. dat1 packs them all into `varbit.dat` in the config
 * jagfile rather than one file per id; the per-record shape is the same.
 */
struct VarPManager;
struct Dat1BuildCache;
struct ToriRS_MusicPlayer;

/** Make `archive` (RSCACHE_DAT1_CONFIG_*: the title's, the records', the 2D
 *  media's, the version list's, the textures' or the sounds') resident in `bc`.
 *  NULL: it is. It may not be after the task: the cache has none. */
struct ToriRS_Task*
CreateTask_Dat1JagfileLoad(
    struct Dat1BuildCache* bc,
    int archive);

/** Load every varplayer type into `varps`, once, at boot and before the varbits:
 *  the dat1 counterpart of CreateTask_Dat2VarpLoad, from `varp.dat` in the config
 *  jagfile. It declares the ids a varp write may name. */
struct ToriRS_Task*
CreateTask_Dat1VarpLoad(
    struct CacheProvider* provider,
    struct VarPManager* varps);

struct ToriRS_Task*
CreateTask_Dat1VarbitLoad(
    struct CacheProvider* provider,
    struct VarPManager* varps);

/* The provider's ComponentPackDecode (cache_provider.h): the conversion of
 * Task_Dat1ComponentPackLoad, on the calling thread. */
struct ToriRS_ComponentPack*
Dat1_ComponentPackDecodeResident(
    struct CacheProvider* provider,
    int iface_id);

struct ToriRS_Task*
CreateTask_Dat1ComponentPackLoad(
    struct CacheProvider* provider,
    int iface_id);

struct ToriRS_Task*
CreateTask_Dat1ClientScriptLoad(
    struct CacheProvider* provider,
    int script_id);

struct ToriRS_Task*
CreateTask_Dat1ObjLoad(
    struct CacheProvider* provider,
    int obj_id);

struct ToriRS_Task*
CreateTask_Dat1NpcLoad(
    struct CacheProvider* provider,
    int npc_id);

struct ToriRS_Task*
CreateTask_Dat1SpotanimLoad(
    struct CacheProvider* provider,
    int spotanim_id);

struct ToriRS_Task*
CreateTask_Dat1SoundLoad(
    struct CacheProvider* provider,
    int sound_id);

/** A song or a jingle, on the instruments of a SoundFont (dat1_music.h).
 *  `song_id`: of the cache's songs, or an id of that header's. */
struct ToriRS_Task*
CreateTask_Dat1MusicLoad(
    struct CacheProvider* provider,
    struct ToriRS_MusicPlayer* player,
    int song_id,
    int source);

/** The dat1 audio loads (an effect's render is a worker conversation): what
 *  the game thread's owner installs (CacheProvider_SetAudioLoads,
 *  cache_mounts.c). */
struct CacheProviderAudioLoads const*
Dat1_AudioLoadsThreaded(void);

struct ToriRS_Task*
CreateTask_Dat1IdkLoad(
    struct CacheProvider* provider,
    int idk_id);

/** Every kit of the idk table in one task (Task_IdkTableLoad). */
struct ToriRS_Task*
CreateTask_Dat1IdkTableLoad(struct CacheProvider* provider);

struct ToriRS_Task*
CreateTask_Dat1SpriteLoad(
    struct CacheProvider* provider,
    int sprite_id);

struct ToriRS_Task*
CreateTask_Dat1SpriteLoadByName(
    struct CacheProvider* provider,
    char const* archive_name);

struct ToriRS_Task*
CreateTask_Dat1SpriteLoadFromSource(
    struct CacheProvider* provider,
    struct CacheProviderSpriteSource const* source);

struct ToriRS_Task*
CreateTask_Dat1FontLoad(
    struct CacheProvider* provider,
    int font_id);

struct ToriRS_Task*
CreateTask_Dat1FontLoadByName(
    struct CacheProvider* provider,
    char const* font_name,
    int cache_font_id);

struct ToriRS_Task*
CreateTask_Dat1ComponentLoad(
    struct CacheProvider* provider,
    int packed_component_id);

struct ToriRS_Task*
CreateTask_Dat1MapTerrainLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z);

struct ToriRS_Task*
CreateTask_Dat1MapSceneryLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z);

struct ToriRS_Task*
CreateTask_Dat1LocLoad(
    struct CacheProvider* provider,
    int loc_id);

/** Decodes the whole flo.dat table into both the flotype and underlay caches;
 * dat1 has one floor table serving both roles. */
struct ToriRS_Task*
CreateTask_Dat1FlotypeLoad(
    struct CacheProvider* provider,
    int flo_id);

struct ToriRS_Task*
CreateTask_Dat1UnderlayLoad(
    struct CacheProvider* provider,
    int underlay_id);

struct ToriRS_Task*
CreateTask_Dat1TextureLoad(
    struct CacheProvider* provider,
    int texture_id);

struct Dat1BuildCache;
struct ToriMem_Group;

/** [memory] keep_texture_archive=0: bake every texture the archive holds, then free it. */
void
Dat1_TexturesBakeAllAndRelease(
    struct Dat1BuildCache* bc,
    struct ToriMem_Group* mem);

struct ToriRS_Task*
CreateTask_Dat1SequenceLoad(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int seq_id);

struct RS_PreloadTable;
struct RS_LoginReplyTable;
/**
 * Fetch the jag archives the profile's [preload:] list names, showing the
 * bar move as each is requested -- and, on a `source=ondemand` world, perform
 * the list's kind=ondemand prefetch passes (anims, flagged models, map
 * squares) the same way the reference does before its title screen. A disk
 * world skips the ondemand steps: there is no wire to warm.
 *
 * The `interface` step also keeps the interfaces "data" file encoded and
 * indexed (dat1_buildcache_set_interfaces_store): CreateTask_Dat1ComponentPackLoad
 * asserts it, and the media jagfile, resident.
 *
 * NULL when the profile names none this client holds whole -- an absent
 * list is a revision that does not preload, not an error.
 */
struct ToriRS_Task*
CreateTask_Dat1Preload(
    struct CacheProvider* provider,
    struct RS_PreloadTable const* steps,
    struct RS_LoginReplyTable const* strings,
    int on_demand);

#endif
