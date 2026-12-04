#ifndef WORLD_ASSET_SOURCE_H
#define WORLD_ASSET_SOURCE_H

/*
 * What a world build reads, and nothing else: the nine records the builder
 * asks for, as a table (WorldBuilderOps is already one in this module).
 *
 * Two backings:
 *
 *   the provider   world_asset_source_provider.c: the asset table's resident
 *                  records, for every caller that builds on the game thread
 *                  (a blocking REBUILD, the editor, the other world views).
 *   the worker     taskworker_world_rebuild.c: the world rebuild's worker
 *                  half, over its program's runner's provider (its own
 *                  instance, the same reads as the provider's backing) for
 *                  every record but a texture, which is the client's fact
 *                  (the scene that draws it is the game thread's).
 *
 * Every read answers NULL for "not resident here": the build treats it as the
 * provider's NULL always was (a square with no terrain, a loc not placed).
 * A record a read returns is the backing's, valid until the build ends.
 */

#include <stdbool.h>

struct RSCache;
struct ToriRS_Location;
struct ToriRS_MapTerrain;
struct ToriRS_MapLocs;
struct ToriRS_Flotype;
struct ToriRS_Texture;
struct ToriRS_Model;

struct WorldAssetSourceOps
{
    struct ToriRS_Location* (*location)(void* ud, int loc_id);
    struct ToriRS_MapTerrain* (*map_terrain)(void* ud, int map_id);
    struct ToriRS_MapLocs* (*map_scenery)(void* ud, int map_id);
    struct ToriRS_Flotype* (*flotype)(void* ud, int flo_id);
    struct ToriRS_Flotype* (*underlay)(void* ud, int underlay_id);
    struct ToriRS_Texture* (*texture)(void* ud, int texture_id);
    bool (*texture_is_sd)(void* ud, int texture_id);
    struct ToriRS_Model* (*model)(void* ud, int model_id);
    struct RSCache const* (*profile)(void* ud);
    /* The build has finished reading models: a source that caches them may
     * let the build-only ones go (the provider's
     * CacheProvider_DropBuildOnlyModels). NULL: the source keeps them. */
    void (*build_done)(void* ud);
};

struct WorldAssetSource
{
    struct WorldAssetSourceOps const* ops;
    void* ud;
};

/* A map square's key: (map_x, map_z) in one int (the provider's encoding). */
static inline int
WorldAssets_MapId(
    int map_x,
    int map_z)
{
    return (map_x << 16) | (map_z & 0xFFFF);
}

static inline struct ToriRS_Location*
WorldAssets_Location(
    struct WorldAssetSource const* src,
    int loc_id)
{
    return src->ops->location(src->ud, loc_id);
}

static inline struct ToriRS_MapTerrain*
WorldAssets_MapTerrain(
    struct WorldAssetSource const* src,
    int map_id)
{
    return src->ops->map_terrain(src->ud, map_id);
}

static inline struct ToriRS_MapLocs*
WorldAssets_MapScenery(
    struct WorldAssetSource const* src,
    int map_id)
{
    return src->ops->map_scenery(src->ud, map_id);
}

static inline struct ToriRS_Flotype*
WorldAssets_Flotype(
    struct WorldAssetSource const* src,
    int flo_id)
{
    return src->ops->flotype(src->ud, flo_id);
}

static inline struct ToriRS_Flotype*
WorldAssets_Underlay(
    struct WorldAssetSource const* src,
    int underlay_id)
{
    return src->ops->underlay(src->ud, underlay_id);
}

static inline struct ToriRS_Texture*
WorldAssets_Texture(
    struct WorldAssetSource const* src,
    int texture_id)
{
    return src->ops->texture(src->ud, texture_id);
}

static inline bool
WorldAssets_TextureIsSd(
    struct WorldAssetSource const* src,
    int texture_id)
{
    return src->ops->texture_is_sd(src->ud, texture_id);
}

static inline struct ToriRS_Model*
WorldAssets_Model(
    struct WorldAssetSource const* src,
    int model_id)
{
    return src->ops->model(src->ud, model_id);
}

/* The build that read `src` has finished (see WorldAssetSourceOps::build_done). */
static inline void
WorldAssets_BuildDone(struct WorldAssetSource const* src)
{
    if( src->ops->build_done )
        src->ops->build_done(src->ud);
}

static inline struct RSCache const*
WorldAssets_Profile(struct WorldAssetSource const* src)
{
    return src->ops->profile(src->ud);
}

/* The provider's backing: `provider` (a struct CacheProvider*) is borrowed. */
struct CacheProvider;
struct WorldAssetSource
WorldAssets_FromProvider(struct CacheProvider* provider);

#endif
