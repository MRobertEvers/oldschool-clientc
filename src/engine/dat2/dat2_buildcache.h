#ifndef DAT2_BUILDCACHE_H
#define DAT2_BUILDCACHE_H

#include "engine/cache_provider.h"
#include "engine/dat2/dat2_group_cache.h"
#include "engine/dat2/dat2_resident.h"

#include <rscache.h>
#include <stdbool.h>

struct Assets;
#include <stddef.h>

struct Dat2BuildCache
{
    struct CacheProvider base;
    struct HMap* models_hmap;
    struct HMap* object_hmap;
    struct HMap* npctype_hmap;
    /** RS2 BasType / render-animation configs (config group 32). */
    struct HMap* bas_hmap;
    struct HMap* identkit_hmap;
    /** The identkit config group has been decoded whole into identkit_hmap:
     *  a kit it does not hold is absent from the cache, not waiting to be
     *  loaded. Without it a missing kit read as "not loaded yet" on every
     *  request and the whole group was fetched and decoded again each time
     *  (idk 307, hundreds of times in a 30 s replay, 2026-11-13). */
    uint8_t identkits_whole;
    struct HMap* map_terrain_hmap;
    struct HMap* map_scenery_hmap;
    struct HMap* loc_hmap;
    struct HMap* underlay_hmap;
    struct HMap* overlay_hmap;
    struct HMap* texture_hmap;
    struct HMap* clientscripts_hmap;
    /** Indexed by enum RSCache_Dat2Table — see dat2_buildcache_reference_table_add. */
    struct RSCache_ReferenceTable* reference_tables[RSCACHE_DAT2_TABLE_COUNT];
    /** Which tables a `[preload:] groups=all` step has fetched whole this
     *  process. The boot task runs more than once per boot and creates a
     *  preload task each time; the reference tables above are what stop the
     *  index steps repeating, and this is what stops the fills repeating. */
    uint8_t reference_table_filled[RSCACHE_DAT2_TABLE_COUNT];
    /** The tables held in memory whole as raw containers (dat2_resident.h):
     *  the clientscripts and the interfaces, filled by the boot's preload.
     *  NULL for every other table, and for these until the preload runs. */
    struct Dat2ResidentTable* resident[RSCACHE_DAT2_TABLE_COUNT];
    /** The one-id arrays a live reload's refresh wave lends its prefetch
     *  (Dat2Resident_Refresh), by group. */
    int* resident_refresh_ids;
    int resident_refresh_count;
    /** The client's assets table (Dat2BuildCache_AttachAssets). A reference
     *  table a loader needs is awaited through it (ASSET_KIND_REF_TABLE, id =
     *  the table): one load while every sibling waits, rather than each
     *  fetching and decoding a copy -- a region rebuild fans out eighteen map
     *  loads, and every one of them asks for the maps table. */
    struct Assets* assets;
    /** (name hash, group id) pairs from the clientscript reference table,
     *  sorted by hash. Built lazily by dat2_clientscript_id_by_name_hash; see
     *  game/rs_client_trigger.h for what names them. */
    int* clientscript_names;
    int clientscript_name_count;
    /** Bytes to runnable script, in this cache's dialect (cs2_script_decode.h).
     *  Made by the first script decoded: a cache without CS2 never has one. */
    struct CS2ScriptDecoder* script_decoder;
    size_t map_buffer_bytes;

    /*
     * Procedural texture state (RS2 / 643 only).
     *
     * Which texture system a cache uses is decided by whether it ships a materials table, not
     * by its revision (rs-map-viewer gates on exactly that). Rather than ask the disk layer
     * synchronously — which the async IO design does not offer — the texture task probes table
     * 26 once on first texture load and memoises the answer here. `proctex_mode` is tri-state
     * so "not probed yet" is distinguishable from "probed, absent".
     */
    int proctex_mode; /* enum Dat2ProcTexMode */
    struct RSCache_Dat2MaterialTable* materials;

    /*
     * Dependency caches for procedural textures.
     *
     * A texture program can name other *textures* (`texture_source`) and *sprites*
     * (`sprite_source`), so baking one is not self-contained: the dependency closure has to be
     * resident first. Both are indexed by id and process-lifetime, because a program is
     * immutable once decoded and the same handful get referenced repeatedly across a square.
     *
     * Residency is also what makes the closure walk terminate: a program already present is
     * never re-queued, so a cyclic `texture_source` reference cannot loop forever.
     */
    struct RSCache_Dat2ProcTexture** proctex_programs;
    int proctex_program_capacity;

    struct Dat2ProcTexSprite* proctex_sprites;
    int proctex_sprite_count;
    int proctex_sprite_capacity;

    /*
     * Split config/record groups, LRU by bytes. This is what makes reading one
     * record out of a group cheap enough to do lazily — see dat2_group_cache.h.
     * Pure derived data: clearing it costs a re-split, never correctness.
     */
    struct Dat2GroupCache* group_cache;
};

/** A sprite dependency, decoded once to ARGB for the generator to sample. */
struct Dat2ProcTexSprite
{
    int sprite_id;
    int32_t* argb;
    int width;
    int height;
};

/** Tri-state for `Dat2BuildCache.proctex_mode`. */
enum Dat2ProcTexMode
{
    DAT2_PROCTEX_UNPROBED = 0,
    /** Sprite-backed textures (OSRS, and RS2 before 474). */
    DAT2_PROCTEX_SPRITE,
    /** Procedural materials (RS2 474+ with a table 26). */
    DAT2_PROCTEX_PROCEDURAL,
};

struct Dat2BuildCache*
dat2_buildcache_new(void);

void
dat2_buildcache_free(struct Dat2BuildCache* dat2_buildcache);

struct CacheProvider*
dat2_buildcache_as_provider(struct Dat2BuildCache* dat2_buildcache);

size_t
dat2_buildcache_bytes_total(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_model_add(
    struct Dat2BuildCache* dat2_buildcache,
    int model_id,
    struct RSCache_Model* model);

struct RSCache_Model*
dat2_buildcache_model_get(
    struct Dat2BuildCache* dat2_buildcache,
    int model_id);

void
dat2_buildcache_model_remove(
    struct Dat2BuildCache* dat2_buildcache,
    int model_id);

void
dat2_buildcache_models_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_map_terrain_add(
    struct Dat2BuildCache* dat2_buildcache,
    int map_id,
    struct RSCache_MapTerrain* terrain);

struct RSCache_MapTerrain*
dat2_buildcache_map_terrain_get(
    struct Dat2BuildCache* dat2_buildcache,
    int map_id);

bool
dat2_buildcache_map_terrain_has(
    struct Dat2BuildCache* dat2_buildcache,
    int map_id);

void
dat2_buildcache_map_terrain_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_map_scenery_add(
    struct Dat2BuildCache* dat2_buildcache,
    int map_id,
    struct RSCache_MapLocs* locs);

struct RSCache_MapLocs*
dat2_buildcache_map_scenery_get(
    struct Dat2BuildCache* dat2_buildcache,
    int map_id);

bool
dat2_buildcache_map_scenery_has(
    struct Dat2BuildCache* dat2_buildcache,
    int map_id);

void
dat2_buildcache_map_scenery_cleanup(struct Dat2BuildCache* dat2_buildcache);





void
dat2_buildcache_object_add(
    struct Dat2BuildCache* dat2_buildcache,
    int obj_id,
    struct RSCache_Dat2ConfigObj* object);

struct RSCache_Dat2ConfigObj*
dat2_buildcache_object_get(
    struct Dat2BuildCache* dat2_buildcache,
    int obj_id);

bool
dat2_buildcache_object_has(
    struct Dat2BuildCache* dat2_buildcache,
    int obj_id);

void
dat2_buildcache_objects_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_objects_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count);

void
dat2_buildcache_npctype_add(
    struct Dat2BuildCache* dat2_buildcache,
    int npc_id,
    struct RSCache_Dat2ConfigNpc* npc);

struct RSCache_Dat2ConfigNpc*
dat2_buildcache_npctype_get(
    struct Dat2BuildCache* dat2_buildcache,
    int npc_id);

bool
dat2_buildcache_npctype_has(
    struct Dat2BuildCache* dat2_buildcache,
    int npc_id);

void
dat2_buildcache_npctypes_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_npctypes_init_from_archive_based(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count,
    int base_id);

void
dat2_buildcache_npctypes_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count);

struct RSCache_Dat2ConfigBas*
dat2_buildcache_bas_get(
    struct Dat2BuildCache* dat2_buildcache,
    int bas_id);

void
dat2_buildcache_bas_cleanup(struct Dat2BuildCache* dat2_buildcache);

/** Decode every BasType in config group 32 into the bas hmap (idempotent per id). */
void
dat2_buildcache_bas_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive);

void
dat2_buildcache_identkit_add(
    struct Dat2BuildCache* dat2_buildcache,
    int idk_id,
    struct RSCache_Dat2ConfigIdk* idk);

struct RSCache_Dat2ConfigIdk*
dat2_buildcache_identkit_get(
    struct Dat2BuildCache* dat2_buildcache,
    int idk_id);

bool
dat2_buildcache_identkit_has(
    struct Dat2BuildCache* dat2_buildcache,
    int idk_id);

void
dat2_buildcache_identkits_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_identkits_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count);

void
dat2_buildcache_loc_add(
    struct Dat2BuildCache* dat2_buildcache,
    int loc_id,
    struct RSCache_Dat2ConfigLoc* loc);

struct RSCache_Dat2ConfigLoc*
dat2_buildcache_loc_get(
    struct Dat2BuildCache* dat2_buildcache,
    int loc_id);

bool
dat2_buildcache_loc_has(
    struct Dat2BuildCache* dat2_buildcache,
    int loc_id);

void
dat2_buildcache_locs_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_locs_init_from_archive_based(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count,
    int base_id);

void
dat2_buildcache_locs_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count);

void
dat2_buildcache_underlay_add(
    struct Dat2BuildCache* dat2_buildcache,
    int underlay_id,
    struct RSCache_Dat2ConfigUnderlay* underlay);

struct RSCache_Dat2ConfigUnderlay*
dat2_buildcache_underlay_get(
    struct Dat2BuildCache* dat2_buildcache,
    int underlay_id);

bool
dat2_buildcache_underlay_has(
    struct Dat2BuildCache* dat2_buildcache,
    int underlay_id);

void
dat2_buildcache_underlays_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_underlays_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count);

void
dat2_buildcache_overlay_add(
    struct Dat2BuildCache* dat2_buildcache,
    int overlay_id,
    struct RSCache_Dat2ConfigOverlay* overlay);

struct RSCache_Dat2ConfigOverlay*
dat2_buildcache_overlay_get(
    struct Dat2BuildCache* dat2_buildcache,
    int overlay_id);

bool
dat2_buildcache_overlay_has(
    struct Dat2BuildCache* dat2_buildcache,
    int overlay_id);

void
dat2_buildcache_overlays_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_overlays_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count);

void
dat2_buildcache_texture_add(
    struct Dat2BuildCache* dat2_buildcache,
    int texture_id,
    struct RSCache_Dat2Texture* texture);

struct RSCache_Dat2Texture*
dat2_buildcache_texture_get(
    struct Dat2BuildCache* dat2_buildcache,
    int texture_id);

bool
dat2_buildcache_texture_has(
    struct Dat2BuildCache* dat2_buildcache,
    int texture_id);

void
dat2_buildcache_textures_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_textures_init_from_archive(
    struct Dat2BuildCache* dat2_buildcache,
    struct RSCache_Dat2DiskArchive* archive,
    const int* wanted_ids,
    int wanted_count);

void
dat2_buildcache_clientscript_add(
    struct Dat2BuildCache* dat2_buildcache,
    int script_id,
    struct RSCache_ClientScript* script);

struct RSCache_ClientScript*
dat2_buildcache_clientscript_get(
    struct Dat2BuildCache* dat2_buildcache,
    int script_id);

bool
dat2_buildcache_clientscript_has(
    struct Dat2BuildCache* dat2_buildcache,
    int script_id);

void
dat2_buildcache_clientscripts_cleanup(struct Dat2BuildCache* dat2_buildcache);

/*
 * Reference tables are held by LOGICAL table (enum RSCache_Dat2Table), not by on-disk id.
 *
 * The build cache outlives no cache but its own, so either key would work here; logical
 * keeps it in the same currency as the loads that fill it, and stops a task having to know
 * which branch is open in order to look up what it just requested.
 */
void
dat2_buildcache_reference_table_add(
    struct Dat2BuildCache* dat2_buildcache,
    int table,
    struct RSCache_ReferenceTable* reference_table);

struct RSCache_ReferenceTable*
dat2_buildcache_reference_table_get(
    struct Dat2BuildCache* dat2_buildcache,
    int table);

bool
dat2_buildcache_reference_table_has(
    struct Dat2BuildCache* dat2_buildcache,
    int table);

void
dat2_buildcache_reference_tables_cleanup(struct Dat2BuildCache* dat2_buildcache);

void
dat2_buildcache_prune(struct Dat2BuildCache* dat2_buildcache);

/** Does this cache have `table` at all? Tasks for a table only one branch or era has
 *  (world map, db index, materials) gate on this rather than queueing a load that the
 *  platform layer will only refuse.
 *
 *  The branch decides first. Then the one era test: the OldSchool launch build (revision
 *  1) ships idx0..idx15 and nothing past them -- its client opens exactly those sixteen
 *  (openJs5(0..15) in the launch Client's loading step 30), so every table it is told of
 *  beyond the music patches is one it predates. When later OldSchool revisions grew the
 *  rest is not established in this tree, so they keep the branch's answer. */
static inline bool
dat2_profile_has_table(
    const struct RSCache* profile,
    enum RSCache_Dat2Table table)
{
    int game = profile ? profile->game : RSCACHE_GAME_OLDSCHOOL;
    int disk = RSCache_Dat2DiskTableForGame(game, table);
    if( disk == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return false;
    if( profile && profile->game == RSCACHE_GAME_OLDSCHOOL && profile->revision == 1 )
        return disk <= RSCACHE_DAT2_OSRS_TABLE_MUSIC_PATCHES;
    return true;
}

#endif
