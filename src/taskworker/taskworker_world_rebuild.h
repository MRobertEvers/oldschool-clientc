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
 *            instance grid), the squares' XTEA keys, the varp values and the
 *            varbit table the multilocs resolve against.
 *   GATHER   the worker reads the store as deep as it goes -- reference
 *            tables, squares, underlays, overlays, locs (and their multiloc
 *            children), models -- and replies GATHERED: the ids the store did
 *            not have (empty when it had everything), and the textures and
 *            loc sequences the build will ask about, which live on the game
 *            thread only. Asked again after the client has loaded what was
 *            missing. The store only grows, so a later GATHER finds more.
 *   BUILD    the facts about those textures and sequences, as the client's
 *            scene holds them. The worker builds, a slice at a time, keeps the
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

#include "taskworker/taskworker.h"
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
#define TASKWORKER_WORLD_REBUILD_KEYS_PER_SQUARE 2

/* One XTEA key the client's table holds for a square (group -1: not bound to
 * a group yet; see RSCache_XteaConfigKeysForSquare). */
struct TaskWorker_WorldRebuildKey
{
    int32_t map_x;
    int32_t map_z;
    int32_t group;
    int32_t key[4];
};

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
    struct RSCache profile;
    /* enum WorldBuildKind: CENTERZONE, CHUNKLIST or INSTANCE. */
    int32_t kind;
    int32_t zone_x;
    int32_t zone_z;
    int32_t scene_size;
    int32_t chunk_count;
    int32_t chunks[TASKWORKER_WORLD_REBUILD_MAX_CHUNKS * 2];
    int32_t zones[TASKWORKER_WORLD_REBUILD_ZONES];
    int32_t key_count;
    struct TaskWorker_WorldRebuildKey keys[TASKWORKER_WORLD_REBUILD_MAX_CHUNKS * TASKWORKER_WORLD_REBUILD_KEYS_PER_SQUARE];
    int32_t varp_count;
    int32_t varbit_count;
    int32_t readbit[32];
    /* TORIRS_REBUILD_TIMING: the worker says what its build cost. */
    int32_t timing;
};

/* A GATHERED reply's head; `missing_count` (kind, id) int32 pairs follow,
 * then `texture_count` texture ids and `seq_count` sequence ids. */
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
    int32_t reserved;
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
