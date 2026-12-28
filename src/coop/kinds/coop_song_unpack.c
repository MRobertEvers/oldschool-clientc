#include "coop/kinds/coop_song_unpack.h"

#include "coop/kinds/coop_archive_bytes.h"
#include "datatypes/music_song.h"
#include "mem/torimem_rscache.h"

#include <assert.h>
#include <string.h>

struct CoopParcel*
CoopSongUnpack_In(
    int table,
    int song_id)
{
    struct CoopSongUnpackIn const head = { table, song_id };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* const in = CoopParcel_New(&layout);

    assert(song_id >= 0);
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

static struct CoopParcel*
new_part(struct RSCache_MusicSong const* song)
{
    struct CoopSongUnpackOut head = { .midi_size = song->midi_size,
        .track_count = song->track_count,
        .division = song->division,
        .patch_count = song->patch_count };
    size_t const patch_bytes = (size_t)song->patch_count * sizeof(*song->patches);
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* part;

    head.midi = CoopLayout_Add(&layout, (size_t)song->midi_size);
    head.patches = CoopLayout_Add(&layout, patch_bytes);
    part = CoopParcel_New(&layout);
    CoopParcel_Write(part, at, &head, sizeof(head));
    CoopParcel_Write(part, head.midi, song->midi, (size_t)song->midi_size);
    if( patch_bytes > 0u )
        CoopParcel_Write(part, head.patches, song->patches, patch_bytes);
    return part;
}

static void*
copy_out(
    struct CoopParcel const* part,
    CoopOffset at,
    size_t bytes)
{
    void* const copy = RSCACHE_MALLOC(bytes > 0u ? bytes : 1u);

    assert(copy);
    memcpy(copy, COOP_PARCEL_READ_AT(part, at, char), bytes);
    return copy;
}

struct RSCache_MusicSong*
CoopSongUnpack_Open(struct CoopParcel const* part)
{
    struct CoopSongUnpackOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopSongUnpackOut);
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
CoopSongUnpack_Begin(struct CoopSealed* self)
{
    struct CoopSongUnpackIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSongUnpackIn);

    CoopSealed_Ask(self, CoopArchiveBytes_Key(in->table, in->song_id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
CoopSongUnpack_Step(struct CoopSealed* self)
{
    struct CoopSongUnpackState* const state = self->state;
    struct RSCache_MusicSong* song;

    if( self->answers[0].status != COOP_OK )
        return CoopSealed_Fail(self);
    if( !state->decode )
        state->decode = RSCache_MusicSongDecodeNew(CoopArchiveBytes_Data(self->answers[0].parcel),
            COOP_PARCEL_READ_ROOT(self->answers[0].parcel, struct CoopArchiveBytes)->size);
    if( !state->decode )
        return CoopSealed_Fail(self);
    if( !RSCache_MusicSongDecodeStep(state->decode, COOP_SONG_UNPACK_STEP_UNITS) )
        return TORIRS_STEP_MORE;
    song = RSCache_MusicSongDecodeTake(state->decode);
    if( !song )
        return CoopSealed_Fail(self);
    self->emit = new_part(song);
    RSCache_MusicSongFree(song);
    return TORIRS_STEP_DONE;
}

void
CoopSongUnpack_Free(void* state)
{
    RSCache_MusicSongDecodeFree(((struct CoopSongUnpackState*)state)->decode);
}
