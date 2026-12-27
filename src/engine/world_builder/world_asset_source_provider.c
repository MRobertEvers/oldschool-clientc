/*
 * The provider's backing of struct WorldAssetSource (world_asset_source.h),
 * and WorldBuilder_New, which binds a builder to it: the asset table's
 * resident records, for every build on the game thread. The world rebuild's
 * worker half binds its own backing (WorldBuilder_NewWithSource) and never
 * links this file.
 */
#include "engine/world_builder/world_asset_source.h"

#include "engine/cache_provider.h"
#include "engine/world_builder/world_builder.h"

static struct ToriRS_Location*
wasp_location(
    void* ud,
    int loc_id)
{
    return CacheProvider_LocationGet((struct CacheProvider*)ud, loc_id);
}

static struct ToriRS_MapTerrain*
wasp_map_terrain(
    void* ud,
    int map_id)
{
    return CacheProvider_MapTerrainGet((struct CacheProvider*)ud, map_id);
}

static struct ToriRS_MapLocs*
wasp_map_scenery(
    void* ud,
    int map_id)
{
    return CacheProvider_MapSceneryGet((struct CacheProvider*)ud, map_id);
}

static struct ToriRS_Flotype*
wasp_flotype(
    void* ud,
    int flo_id)
{
    return CacheProvider_FlotypeGet((struct CacheProvider*)ud, flo_id);
}

static struct ToriRS_Flotype*
wasp_underlay(
    void* ud,
    int underlay_id)
{
    return CacheProvider_UnderlayGet((struct CacheProvider*)ud, underlay_id);
}

static struct ToriRS_Texture*
wasp_texture(
    void* ud,
    int texture_id)
{
    return CacheProvider_TextureGet((struct CacheProvider*)ud, texture_id);
}

static bool
wasp_texture_is_sd(
    void* ud,
    int texture_id)
{
    return CacheProvider_TextureIsSd((struct CacheProvider*)ud, texture_id);
}

static struct ToriRS_Model*
wasp_model(
    void* ud,
    int model_id)
{
    /* A build's read: not a use that keeps the model past the build. */
    return CacheProvider_ModelGetForBuild((struct CacheProvider*)ud, model_id);
}

static struct ModelFacts**
wasp_model_facts(void* ud)
{
    return CacheProvider_ModelFacts((struct CacheProvider*)ud);
}

static struct RSCache const*
wasp_profile(void* ud)
{
    return CacheProvider_Profile((struct CacheProvider const*)ud);
}

static struct WorldAssetSourceOps const k_world_assets_provider = {
    .location = wasp_location,
    .map_terrain = wasp_map_terrain,
    .map_scenery = wasp_map_scenery,
    .flotype = wasp_flotype,
    .underlay = wasp_underlay,
    .texture = wasp_texture,
    .texture_is_sd = wasp_texture_is_sd,
    .model = wasp_model,
    .model_facts = wasp_model_facts,
    .profile = wasp_profile,
};

struct WorldAssetSource
WorldAssets_FromProvider(struct CacheProvider* provider)
{
    struct WorldAssetSource src;

    /* NULL is a builder that never reads (a test's flat deck): every read
     * asserts in the provider, as it did when the builder held the provider. */
    src.ops = &k_world_assets_provider;
    src.ud = provider;
    return src;
}

struct WorldBuilder*
WorldBuilder_New(
    struct World* world,
    struct CacheProvider* cache,
    struct ToriDraw_Scene* scene,
    struct VarPManager* varp)
{
    struct WorldAssetSource src = WorldAssets_FromProvider(cache);

    return WorldBuilder_NewWithSource(world, &src, scene, varp);
}
