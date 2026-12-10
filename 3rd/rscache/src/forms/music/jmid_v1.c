#include "jmid_parts.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <stdlib.h>

/*
 * jmid_v1: music tracks (index 6) and jingles (index 11), the layout every
 * dat2 cache this library reads uses today.
 *
 * The archive is column-packed MIDI (src/datatypes/music_song.h): the opcode
 * stream, then the delta stream, then the controller numbers, then one column
 * per field in the order jmid_v1_place_columns lists, and the header -- track
 * count (u8) and division (u16) -- in the last three bytes.
 *
 * What is v1's own is the header and the column order; the passes, the
 * re-emitter and the manifest are jmid_parts.c.
 */

/* The columns, in archive order, each as long as the count pass said. */
static bool
jmid_v1_place_columns(struct RSCache_MusicSongDecode* d)
{
    struct jmid_reader* reader = &d->reader;

#define JMID_V1_TAKE_COLUMN(name, length)                                                          \
    do                                                                                             \
    {                                                                                              \
        (name) = reader->pos;                                                                      \
        reader->pos += (length);                                                                   \
        if( reader->pos > reader->size )                                                           \
            return false;                                                                          \
    } while( 0 )

    JMID_V1_TAKE_COLUMN(d->cursor_switch, d->count_switch);
    JMID_V1_TAKE_COLUMN(d->cursor_poly_pressure, d->count_poly_pressure);
    JMID_V1_TAKE_COLUMN(d->cursor_channel_pressure, d->count_channel_pressure);
    JMID_V1_TAKE_COLUMN(d->cursor_bend_msb, d->count_pitch_bend);
    JMID_V1_TAKE_COLUMN(d->cursor_modwheel_msb, d->count_modwheel_msb);
    JMID_V1_TAKE_COLUMN(d->cursor_volume_msb, d->count_volume_msb);
    JMID_V1_TAKE_COLUMN(d->cursor_pan_msb, d->count_pan_msb);
    JMID_V1_TAKE_COLUMN(
        d->cursor_note, d->count_note_on + d->count_note_off + d->count_poly_pressure);
    JMID_V1_TAKE_COLUMN(d->cursor_note_on_velocity, d->count_note_on);
    JMID_V1_TAKE_COLUMN(d->cursor_other_controller, d->count_other_controller);
    JMID_V1_TAKE_COLUMN(d->cursor_note_off_velocity, d->count_note_off);
    JMID_V1_TAKE_COLUMN(d->cursor_modwheel_lsb, d->count_modwheel_lsb);
    JMID_V1_TAKE_COLUMN(d->cursor_volume_lsb, d->count_volume_lsb);
    JMID_V1_TAKE_COLUMN(d->cursor_pan_lsb, d->count_pan_lsb);
    JMID_V1_TAKE_COLUMN(d->cursor_program, d->count_program);
    JMID_V1_TAKE_COLUMN(d->cursor_bend_lsb, d->count_pitch_bend);
    JMID_V1_TAKE_COLUMN(d->cursor_nrpn_msb, d->count_nrpn_msb);
    JMID_V1_TAKE_COLUMN(d->cursor_nrpn_lsb, d->count_nrpn_lsb);
    JMID_V1_TAKE_COLUMN(d->cursor_rpn_msb, d->count_rpn_msb);
    JMID_V1_TAKE_COLUMN(d->cursor_rpn_lsb, d->count_rpn_lsb);
    JMID_V1_TAKE_COLUMN(d->cursor_tempo, d->count_tempo * 3);
#undef JMID_V1_TAKE_COLUMN
    return true;
}

struct RSCache_MusicSongDecode*
jmid_v1_decode_new(
    const char* data,
    int data_size)
{
    struct RSCache_MusicSongDecode* d;

    if( data_size < 4 )
        return NULL;
    assert(data);
    d = RSCACHE_CALLOC(1, sizeof(*d));
    assert(d);
    d->place_columns = jmid_v1_place_columns;
    d->reader.data = (const uint8_t*)data;
    d->reader.size = data_size;
    d->reader.overrun = false;

    /* The header is at the tail: track count then division. */
    d->reader.pos = data_size - 3;
    d->track_count = jmid_read_u8(&d->reader);
    d->division = jmid_read_u16(&d->reader);
    if( d->track_count <= 0 || d->track_count > 64 || d->reader.overrun )
    {
        RSCACHE_FREE(d);
        return NULL;
    }
    d->header_bytes = d->track_count * 10 + 14;

    d->reader.pos = 0;
    d->phase = JMID_PHASE_COUNT;
    d->track = 0;
    d->previous = -1;
    return d;
}

struct RSCache_MusicSong*
jmid_v1_decode(
    const char* data,
    int data_size)
{
    struct RSCache_MusicSongDecode* decode = jmid_v1_decode_new(data, data_size);
    struct RSCache_MusicSong* song;

    if( !decode )
        return NULL;
    while( !jmid_decode_step(decode, 1 << 30) )
        ;
    song = jmid_decode_take(decode);
    jmid_decode_free(decode);
    return song;
}

const struct RSCache_SongForm RSCACHE_JMID_V1 = {
    .name = "jmid_v1",
    .new_decode = jmid_v1_decode,
    .decode_new = jmid_v1_decode_new,
    .decode_step = jmid_decode_step,
    .decode_take = jmid_decode_take,
    .decode_free = jmid_decode_free,
    .free = jmid_song_free,
};
