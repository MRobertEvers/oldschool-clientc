#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "audio/torirs_music.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_sound_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_sample_decode.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

#define RS2012_QBD_SONG_ID 1118
#define RS2012_AWOKEN_SONG_ID 1119
#define RS2012_SAMPLE_SETUP_ID 16000

/*
 * Make a song playable: the track, its instruments, and their samples.
 *
 *   1. the track archive (index 6, or 11 for a jingle) unpacks to a MIDI file
 *      *and* an instrument manifest -- which banked programs it uses and which
 *      notes it plays on each.
 *   2. the shared Vorbis setup (index 14 archive 0), once per session. Every
 *      music sample is decoded against it; without it they are all silence.
 *   3. each patch named by the manifest (index 15).
 *   4. each sample each patch's *used* notes reference -- from index 14 for
 *      pitched instruments and from index 4 (the sound-effect table) for
 *      percussion, which is why the soundbank keys samples by table and id.
 *
 * Step 4 is where the "used notes" matter. A patch has 128 notes and a song
 * typically plays a dozen of them; loading all 128 would be several times the
 * memory and a much longer wait before the first bar.
 *
 * ## Two tasks, because there are two things
 *
 * Only two of those arrows are dependencies: the track names the instruments,
 * an instrument names its samples. The instruments are a SET, one sub-task a
 * member (Task_Spawn) waited for once at the end. The samples are a set too,
 * and are decoded by sealed tasks the song awaits.
 *
 * That is also why neither carries a walk cursor. A loop that waits
 * in the middle of itself has to keep every loop variable in the task, because
 * a protothread forgets its locals at each yield -- which is where this file's
 * previous 28 fields came from, first as a frame cursor and then as a survey
 * with prefetch waves bolted beside it. The loops below queue tasks and do not
 * wait, so their variables are ordinary locals and the structs stay small.
 *
 * Speed is unchanged by that: every sibling of a fan-out queues its read in
 * the same pass, so all of an instrument's samples go onto the wire in one
 * batch exactly as a prefetch wave did. A cold twelve-instrument track is four
 * round trips -- track, setup, all instruments, all samples -- against the
 * forty-four it once walked one at a time.
 *
 * ## The heavy halves
 *
 * These tasks run on the asset queue, which is drained every frame and pays its
 * processor time out of that frame, so a task there must wait, then do a
 * little. Two things here are not a little:
 *
 *  - the track's unpack (RSCache_MusicSongNewDecode): up to 2.9 ms of CPU for
 *    the largest osrs239 track natively, several times that in wasm. It is a
 *    job on the provider's compute queue (the background queue: given time),
 *    MUSIC_UNPACK_UNITS units a step, which the song joins;
 *  - decoding the samples: a Vorbis sample is up to 8 ms of CPU natively, a
 *    rendered percussion effect up to 0.7 ms (one whole sample was a 15-16 ms
 *    step in wasm, which aborted a strict web session at login). It is a
 *    sealed task (coop/kinds/coop_sample_decode.h) for every
 *    COOP_SAMPLES_MAX samples, sliced here or done on the worker. Each sample
 *    goes into the bank as it comes, and the song is installed after the last:
 *    a song starts with every sample ready.
 *
 * A patch (0.01 ms) is decoded where it is read.
 */

/* How much of the work one step of the unpack does (see above). */
#define MUSIC_UNPACK_UNITS 16384

/* --- the track's unpack: one job on the background queue ---------------- */

/*
 * The track archive the song read, unpacked MUSIC_UNPACK_UNITS units a step
 * (RSCache_MusicSongDecodeStep), stopping between steps when the background
 * queue's slice is spent. It OWNS the archive (the song hands it over) and
 * writes its one result, the unpacked song, into the song's field as it ends:
 * the song is parked on the join that counts this job until then, and the
 * background queue is freed before the asset queue at shutdown, so the field
 * outlives it as the join itself does.
 */
struct Task_Dat2MusicUnpack
{
    struct ToriRS_Task task;
    struct pt pt;
    int song_id;
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_MusicSongDecode* decode;
    struct RSCache_MusicSong** out;
};

static int
Task_Dat2MusicUnpack_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2MusicUnpack* task = (struct Task_Dat2MusicUnpack*)task_base;

    PT_BEGIN(&task->pt);

    task->decode = RSCache_MusicSongDecodeNew(task->archive->data, task->archive->data_size);
    if( task->decode )
    {
        do
            TASK_YIELD_BEFORE(&task->task, &task->pt, io, LEDGER_MUSIC, 1);
        while( !RSCache_MusicSongDecodeStep(task->decode, MUSIC_UNPACK_UNITS) );
        *task->out = RSCache_MusicSongDecodeTake(task->decode);
    }
    if( !*task->out )
        TORIRS_LOG("music: song %d did not unpack\n", task->song_id);

    PT_END(&task->pt);
}

static void
Task_Dat2MusicUnpack_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2MusicUnpack* task = (struct Task_Dat2MusicUnpack*)task_base;

    RSCache_MusicSongDecodeFree(task->decode);
    RSCache_Dat2DiskArchiveFree(task->archive);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2MusicUnpack_VTable = {
    .run = Task_Dat2MusicUnpack_Run,
    .free = Task_Dat2MusicUnpack_Free,
};

static struct ToriRS_Task*
create_unpack(
    int song_id,
    struct RSCache_Dat2DiskArchive* archive,
    struct RSCache_MusicSong** out)
{
    struct Task_Dat2MusicUnpack* task;

    assert(archive);
    assert(out);
    assert(!*out);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MusicUnpack_VTable;
    strcpy(task->task.name, "Dat2MusicUnpack");
    task->song_id = song_id;
    task->archive = archive;
    task->out = out;
    PT_INIT(&task->pt);
    return &task->task;
}

/* --- one instrument ------------------------------------------------------ */

struct Task_Dat2MusicPatchLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct ToriRS_MusicPlayer* player;
    /** The song's manifest, for which notes THIS track plays on this patch.
     *  Borrowed: the song is parked on the join that counts us. */
    const struct RSCache_MusicSong* song;
    int patch_index;
    int patch_id;
    struct RSCache_MusicPatch* patch;
    /** The patch was already in the bank; we neither own nor install it. A
     *  later song can still play notes the earlier one never touched, which
     *  is why a resident patch is walked again rather than skipped. */
    bool borrowed;
    bool rs2012_audio;
    bool* failed;
};

static int
Task_Dat2MusicPatchLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2MusicPatchLoad* task = (struct Task_Dat2MusicPatchLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive;
    struct ToriRS_SoundBankPatch* slot;

    PT_BEGIN(&task->pt);

    slot = ToriRS_SoundBank_FindPatch(&task->player->bank, task->patch_id);
    if( slot )
    {
        task->borrowed = true;
        task->patch = slot->patch;
    }
    else
    {
        RSCache_IO_Dat2MusicLoad(io, 0, RSCACHE_DAT2_TABLE_MUSIC_PATCHES, task->patch_id);
        PT_YIELD(&task->pt);
        archive = RSCache_IO_Dat2MusicDecode(io, 0, RSCACHE_DAT2_TABLE_MUSIC_PATCHES);
        if( archive )
        {
            task->patch = RSCache_MusicPatchNewDecode(archive->data, archive->data_size);
            RSCache_Dat2DiskArchiveFree(archive);
        }
        if( !task->patch )
        {
            /* A song naming a patch this cache does not carry is ordinary;
             * for the two raw rev-727 tracks it is not. */
            if( task->rs2012_audio )
                *task->failed = true;
            PT_EXIT(&task->pt);
        }
    }

    if( task->borrowed )
        PT_EXIT(&task->pt);

    if( ToriRS_SoundBank_AddPatch(&task->player->bank, task->patch_id, task->patch) )
        task->patch = NULL; /* the bank owns it now; our Free must not */

    PT_END(&task->pt);
}

static void
Task_Dat2MusicPatchLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2MusicPatchLoad* task = (struct Task_Dat2MusicPatchLoad*)task_base;

    /* Only what we decoded ourselves and never handed over. */
    if( !task->borrowed )
        RSCache_MusicPatchFree(task->patch);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2MusicPatchLoad_VTable = {
    .run = Task_Dat2MusicPatchLoad_Run,
    .free = Task_Dat2MusicPatchLoad_Free,
};

static struct ToriRS_Task*
create_patch_load(
    struct Dat2BuildCache* bc,
    struct ToriRS_MusicPlayer* player,
    const struct RSCache_MusicSong* song,
    int patch_index,
    bool rs2012_audio,
    bool* failed)
{
    struct Task_Dat2MusicPatchLoad* task;

    assert(bc);
    assert(player);
    assert(song);
    assert(failed);
    assert(patch_index >= 0);
    assert(patch_index < song->patch_count);

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MusicPatchLoad_VTable;
    strcpy(task->task.name, "Dat2MusicPatchLoad");
    task->bc = bc;
    task->player = player;
    task->song = song;
    task->patch_index = patch_index;
    task->patch_id = song->patches[patch_index].patch_id;
    task->rs2012_audio = rs2012_audio;
    task->failed = failed;
    PT_INIT(&task->pt);
    return &task->task;
}

/* --- one song ------------------------------------------------------------ */

/* The bank's table for a sample: it keys samples by table and id. */
static int
sample_table(struct CoopSampleId sample)
{
    return sample.effect ? TORIRS_SOUNDBANK_TABLE_EFFECTS : TORIRS_SOUNDBANK_TABLE_MUSIC;
}

struct Task_Dat2MusicLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct ToriRS_MusicPlayer* player;

    int song_id;
    enum ToriRS_MusicSource source;
    int song_table;

    struct RSCache_MusicSong* song;

    /** These two raw rev-727 tracks must decode against setup 14:16000. */
    bool rs2012_audio;
    bool failed;
    bool setup_said;

    /** Instruments still loading. */
    int pending;
    /** The unpack job on the compute queue: 1 while it runs. */
    int unpacking;

    /** The samples the song plays that the bank did not hold, and a job for
     *  every COOP_SAMPLES_MAX of them; `job_at` is the one being awaited. */
    struct CoopSampleId* samples;
    int sample_count;
    struct CoopJob* jobs;
    int job_count;
    int job_at;

    int retained[TORIRS_MUSIC_MAX_PATCHES];
    int retained_count;
};

/* Every sample the song's instruments play that the bank does not hold, each
 * once: instruments share samples, and only the song sees the whole set
 * (asked for by instrument it was 58 reads where 13 were wanted). */
static void
list_samples(struct Task_Dat2MusicLoad* task)
{
    struct RSCache_MusicSong const* const song = task->song;

    if( song->patch_count <= 0 )
        return;
    task->samples = ToriMem_Alloc(ToriMem_Assets(), (size_t)song->patch_count * 128u * sizeof(*task->samples));
    assert(task->samples);
    for( int i = 0; i < song->patch_count && i < TORIRS_MUSIC_MAX_PATCHES; i++ )
    {
        struct ToriRS_SoundBankPatch* const slot =
            ToriRS_SoundBank_FindPatch(&task->player->bank, song->patches[i].patch_id);

        for( int note = 0; slot && note < 128; note++ )
        {
            struct CoopSampleId sample;
            bool listed = false;

            if( !RSCache_MusicSongPatchUsesNote(&song->patches[i], note) )
                continue;
            sample.id = RSCache_MusicPatchNoteSampleId(slot->patch, note);
            if( sample.id < 0 )
                continue;
            sample.effect = !RSCache_MusicPatchNoteIsMusicSample(slot->patch, note);
            /* Keyed on both: percussion and pitched samples share an id space
             * only by accident. */
            for( int k = 0; k < task->sample_count && !listed; k++ )
                listed = task->samples[k].effect == sample.effect && task->samples[k].id == sample.id;
            if( listed || ToriRS_SoundBank_FindSample(&task->player->bank, sample_table(sample), sample.id) )
                continue;
            task->samples[task->sample_count++] = sample;
        }
    }
}

static void
start_decodes(struct Task_Dat2MusicLoad* task)
{
    /* Foreign samples cannot be decoded with OSRS archive 0. */
    int const setup_id = task->rs2012_audio ? RS2012_SAMPLE_SETUP_ID : 0;

    if( task->sample_count == 0 )
        return;
    task->job_count = (task->sample_count + COOP_SAMPLES_MAX - 1) / COOP_SAMPLES_MAX;
    task->jobs = ToriMem_Calloc(ToriMem_Assets(), (size_t)task->job_count, sizeof(*task->jobs));
    assert(task->jobs);
    for( int i = 0; i < task->job_count; i++ )
    {
        int const first = i * COOP_SAMPLES_MAX;
        int const left = task->sample_count - first;

        CoopJob_Start(task->bc->base.coop, &task->task, &task->jobs[i], COOP_KIND_SAMPLE_DECODE, 0,
            CoopSampleDecode_In(CacheProvider_Profile(&task->bc->base), setup_id, &task->samples[first],
                left < COOP_SAMPLES_MAX ? left : COOP_SAMPLES_MAX));
    }
}

/* A decoded sample into the bank, unless another song's put it there
 * meanwhile. A percussion render that came out empty is not kept. */
static void
install_sample(
    struct Task_Dat2MusicLoad* task,
    struct CoopParcel const* part)
{
    struct CoopSampleDecodeOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopSampleDecodeOut);
    int const table = sample_table(out->sample);
    int16_t* samples = NULL;

    if( out->result == COOP_SAMPLE_NO_SETUP && !task->setup_said )
    {
        task->setup_said = true;
        if( task->rs2012_audio )
            TORIRS_ERR("music: rev-727 setup index 14:%d is absent or invalid for QBD song %d\n",
                RS2012_SAMPLE_SETUP_ID, task->song_id);
        else
            TORIRS_LOG("music: no Vorbis setup (index 14 archive 0); samples will be absent\n");
    }
    if( out->result != COOP_SAMPLE_DECODED || (out->sample.effect && out->sample_count == 0) ||
        ToriRS_SoundBank_FindSample(&task->player->bank, table, out->sample.id) )
        return;
    if( out->sample_count > 0 )
        samples = ToriMem_Memdup(ToriMem_Assets(), COOP_PARCEL_READ_AT(part, out->samples, int16_t),
            (size_t)out->sample_count * sizeof(int16_t));
    /* The bank takes the samples, kept or not. */
    (void)ToriRS_SoundBank_AddSample(&task->player->bank, table, out->sample.id, samples, out->sample_count,
        out->sample_rate, out->loop_start, out->loop_end, out->loop != 0);
}

static int
Task_Dat2MusicLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2MusicLoad* task = (struct Task_Dat2MusicLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;

    PT_BEGIN(&task->pt);

    /* 1. the track itself. */
    RSCache_IO_Dat2MusicLoad(io, 0, task->song_table, task->song_id);
    PT_YIELD(&task->pt);
    archive = RSCache_IO_Dat2MusicDecode(io, 0, task->song_table);
    if( !archive )
    {
        task->failed = true;
        goto done;
    }
    /* Unpacked on the compute queue, in steps (the note at the top of this
     * file); the job takes the archive and writes the song here. */
    assert(task->bc->base.compute_queue);
    /* The heavy half, detached on the deferred queue (Task_SpawnOn). */
    Task_SpawnOn(
        &task->task, task->bc->base.compute_queue, create_unpack(task->song_id, archive, &task->song),
        &task->unpacking);
    archive = NULL;
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->unpacking);
    if( !task->song )
    {
        task->failed = true;
        goto done;
    }

    /*
     * 2. Every instrument the song names.
     *
     * Bounded by what the bank will hold: a song naming more patches than
     * TORIRS_MUSIC_MAX_PATCHES cannot retain them all, and queuing loads for
     * instruments that can never be installed is work thrown away.
     */
    for( int i = 0; i < task->song->patch_count && i < TORIRS_MUSIC_MAX_PATCHES; i++ )
        Task_Spawn(
            &task->task,
            create_patch_load(
                task->bc, task->player, task->song, i, task->rs2012_audio, &task->failed),
            &task->pending);
    /* PT_TASK_JOIN's shape, written out because that macro names its task
     * `self` and this file names it `task`. @see task_dat2_healthbar_load.c. */
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->pending);

    /* 3. Every sample those instruments play, and the setup the pitched ones
     * need, each into the bank as it comes. */
    list_samples(task);
    start_decodes(task);
    for( task->job_at = 0; task->job_at < task->job_count; )
    {
        struct CoopParcel* part;

        COOP_AWAIT_PART(&task->pt, &task->jobs[task->job_at]);
        part = CoopJob_TakePart(&task->jobs[task->job_at]);
        if( part )
            install_sample(task, part);
        else
            task->job_at++;
        CoopParcel_Free(part);
    }

    /* A required sample that did not land fails the whole track: only the two
     * raw rev-727 tracks have no rendition worth playing without one. */
    for( int i = 0; task->rs2012_audio && i < task->sample_count; i++ )
        if( !task->samples[i].effect &&
            !ToriRS_SoundBank_FindSample(&task->player->bank, TORIRS_SOUNDBANK_TABLE_MUSIC, task->samples[i].id) )
        {
            TORIRS_ERR("music: rev-727 QBD sample %d is absent or invalid\n", task->samples[i].id);
            task->failed = true;
        }

    /*
     * 4. What actually landed. The instruments installed themselves and their
     * samples are in now, so each one can be bound and held; the song only
     * has to hold what it is playing, which it can read back out of the bank
     * because it has known the ids since step 1.
     */
    for( int i = 0; i < task->song->patch_count && i < TORIRS_MUSIC_MAX_PATCHES; i++ )
    {
        int const patch_id = task->song->patches[i].patch_id;
        struct ToriRS_SoundBankPatch* slot =
            ToriRS_SoundBank_FindPatch(&task->player->bank, patch_id);
        if( !slot )
        {
            /* Ordinary for an OSRS cache that simply lacks the record; fatal
             * for the two rev-727 tracks, which have no silent-instrument
             * rendition worth playing. */
            if( task->rs2012_audio )
                task->failed = true;
            continue;
        }
        if( task->retained_count >= TORIRS_MUSIC_MAX_PATCHES )
            break;
        ToriRS_SoundBank_ResolvePatch(&task->player->bank, slot);
        ToriRS_SoundBank_RetainPatch(&task->player->bank, patch_id);
        task->retained[task->retained_count++] = patch_id;
    }

done:
    if( task->failed || !task->song )
    {
        ToriRS_Music_LoadFailed(task->player, task->song_id);
    }
    else
    {
        /* The queue the player pushes stream commands onto is the app's; the
         * install itself only needs to hand over the song and the retained
         * patch list, and the next tick opens the stream. */
        ToriRS_Music_Installed(
            task->player,
            task->song_id,
            task->source,
            task->song,
            task->retained,
            task->retained_count,
            NULL);
        task->song = NULL;
    }

    PT_END(&task->pt);
}

static void
Task_Dat2MusicLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2MusicLoad* task = (struct Task_Dat2MusicLoad*)task_base;

    /* A task killed mid-load still owns the song it decoded, and lets go of
     * what is still decoding. Its instruments own nothing of ours. */
    for( int i = 0; i < task->job_count; i++ )
        CoopJob_End(&task->jobs[i]);
    ToriMem_Free(ToriMem_Assets(), task->jobs);
    ToriMem_Free(ToriMem_Assets(), task->samples);
    RSCache_MusicSongFree(task->song);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2MusicLoad_VTable = {
    .run = Task_Dat2MusicLoad_Run,
    .free = Task_Dat2MusicLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2MusicLoad(
    struct CacheProvider* provider,
    struct ToriRS_MusicPlayer* player,
    int song_id,
    int source)
{
    struct Task_Dat2MusicLoad* task;

    assert(provider);
    assert(player);
    if( song_id < 0 )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MusicLoad_VTable;
    strcpy(task->task.name, "Dat2MusicLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    task->player = player;
    task->song_id = song_id;
    task->source = (enum ToriRS_MusicSource)source;
    task->song_table = source == TORIRS_MUSIC_SOURCE_JINGLE
                           ? RSCACHE_DAT2_TABLE_MUSIC_JINGLES
                           : RSCACHE_DAT2_TABLE_MUSIC_TRACKS;
    task->rs2012_audio = task->song_table == RSCACHE_DAT2_TABLE_MUSIC_TRACKS &&
                         (song_id == RS2012_QBD_SONG_ID || song_id == RS2012_AWOKEN_SONG_ID);
    PT_INIT(&task->pt);
    return &task->task;
}
