#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "audio/torirs_music.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_sound_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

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
 * So both are jobs on the provider's compute queue (the background queue:
 * given time, time-sliced), and both are CUT INTO BOUNDED STEPS with the
 * decoder's state kept in the job between them: the unpack MUSIC_UNPACK_UNITS
 * units of the track at a time, a Vorbis sample MUSIC_DECODE_FRAMES frames at
 * a time, a percussion effect TORIRS_SOUND_RENDER_STEP_SAMPLES samples of
 * render at a time (inside a tone); the clock is checked after
 * every step (TASK_YIELD_IF_SPENT). A step is then a fraction of a millisecond
 * natively, whatever the song (test-music-load reports the longest). The song
 * hands the unpack the track's archive and joins it; later it hands the decode
 * every sample's archive, and the shared Vorbis setup's, and joins that, and
 * installs only after it: a song still starts with every sample ready. The
 * setup (0.2 ms natively) and each patch (0.01 ms) are small enough to be one
 * step: the setup is decoded by the decode job, a patch where it is read.
 */

/* How much of the work one step of a background job does (see above). */
#define MUSIC_UNPACK_UNITS 16384
#define MUSIC_DECODE_FRAMES 4096

/* --- one sample: its read ----------------------------------------------- */

/*
 * One sample the song wants that the bank does not hold: which, and the
 * archive its read returned (NULL until it lands, and if it could not be
 * read). The song owns the list; each read task fills its own slot.
 */
struct MusicSampleSlot
{
    /** TORIRS_SOUNDBANK_TABLE_MUSIC (pitched) or _EFFECTS (percussion). */
    int table;
    int id;
    struct RSCache_Dat2DiskArchive* archive;
};

struct Task_Dat2MusicSampleRead
{
    struct ToriRS_Task task;
    struct pt pt;
    /* The song's slot. The song outlives us -- it is parked on the join that
     * counts us -- so the pointer is good for our whole life. */
    struct MusicSampleSlot* slot;
};

static int
Task_Dat2MusicSampleRead_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2MusicSampleRead* task = (struct Task_Dat2MusicSampleRead*)task_base;
    int const table = task->slot->table == TORIRS_SOUNDBANK_TABLE_MUSIC
                          ? RSCACHE_DAT2_TABLE_MUSIC_SAMPLES
                          : RSCACHE_DAT2_TABLE_SOUND_EFFECTS;

    PT_BEGIN(&task->pt);

    RSCache_IO_Dat2MusicLoad(io, 0, table, task->slot->id);
    PT_YIELD(&task->pt);
    task->slot->archive = RSCache_IO_Dat2MusicDecode(io, 0, table);

    PT_END(&task->pt);
}

static void
Task_Dat2MusicSampleRead_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2MusicSampleRead_VTable = {
    .run = Task_Dat2MusicSampleRead_Run,
    .free = Task_Dat2MusicSampleRead_Free,
};

static struct ToriRS_Task*
create_sample_read(struct MusicSampleSlot* slot)
{
    struct Task_Dat2MusicSampleRead* task;

    assert(slot);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MusicSampleRead_VTable;
    strcpy(task->task.name, "Dat2MusicSampleRead");
    task->slot = slot;
    PT_INIT(&task->pt);
    return &task->task;
}

/* --- the decoding: one job on the background queue ----------------------- */

/*
 * Everything the song read and the bank does not hold yet, decoded one item
 * a step, stopping between items when the background queue's slice is
 * spent. It OWNS what it decodes (the archives, handed over by the song) and
 * writes only into the player (the Vorbis setups and the bank), never into
 * the song: the song learns what landed by asking the bank. So it needs
 * nothing of the song's to be alive -- a queue freed whole frees it without
 * counting into the song's join.
 */
struct Task_Dat2MusicDecode
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct ToriRS_MusicPlayer* player;
    bool rs2012_audio;
    /** The shared setup's archive, when the song had to read it; NULL when
     *  the player already held the setup. */
    struct RSCache_Dat2DiskArchive* setup;
    struct MusicSampleSlot* slots;
    int slot_count;
    /** The slot being decoded, and its decoder between steps: a Vorbis
     *  sample's (reading slots[next].archive), or a percussion effect's
     *  render (reading `effect`). Kept here, since a step ends at a slice. */
    int next;
    struct RSCache_VorbisSampleDecode* vorbis;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundRender* render;
};

/** Widen a sound-effect render (8-bit unsigned) into the bank's 16-bit form. */
static int16_t*
widen_effect(
    const struct RSCache_SoundPcm* pcm)
{
    /* ASSET: ToriRS_SoundBank_AddSample adopts it. */
    int16_t* out = ToriMem_Alloc(ToriMem_Assets(), (size_t)pcm->sample_count * sizeof(int16_t));

    assert(out);
    for( int i = 0; i < pcm->sample_count; i++ )
        out[i] = (int16_t)(((int)pcm->samples[i] - 128) << 8);
    return out;
}

/** Start the percussion sample at `id` out of the sound-effect table: its
 *  record decoded (a small parse) and its render made, stepped later.
 *  False when there is nothing to render. */
static bool
effect_sample_begin(
    struct Task_Dat2MusicDecode* task,
    struct RSCache_Dat2DiskArchive* archive)
{
    const struct RSCache* profile = CacheProvider_Profile(&task->bc->base);

    assert(!task->effect);
    assert(!task->render);
    /* A percussion sample whose read failed. */
    if( !archive )
        return false;
    task->effect = RSCache_SoundEffectNewDecode(profile, archive->data, archive->data_size);
    if( !task->effect )
        return false;
    task->render = RSCache_SoundRenderNew(profile, task->effect);
    return task->render != NULL;
}

/** The percussion render is finished: put it in the bank (unless another
 *  song's job did meanwhile) and drop the render. */
static void
effect_sample_end(
    struct Task_Dat2MusicDecode* task,
    int id)
{
    struct RSCache_SoundPcm pcm;

    assert(task->render);
    RSCache_SoundRenderTake(task->render, &pcm);
    if( pcm.sample_count > 0 &&
        !ToriRS_SoundBank_FindSample(&task->player->bank, TORIRS_SOUNDBANK_TABLE_EFFECTS, id) )
        (void)ToriRS_SoundBank_AddSample(
            &task->player->bank,
            TORIRS_SOUNDBANK_TABLE_EFFECTS,
            id,
            widen_effect(&pcm),
            pcm.sample_count,
            pcm.sample_rate,
            0,
            pcm.sample_count,
            false);
    RSCache_SoundPcmRelease(&pcm);
}

/** Start a Vorbis music sample against the shared setup, stepped later.
 *  False when it cannot be decoded at all. */
static bool
music_sample_begin(
    struct Task_Dat2MusicDecode* task,
    struct RSCache_Dat2DiskArchive* archive)
{
    const struct RSCache_VorbisSetup* setup = task->rs2012_audio
                                                  ? task->player->rs2012_vorbis_setup
                                                  : task->player->vorbis_setup;

    assert(!task->vorbis);
    if( !archive || !setup )
        return false;
    task->vorbis = RSCache_VorbisSampleDecodeNew(setup, archive->data, archive->data_size);
    return task->vorbis != NULL;
}

/** The Vorbis decode is finished: put it in the bank (unless it was
 *  malformed, or another song's job put it there meanwhile). */
static void
music_sample_end(
    struct Task_Dat2MusicDecode* task,
    int id)
{
    struct RSCache_AudioSample* sample;
    int16_t* samples = NULL;

    assert(task->vorbis);
    sample = RSCache_VorbisSampleDecodeTake(task->vorbis);
    if( !sample )
        return;
    if( ToriRS_SoundBank_FindSample(&task->player->bank, TORIRS_SOUNDBANK_TABLE_MUSIC, id) )
    {
        RSCache_AudioSampleFree(sample);
        return;
    }
    if( sample->samples && sample->sample_count > 0 )
    {
        samples = ToriMem_TakeFromRSCache(
            ToriMem_Assets(), sample->samples, (size_t)sample->sample_count * sizeof(*sample->samples));
        sample->samples = NULL;
    }
    (void)ToriRS_SoundBank_AddSample(
        &task->player->bank,
        TORIRS_SOUNDBANK_TABLE_MUSIC,
        id,
        samples,
        sample->sample_count,
        sample->sample_rate,
        sample->loop_start,
        sample->loop_end,
        sample->loop);
    /* Ownership moved into the bank on success AND on failure: AddSample
     * frees what it cannot keep. A buffer that was not taken (no samples)
     * is still the decoder's and goes with it. */
    RSCache_AudioSampleFree(sample);
}

/* The slot's decoder, whichever it was, is done with. */
static void
decode_drop_current(struct Task_Dat2MusicDecode* task)
{
    RSCache_VorbisSampleDecodeFree(task->vorbis);
    task->vorbis = NULL;
    RSCache_SoundRenderFree(task->render);
    task->render = NULL;
    if( task->effect )
        RSCache_SoundEffectFree(task->effect);
    task->effect = NULL;
}

static int
Task_Dat2MusicDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2MusicDecode* task = (struct Task_Dat2MusicDecode*)task_base;
    struct MusicSampleSlot* slot;

    PT_BEGIN(&task->pt);

    /* The setup first: every music sample decodes against it. Another song's
     * decode may have made it since this song read it. One step: it is small
     * (see the note at the top of this file). */
    if( task->setup )
    {
        if( task->rs2012_audio && !task->player->rs2012_vorbis_setup )
            task->player->rs2012_vorbis_setup =
                RSCache_VorbisSetupNewDecode(task->setup->data, task->setup->data_size);
        else if( !task->rs2012_audio && !task->player->vorbis_setup )
            task->player->vorbis_setup =
                RSCache_VorbisSetupNewDecode(task->setup->data, task->setup->data_size);
        RSCache_Dat2DiskArchiveFree(task->setup);
        task->setup = NULL;
        TASK_YIELD_IF_SPENT(&task->task, &task->pt, io);
    }

    for( task->next = 0; task->next < task->slot_count; task->next++ )
    {
        slot = &task->slots[task->next];
        /* Decoded meanwhile by another song's job: nothing to start. */
        if( !ToriRS_SoundBank_FindSample(&task->player->bank, slot->table, slot->id) )
        {
            if( slot->table == TORIRS_SOUNDBANK_TABLE_MUSIC )
            {
                if( music_sample_begin(task, slot->archive) )
                {
                    /* MUSIC_DECODE_FRAMES frames a step. */
                    while( !RSCache_VorbisSampleDecodeStep(task->vorbis, MUSIC_DECODE_FRAMES) )
                        TASK_YIELD_IF_SPENT(&task->task, &task->pt, io);
                    slot = &task->slots[task->next];
                    music_sample_end(task, slot->id);
                }
            }
            else if( effect_sample_begin(task, slot->archive) )
            {
                /* TORIRS_SOUND_RENDER_STEP_SAMPLES samples of work a step. */
                while( !RSCache_SoundRenderStep(task->render, TORIRS_SOUND_RENDER_STEP_SAMPLES) )
                    TASK_YIELD_IF_SPENT(&task->task, &task->pt, io);
                slot = &task->slots[task->next];
                effect_sample_end(task, slot->id);
            }
            decode_drop_current(task);
        }
        slot = &task->slots[task->next];
        RSCache_Dat2DiskArchiveFree(slot->archive);
        slot->archive = NULL;
        TASK_YIELD_IF_SPENT(&task->task, &task->pt, io);
    }

    PT_END(&task->pt);
}

static void
Task_Dat2MusicDecode_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2MusicDecode* task = (struct Task_Dat2MusicDecode*)task_base;

    /* Freed before it reached them (a queue freed whole): what is left,
     * and the decoder of the slot it was in the middle of. */
    decode_drop_current(task);
    RSCache_Dat2DiskArchiveFree(task->setup);
    for( int i = 0; i < task->slot_count; i++ )
        RSCache_Dat2DiskArchiveFree(task->slots[i].archive);
    ToriMem_Free(ToriMem_Assets(), task->slots);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2MusicDecode_VTable = {
    .run = Task_Dat2MusicDecode_Run,
    .free = Task_Dat2MusicDecode_Free,
};

/* The decode job for what the song read: the setup's archive and the slots,
 * copied, their archives moved (the song's slots keep table and id, which it
 * checks against the bank afterwards). */
static struct ToriRS_Task*
create_decode(
    struct Dat2BuildCache* bc,
    struct ToriRS_MusicPlayer* player,
    bool rs2012_audio,
    struct RSCache_Dat2DiskArchive* setup,
    struct MusicSampleSlot* slots,
    int slot_count)
{
    struct Task_Dat2MusicDecode* task;

    assert(bc);
    assert(player);
    assert(slot_count >= 0);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MusicDecode_VTable;
    strcpy(task->task.name, "Dat2MusicDecode");
    task->bc = bc;
    task->player = player;
    task->rs2012_audio = rs2012_audio;
    task->setup = setup;
    task->slot_count = slot_count;
    if( slot_count > 0 )
    {
        assert(slots);
        task->slots = ToriMem_Alloc(ToriMem_Assets(), (size_t)slot_count * sizeof(*task->slots));
        assert(task->slots);
        for( int i = 0; i < slot_count; i++ )
        {
            task->slots[i] = slots[i];
            slots[i].archive = NULL;
        }
    }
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

    /** Instruments, then sample reads, still loading. */
    int pending;
    /** The unpack job on the compute queue: 1 while it runs. */
    int unpacking;

    /** The shared Vorbis setup's archive, read here and decoded by the
     *  decode job; NULL when the player holds the setup already. */
    struct RSCache_Dat2DiskArchive* setup_archive;
    /** The samples the song plays that the bank did not hold, with each
     *  read's archive until the decode job takes them. */
    struct MusicSampleSlot* slots;
    int slot_count;
    /** The decode job on the compute queue: 1 while it runs. */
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
    /* Not Task_Spawn yet: the next phase puts it where its loader is. */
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

    /* 2. the matching shared Vorbis setup, once per session. Foreign samples
     * cannot be decoded with OSRS archive 0 and must never replace it. */
    /* Read here; decoded by the decode job, before any sample (step 4). */
    if( task->rs2012_audio && !task->player->rs2012_vorbis_setup )
    {
        RSCache_IO_Dat2MusicLoad(
            io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, RS2012_SAMPLE_SETUP_ID);
        PT_YIELD(&task->pt);
        task->setup_archive = RSCache_IO_Dat2MusicDecode(io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
        if( !task->setup_archive )
        {
            TORIRS_ERR("music: rev-727 setup index 14:%d is absent or invalid for QBD song %d\n",
                    RS2012_SAMPLE_SETUP_ID, task->song_id);
            task->failed = true;
            goto done;
        }
    }
    else if( !task->rs2012_audio && !task->player->vorbis_setup )
    {
        RSCache_IO_Dat2MusicLoad(io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, 0);
        PT_YIELD(&task->pt);
        task->setup_archive = RSCache_IO_Dat2MusicDecode(io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
    }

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
     * 4. Every sample those instruments play, fetched together.
     *
     * Fanned out HERE and not from each instrument, which is what a first cut
     * did: instruments share samples, and siblings all queue in the same pass
     * before any of them lands, so each one asked for the shared sample again.
     * Measured on a cold track that was 58 fetches where 13 were wanted. The
     * song is the only place that sees the whole set, so it is the only place
     * that can ask for each sample once.
     *
     * Each read fills its own slot of the song's list, which is sized for
     * the most there can be before any read is queued, so a slot never moves
     * under its read. The loop's counters are locals: nothing below yields
     * until the fan-out is finished -- see the note at the top of this file.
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
                task->slots[task->slot_count].archive = NULL;
                Task_Spawn(
                    &task->task,
                    create_sample_read(&task->slots[task->slot_count]),
                    &task->pending);
                task->slot_count++;
            }
        }
    }
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->pending);

    /*
     * 4b. Decode what was read, on the compute queue (the background queue:
     * see the note at the top of this file), and wait for it as for any
     * fan-out. The job takes the archives; the song keeps which samples it
     * wanted, to ask the bank afterwards.
     */
    if( task->setup_archive || task->slot_count > 0 )
    {
        assert(task->bc->base.compute_queue);
        /* Not Task_Spawn yet: the next phase puts it where its loader is. */
        Task_SpawnOn(
            &task->task, task->bc->base.compute_queue,
            create_decode(
                task->bc, task->player, task->rs2012_audio, task->setup_archive,
                task->slots, task->slot_count),
            &task->decoding);
        task->setup_archive = NULL;
        TASK_AWAIT_JOIN(&task->task, &task->pt, task->decoding);
    }
    if( task->rs2012_audio && !task->player->rs2012_vorbis_setup )
    {
        TORIRS_ERR("music: rev-727 setup index 14:%d is absent or invalid for QBD song %d\n",
                RS2012_SAMPLE_SETUP_ID, task->song_id);
        task->failed = true;
        goto done;
    }
    if( !task->rs2012_audio && !task->player->vorbis_setup )
        TORIRS_LOG("music: no Vorbis setup (index 14 archive 0); samples will be absent\n");
    /* A required sample that did not land fails the whole track: only the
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

    /* A task killed mid-load still owns the song it decoded, and what it read
     * and did not yet hand to the decode job. Its instruments and reads own
     * nothing of ours: each one freed whatever it held when the queue reaped
     * it. Nor does the decode job, which holds its own copy: a queue freed
     * whole frees it without counting into `decoding`. */
    RSCache_MusicSongFree(task->song);
    RSCache_Dat2DiskArchiveFree(task->setup_archive);
    for( int i = 0; task->slots && i < task->slot_count; i++ )
        RSCache_Dat2DiskArchiveFree(task->slots[i].archive);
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
