/*
 * A skeletal sequence comes in two loads (toridraw_animation.h): its record, then,
 * when something shows it, its matrices (engine/dat2/task_dat2_skeletal_load.c),
 * which nobody waits for. Over a real cache, on this thread and on the worker:
 *
 *   - the record registers it with all that the world steps it by, and no matrices;
 *   - the matrices are those of the library's own decode of the whole file, bit for
 *     bit;
 *   - what this thread does of them comes in steps, none of them long.
 *
 * And what the scene keeps of them (ToriDraw_SceneSkeletalTick).
 *
 *   skeletal_load_test <directory of cache.osrs243> [every nth sequence]
 *
 *   make -C src test-skeletal-load [SKELETAL_NTH=1]
 */
#include "task/asyncio.h"
#include "task/workers/task_workers.h"
#include "datatypes/dat2_animaya.h"
#include "datatypes/dat2_config_sequence.h"
#include "datatypes/dat2_framemap.h"
#include "datatypes/dat2_skeletalbase.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/dat2/task_dat2_sequence_load.h"
#include "engine/toridraw_animation_from_rscache.h"
#include "engine/toridraw_element_anim.h"
#include "filelist.h"
#include "mem/torimem_rscache.h"
#include "mem/torimem_toridraw.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"
#include "task/task_runner.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* The longest a step of it may be on this thread: its processor time, optimised. */
#define LONGEST_STEP_US 2000

static uint64_t
cpu_now(void* data)
{
    struct timespec ts;

    (void)data;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* ---- the library's own, straight from the disk ------------------------------ */

static struct ToriDraw_SkeletalAnim*
whole_decode(
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile,
    int seq_id,
    struct ToriDraw_Animation const* anim)
{
    int const group = anim->skeletal_id >> 16 & 0xFFFF;
    struct RSCache_Dat2DiskArchive* const curves =
        RSCache_Dat2DiskArchiveNewLoad(disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_ANIMAYAS), group);
    struct RSCache_Dat2AnimMaya* maya;
    struct RSCache_Dat2DiskArchive* skeleton;
    struct RSCache_Dat2Framemap* framemap;
    struct RSCache_Dat2SkeletalBase* rig;
    struct ToriDraw_SkeletalAnim* whole;

    assert(curves);
    maya = RSCache_Dat2AnimMayaNewDecodeTicks(group << 16, curves->data, curves->data_size, anim->skeletal_ticks);
    assert(maya);
    skeleton = RSCache_Dat2DiskArchiveNewLoad(
        disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SKELETONS), maya->base_id);
    assert(skeleton);
    framemap = RSCache_Dat2FramemapNewFromArchiveProfile(profile, skeleton, maya->base_id);
    assert(framemap);
    rig = RSCache_Dat2SkeletalBaseNewFromFramemap(framemap);
    assert(rig);
    whole = ToriDraw_SkeletalAnimFromRSCache(seq_id, maya, rig, framemap, anim->skeletal_ticks);
    RSCache_Dat2SkeletalBaseFree(rig);
    RSCache_Dat2FramemapFree(framemap);
    RSCache_Dat2DiskArchiveFree(skeleton);
    RSCache_Dat2AnimMayaFree(maya);
    RSCache_Dat2DiskArchiveFree(curves);
    return whole;
}

static int
same_track(
    struct ToriDraw_SkeletalTrack const* a,
    struct ToriDraw_SkeletalTrack const* b)
{
    if( a->frame_count != b->frame_count || a->bone_count != b->bone_count )
        return 0;
    for( int frame = 0; frame < a->frame_count; frame++ )
        for( int bone = 0; bone < a->bone_count; bone++ )
            if( memcmp(ToriDraw_SkeletalTrackMatrix(a, frame, bone), ToriDraw_SkeletalTrackMatrix(b, frame, bone),
                    16u * sizeof(float)) != 0 )
                return 0;
    return 1;
}

static int
same_anim(
    struct ToriDraw_SkeletalAnim const* a,
    struct ToriDraw_SkeletalAnim const* b)
{
    size_t const bones = (size_t)a->bone_count;
    size_t const groups = (size_t)a->alpha_group_count;

    if( a->bone_count != b->bone_count || a->frame_count != b->frame_count || a->base_id != b->base_id ||
        a->alpha_group_count != b->alpha_group_count )
        return 0;
    if( memcmp(a->parents, b->parents, bones * sizeof(*a->parents)) != 0 ||
        memcmp(a->inverse_binds, b->inverse_binds, bones * 16u * sizeof(*a->inverse_binds)) != 0 )
        return 0;
    for( size_t i = 0; i < groups; i++ )
        if( a->alpha_label_counts[i] != b->alpha_label_counts[i] ||
            memcmp(a->alpha_labels[i], b->alpha_labels[i], (size_t)a->alpha_label_counts[i] * sizeof(int)) != 0 )
            return 0;
    if( groups > 0 && memcmp(a->alpha_values, b->alpha_values,
                          (size_t)a->frame_count * groups * sizeof(*a->alpha_values)) != 0 )
        return 0;
    return same_track(&a->palette, &b->palette) && same_track(&a->locals, &b->locals);
}

/* ---- a client's half of a load ----------------------------------------------- */

struct Fixture
{
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct PlatformX_IO* px;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct Assets* assets;
    struct ToriDraw_Scene* scene;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct ToriRS_TriggerState triggers;
    struct ToriPlatform_WorkerThread* worker;
    struct TaskWorkers* task_workers;
    int threads;
};

static void
runner_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    int role)
{
    runner->queue = ToriRS_TaskQueue_New();
    runner->pass = ToriRS_Pass_New();
    runner->px = px;
    runner->role = role;
    runner->parallel = 1;
    TaskRunner_SetClock(runner, cpu_now, NULL);
    TaskProf_SetSlowTask(runner, UINT64_MAX / 2);
}

static void
runner_free(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_Pass_Free(runner->pass);
}

static void
fixture_open(
    struct Fixture* f,
    char const* root,
    int threads)
{
    char path[1024];

    memset(f, 0, sizeof(*f));
    snprintf(path, sizeof(path), "%s/cache.osrs243", root);
    f->disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !f->disk )
    {
        printf("%s is needed\n", path);
        exit(2);
    }
    if( !RSCache_ProfileByName("osrs243", &f->profile) )
        abort();
    RSCache_Dat2DiskSetProfile(f->disk, &f->profile);
    f->px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(f->px, f->disk);
    runner_init(&f->parallel, f->px, TASK_RUNNER_ROLE_LOAD);
    runner_init(&f->background, f->px, TASK_RUNNER_ROLE_LATER);
    ToriRS_TriggerState_Init(&f->triggers);
    ToriRS_TaskQueue_SetTriggers(f->parallel.queue, &f->triggers);
    ToriRS_TaskQueue_SetTriggers(f->background.queue, &f->triggers);
    ToriRS_TaskQueue_SetLater(f->background.queue);
    f->bc = dat2_buildcache_new();
    f->provider = dat2_buildcache_as_provider(f->bc);
    CacheProvider_SetProfile(f->provider, &f->profile);
    CacheProvider_SetAssetQueue(f->provider, f->parallel.queue);
    f->assets = Assets_New(&f->triggers);
    Dat2BuildCache_AttachAssets(f->bc, f->assets);
    f->threads = threads;
    f->worker = ToriPlatform_WorkerThread_New();
    ToriPlatform_WorkerThread_Start(f->worker);
    f->task_workers = TaskWorkers_New(f->background.queue, f->parallel.queue, f->worker);
    CacheProvider_SetTaskWorkers(f->provider, f->task_workers);
    f->scene = ToriDraw_SceneNew(TORIDRAW_SCENE_FULL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
}

static void
fixture_close(struct Fixture* f)
{
    Assets_Close(f->assets);
    ToriDraw_SceneFree(f->scene);
    runner_free(&f->parallel);
    runner_free(&f->background);
    dat2_buildcache_free(f->bc);
    Assets_Free(f->assets);
    TaskWorkers_Free(f->task_workers);
    ToriPlatform_WorkerThread_Free(f->worker);
    PlatformX_IO_Free(f->px);
    RSCache_Dat2DiskFree(f->disk);
}

/* Until nothing is left to do: frames whose slice is over when it begins, so that
 * a turn is one unit of work. How many turns. */
static int
run_out(struct Fixture* f)
{
    int turns = 0;
    int steps = 0;

    while( (f->parallel.queue->head || f->background.queue->head) && turns < 1000000 )
    {
        TaskWorkers_Pump(f->task_workers, f->threads);
        (void)TaskRunner_PumpToStandstill(&f->parallel, 1 << 20, &steps);
        (void)TaskRunner_RunUntil(&f->background, cpu_now(NULL));
        if( f->threads )
            nanosleep(&(struct timespec){ 0, 50000 }, NULL);
        turns++;
    }
    CHECK(!f->parallel.queue->head && !f->background.queue->head, "work is left");
    return turns;
}

static int
skeletal_sequences(
    struct Fixture* f,
    int* ids,
    int cap)
{
    struct RSCache_Dat2DiskArchive* const group = RSCache_Dat2DiskArchiveNewLoad(
        f->disk, RSCache_Dat2DiskTableId(f->disk, RSCACHE_DAT2_TABLE_CONFIGS), RSCACHE_DAT2_CONFIG_KIND_SEQUENCE);
    struct RSCache_FileList* files;
    int count = 0;

    assert(group);
    if( !RSCache_Dat2DiskArchiveInitMetadata(f->disk, group) )
        abort();
    files = RSCache_FileListNewFromDecode(group->data, group->data_size, group->file_count);
    assert(files);
    for( int i = 0; i < group->file_count; i++ )
    {
        struct RSCache_Dat2ConfigSequence* const seq =
            RSCache_Dat2ConfigSequenceNewDecodeProfile(&f->profile, files->files[i], files->file_sizes[i]);

        assert(seq);
        if( seq->frame_count <= 0 && seq->anim_maya_id > 0 )
        {
            assert(count < cap);
            ids[count++] = group->file_ids[i];
        }
        RSCache_Dat2ConfigSequenceFree(seq);
    }
    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(group);
    return count;
}

static void
test_loads(
    char const* root,
    int nth,
    int threads)
{
    static int ids[8192];
    struct Fixture f;
    int count;
    int loaded = 0;
    int turns = 0;
    uint64_t longest = 0;

    fixture_open(&f, root, threads);
    count = skeletal_sequences(&f, ids, (int)(sizeof(ids) / sizeof(ids[0])));
    CHECK(count > 1000, "%d skeletal sequences", count);
    for( int i = 0; i < count; i += nth )
    {
        struct ToriDraw_Animation* anim;
        struct ToriDraw_SkeletalAnim* whole;

        ToriRS_TaskQueue_Add(f.parallel.queue, CreateTask_Dat2SequenceLoad(f.provider, f.scene, ids[i]));
        (void)run_out(&f);
        anim = ToriDraw_SceneAnimationGet(f.scene, ids[i]);
        if( !anim || !anim->is_skeletal )
        {
            CHECK(0, "sequence %d is not registered as skeletal", ids[i]);
            continue;
        }
        CHECK(anim->frame_count > 0 && !anim->skeletal, "sequence %d: its record, without matrices", ids[i]);
        CHECK(!ToriDraw_ElementAnimPlayable(anim), "sequence %d can be shown without them", ids[i]);

        /* A step that was long is a machine that was busy, unless it is long again. */
        for( int again = 0; again < 2; again++ )
        {
            f.parallel.prof.longest_step_us = 0;
            f.background.prof.longest_step_us = 0;
            ToriRS_TaskQueue_Add(f.parallel.queue, CreateTask_SkeletalLoad(f.provider, f.scene, ids[i]));
            turns += run_out(&f);
            if( again || (f.background.prof.longest_step_us < LONGEST_STEP_US &&
                             f.parallel.prof.longest_step_us < LONGEST_STEP_US) )
                break;
            for( int tick = 0; tick <= TORIDRAW_SKELETAL_KEEP_TICKS; tick++ )
                ToriDraw_SceneSkeletalTick(f.scene, 0);
            CHECK(!anim->skeletal, "sequence %d was not let go", ids[i]);
        }
        CHECK(anim->skeletal && ToriDraw_ElementAnimPlayable(anim), "sequence %d: no matrices came", ids[i]);
        if( !anim->skeletal )
            continue;
        CHECK(anim->frame_count <= anim->skeletal->frame_count, "sequence %d plays %d of %d", ids[i],
            anim->frame_count, anim->skeletal->frame_count);
        whole = whole_decode(f.disk, &f.profile, ids[i], anim);
        CHECK(same_anim(anim->skeletal, whole), "sequence %d is not the library's", ids[i]);
        ToriDraw_SkeletalAnimFree(whole);
        CHECK(!CreateTask_SkeletalLoad(f.provider, f.scene, ids[i]), "and it is asked for again");
#if defined(__OPTIMIZE__)
        CHECK(f.background.prof.longest_step_us < LONGEST_STEP_US && f.parallel.prof.longest_step_us < LONGEST_STEP_US,
            "sequence %d: a step of %d us (%s) and one of %d us (%s)", ids[i],
            (int)f.background.prof.longest_step_us, f.background.prof.longest_step_name,
            (int)f.parallel.prof.longest_step_us, f.parallel.prof.longest_step_name);
#endif
        if( f.background.prof.longest_step_us > longest )
            longest = f.background.prof.longest_step_us;
        loaded++;
        ToriDraw_SceneSkeletalTick(f.scene, 0);
    }
    printf("%s: %d sequences, %.1f turns each, the longest step %d us; %d sealed tasks here, %d on the worker\n",
        threads ? "with the worker" : "on this thread", loaded, (double)turns / (loaded ? loaded : 1), (int)longest,
        TaskWorkers_Stats(f.task_workers).here, TaskWorkers_Stats(f.task_workers).worker);
    CHECK((TaskWorkers_Stats(f.task_workers).worker > 0) == threads, "the worker was used as it may be");
    fixture_close(&f);
}

/* ---- what the scene keeps ------------------------------------------------------ */

#define MATRIX_FRAMES 64

static void
add_skeletal(
    struct ToriDraw_Scene* scene,
    int id)
{
    static float const matrices[MATRIX_FRAMES * 16];
    struct ToriDraw_SkeletalAnim* const made = TORIDRAW_CALLOC(1, sizeof(*made));

    assert(made);
    made->frame_count = MATRIX_FRAMES;
    made->bone_count = 1;
    ToriDraw_SkeletalTrackFromArray(&made->palette, matrices, MATRIX_FRAMES, 1);
    ToriDraw_SkeletalTrackFromArray(&made->locals, matrices, MATRIX_FRAMES, 1);
    if( !ToriDraw_SceneAnimationHas(scene, id) )
    {
        struct ToriDraw_Animation* const anim = TORIDRAW_CALLOC(1, sizeof(*anim));

        assert(anim);
        anim->is_skeletal = true;
        anim->frame_count = MATRIX_FRAMES;
        ToriDraw_SceneAnimationAdd(scene, id, anim);
    }
    ToriDraw_SceneSkeletalSet(scene, id, made);
}

static int
here(
    struct ToriDraw_Scene* scene,
    int id)
{
    return ToriDraw_SceneAnimationGet(scene, id)->skeletal != NULL;
}

static void
ticks(
    struct ToriDraw_Scene* scene,
    size_t budget,
    int count,
    int shown)
{
    for( int i = 0; i < count; i++ )
    {
        ToriDraw_SceneSkeletalTick(scene, budget);
        ToriDraw_SceneSkeletalShown(scene, ToriDraw_SceneAnimationGet(scene, shown));
    }
}

static void
test_keeps(void)
{
    struct ToriDraw_Scene* const scene = ToriDraw_SceneNew(TORIDRAW_SCENE_FULL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    struct ToriDraw_SceneElement* element;
    int element_id;
    size_t one;

    add_skeletal(scene, 1);
    one = ToriDraw_SceneSkeletalBytes(scene);
    CHECK(one > 0, "it has a size");
    add_skeletal(scene, 2);
    add_skeletal(scene, 3);
    CHECK(ToriDraw_SceneSkeletalBytes(scene) == 3 * one, "three have three");

    ticks(scene, 0, TORIDRAW_SKELETAL_KEEP_TICKS, 3);
    CHECK(here(scene, 1) && here(scene, 2) && here(scene, 3), "what was shown a moment ago stays, whatever the bound");
    ticks(scene, 3 * one, 4 * TORIDRAW_SKELETAL_KEEP_TICKS, 3);
    CHECK(here(scene, 1) && here(scene, 2), "and within the bound all of it does");

    ToriDraw_SceneSkeletalShown(scene, ToriDraw_SceneAnimationGet(scene, 1));
    ticks(scene, 3 * one, TORIDRAW_SKELETAL_KEEP_TICKS + 1, 3);
    add_skeletal(scene, 4);
    ticks(scene, 3 * one, 1, 3);
    CHECK(here(scene, 1) && !here(scene, 2) && here(scene, 3) && here(scene, 4),
        "over it the one shown the longest ago goes, at the next tick");
    CHECK(ToriDraw_SceneSkeletalBytes(scene) == 3 * one, "back at the bound");

    /* An element that plays one keeps it. */
    element_id = ToriDraw_SceneElementAdd(scene);
    element = ToriDraw_SceneElementGet(scene, element_id);
    ToriDraw_ElementSetAnim(element, ToriDraw_SceneAnimationGet(scene, 1));
    ticks(scene, 0, 3 * TORIDRAW_SKELETAL_KEEP_TICKS, 3);
    CHECK(here(scene, 1) && here(scene, 3) && !here(scene, 4), "what an element plays stays, and what is shown");
    ToriDraw_ElementSetAnim(element, NULL);
    ticks(scene, 0, 3 * TORIDRAW_SKELETAL_KEEP_TICKS, 3);
    CHECK(!here(scene, 1) && here(scene, 3), "until it does not");

    add_skeletal(scene, 1);
    CHECK(here(scene, 1), "and it comes again");
    ToriDraw_SceneFree(scene);
}

int
main(
    int argc,
    char** argv)
{
    char const* const root = argc > 1 ? argv[1] : "..";
    int const nth = argc > 2 ? atoi(argv[2]) : 20;

    assert(nth > 0);
    ToriMem_InstallRSCache();
    ToriMem_InstallToriDraw();
    test_keeps();
    test_loads(root, nth, 0);
    test_loads(root, nth, 1);
    printf("skeletal_load_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
