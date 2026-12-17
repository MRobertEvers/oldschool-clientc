#ifndef TASKWORKER_WORLD_REBUILD_H
#define TASKWORKER_WORLD_REBUILD_H

/*
 * TaskWorker_WorldRebuild: the world rebuild as a worker pair (taskworker.h).
 * The client is Task_WorldRebuild (app/app_world_job.c), the background world
 * job on the deferred queue; the worker half reads the persisted store, builds
 * the scene in a World and a ToriDraw_Scene of its own, and answers with the
 * scene in serialized PARTS the client reads into its staging World.
 *
 * The conversation, the same messages in every placement:
 *
 *   open     the cache profile, the window (a zone centre, a square list or an
 *            instance grid), the varp values and the varbit table the
 *            multilocs resolve against. No XTEA keys: a square's loc key is
 *            read like any other record, through the executor from the
 *            platform's persisted key store (platform/platform_map_keys.h).
 *   GATHER   the worker runs the game thread's gather (CreateTask_WorldGather's
 *            task, TaskWorker_WorldRebuild_Gather) on its program's runner --
 *            the same Assets table, loaders, load tasks and provider, its own
 *            instances, reading only the persisted store -- and replies
 *            GATHERED: the keys whose loads ended not resident (empty when
 *            the store had everything: for an encrypted square's scenery,
 *            also a loc key not persisted yet -- the client persists it,
 *            Platform_IO_MapKeyPersist, and asks again), the keys whose loads
 *            FAILED (a scenery whose persisted key does not decrypt it:
 *            BAD_KEY), and the textures and loc sequences the build will ask
 *            about, which live on the game thread only. A FAILED record is
 *            built as the game thread's build has it after the same failure
 *            (a square whose scenery failed places no locs, and the load
 *            said so loudly on its own line); the client may instead build
 *            that rebuild on the game thread, whose executor refuses the key.
 *            Asked again after the client has loaded what was missing. The
 *            store only grows, so a later GATHER finds more.
 *   BUILD    the facts about those textures and sequences, as the client's
 *            scene holds them. The worker runs the game thread's build
 *            (TaskWorker_WorldRebuild_BuildBegin, WorldBuilder_BuildStep) over
 *            its runner's provider, a slice at a time, keeps the
 *            built scene, and replies BUILT: how many parts, and what the
 *            client's own scene needs resident afterwards.
 *   PART i   the i-th part, serialized when it is asked for: the elements and
 *            their models a part at a time (0 .. part_count-2), then the world's
 *            scene half (the last part). Read on the client in that order.
 *   DONE     the client has all of it: the worker frees its state and ends.
 *
 * Every reply has the same op for a message whatever the store held, so a
 * restart's replay (TASKWORKER_STATEFUL) gets the op it got the first time.
 */

#include "engine/torirs_lowmem.h"
#include "taskworker/taskworker.h"
#include "taskworker/taskworker_profile.h"
#include "toridraw_scene.h"

#include <rscache.h>

#include <stdint.h>

/* The ops of the client's messages. */
enum TaskWorker_WorldRebuildOp
{
    TASKWORKER_WORLD_REBUILD_GATHER = 1,
    TASKWORKER_WORLD_REBUILD_BUILD,
    TASKWORKER_WORLD_REBUILD_PART,
    TASKWORKER_WORLD_REBUILD_DONE,
};

/* The ops of its replies. */
enum TaskWorker_WorldRebuildReply
{
    TASKWORKER_WORLD_REBUILD_GATHERED = 1,
    TASKWORKER_WORLD_REBUILD_BUILT,
    TASKWORKER_WORLD_REBUILD_PART_BYTES,
    TASKWORKER_WORLD_REBUILD_ENDED,
};

/* The world view whose pool pair a staging scene is built in: the last one the
 * scene can mint, which no world view is (app_world_job.c asserts it). The
 * worker builds its own scene in the same pools, so the build takes the
 * staging path it takes on the game thread (no batch opened, loads withheld). */
#define TASKWORKER_WORLD_REBUILD_VIEW (TORIDRAW_SCENE_POOL_VIEW_MAX - 1)

/* What a GATHERED reply can name as missing from the store. */
enum TaskWorker_WorldRebuildMissing
{
    TASKWORKER_WORLD_REBUILD_MISSING_REF_TABLE = 1, /* id: the on-disk table */
    TASKWORKER_WORLD_REBUILD_MISSING_MAP_TERRAIN,   /* id: WorldAssets_MapId */
    TASKWORKER_WORLD_REBUILD_MISSING_MAP_SCENERY,
    TASKWORKER_WORLD_REBUILD_MISSING_UNDERLAY,
    TASKWORKER_WORLD_REBUILD_MISSING_FLOTYPE,
    TASKWORKER_WORLD_REBUILD_MISSING_LOC,
    TASKWORKER_WORLD_REBUILD_MISSING_MODEL,
};

#define TASKWORKER_WORLD_REBUILD_MAX_CHUNKS 64
#define TASKWORKER_WORLD_REBUILD_ZONES (4 * 13 * 13)

/* One varbit of the table, as VarPManager_GetVarbit reads it. */
struct TaskWorker_WorldRebuildVarbit
{
    int32_t basevar;
    int32_t startbit;
    int32_t endbit;
};

/*
 * The start bytes. The varp values (varp_count int32) and the varbit table
 * (varbit_count struct TaskWorker_WorldRebuildVarbit) follow it.
 */
struct TaskWorker_WorldRebuildStart
{
    struct TaskWorker_WireProfile profile;
    /* enum WorldBuildKind: CENTERZONE, CHUNKLIST or INSTANCE. */
    int32_t kind;
    int32_t zone_x;
    int32_t zone_z;
    int32_t scene_size;
    int32_t chunk_count;
    int32_t chunks[TASKWORKER_WORLD_REBUILD_MAX_CHUNKS * 2];
    int32_t zones[TASKWORKER_WORLD_REBUILD_ZONES];
    /* The varp values by SLOT (VarPManager's map): `varp_count` slots, ids
     * below `varp_direct_count` their own slot, then `varp_high_count` wide
     * ids, which follow the varbits in the message, ascending. */
    int32_t varp_count;
    int32_t varp_direct_count;
    int32_t varp_high_count;
    int32_t varbit_count;
    int32_t readbit[32];
    /* TORIRS_REBUILD_TIMING: the worker says what its build cost. */
    int32_t timing;
    /* The low-memory rules (App::lowmem) and the player's level: the half's
     * WorldBuilder::lowmem / lowmem_level. */
    struct ToriRS_LowMem lowmem;
    int32_t lowmem_level;
    /* App::features.loc_occluders_off: WorldBuilder::loc_occluders_off. */
    int32_t loc_occluders_off;
    /* App::features.ground_decor_blocks_inactive: the same field of the
     * half's WorldBuilder. */
    int32_t ground_decor_blocks_inactive;
};

/* A GATHERED reply's head; `missing_count` (kind, id) int32 pairs follow,
 * then `texture_count` texture ids, `seq_count` sequence ids, and
 * `failed_count` (kind, id) pairs: the records whose loads FAILED (kinds as
 * for missing). */
struct TaskWorker_WorldRebuildGathered
{
    int32_t missing_count;
    int32_t texture_count;
    int32_t seq_count;
    int32_t store_reads;
    /* What the store held (the counts a gather report gives). */
    int32_t squares;
    int32_t locs;
    int32_t models;
    /* What sizes the build (TaskWorker_WorldRebuild_PeakBytes): the loc
     * placements in the squares, the faces of the distinct models, and the
     * faces placed (each placement's models' faces, summed). */
    int32_t placements;
    int32_t model_faces;
    int32_t placed_faces;
    int32_t failed_count;
};

/* One texture the build asks about, as the client's provider answers. */
struct TaskWorker_WorldRebuildTexture
{
    int32_t id;
    int32_t present;
    int32_t is_sd;
    int32_t average_hsl;
};

/* One loc sequence, as the client's scene holds it (present: registered and
 * playable, so a placement binds it during the build). */
struct TaskWorker_WorldRebuildSeq
{
    int32_t id;
    int32_t present;
    int32_t frame_count;
    int32_t skeletal;
};

/* BUILD's head; `texture_count` textures and `seq_count` seqs follow. */
struct TaskWorker_WorldRebuildFacts
{
    int32_t texture_count;
    int32_t seq_count;
};

/* BUILT: the summary. `loc_count` loc ids follow (every loc config the scene
 * placed: the client's provider must hold them after the swap). */
struct TaskWorker_WorldRebuildBuilt
{
    int32_t part_count;
    int32_t element_count;
    /* Every element id a part names is below this (the client's remap). */
    int32_t element_id_limit;
    int32_t loc_count;
    int32_t units;
    /* Parts [0, scene_part_first) are element parts; parts [scene_part_first,
     * part_count) are the scene half's bytes in order (one part, or slices cut
     * at the part budget): the client reads the scene half once it has them
     * all, and never asks for an element part after the first of them. */
    int32_t scene_part_first;
    /* The build's busy time and the bytes its parts will take, measured by
     * the worker. */
    double build_ms;
    int64_t part_bytes;
    /* The scene half's bytes, all its parts together: the client reads a
     * scene half sent in several parts from one buffer this size. */
    int64_t scene_bytes;
};

/*
 * THE SCENE-SIZED ADMISSION FIGURE: what a world rebuild's worker half will
 * hold at its peak (the build, then one part), from what its GATHERED reply
 * counted (squares, locs, models), with the program's kept caches. Fitted to
 * measured peaks (the worker cap's, natively; the module's memory in the
 * browser is within 4 MB of it with linear growth) for a walk, towns and
 * Civitas illa Fortis, with headroom: logs/taskq/rebuild_worker_web/NOTES.md.
 * The client calls it on GATHERED, before BUILD, and gives it to
 * TaskWorker_Threaded_Readmit; until GATHERED the open is admitted at the
 * row's peak_bytes (the largest scene's).
 */
size_t
TaskWorker_WorldRebuild_PeakBytes(struct TaskWorker_WorldRebuildGathered const* counts);

/* ---- what both implementations call (taskworker_world_rebuild_work.c) ------------ */

struct CacheProvider;
struct WorldBuilder;
struct WorldLoadGatherReport;
struct WorldLoadGatherOut;

/* The window a rebuild builds, as both implementations name it. */
struct TaskWorker_WorldRebuildWindow
{
    /* enum WorldBuildKind: CENTERZONE, CHUNKLIST or INSTANCE. */
    int kind;
    int zone_x;
    int zone_z;
    int scene_size;
    /* (map_x, map_z) pairs: the squares read (an instance's source squares). */
    int const* chunks;
    int chunk_count;
    /* INSTANCE: the PKT_MAP_REBUILD_ZONES grid. */
    int32_t const* zones;
};

/*
 * THE GATHER: every record the build reads, loaded through `provider`'s
 * Assets table on `queue` (CreateTask_WorldGather's task). `out` NULL: the
 * game thread's gather (textures loaded, nothing reported but `report`);
 * otherwise the gather for a build on another thread, which also says what
 * the persisted store did not hold (CreateTask_WorldGatherFor).
 */
struct ToriRS_Task*
TaskWorker_WorldRebuild_Gather(
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue,
    struct TaskWorker_WorldRebuildWindow const* window,
    struct WorldLoadGatherReport* report,
    struct WorldLoadGatherOut* out);

/* THE BUILD's begin: the window recorded on `builder`; then
 * WorldBuilder_BuildStep a unit at a time to its end. */
void
TaskWorker_WorldRebuild_BuildBegin(
    struct WorldBuilder* builder,
    struct TaskWorker_WorldRebuildWindow const* window);

/* ---- the client's messages ------------------------------------------------------ */

/* `start` (a TaskWorker_Threaded_BlockNew block of the start and what follows
 * it) is moved. Only when TaskWorker_ClientChoose(io,
 * TASKWORKER_KIND_WORLD_REBUILD, 0) has just said THREADED (or, in a test
 * service, TEST_SERIAL): a real session's half never runs on the game thread.
 * Where it would not get a thread the client runs TaskWorker_Inline_WorldRebuild
 * (app/app_world_job.c, v3's sliced build) and opens nothing here. A
 * conversation that loses its thread ends LOST (TaskWorker_ClientThreadLost);
 * the client then starts the rebuild again inline. */
void
TaskWorker_WorldRebuild_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void* start);

void
TaskWorker_WorldRebuild_ClientGather(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

/* `facts` is moved (a block: the head, then the textures and the seqs). */
void
TaskWorker_WorldRebuild_ClientBuild(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void* facts);

void
TaskWorker_WorldRebuild_ClientPart(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int part);

void
TaskWorker_WorldRebuild_ClientDone(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

/* The GATHERED reply, read in place (borrowed from the client's reply). */
struct TaskWorker_WorldRebuildGatheredView
{
    struct TaskWorker_WorldRebuildGathered head;
    int32_t const* missing; /* (kind, id) pairs */
    int32_t const* textures;
    int32_t const* seqs;
    int32_t const* failed; /* (kind, id) pairs */
};

void
TaskWorker_WorldRebuild_ClientGathered(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldRebuildGatheredView* out);

/* The BUILT reply; `*loc_ids` borrowed from it. */
void
TaskWorker_WorldRebuild_ClientBuilt(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldRebuildBuilt* out,
    int32_t const** loc_ids);

/* A PART_BYTES reply: its bytes, borrowed. */
void const*
TaskWorker_WorldRebuild_ClientPartBytes(
    struct TaskWorker_Client const* client,
    int* size);

#endif
