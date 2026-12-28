#ifndef WORLD_GATHER_H
#define WORLD_GATHER_H

struct CacheProvider;
struct ToriRS_Task;
struct AssetKey;

/**
 * What a gather tells its owner.
 *
 *   textures_listed  set by the owner: textures are not loaded but listed
 *                    (every face texture, no SD gate) -- the build is told
 *                    them by the thread whose scene draws them.
 *   models_listed    set by the owner: models are not loaded but listed. Its
 *                    build takes them late (WorldBuilder_BuildModelsLate) and
 *                    it loads them, and their textures, as the build asks.
 *   not_resident     the keys whose loads ended ASSET_OUTCOME_NOT_RESIDENT,
 *                    each once: the persisted store lacks them and nothing
 *                    was fetched. The owner warms the store and gathers again.
 *   failed           the keys whose loads ended ASSET_OUTCOME_FAILED, each
 *                    once (an encrypted square's scenery whose key will not
 *                    decrypt it, a record that will not decode): absent from
 *                    the build, and said.
 *   textures, seqs   what the build will ask about and this thread cannot
 *                    answer (listed textures; the locs' sequences, never
 *                    loaded by a gather).
 *   models, locs     every model and loc the gather asked for.
 *
 * Written once, as the gather ends (done = 1); the arrays are ToriMem_Assets
 * blocks the owner frees with WorldGatherOut_Reset, which keeps
 * textures_listed and models_listed.
 */
struct WorldGatherOut
{
    int textures_listed;
    int models_listed;
    int done;
    struct AssetKey* not_resident;
    int not_resident_count;
    struct AssetKey* failed;
    int failed_count;
    int* textures;
    int texture_count;
    int* seqs;
    int seq_count;
    int* models;
    int model_count;
    int* locs;
    int loc_count;
};

void
WorldGatherOut_Reset(struct WorldGatherOut* out);

/**
 * Every record a world of these map squares is made from: the squares' terrain
 * and scenery, then the underlays, flotypes and locs they name, the locs' morph
 * targets, their models, and the textures of all of it. Each stage asks for its
 * records at once and waits for them all; a resident one is not read again.
 * Nothing a frame reads is touched.
 *
 * `squares` is (map x, map z) pairs, copied. `out` (NULL: nothing is told, and
 * every record is loaded here) must outlive the task.
 */
struct ToriRS_Task*
CreateTask_WorldGather(
    struct CacheProvider* provider,
    int const* squares,
    int square_count,
    struct WorldGatherOut* out);

#endif
