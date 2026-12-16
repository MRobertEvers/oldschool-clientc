#ifndef TASKWORKER_SOUND_RENDER_H
#define TASKWORKER_SOUND_RENDER_H

/*
 * TaskWorker_SoundRender: a sound effect's FM synthesis, as a worker pair
 * (taskworker.h). The clients are the dat2 and dat1 sound loaders
 * (task_dat2_sound_load.c, task_dat1_sound_load.c); the reply is the
 * rendered 8-bit PCM.
 *
 * The conversation, the same lines whichever implementation answers:
 *
 *   open    the cache profile and the effect id.
 *   dat2    RENDER_ID: TaskWorker_Threaded_SoundRender reads the effect's
 *           group from the store itself (and the table's reference table,
 *           once per worker) and renders it. MISSING when the store does not
 *           hold it yet -- and always from TaskWorker_Inline_SoundRender, which
 *           has no store of its own: the client reads it on the game thread
 *           (the read that fetches and stores it) and sends the record
 *           instead (RENDER_RECORD).
 *   dat1    RENDER_TRIMMED: the record itself. A dat1 sound bank is one
 *           jagfile with no per-record address, decoded once on the game
 *           thread; the client trims the bank's record there (the lead-in is
 *           the bank's, as it always was) and sends it encoded.
 *
 * A reply is one of the statuses below. A thread lost (TASKWORKER_REPLY_LOST)
 * reads as MISSING: the client reads the record and sends it again, and the
 * facade sends it to TaskWorker_Inline_SoundRender. Every status but MISSING
 * ends the conversation.
 *
 * Files: this facade (taskworker_sound_render.c), the work both
 * implementations call (_work.c), the worker half (_threaded.c), the direct
 * render (_inline.c).
 */

#include "taskworker/taskworker.h"
#include "taskworker/taskworker_profile.h"

#include <rscache.h>

#include <stdint.h>

struct ToriRS_Sound;

enum TaskWorker_SoundRenderOp
{
    TASKWORKER_SOUND_RENDER_ID = 1,
    TASKWORKER_SOUND_RENDER_RECORD,
    TASKWORKER_SOUND_RENDER_TRIMMED,
};

/* The reply's op. */
enum TaskWorker_SoundRenderStatus
{
    /* Rendered: a struct TaskWorker_SoundRenderPcm and the samples. */
    TASKWORKER_SOUND_RENDERED = 1,
    /* The effect has no audible tone: play nothing. */
    TASKWORKER_SOUND_NO_TONE,
    /* Not a synth record (a sample-only id) or one that did not decode. */
    TASKWORKER_SOUND_NOT_EFFECT,
    /* The store does not hold it (yet): send the record. */
    TASKWORKER_SOUND_MISSING,
};

/* The start. */
struct TaskWorker_SoundRenderStart
{
    struct TaskWorker_WireProfile profile;
    int32_t sound_id;
    int32_t reserved;
};

/* RENDER_TRIMMED's head; the record follows. */
struct TaskWorker_SoundRenderTrimmed
{
    int32_t queue_delay;
    int32_t reserved;
};

/* RENDERED's head; `sample_count` bytes of 8-bit unsigned mono follow. */
struct TaskWorker_SoundRenderPcm
{
    int32_t queue_delay;
    int32_t sample_count;
    int32_t sample_rate;
    int32_t loop_start;
    int32_t loop_end;
    int32_t reserved;
};

/* A RENDERED reply, read in place (the samples are borrowed from it). */
struct TaskWorker_SoundRenderPcmView
{
    struct TaskWorker_SoundRenderPcm head;
    uint8_t const* samples;
};

void
TaskWorker_SoundRender_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct RSCache const* profile,
    int sound_id);

void
TaskWorker_SoundRender_ClientRenderId(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

/* `record` is copied. */
void
TaskWorker_SoundRender_ClientRenderRecord(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void const* record,
    int record_size);

/* `record` is copied. */
void
TaskWorker_SoundRender_ClientRenderTrimmed(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int queue_delay,
    void const* record,
    int record_size);

/*
 * dat1: render `effect`, already trimmed by `queue_delay` ticks (borrowed: the
 * sound bank's, which outlives the conversation). A thread is sent it encoded
 * (RENDER_TRIMMED); the inline render renders the bank's effect itself, as
 * the dat1 render job always did.
 */
void
TaskWorker_SoundRender_ClientRenderEffect(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct RSCache_SoundEffect const* effect,
    int queue_delay);

/* The reply's status (enum TaskWorker_SoundRenderStatus; a lost thread reads
 * as MISSING). */
int
TaskWorker_SoundRender_ClientStatus(struct TaskWorker_Client const* client);

/* A RENDERED answer as the sound the provider keeps: the inline render's PCM
 * taken whole, a thread's reply copied out. NULL for any other status. */
struct ToriRS_Sound*
TaskWorker_SoundRender_ClientTakeSound(
    struct TaskWorker_Client* client,
    int sound_id);

/*
 * The sound NOW, outside any conversation, for an audio deadline whose render
 * is on a worker thread (CacheProvider_SoundRenderFinish): the effect read
 * from the persisted store on this thread when the store answers at once (a
 * disk; the browser's database does not: NULL) and rendered whole by the
 * direct code. NULL when it cannot be had now, or there is nothing to hear.
 */
struct ToriRS_Sound*
TaskWorker_SoundRender_RenderNow(
    struct TaskWorker_Service* service,
    struct RSCache const* profile,
    int sound_id);

/* Is an inline render under way: its record in hand, its answer not given
 * (what an audio deadline can finish now: CacheProvider_SoundRenderFinish)? */
int
TaskWorker_SoundRender_ClientRendering(struct TaskWorker_Client const* client);

/* The reply's status; for RENDERED, `out` is filled. */
int
TaskWorker_SoundRender_ClientRenderReply(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SoundRenderPcmView* out);

/*
 * The synth record in a dat2 sound archive: the archive itself, or file 0 of
 * a two-file one (modern OldSchool pairs it with a compressed sample). Fills
 * `*record` / `*size` (borrowed from `archive` or from `*group_out`, which
 * the caller frees with RSCache_FileListFree when it is not NULL).
 */
void
TaskWorker_SoundRender_RecordOf(
    struct RSCache_Dat2DiskArchive const* archive,
    char const** record,
    int* size,
    struct RSCache_FileList** group_out);

/* ---- the work both implementations call (_work.c) ------------------------- */

/* The record decoded; NULL (with the reason logged as the loaders always
 * logged it) when it is a sample or does not decode. */
struct RSCache_SoundEffect*
TaskWorker_SoundRender_DecodeRecord(
    struct RSCache const* profile,
    int sound_id,
    char const* record,
    int record_size);

/* A stored reference table container (`bytes`, NULL: not stored) decoded,
 * or NULL. */
struct RSCache_ReferenceTable*
TaskWorker_SoundRender_RefTableOfContainer(
    void const* bytes,
    int size,
    int disk_table);

/* The effect in a stored group container (`bytes`, NULL: not stored), its
 * file count from `table`. NULL with *missing set when it is not stored or
 * would not open; NULL with *missing clear when it is no effect. */
struct RSCache_SoundEffect*
TaskWorker_SoundRender_EffectOfContainer(
    struct RSCache const* profile,
    struct RSCache_ReferenceTable* table,
    int disk_table,
    int sound_id,
    void const* bytes,
    int size,
    int* missing);

/* TORIRS_AUDIO_DEBUG, read once before any worker thread starts. */
int
TaskWorker_SoundRender_AudioDebug(void);

/* The statics the render reads (TaskWorker_PrepareStatics). */
void
TaskWorker_SoundRender_Prepare(void);

/* ---- TaskWorker_Inline_SoundRender (_inline.c): the facade's -------------- */

/* Ask RENDER_ID (answered MISSING: no store on this thread). */
void
TaskWorker_Inline_SoundRender_AskId(struct TaskWorker_Client* client);

/* Ask the render of `record` (decoded here, a small parse; borrowed). */
void
TaskWorker_Inline_SoundRender_AskRecord(
    struct TaskWorker_Client* client,
    void const* record,
    int record_size);

/* Ask the render of a dat1 record the client trimmed. */
void
TaskWorker_Inline_SoundRender_AskTrimmed(
    struct TaskWorker_Client* client,
    int queue_delay,
    void const* record,
    int record_size);

/* Ask the render of a dat1 bank effect the client trimmed (borrowed). */
void
TaskWorker_Inline_SoundRender_AskEffect(
    struct TaskWorker_Client* client,
    struct RSCache_SoundEffect const* effect,
    int queue_delay);

/* A RENDERED answer, read in place. */
void
TaskWorker_Inline_SoundRender_View(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SoundRenderPcmView* out);

/* A RENDERED answer's PCM, taken into a sound. */
struct ToriRS_Sound*
TaskWorker_Inline_SoundRender_TakeSound(
    struct TaskWorker_Client* client,
    int sound_id);

/* An inline render with its record and no answer yet. */
int
TaskWorker_Inline_SoundRender_Rendering(struct TaskWorker_Client const* client);

#endif
