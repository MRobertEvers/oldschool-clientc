#ifndef TASKWORKER_SOUND_RENDER_H
#define TASKWORKER_SOUND_RENDER_H

/*
 * TaskWorker_SoundRender: a sound effect's FM synthesis, as a worker pair
 * (taskworker.h). The clients are the dat2 and dat1 sound loaders
 * (task_dat2_sound_load.c, task_dat1_sound_load.c); the reply is the
 * rendered 8-bit PCM.
 *
 * The conversation, the same lines in every placement:
 *
 *   open    the cache profile and the effect id.
 *   dat2    RENDER_ID: the worker reads the effect's group from the store
 *           itself (and the table's reference table, once per worker) and
 *           renders it. MISSING when the store does not hold it yet: the
 *           client reads it on the game thread -- which fetches and stores
 *           it -- and sends the record instead (RENDER_RECORD).
 *   dat1    RENDER_TRIMMED: the record itself. A dat1 sound bank is one
 *           jagfile with no per-record address, decoded once on the game
 *           thread; the client trims the bank's record there (the lead-in is
 *           the bank's, as it always was) and sends it encoded.
 *
 * A reply is one of the statuses below; RENDERED carries the samples. Every
 * status but MISSING ends the worker half.
 */

#include "taskworker/taskworker.h"

#include <rscache.h>

#include <stdint.h>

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
    struct RSCache profile;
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

/* The reply's status (enum TaskWorker_SoundRenderStatus). */
int
TaskWorker_SoundRender_ClientStatus(struct TaskWorker_Client const* client);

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

#endif
