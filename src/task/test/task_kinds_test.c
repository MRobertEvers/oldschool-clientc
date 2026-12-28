/*
 * The client's kinds of sealed task over real caches, on this thread and on the
 * platform's worker: the same bytes, part for part, and again when the worker
 * is killed half way, when it runs into its memory cap, and when it is taken
 * away. That those bytes are the right ones is the loaders' tests' to say
 * (test-sound-load, test-music-load, test-worldmap-load, test-dat1-sound-load).
 *
 *   task_kinds_test <directory of cache.osrs242 and cache254.lostcity> [set.bin]
 *
 * `set.bin`: write the set for the browser's run (task/test/task_web_test.c).
 *
 *   make -C src test-task-kinds [TASK_TEST_ROOT=<directory>]
 */
#include "task/workers/task_carrier_platform.h"
#include "task/kinds/task_archive_bytes.h"
#include "task/kinds/task_archive_read.h"
#include "task/kinds/task_font_decode.h"
#include "task/kinds/task_kinds.h"
#include "task/kinds/task_model_decode.h"
#include "task/kinds/task_sample_decode.h"
#include "task/kinds/task_sequence_decode.h"
#include "task/kinds/task_skeletal_decode.h"
#include "task/kinds/task_song_unpack.h"
#include "task/kinds/task_sound_render.h"
#include "task/kinds/task_sprite_decode.h"
#include "task/kinds/task_texture_decode.h"
#include "task/kinds/task_worldmap_decode.h"
#include "task/kinds/task_worldmap_region.h"
#include "task/test/task_kinds_run.h"
#include "task/test/task_test.h"
#include "mem/torimem_rscache.h"
#include "platform/platform_worker_thread.h"

#include "datatypes/dat2_animaya.h"
#include "datatypes/dat2_texture.h"
#include "filelist.h"
#include "toridraw_animation.h"

#include <assert.h>
#include <string.h>
#include <time.h>

/* ---- the set, from real caches --------------------------------------------- */

static struct RSCache_Dat2Disk*
open_dat2(
    char const* root,
    char const* name,
    char const* revision,
    struct RSCache* profile)
{
    char path[1024];
    struct RSCache_Dat2Disk* disk;

    snprintf(path, sizeof(path), "%s/%s", root, name);
    disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !disk )
    {
        printf("%s is needed\n", path);
        exit(2);
    }
    if( !RSCache_ProfileByName(revision, profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, profile);
    return disk;
}

/* `table`'s `id` with its file ids, or NULL when it is not in the cache. */
static struct RSCache_Dat2DiskArchive*
load(
    struct RSCache_Dat2Disk* disk,
    int table,
    int id)
{
    struct RSCache_Dat2DiskArchive* const archive =
        RSCache_Dat2DiskArchiveNewLoad(disk, RSCache_Dat2DiskTableId(disk, table), id);

    if( archive && !RSCache_Dat2DiskArchiveInitMetadata(disk, archive) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    return archive;
}

/* So that a task that asks for it is answered. */
static void
store(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    int table,
    int id)
{
    struct RSCache_Dat2DiskArchive* const archive = load(disk, table, id);

    if( !archive )
        return;
    assert(set->key_count < KINDS_STORE_MAX);
    set->keys[set->key_count] = TaskArchiveBytes_Key(table, id);
    set->bytes[set->key_count++] = TaskArchiveBytes_New(archive);
    RSCache_Dat2DiskArchiveFree(archive);
}

static void
add_sounds(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    for( int id = 0; id < 12000; id += 151 )
    {
        struct RSCache_Dat2DiskArchive* const archive = load(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS, id);
        struct RSCache_SoundEffect* effect;
        int delay;

        if( !archive )
            continue;
        KindsSet_Add(set, TASK_KIND_SOUND_RENDER, TaskSoundRender_In(profile, archive->data, archive->data_size));
        /* And as a dat1 bank's is given: trimmed, and encoded again. */
        effect = id % 2 ? RSCache_SoundEffectNewDecode(profile, archive->data, archive->data_size) : NULL;
        if( effect )
        {
            delay = RSCache_SoundEffectTrim(effect);
            KindsSet_Add(set, TASK_KIND_SOUND_RENDER, TaskSoundRender_InTrimmed(profile, effect, delay));
            RSCache_SoundEffectFree(effect);
        }
        RSCache_Dat2DiskArchiveFree(archive);
    }
}

/* Lists as a song makes them: pitched samples, percussion, one that is not in
 * the cache, one whose setup is not. */
static void
add_samples(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    struct TaskSampleId samples[TASK_SAMPLES_MAX];

    store(set, disk, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, 0);
    for( int list = 0; list < 3; list++ )
    {
        for( int i = 0; i < TASK_SAMPLES_MAX; i++ )
        {
            samples[i].effect = i % 4 == 3;
            samples[i].id = 1 + list * 40 + i;
            store(set, disk, samples[i].effect ? RSCACHE_DAT2_TABLE_SOUND_EFFECTS : RSCACHE_DAT2_TABLE_MUSIC_SAMPLES,
                samples[i].id);
        }
        samples[7] = (struct TaskSampleId){ .effect = list == 1, .id = 60000 };
        KindsSet_Add(set, TASK_KIND_SAMPLE_DECODE,
            TaskSampleDecode_In(profile, list == 2 ? 60001 : 0, samples, list == 0 ? TASK_SAMPLES_MAX : 9 + list));
    }
}

static void
add_songs(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk)
{
    static int const songs[] = { 0, 76, 735, 60000 };

    for( size_t i = 0; i < sizeof(songs) / sizeof(songs[0]); i++ )
    {
        store(set, disk, RSCACHE_DAT2_TABLE_MUSIC_TRACKS, songs[i]);
        KindsSet_Add(set, TASK_KIND_SONG_UNPACK, TaskSongUnpack_In(RSCACHE_DAT2_TABLE_MUSIC_TRACKS, songs[i]));
    }
}

static void
add_worldmap(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    store(set, disk, RSCACHE_DAT2_TABLE_WORLDMAP, 1);
    store(set, disk, RSCACHE_DAT2_TABLE_WORLDMAP, 2);
    KindsSet_Add(set, TASK_KIND_WORLDMAP_DECODE, TaskWorldMapDecode_In(profile, 1, 2));
    /* One archive the table lacks, one that is not stored. */
    KindsSet_Add(set, TASK_KIND_WORLDMAP_DECODE, TaskWorldMapDecode_In(profile, -1, 60000));
}

/* Static, rigged and skinned ones, and one that is not in the cache. */
static void
add_models(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    int skinned = 0;

    for( int id = 57; id < 62000; id += 1207 )
    {
        store(set, disk, RSCACHE_DAT2_TABLE_MODELS, id);
        KindsSet_Add(set, TASK_KIND_MODEL_DECODE, TaskModelDecode_In(profile, id));
    }
    for( int id = 40000; skinned < 3; id++ )
    {
        struct RSCache_Dat2DiskArchive* const archive = load(disk, RSCACHE_DAT2_TABLE_MODELS, id);
        struct RSCache_Model* const model =
            archive ? RSCache_ModelNewDecodeProfile(profile, (uint8_t*)archive->data, archive->data_size) : NULL;

        if( model && model->animaya_vertex_count > 0 )
        {
            store(set, disk, RSCACHE_DAT2_TABLE_MODELS, id);
            KindsSet_Add(set, TASK_KIND_MODEL_DECODE, TaskModelDecode_In(profile, id));
            skinned++;
        }
        RSCache_ModelFree(model);
        RSCache_Dat2DiskArchiveFree(archive);
    }
    KindsSet_Add(set, TASK_KIND_MODEL_DECODE, TaskModelDecode_In(profile, 900000));
}

static void
add_sprites(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    for( int id = 0; id < 7000; id += 251 )
    {
        store(set, disk, RSCACHE_DAT2_TABLE_SPRITES, id);
        KindsSet_Add(set, TASK_KIND_SPRITE_DECODE, TaskSpriteDecode_In(profile, id));
    }
    KindsSet_Add(set, TASK_KIND_SPRITE_DECODE, TaskSpriteDecode_In(profile, 900000));
}

/* A group as it is stored; `cut`: one that ends early. */
static struct TaskParcel*
stored(
    struct RSCache_Dat2Disk* disk,
    int table,
    int id,
    int cut)
{
    struct RSCache_Dat2DiskArchive* const archive =
        RSCache_Dat2DiskArchiveNewLoadRaw(disk, RSCache_Dat2DiskTableId(disk, table), id);

    assert(archive);
    if( !RSCache_Dat2DiskArchiveInitMetadata(disk, archive) )
        abort();
    if( cut )
        archive->data_size /= 2;
    return TaskArchiveBytes_Crossing(TaskArchiveBytes_LendStored(archive, NULL));
}

/* Small groups and a config's, and one that is no container. */
static void
add_unpacks(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk)
{
    for( int id = 0; id < 12; id++ )
        KindsSet_Add(set, TASK_KIND_ARCHIVE_UNPACK, stored(disk, RSCACHE_DAT2_TABLE_SPRITES, id, 0));
    KindsSet_Add(set, TASK_KIND_ARCHIVE_UNPACK,
        stored(disk, RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_OBJECT, 0));
    KindsSet_Add(set, TASK_KIND_ARCHIVE_UNPACK, stored(disk, RSCACHE_DAT2_TABLE_SPRITES, 0, 1));
}

/* The matrices of a skeletal sequence, from the group of its curves as it is
 * stored; `cut`: a group that ends early. */
static void
add_skeletal(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile,
    struct ToriDraw_Animation const* anim,
    int seq_id,
    int cut)
{
    int const group = anim->skeletal_id >> 16 & 0xFFFF;
    struct RSCache_Dat2DiskArchive* const whole = load(disk, RSCACHE_DAT2_TABLE_ANIMAYAS, group);
    struct TaskSkeletalDecodeIn wanted = {
        .seq_id = seq_id, .group = group, .ticks = anim->skeletal_ticks };
    struct RSCache_FileList* files;
    struct RSCache_Dat2AnimMaya* maya;
    int base_id;

    assert(whole);
    assert(whole->file_count == 1);
    files = RSCache_FileListNewFromDecode(whole->data, whole->data_size, whole->file_count);
    assert(files);
    maya = RSCache_Dat2AnimMayaNewDecodeTicks(group << 16, files->files[0], files->file_sizes[0], 1);
    assert(maya);
    base_id = maya->base_id;
    RSCache_Dat2AnimMayaFree(maya);
    RSCache_FileListFree(files);
    store(set, disk, RSCACHE_DAT2_TABLE_SKELETONS, base_id);
    assert(set->key_count < KINDS_STORE_MAX);
    if( cut )
        wanted.group = 60000;
    set->keys[set->key_count] =
        TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT2_STORED, RSCACHE_DAT2_TABLE_ANIMAYAS, wanted.group);
    set->bytes[set->key_count++] = stored(disk, RSCACHE_DAT2_TABLE_ANIMAYAS, group, cut);
    wanted.file_count = 1;
    KindsSet_Add(set, TASK_KIND_SKELETAL_DECODE, TaskSkeletalDecode_In(profile, wanted));
    RSCache_Dat2DiskArchiveFree(whole);
}

/* Classic and skeletal ones, over what each reads. */
static void
add_sequences(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    static int const ids[] = { 808, 819, 7, 1500, 4230, 9029, 10170, 11430, 2973, 9623, 10715, 12551, 14882 };
    struct RSCache_Dat2DiskArchive* const group =
        load(disk, RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE);
    struct RSCache_FileList* files;
    int skeletal = 0;

    assert(group);
    files = RSCache_FileListNewFromDecode(group->data, group->data_size, group->file_count);
    assert(files);
    for( size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++ )
    {
        int at = 0;
        struct TaskSealed sealed = { 0 };
        struct TaskSequenceDecodeState state = { 0 };
        struct TaskParcel* in;

        while( at < group->file_count && group->file_ids[at] != ids[i] )
            at++;
        if( at == group->file_count )
            continue;
        in = TaskSequenceDecode_In(profile, ids[i], files->files[at], files->file_sizes[at]);
        /* What it asks for is stored as it asks for it. */
        sealed.in = in;
        sealed.state = &state;
        for( enum ToriRS_TaskStep step = TaskSequenceDecode_Begin(&sealed); step == TORIRS_STEP_WAIT;
             step = TaskSequenceDecode_Step(&sealed) )
        {
            sealed.answer_count = sealed.ask_count;
            for( int ask = 0; ask < sealed.ask_count; ask++ )
            {
                int row = 0;

                store(set, disk, TaskArchiveBytes_KeyTable(sealed.asks[ask]), TaskArchiveBytes_KeyArchive(sealed.asks[ask]));
                while( row < set->key_count && set->keys[row] != sealed.asks[ask] )
                    row++;
                sealed.answers[ask].status = row < set->key_count ? TASK_OK : TASK_ABSENT;
                sealed.answers[ask].parcel = row < set->key_count ? set->bytes[row] : NULL;
            }
            sealed.ask_count = 0;
        }
        if( sealed.emit )
        {
            struct ToriDraw_Animation* const anim = TaskSequenceDecode_Open(sealed.emit);

            CHECK(!anim->is_skeletal || !anim->skeletal, "a skeletal sequence comes without its matrices");
            if( anim->is_skeletal )
                add_skeletal(set, disk, profile, anim, ids[i], 0);
            if( anim->is_skeletal && skeletal++ == 0 )
                add_skeletal(set, disk, profile, anim, ids[i], 1);
            ToriDraw_AnimationFree(anim);
        }
        TaskParcel_Free(sealed.emit);
        TaskSequenceDecode_Free(&state);
        KindsSet_Add(set, TASK_KIND_SEQUENCE_DECODE, in);
    }
    CHECK(skeletal > 2, "skeletal sequences are among them");
    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(group);
}

static void
add_fonts(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    static int const ids[] = { 494, 495, 496, 645, 900000 };

    for( size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++ )
    {
        store(set, disk, RSCACHE_DAT2_TABLE_FONTS, ids[i]);
        store(set, disk, RSCACHE_DAT2_TABLE_SPRITES, ids[i]);
        KindsSet_Add(set, TASK_KIND_FONT_DECODE, TaskFontDecode_In(profile, ids[i]));
    }
}

static void
add_textures(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    struct RSCache_Dat2DiskArchive* const group = load(disk, RSCACHE_DAT2_TABLE_TEXTURES, 0);
    struct RSCache_FileList* files;

    assert(group);
    files = RSCache_FileListNewFromDecode(group->data, group->data_size, group->file_count);
    assert(files);
    for( int i = 0; i < files->file_count; i += 11 )
    {
        struct RSCache_Dat2Texture* const def =
            RSCache_Dat2TextureNewDecodeProfile(profile, files->files[i], files->file_sizes[i]);

        assert(def);
        for( int layer = 0; layer < def->sprite_ids_count; layer++ )
            store(set, disk, RSCACHE_DAT2_TABLE_SPRITES, def->sprite_ids[layer]);
        KindsSet_Add(set, TASK_KIND_TEXTURE_DECODE, TaskTextureDecode_In(profile, def, i % 2 ? 64 : 128));
        RSCache_Dat2TextureFree(def);
    }
    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(group);
}

/* Regions of the main map, each a headerless file that is the whole of it, and
 * one that the cache does not have. */
static void
add_worldmap_regions(
    struct KindsSet* set,
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile)
{
    for( int x = 48; x < 52; x++ )
        for( int y = 48; y < 52; y += 3 )
        {
            struct TaskWorldMapSource const source = {
                .group = x << 8 | y, .headerless = 1, .planes = 4, .region_x = x, .region_y = y };

            store(set, disk, RSCACHE_DAT2_TABLE_WORLDMAP_GEOGRAPHY, source.group);
            store(set, disk, RSCACHE_DAT2_TABLE_WORLDMAP_GROUND, source.group);
            KindsSet_Add(set, TASK_KIND_WORLDMAP_REGION, TaskWorldMapRegion_In(profile, 0, &source, 1));
        }
    KindsSet_Add(set, TASK_KIND_WORLDMAP_REGION,
        TaskWorldMapRegion_In(profile, 0, &(struct TaskWorldMapSource){ .group = 7, .headerless = 1, .planes = 1 }, 1));
}

/* What the set's store holds, twice over, and one that it does not. */
static void
add_archive_reads(struct KindsSet* set)
{
    uint64_t keys[TASK_ASKS_MAX];

    for( int first = 0; first + 8 <= set->key_count; first += 40 )
    {
        memcpy(keys, &set->keys[first], 8 * sizeof(keys[0]));
        keys[8] = TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_MODELS, 900000);
        KindsSet_Add(set, TASK_KIND_ARCHIVE_READ, TaskArchiveRead_In(keys, 9));
        KindsSet_Add(set, TASK_KIND_ARCHIVE_READ, TaskArchiveRead_In(keys, 1));
    }
}

/* ---- the runs -------------------------------------------------------------- */

static void
nap(void)
{
    struct timespec const time = { 0, 200000 };

    nanosleep(&time, NULL);
}

/* Run the whole set on the worker; `kill_at`: kill it once so many have ended
 * (-1: never). 1: everything it gave is as `want` says. */
static int
same_on_worker(
    struct KindsSet const* set,
    int kill_at,
    char const* what)
{
    struct ToriPlatform_WorkerThread* const thread = ToriPlatform_WorkerThread_New();
    struct TaskCarrier* const carrier = TaskCarrierPlatform_New(thread);
    struct KindsRun* const run = KindsRun_New(set, carrier);
    int here;
    int worker;
    int again;
    int ended;
    int differ = 0;
    int const half_way = kill_at >= 0 && kill_at <= set->case_count / 2;

    ToriPlatform_WorkerThread_Start(thread);
    while( (ended = KindsRun_Step(run)) < set->case_count )
    {
        if( kill_at >= 0 && ended >= kill_at )
        {
            ToriPlatform_WorkerThread_Kill(thread);
            kill_at = -1;
        }
        nap();
    }
    for( int i = 0; i < set->case_count; i++ )
    {
        int parts;

        if( KindsRun_Hash(run, i, &parts) == set->cases[i].want )
            continue;
        printf("   case %d (kind %d, %d part(s)) differs\n", i, set->cases[i].kind, parts);
        differ++;
    }
    KindsRun_Counts(run, &here, &worker, &again);
    printf("%s: %d on the worker, %d here, %d run again; %d of %d differ\n", what, worker, here, again, differ,
        set->case_count);
    CHECK(worker > 0, "the worker was used");
    CHECK(again == 0 || ToriPlatform_WorkerThread_Lost(thread) != 0, "nothing is run again but what a lost worker had");
    /* It may have ended its last tasks before it died; half way it has not. */
    CHECK(again > 0 || !half_way, "what a lost worker had is run again");
    KindsRun_Free(run);
    TaskCarrierPlatform_Free(carrier);
    ToriPlatform_WorkerThread_Free(thread);
    return differ == 0;
}

int
main(
    int argc,
    char** argv)
{
    char const* const root = argc > 1 ? argv[1] : "..";
    static struct KindsSet set;
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct KindsRun* run;
    int parts = 0;

    /* As the worker's module: what a kind allocates is counted by the cap. */
    ToriMem_InstallRSCache();
    disk = open_dat2(root, "cache.osrs242", "osrs242", &profile);
    add_sounds(&set, disk, &profile);
    add_samples(&set, disk, &profile);
    add_songs(&set, disk);
    add_worldmap(&set, disk, &profile);
    add_models(&set, disk, &profile);
    add_sprites(&set, disk, &profile);
    add_unpacks(&set, disk);
    add_sequences(&set, disk, &profile);
    add_fonts(&set, disk, &profile);
    add_textures(&set, disk, &profile);
    add_worldmap_regions(&set, disk, &profile);
    add_archive_reads(&set);

    run = KindsRun_New(&set, NULL);
    while( KindsRun_Step(run) < set.case_count )
        ;
    for( int i = 0; i < set.case_count; i++ )
    {
        int of_case;

        set.cases[i].want = KindsRun_Hash(run, i, &of_case);
        parts += of_case;
    }
    KindsRun_Free(run);
    printf("here: %d task(s), %d part(s)\n", set.case_count, parts);
    CHECK(set.case_count > 100 && parts > set.case_count + 100, "the set is worth running");
    if( argc > 2 )
    {
        size_t bytes;
        void* const saved = KindsSet_Save(&set, &bytes);
        FILE* const file = fopen(argv[2], "wb");

        assert(file);
        CHECK(fwrite(saved, 1, bytes, file) == bytes, "written");
        fclose(file);
        free(saved);
        printf("wrote %zu bytes to %s\n", bytes, argv[2]);
    }

    CHECK(same_on_worker(&set, -1, "on the worker"), "the same on the worker");
    CHECK(same_on_worker(&set, set.case_count / 2, "killed half way"), "the same after a kill");
    CHECK(same_on_worker(&set, set.case_count - 3, "killed near the end"), "the same after a late kill");
    KindsSet_Free(&set);
    RSCache_Dat2DiskFree(disk);
    CHECK(ToriMem_CapLive(ToriMem_WorkerCap()) == 0, "nothing the worker made is left");

    /* Last: what the worker held when it ran into its cap stays taken. */
    disk = open_dat2(root, "cache.osrs242", "osrs242", &profile);
    add_worldmap(&set, disk, &profile);
    run = KindsRun_New(&set, NULL);
    while( KindsRun_Step(run) < set.case_count )
        ;
    for( int i = 0; i < set.case_count; i++ )
        set.cases[i].want = KindsRun_Hash(run, i, &parts);
    KindsRun_Free(run);
    setenv("TORIRS_WORKER_CAP_MB", "1", 1);
    CHECK(same_on_worker(&set, -1, "at a cap of 1 MB"), "the same after the worker ran out of memory");
    CHECK(ToriMem_WorkerCap()->refused > 0, "it did run out");
    KindsSet_Free(&set);
    RSCache_Dat2DiskFree(disk);
    printf("task_kinds: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
