#ifndef TASKWORKER_SAMPLE_DECODE_H
#define TASKWORKER_SAMPLE_DECODE_H

/*
 * TaskWorker_SampleDecode: one audio sample made into 16-bit PCM, as a
 * worker pair (taskworker.h). Two kinds share the half and differ only in
 * the heap they declare:
 *
 *   MUSIC_SAMPLE_DECODE  a song's samples (task_dat2_music_load.c): one
 *                        client per sample the song plays, fanned out on the
 *                        compute queue and joined by the song. A pitched
 *                        sample is a Vorbis blob of the music-samples table
 *                        decoded against the shared setup (archive 0); a
 *                        percussion sample is a sound effect rendered whole
 *                        (no trim) and widened to 16 bits, as the bank keeps
 *                        it.
 *   SOUND_SAMPLE_DECODE  a rev-727 recorded effect (task_dat2_sound_load.c):
 *                        a Vorbis blob against setup 16000. The longest is
 *                        4.4 MB of PCM, hence its own, larger heap.
 *
 * The conversation, the same lines whichever implementation answers:
 *
 *   open    the profile, which sample (and its setup), and -- only after the
 *           store missed -- the setup's and the sample's bytes as the game
 *           thread read them (which fetched and stored them).
 *   DECODE  TaskWorker_Threaded_SampleDecode reads what the start did not
 *           carry from the store (the setup is parsed once per worker program
 *           and kept there) and decodes it. MISSING when the store does not
 *           hold it -- and always from TaskWorker_Inline_SampleDecode opened
 *           without the bytes, as it has no store: the client closes, reads
 *           both on the game thread and opens again with the bytes in the
 *           start. Any other status but DECODED ends the conversation. A
 *           thread lost (TASKWORKER_REPLY_LOST) reads as MISSING.
 *   PART i  a thread's DECODED reply carries the first
 *           TASKWORKER_SAMPLE_PART_SAMPLES_MAX samples and says how many parts
 *           there are; the client asks for each further part in turn. The half
 *           holds the PCM until it gives the last part, and then ends. One
 *           message out at a time, so a long sample is never one block. The
 *           inline decode answers in one part, its PCM taken whole. A thread
 *           lost between parts: TakePart says so (-1) and the client starts
 *           again with the bytes, inline.
 *
 * Files: this facade (taskworker_sample_decode.c), the work both
 * implementations call (_work.c), the worker half (_threaded.c), the direct
 * decode (_inline.c).
 */

#include "taskworker/taskworker.h"
#include "taskworker/taskworker_profile.h"

#include <rscache.h>

#include <stdint.h>

enum TaskWorker_SampleDecodeSource
{
    TASKWORKER_SAMPLE_VORBIS = 1, /* the music-samples table, against a setup */
    TASKWORKER_SAMPLE_EFFECT,     /* the sound-effects table, rendered */
};

enum TaskWorker_SampleDecodeOp
{
    TASKWORKER_SAMPLE_DECODE = 1,
    TASKWORKER_SAMPLE_PART,
};

/* The reply's op. */
enum TaskWorker_SampleDecodeStatus
{
    /* A struct TaskWorker_SampleDecodePcm and part 0's samples. */
    TASKWORKER_SAMPLE_DECODED = 1,
    /* PART's reply: int16 samples. */
    TASKWORKER_SAMPLE_PART_SAMPLES,
    /* The store does not hold the sample or its setup (yet): open again with
     * the bytes. */
    TASKWORKER_SAMPLE_MISSING,
    /* The setup did not decode. */
    TASKWORKER_SAMPLE_SETUP_INVALID,
    /* The sample did not decode (malformed; an effect with no audible tone). */
    TASKWORKER_SAMPLE_NOT_DECODED,
};

/* Samples per part (16-bit: 512 KB). */
#define TASKWORKER_SAMPLE_PART_SAMPLES_MAX (256 * 1024)

/* The start; `setup_size` then `sample_size` bytes follow. */
struct TaskWorker_SampleDecodeStart
{
    struct TaskWorker_WireProfile profile;
    int32_t source; /* enum TaskWorker_SampleDecodeSource */
    int32_t sample_id;
    int32_t setup_id; /* VORBIS: the setup's archive in the music-samples table */
    int32_t setup_size;
    int32_t sample_size;
    int32_t reserved;
};

/* DECODED's head; part 0's samples (int16) follow. */
struct TaskWorker_SampleDecodePcm
{
    int32_t sample_rate;
    int32_t sample_count;
    int32_t loop_start;
    int32_t loop_end;
    int32_t loop;
    int32_t part_count;
};

/* What a client assembles: the head and every part's samples, in one buffer
 * from the Assets group (NULL when sample_count is 0). */
struct TaskWorker_SampleDecodeResult
{
    struct TaskWorker_SampleDecodePcm head;
    int16_t* samples;
    int parts_taken;
};

/* `setup` / `sample`: the bytes the game thread read (copied), or NULL / 0 to
 * have the half read them from the store. */
void
TaskWorker_SampleDecode_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    struct RSCache const* profile,
    int source,
    int sample_id,
    int setup_id,
    void const* setup,
    int setup_size,
    void const* sample,
    int sample_size);

/* Sends DECODE. */
void
TaskWorker_SampleDecode_ClientDecode(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

/* The reply's status (enum TaskWorker_SampleDecodeStatus). */
int
TaskWorker_SampleDecode_ClientStatus(struct TaskWorker_Client const* client);

/* Take a DECODED reply into `out` (its buffer is allocated here, part 0
 * copied in). Returns 1 when more parts are to be asked for. */
int
TaskWorker_SampleDecode_ClientTakeDecoded(
    struct TaskWorker_Client* client,
    struct TaskWorker_SampleDecodeResult* out);

/* Sends PART for the next part `out` lacks. */
void
TaskWorker_SampleDecode_ClientPart(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct TaskWorker_SampleDecodeResult const* out);

/* Take a PART reply into `out`. Returns 1 when more parts are to be asked
 * for, 0 when `out` is whole, -1 when the thread was lost before the part
 * came: the client releases `out`, closes, and starts again with the bytes. */
int
TaskWorker_SampleDecode_ClientTakePart(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SampleDecodeResult* out);

/* Free what `out` still holds (accepts an empty one). */
void
TaskWorker_SampleDecode_ResultRelease(struct TaskWorker_SampleDecodeResult* out);

/* Frames of a Vorbis decode between two asks of "is the slice over?" (the
 * music and rev-727 decode jobs' step). */
#define TASKWORKER_SAMPLE_DECODE_FRAMES 4096

/* ---- the work both implementations call (_work.c) ------------------------- */

/* The program's (or the inline memo's) key for a setup. */
uint32_t
TaskWorker_SampleDecode_SetupKey(
    int setup_disk_table,
    int setup_id);

/* Frees a kept setup. */
void
TaskWorker_SampleDecode_SetupFree(void* setup);

/* An archive holding a copy of `bytes` (already decompressed). */
struct RSCache_Dat2DiskArchive*
TaskWorker_SampleDecode_ArchiveOfBytes(
    char const* bytes,
    int size);

/* A rendered effect widened to the bank's 16 bits ((s - 128) << 8), in the
 * Assets group; NULL when it has no samples. */
int16_t*
TaskWorker_SampleDecode_Widen(struct RSCache_SoundPcm const* pcm);

/* The first sample of part `part`, and how many it holds. */
int
TaskWorker_SampleDecode_PartFirst(int part);

int
TaskWorker_SampleDecode_PartSamples(
    struct TaskWorker_SampleDecodePcm const* head,
    int part);

/* The statics a decode reads (TaskWorker_PrepareStatics). */
void
TaskWorker_SampleDecode_Prepare(void);

/* ---- TaskWorker_Inline_SampleDecode (_inline.c): the facade's ------------- */

/* The inline start: the same facts, the bytes borrowed until the create
 * returns. */
struct TaskWorker_Inline_SampleDecodeStart
{
    struct RSCache profile;
    int kind;
    int source;
    int sample_id;
    int setup_id;
    void const* setup;
    int setup_size;
    void const* sample;
    int sample_size;
};

/* A DECODED answer taken into `out` (the PCM moved, not copied). */
void
TaskWorker_Inline_SampleDecode_Take(
    struct TaskWorker_Client* client,
    struct TaskWorker_SampleDecodeResult* out);

#endif
