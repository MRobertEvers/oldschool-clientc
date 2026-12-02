#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "audio/torirs_music.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_sound_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "taskworker/taskworker_sample_decode.h"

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
 * ## Three tasks, because there are three things
 *
 * Only two of those arrows are dependencies: the track names the instruments,
 * an instrument names its samples. The rest are SETS, and a set is one
 * sub-task per member (Task_Spawn) waited for
 * once at the end (PT_TASK_JOIN). So this file is a song task that fans out
 * instruments, an instrument task that fans out samples, and a sample task.
 *
 * That is also why none of the three carries a walk cursor. A loop that waits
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
 * ## Reads here, unpacking and decoding on the background queue, in steps
 *
 * Those three tasks only READ: they run on the asset queue, which is drained
 * every frame and pays its processor time out of that frame, so a task there
 * must wait, then do a little. Two things here are not a little:
 *
 *  - the track's unpack (RSCache_MusicSongNewDecode): up to 2.9 ms of CPU for
 *    the largest osrs239 track natively, several times that in wasm;
 *  - decoding the samples: a Vorbis sample is up to 8 ms of CPU natively, a
 *    rendered percussion effect up to 0.7 ms (one whole sample was a 15-16 ms
 *    step in wasm, which aborted a strict web session at login).
 *
 * So both run on the provider's compute queue (the background queue: given
 * time, time-sliced), CUT INTO BOUNDED STEPS: the unpack MUSIC_UNPACK_UNITS
 * units of the track at a time; the clock is checked after every step
 * (TASK_YIELD_IF_SPENT). The song hands the unpack the track's archive and
 * joins it.
 *
 * The samples are a worker pair (TaskWorker_SampleDecode, kind
 * MUSIC_SAMPLE_DECODE): one detached client per sample the song plays
 * (Task_Dat2MusicSampleDecode), fanned out on the compute queue and joined by
 * the song, which installs only after the join: a song still starts with every
 * sample ready. In an unlocked run with a worker thread,
 * TaskWorker_Threaded_SampleDecode reads the sample -- and, for a pitched one,
 * the shared setup, parsed once per worker program -- from the persisted store
 * and decodes it; when the store does not hold them, or no thread takes the
 * conversation (TaskWorker_Inline_SampleDecode, the direct decode in the
 * client's slice, which has no store), the client reads them here -- the
 * reads that fetch and store them -- and opens again with their bytes. Either
 * decodes in steps (a Vorbis sample 4096 frames, a percussion effect
 * TORIRS_SOUND_RENDER_STEP_SAMPLES samples of render). Each client puts
 * its sample in the bank as it ends (the player outlives it; the song asks the
 * bank afterwards). A patch (0.01 ms) is decoded where it is read.
 *
 * The unpack stays a plain job: a track unpacks in 0.12 ms natively (median of
 * osrs242's 895 tracks; 2.1 ms the largest), less than a reply carrying its
 * MIDI back would save (logs/taskq/worker_pairs/NOTES.md).
 */

/* How much of the work one step of the unpack does (see above). */
#define MUSIC_UNPACK_UNITS 16384

/* --- one sample: its decode's client ------------------------------------- */

/* One sample the song wants that the bank does not hold. */
struct MusicSampleSlot
{
    /** TORIRS_SOUNDBANK_TABLE_MUSIC (pitched) or _EFFECTS (percussion). */
    int table;
    int id;
};

/*
 * A sample's decode, on the compute queue: the client of a
 * TaskWorker_SampleDecode conversation. It writes only into the player (the
 * bank), never into the song, so it needs nothing of the song's to be alive:
 * a queue freed whole frees it without counting into the song's join.
 */
struct Task_Dat2MusicSampleDecode
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct ToriRS_MusicPlayer* player;
    int table;
    int id;
    int song_id;
    bool rs2012_audio;
    /* Open with the bytes read here (after a store miss or a lost thread). */
    int with_bytes;
    /* More parts to ask for (1), none (0), the thread lost between them (-1). */
    int more;
    /* The setup's archive (pitched), read here, until the sample's read
     * lands. */
    struct RSCache_Dat2DiskArchive* setup;
    struct TaskWorker_Client worker;
    struct TaskWorker_SampleDecodeResult pcm;
};

static int
sample_source(struct Task_Dat2MusicSampleDecode const* task)
{
    return task->table == TORIRS_SOUNDBANK_TABLE_MUSIC ? TASKWORKER_SAMPLE_VORBIS : TASKWORKER_SAMPLE_EFFECT;
}

static int
sample_setup_id(struct Task_Dat2MusicSampleDecode const* task)
{
    if( task->table != TORIRS_SOUNDBANK_TABLE_MUSIC )
        return -1;
    /* Foreign samples cannot be decoded with OSRS archive 0. */
    return task->rs2012_audio ? RS2012_SAMPLE_SETUP_ID : 0;
}

/* The setup is absent or did not decode: what the song always said. */
static void
sample_setup_failed(struct Task_Dat2MusicSampleDecode const* task)
{
    if( task->rs2012_audio )
        TORIRS_ERR("music: rev-727 setup index 14:%d is absent or invalid for QBD song %d\n",
                RS2012_SAMPLE_SETUP_ID, task->song_id);
    else
        TORIRS_LOG("music: no Vorbis setup (index 14 archive 0); samples will be absent\n");
}

/* What the conversation gave, into the bank (unless another song's decode put
 * it there meanwhile). The bank takes the samples on success and failure. */
static void
sample_install(struct Task_Dat2MusicSampleDecode* task)
{
    struct TaskWorker_SampleDecodePcm const* h = &task->pcm.head;

    if( ToriRS_SoundBank_FindSample(&task->player->bank, task->table, task->id) )
        return;
    if( task->table == TORIRS_SOUNDBANK_TABLE_EFFECTS )
    {
        /* A percussion render that came out empty is not kept. */
        if( h->sample_count <= 0 )
            return;
        (void)ToriRS_SoundBank_AddSample(&task->player->bank, TORIRS_SOUNDBANK_TABLE_EFFECTS, task->id,
            task->pcm.samples, h->sample_count, h->sample_rate, 0, h->sample_count, false);
    }
    else
        (void)ToriRS_SoundBank_AddSample(&task->player->bank, TORIRS_SOUNDBANK_TABLE_MUSIC, task->id,
            task->pcm.samples, h->sample_count, h->sample_rate, h->loop_start, h->loop_end, h->loop != 0);
    task->pcm.samples = NULL;
}

static int
Task_Dat2MusicSampleDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2MusicSampleDecode* task = (struct Task_Dat2MusicSampleDecode*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    int const sample_table = task->table == TORIRS_SOUNDBANK_TABLE_MUSIC ? RSCACHE_DAT2_TABLE_MUSIC_SAMPLES
                                                                          : RSCACHE_DAT2_TABLE_SOUND_EFFECTS;
    int status;

    PT_BEGIN(&task->pt);

    /* Decoded meanwhile by another song's: nothing to start. */
    if( ToriRS_SoundBank_FindSample(&task->player->bank, task->table, task->id) )
        PT_EXIT(&task->pt);

    for( ;; )
    {
        if( !task->with_bytes )
        {
            /* A worker thread reads the stored sample (and setup) and decodes
             * it; the inline decode asks for them at once (MISSING). */
            TaskWorker_SampleDecode_ClientOpen(io, &task->worker, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE,
                CacheProvider_Profile(&task->bc->base), sample_source(task), task->id, sample_setup_id(task), NULL,
                0, NULL, 0);
        }
        else
        {
            /* Read them here, which fetches and stores them, and open with
             * their bytes. */
            if( sample_source(task) == TASKWORKER_SAMPLE_VORBIS )
            {
                RSCache_IO_Dat2MusicLoad(io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, sample_setup_id(task));
                PT_YIELD(&task->pt);
                task->setup = RSCache_IO_Dat2MusicDecode(io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
                if( !task->setup )
                {
                    sample_setup_failed(task);
                    PT_EXIT(&task->pt);
                }
            }
            RSCache_IO_Dat2MusicLoad(io, 0, sample_table, task->id);
            PT_YIELD(&task->pt);
            archive = RSCache_IO_Dat2MusicDecode(io, 0, sample_table);
            /* A sample whose read failed: nothing to decode. */
            if( !archive )
                PT_EXIT(&task->pt);
            TaskWorker_SampleDecode_ClientOpen(io, &task->worker, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE,
                CacheProvider_Profile(&task->bc->base), sample_source(task), task->id, sample_setup_id(task),
                task->setup ? task->setup->data : NULL, task->setup ? task->setup->data_size : 0, archive->data,
                archive->data_size);
            RSCache_Dat2DiskArchiveFree(archive);
            archive = NULL;
            RSCache_Dat2DiskArchiveFree(task->setup);
            task->setup = NULL;
        }
        TaskWorker_SampleDecode_ClientDecode(io, &task->worker);
        TASKWORKER_CLIENT_AWAIT(&task->task, &task->pt, io, &task->worker);

        status = TaskWorker_SampleDecode_ClientStatus(&task->worker);
        /* Not stored yet, or the thread lost: again, with the bytes. */
        if( status == TASKWORKER_SAMPLE_MISSING &&
            (!task->with_bytes || TaskWorker_ClientThreadLost(&task->worker)) )
        {
            TaskWorker_ClientClose(&task->worker);
            task->with_bytes = 1;
            continue;
        }
        if( status == TASKWORKER_SAMPLE_SETUP_INVALID )
            sample_setup_failed(task);
        /* MISSING here: the store holds the table, which does not list it. */
        if( status != TASKWORKER_SAMPLE_DECODED )
            PT_EXIT(&task->pt);
        /* The longest samples from a thread: the rest a part at a time. */
        task->more = TaskWorker_SampleDecode_ClientTakeDecoded(&task->worker, &task->pcm);
        while( task->more > 0 )
        {
            TaskWorker_SampleDecode_ClientPart(io, &task->worker, &task->pcm);
            TASKWORKER_CLIENT_AWAIT(&task->task, &task->pt, io, &task->worker);
            task->more = TaskWorker_SampleDecode_ClientTakePart(&task->worker, &task->pcm);
        }
        if( task->more == 0 )
            break;
        /* The thread was lost between parts: again, with the bytes. */
        TaskWorker_SampleDecode_ResultRelease(&task->pcm);
        TaskWorker_ClientClose(&task->worker);
        task->with_bytes = 1;
    }
    sample_install(task);

    PT_END(&task->pt);
}

static void
Task_Dat2MusicSampleDecode_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2MusicSampleDecode* task = (struct Task_Dat2MusicSampleDecode*)task_base;

    /* A reply on its way is dropped. */
    TaskWorker_ClientClose(&task->worker);
    TaskWorker_SampleDecode_ResultRelease(&task->pcm);
    RSCache_Dat2DiskArchiveFree(task->setup);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2MusicSampleDecode_VTable = {
    .run = Task_Dat2MusicSampleDecode_Run,
    .free = Task_Dat2MusicSampleDecode_Free,
};

static struct ToriRS_Task*
create_sample_decode(
    struct Dat2BuildCache* bc,
    struct ToriRS_MusicPlayer* player,
    struct MusicSampleSlot const* slot,
    int song_id,
    bool rs2012_audio)
{
    struct Task_Dat2MusicSampleDecode* task;

    assert(bc);
    assert(player);
    assert(slot);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MusicSampleDecode_VTable;
    strcpy(task->task.name, "Dat2MusicSampleDecode");
    task->bc = bc;
    task->player = player;
    task->table = slot->table;
    task->id = slot->id;
    task->song_id = song_id;
    task->rs2012_audio = rs2012_audio;
    PT_INIT(&task->pt);
    return &task->task;
}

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
        while( !RSCache_MusicSongDecodeStep(task->decode, MUSIC_UNPACK_UNITS) )
            TASK_YIELD_IF_SPENT(&task->task, &task->pt, io);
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

    /** Instruments still loading. */
    int pending;
    /** The unpack job on the compute queue: 1 while it runs. */
    int unpacking;

    /** The samples the song plays that the bank did not hold. */
    struct MusicSampleSlot* slots;
    int slot_count;
    /** The samples' decode clients on the compute queue, still running. */
    int decoding;

    int retained[TORIRS_MUSIC_MAX_PATCHES];
    int retained_count;
};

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

    /* 2. the shared Vorbis setup is the worker's: each pitched sample's
     * decode reads it (archive 0, or 16000 for the two rev-727 tracks). */

    /*
     * 3. Every instrument the song names.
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

    /*
     * 4. Every sample those instruments play, decoded together.
     *
     * Fanned out HERE and not from each instrument, which is what a first cut
     * did: instruments share samples, and siblings all queue in the same pass
     * before any of them lands, so each one asked for the shared sample again.
     * Measured on a cold track that was 58 fetches where 13 were wanted. The
     * song is the only place that sees the whole set, so it is the only place
     * that can ask for each sample once.
     *
     * One decode client per sample (TaskWorker_SampleDecode), detached on
     * the compute queue; each reads its sample from the store through the
     * worker, puts it in the bank, and counts itself on `decoding`. The list
     * keeps which samples the song wanted, to ask the bank afterwards. The
     * loop's counters are locals: nothing below yields until the fan-out is
     * finished -- see the note at the top of this file.
     */
    {
        int const max_ids = task->song->patch_count * 128;

        task->slots = ToriMem_Alloc(
            ToriMem_Assets(), (size_t)(max_ids > 0 ? max_ids : 1) * sizeof(*task->slots));
        assert(task->slots);
        task->slot_count = 0;

        for( int i = 0; i < task->song->patch_count && i < TORIRS_MUSIC_MAX_PATCHES; i++ )
        {
            struct ToriRS_SoundBankPatch* slot =
                ToriRS_SoundBank_FindPatch(&task->player->bank, task->song->patches[i].patch_id);
            if( !slot )
                continue;
            for( int note = 0; note < 128; note++ )
            {
                int id;
                int table;
                bool dup = false;

                if( !RSCache_MusicSongPatchUsesNote(&task->song->patches[i], note) )
                    continue;
                id = RSCache_MusicPatchNoteSampleId(slot->patch, note);
                if( id < 0 )
                    continue;
                table = RSCache_MusicPatchNoteIsMusicSample(slot->patch, note)
                            ? TORIRS_SOUNDBANK_TABLE_MUSIC
                            : TORIRS_SOUNDBANK_TABLE_EFFECTS;
                /* Keyed on both table and id: percussion and pitched
                 * samples share an id space only by accident. */
                for( int k = 0; k < task->slot_count; k++ )
                    if( task->slots[k].table == table && task->slots[k].id == id )
                        dup = true;
                /* Already decoded by an earlier song, or listed already. */
                if( dup || ToriRS_SoundBank_FindSample(&task->player->bank, table, id) )
                    continue;
                task->slots[task->slot_count].table = table;
                task->slots[task->slot_count].id = id;
                assert(task->bc->base.compute_queue);
                Task_SpawnOn(
                    &task->task, task->bc->base.compute_queue,
                    create_sample_decode(
                        task->bc, task->player, &task->slots[task->slot_count], task->song_id,
                        task->rs2012_audio),
                    &task->decoding);
                task->slot_count++;
            }
        }
    }
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->decoding);

    /* A missing or invalid setup was said by each sample's client. A
     * required sample that did not land fails the whole track: only the
     * two raw rev-727 tracks have no rendition worth playing without one. */
    for( int i = 0; task->rs2012_audio && i < task->slot_count; i++ )
        if( task->slots[i].table == TORIRS_SOUNDBANK_TABLE_MUSIC &&
            !ToriRS_SoundBank_FindSample(&task->player->bank, TORIRS_SOUNDBANK_TABLE_MUSIC, task->slots[i].id) )
        {
            TORIRS_ERR("music: rev-727 QBD sample %d is absent or invalid\n", task->slots[i].id);
            task->failed = true;
        }

    /*
     * 5. What actually landed. The instruments installed themselves and their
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

    /* A task killed mid-load still owns the song it decoded. Its instruments
     * own nothing of ours: each one freed whatever it held when the queue
     * reaped it. Nor do the samples' decode clients, which hold their own
     * table and id: a queue freed whole frees them without counting into
     * `decoding`. */
    RSCache_MusicSongFree(task->song);
    ToriMem_Free(ToriMem_Assets(), task->slots);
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
