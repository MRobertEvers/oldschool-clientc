#include "task/kinds/task_song_unpack.h"

#include "task/kinds/task_archive_bytes.h"
#include "datatypes/music_song.h"
#include "mem/torimem_rscache.h"

#include <assert.h>
#include <string.h>

struct TaskParcel*
TaskSongUnpack_In(
    int table,
    int song_id)
{
    struct TaskSongUnpackIn const head = { table, song_id };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* const in = TaskParcel_New(&layout);

    assert(song_id >= 0);
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

static struct TaskParcel*
new_part(struct RSCache_MusicSong const* song)
{
    struct TaskSongUnpackOut head = { .midi_size = song->midi_size,
        .track_count = song->track_count,
        .division = song->division,
        .patch_count = song->patch_count };
    size_t const patch_bytes = (size_t)song->patch_count * sizeof(*song->patches);
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* part;

    head.midi = TaskLayout_Add(&layout, (size_t)song->midi_size);
    head.patches = TaskLayout_Add(&layout, patch_bytes);
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, at, &head, sizeof(head));
    TaskParcel_Write(part, head.midi, song->midi, (size_t)song->midi_size);
    if( patch_bytes > 0u )
        TaskParcel_Write(part, head.patches, song->patches, patch_bytes);
    return part;
}

static void*
copy_out(
    struct TaskParcel const* part,
    TaskOffset at,
    size_t bytes)
{
    void* const copy = RSCACHE_MALLOC(bytes > 0u ? bytes : 1u);

    assert(copy);
    memcpy(copy, TASK_PARCEL_READ_AT(part, at, char), bytes);
    return copy;
}

struct RSCache_MusicSong*
TaskSongUnpack_Open(struct TaskParcel const* part)
{
    struct TaskSongUnpackOut const* const out = TASK_PARCEL_READ_ROOT(part, struct TaskSongUnpackOut);
    struct RSCache_MusicSong* const song = RSCACHE_CALLOC(1, sizeof(*song));

    assert(song);
    song->midi = copy_out(part, out->midi, (size_t)out->midi_size);
    song->midi_size = out->midi_size;
    song->track_count = out->track_count;
    song->division = out->division;
    song->patches = copy_out(part, out->patches, (size_t)out->patch_count * sizeof(*song->patches));
    song->patch_count = out->patch_count;
    return song;
}

enum ToriRS_TaskStep
TaskSongUnpack_Begin(struct TaskSealed* self)
{
    struct TaskSongUnpackIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskSongUnpackIn);

    TaskSealed_Ask(self, TaskArchiveBytes_Key(in->table, in->song_id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskSongUnpack_Step(struct TaskSealed* self)
{
    struct TaskSongUnpackState* const state = self->state;
    struct RSCache_MusicSong* song;

    if( self->answers[0].status != TASK_OK )
        return TaskSealed_Fail(self);
    if( !state->decode )
        state->decode = RSCache_MusicSongDecodeNew(TaskArchiveBytes_Data(self->answers[0].parcel),
            TASK_PARCEL_READ_ROOT(self->answers[0].parcel, struct TaskArchiveBytes)->size);
    if( !state->decode )
        return TaskSealed_Fail(self);
    if( !RSCache_MusicSongDecodeStep(state->decode, TASK_SONG_UNPACK_STEP_UNITS) )
        return TORIRS_STEP_MORE;
    song = RSCache_MusicSongDecodeTake(state->decode);
    if( !song )
        return TaskSealed_Fail(self);
    self->emit = new_part(song);
    RSCache_MusicSongFree(song);
    return TORIRS_STEP_DONE;
}

void
TaskSongUnpack_Free(void* state)
{
    RSCache_MusicSongDecodeFree(((struct TaskSongUnpackState*)state)->decode);
}
