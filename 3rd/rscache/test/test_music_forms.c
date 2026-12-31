/*
 * The music forms against the decoders they replaced.
 *
 * Music has no corpus on most machines (dat1 caches carry none, and the dat2
 * caches test_music.c opens are not always on disk), so the move of the song
 * and patch decoders into src/forms/music/ is checked against a REFERENCE
 * ORACLE: a verbatim copy of src/datatypes/music_song.c and music_patch.c as
 * they were before the move (commit d77a438d), compiled into this test with
 * their public names renamed to oracle_*. Old and new must agree on:
 *
 *   - test_music.c's own synthetic fixtures (NULL, short, the `i*37+11` noise),
 *   - a few thousand random byte blobs of assorted sizes (most rejected: the
 *     same accept/reject, and when accepted identical records),
 *   - a few thousand VALID column-packed songs from a small encoder below
 *     (jmid_encode), plus truncations and byte flips of them,
 *   - a few thousand structured patches (a well-formed front -- the three
 *     NUL-terminated count runs, envelope and ramp pair counts, the sample
 *     count run -- and a random tail long enough for the walk to finish),
 *     plus each one cut to exactly the bytes it consumed and one short,
 *
 * and the stepped song decode at several budgets must equal the one-call
 * decode. Every revision's music slots are checked against the design.
 *
 * Fixed seed: a failure reproduces; `test_music_forms N` runs N times as many.
 *
 * Under -fsanitize=undefined the ORACLE reports signed overflows and negative
 * left shifts (varint, tick, pitch bend, pan and pan-ramp arithmetic). Those
 * are the old decoders' own; the forms do the same arithmetic without the UB
 * (unsigned or multiply), and this test is what shows the values are equal.
 */

#include "rscache_test.h"

#include <rscache.h>
#include <rscache_revs.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ========================================================================== */
/* REFERENCE ORACLE -- verbatim copy of the pre-forms decoders (d77a438d).     */
/* Do not edit: it is the behaviour the forms must keep. Only the public names */
/* are renamed (below) so both can link into one program.                      */
/* ========================================================================== */

#define RSCache_MusicSongNewDecode oracle_song_new_decode
#define RSCache_MusicSongFree oracle_song_free
#define RSCache_MusicSongDecodeNew oracle_song_decode_new
#define RSCache_MusicSongDecodeStep oracle_song_decode_step
#define RSCache_MusicSongDecodeTake oracle_song_decode_take
#define RSCache_MusicSongDecodeFree oracle_song_decode_free
#define RSCache_MusicSongDecode oracle_song_decode
#define RSCache_MusicPatchNewDecode oracle_patch_new_decode
#define RSCache_MusicPatchFree oracle_patch_free

/* ---- src/datatypes/music_song.c @ d77a438d (includes removed) ---- */

/*
 * A two-pass port of the reference's Song constructor.
 *
 * Pass one walks the opcode stream counting events by kind, which is the only
 * way to know where each field's run starts. Pass two walks it again, pulling
 * one byte from each run as it re-emits a Standard MIDI File. The reference
 * computes the exact output size in pass one; this keeps that and treats a
 * write past it as a decode failure, because the alternative -- growing the
 * buffer -- would hide a counting mistake that is otherwise caught immediately.
 *
 * Event kinds, low nibble of the opcode byte:
 *
 *   0 note on        1 note off       2 controller     3 pitch bend
 *   4 channel aftertouch              5 poly aftertouch
 *   6 program change 7 end of track   23 (whole byte) set tempo
 *
 * The high nibble is a channel *delta*, XORed into the running channel. A
 * status byte is emitted only when the opcode byte differs from the previous
 * one -- that is MIDI running status, reconstructed rather than stored.
 */

#define MIDI_HEADER_MAGIC 1297377380 /* "MThd" */
#define MIDI_TRACK_MAGIC 1297379947  /* "MTrk" */

struct song_reader
{
    const uint8_t* data;
    int size;
    int pos;
    bool overrun;
};

static int
sr_u8(struct song_reader* r)
{
    if( r->pos < 0 || r->pos >= r->size )
    {
        r->overrun = true;
        return 0;
    }
    return r->data[r->pos++];
}

static int
sr_s8(struct song_reader* r)
{
    return (int8_t)sr_u8(r);
}

static int
sr_u16(struct song_reader* r)
{
    int high = sr_u8(r);
    return (high << 8) | sr_u8(r);
}

static int
sr_varint(struct song_reader* r)
{
    int value = 0;
    int byte = sr_s8(r);
    int guard = 0;

    while( byte < 0 )
    {
        value = (value | (byte & 127)) << 7;
        byte = sr_s8(r);
        if( r->overrun || ++guard > 5 )
            return value;
    }
    return value | byte;
}

/** Byte at an absolute offset, signed, with a bound check. */
static int
sr_at_s8(
    struct song_reader* r,
    int* cursor)
{
    if( *cursor < 0 || *cursor >= r->size )
    {
        r->overrun = true;
        return 0;
    }
    return (int8_t)r->data[(*cursor)++];
}

struct song_writer
{
    uint8_t* data;
    int size;
    int pos;
    bool overflow;
};

static void
sw_u8(
    struct song_writer* w,
    int value)
{
    if( w->pos < 0 || w->pos >= w->size )
    {
        w->overflow = true;
        return;
    }
    w->data[w->pos++] = (uint8_t)value;
}

static void
sw_u16(
    struct song_writer* w,
    int value)
{
    sw_u8(w, value >> 8);
    sw_u8(w, value);
}

static void
sw_u32(
    struct song_writer* w,
    int value)
{
    sw_u8(w, value >> 24);
    sw_u8(w, value >> 16);
    sw_u8(w, value >> 8);
    sw_u8(w, value);
}

static void
sw_varint(
    struct song_writer* w,
    int value)
{
    if( (value & ~0x7F) != 0 )
    {
        if( (value & ~0x3FFF) != 0 )
        {
            if( (value & ~0x1FFFFF) != 0 )
            {
                if( (value & ~0x0FFFFFFF) != 0 )
                    sw_u8(w, (int)((uint32_t)value >> 28) | 128);
                sw_u8(w, (int)((uint32_t)value >> 21) | 128);
            }
            sw_u8(w, (int)((uint32_t)value >> 14) | 128);
        }
        sw_u8(w, (int)((uint32_t)value >> 7) | 128);
    }
    sw_u8(w, value & 127);
}

/** Back-patch a track's length into the four bytes before its body. */
static void
sw_patch_length(
    struct song_writer* w,
    int length)
{
    int at = w->pos - length - 4;

    if( length < 0 || at < 0 || at + 4 > w->size )
    {
        w->overflow = true;
        return;
    }
    w->data[at] = (uint8_t)(length >> 24);
    w->data[at + 1] = (uint8_t)(length >> 16);
    w->data[at + 2] = (uint8_t)(length >> 8);
    w->data[at + 3] = (uint8_t)length;
}

/** Find (or append) the manifest entry for a banked program. */
static struct RSCache_MusicSongPatch*
song_patch_for(
    struct RSCache_MusicSong* song,
    int patch_id,
    int tick,
    int* capacity)
{
    struct RSCache_MusicSongPatch* grown;

    for( int i = 0; i < song->patch_count; i++ )
    {
        if( song->patches[i].patch_id == patch_id )
            return &song->patches[i];
    }
    if( song->patch_count >= *capacity )
    {
        int next = *capacity > 0 ? *capacity * 2 : 16;
        grown = RSCACHE_REALLOC(song->patches, (size_t)next * sizeof(*song->patches));
        if( !grown )
            return NULL;
        song->patches = grown;
        *capacity = next;
    }
    grown = &song->patches[song->patch_count++];
    memset(grown, 0, sizeof(*grown));
    grown->patch_id = patch_id;
    grown->first_tick = tick;
    return grown;
}

void
RSCache_MusicSongFree(struct RSCache_MusicSong* song)
{
    if( !song )
        return;
    RSCACHE_FREE(song->midi);
    RSCACHE_FREE(song->patches);
    RSCACHE_FREE(song);
}

/*
 * The decode in steps (RSCache_MusicSongDecodeNew). What the reference's
 * constructor keeps in locals across its passes is kept here, and a step does
 * a bounded number of UNITS -- one opcode counted, one delta skipped, one
 * controller counted, one event re-emitted -- so a large track (a few
 * milliseconds in one piece, natively) is spread over a background job's
 * slices. The passes, their order and every byte written are the one-call
 * decode's: that decode is these steps with an unbounded budget.
 */
enum song_phase
{
    SONG_PHASE_COUNT = 0,   /* pass one: count events by kind */
    SONG_PHASE_DELTAS,      /* skip the delta stream */
    SONG_PHASE_CONTROLLERS, /* count controller numbers */
    SONG_PHASE_EMIT,        /* pass two: re-emit as a Standard MIDI File */
    SONG_PHASE_DONE,
    SONG_PHASE_FAILED,
};

struct RSCache_MusicSongDecode
{
    enum song_phase phase;
    struct song_reader reader; /* borrows the caller's bytes */
    struct song_writer writer;
    struct RSCache_MusicSong* song;
    int patch_capacity;

    int track_count;
    int division;
    int header_bytes;

    int count_tempo;
    int count_controller;
    int count_note_on;
    int count_note_off;
    int count_pitch_bend;
    int count_channel_pressure;
    int count_poly_pressure;
    int count_program;

    int count_modwheel_msb;
    int count_modwheel_lsb;
    int count_volume_msb;
    int count_volume_lsb;
    int count_pan_msb;
    int count_pan_lsb;
    int count_nrpn_msb;
    int count_nrpn_lsb;
    int count_rpn_msb;
    int count_rpn_lsb;
    int count_switch;
    int count_other_controller;

    int total_bytes;
    int delta_stream;
    int delta_count;
    int controller_stream;

    int opcode_cursor;
    int cursor_switch;
    int cursor_poly_pressure;
    int cursor_channel_pressure;
    int cursor_bend_msb;
    int cursor_modwheel_msb;
    int cursor_volume_msb;
    int cursor_pan_msb;
    int cursor_note;
    int cursor_note_on_velocity;
    int cursor_other_controller;
    int cursor_note_off_velocity;
    int cursor_modwheel_lsb;
    int cursor_volume_lsb;
    int cursor_pan_lsb;
    int cursor_program;
    int cursor_bend_lsb;
    int cursor_nrpn_msb;
    int cursor_nrpn_lsb;
    int cursor_rpn_msb;
    int cursor_rpn_lsb;
    int cursor_tempo;

    int channel;
    int running_note;
    int running_note_on_velocity;
    int running_note_off_velocity;
    int running_bend;
    int running_channel_pressure;
    int running_poly_pressure;
    int running_controller;
    int controller_value[128];
    int channel_bank[16];
    int channel_patch[16];

    /* Where the walk is: the track, the previous opcode, the index into the
     * delta or controller stream, the controller being accumulated, and (pass
     * two) whether a track's header is out, where its body starts, its tick. */
    int track;
    int previous;
    int index;
    int controller;
    bool in_track;
    int body_start;
    int tick;
};

void
RSCache_MusicSongDecodeFree(struct RSCache_MusicSongDecode* decode)
{
    if( !decode )
        return;
    RSCache_MusicSongFree(decode->song);
    RSCACHE_FREE(decode);
}

struct RSCache_MusicSongDecode*
RSCache_MusicSongDecodeNew(
    const char* data,
    int data_size)
{
    struct RSCache_MusicSongDecode* d;

    if( data_size < 4 )
        return NULL;
    assert(data);
    d = RSCACHE_CALLOC(1, sizeof(*d));
    if( !d )
        return NULL;
    d->reader.data = (const uint8_t*)data;
    d->reader.size = data_size;
    d->reader.overrun = false;

    /* The header is at the tail: track count then division. */
    d->reader.pos = data_size - 3;
    d->track_count = sr_u8(&d->reader);
    d->division = sr_u16(&d->reader);
    if( d->track_count <= 0 || d->track_count > 64 || d->reader.overrun )
    {
        RSCACHE_FREE(d);
        return NULL;
    }
    d->header_bytes = d->track_count * 10 + 14;

    d->reader.pos = 0;
    d->phase = SONG_PHASE_COUNT;
    d->track = 0;
    d->previous = -1;
    return d;
}

static void
song_fail(struct RSCache_MusicSongDecode* d)
{
    d->phase = SONG_PHASE_FAILED;
}

/* Pass one, one opcode. */
static void
song_count_one(struct RSCache_MusicSongDecode* d)
{
    struct song_reader* reader = &d->reader;
    int opcode = sr_u8(reader);
    int kind;

    if( reader->overrun )
    {
        song_fail(d);
        return;
    }
    if( d->previous != opcode )
        d->header_bytes++;
    kind = opcode & 15;
    d->previous = kind;
    if( opcode == 7 )
    {
        d->track++;
        d->previous = -1;
        if( d->track < d->track_count )
            return;

        d->total_bytes = d->count_tempo * 5 + d->header_bytes;
        d->total_bytes = (d->count_note_on + d->count_note_off + d->count_controller +
                          d->count_pitch_bend + d->count_poly_pressure) *
                             2 +
                         d->total_bytes;
        d->total_bytes = d->count_channel_pressure + d->count_program + d->total_bytes;
        d->delta_stream = reader->pos;
        d->delta_count = d->track_count + d->count_tempo + d->count_controller +
                         d->count_note_on + d->count_note_off + d->count_pitch_bend +
                         d->count_channel_pressure + d->count_poly_pressure + d->count_program;
        d->index = 0;
        d->phase = SONG_PHASE_DELTAS;
        return;
    }
    if( opcode == 23 )
        d->count_tempo++;
    else if( kind == 0 )
        d->count_note_on++;
    else if( kind == 1 )
        d->count_note_off++;
    else if( kind == 2 )
        d->count_controller++;
    else if( kind == 3 )
        d->count_pitch_bend++;
    else if( kind == 4 )
        d->count_channel_pressure++;
    else if( kind == 5 )
        d->count_poly_pressure++;
    else if( kind == 6 )
        d->count_program++;
    else
        song_fail(d);
}

/* The delta stream, one varint (or, past its end, the move to the
 * controller count). */
static void
song_delta_one(struct RSCache_MusicSongDecode* d)
{
    if( d->index < d->delta_count )
    {
        sr_varint(&d->reader);
        d->index++;
        return;
    }
    if( d->reader.overrun )
    {
        song_fail(d);
        return;
    }
    d->total_bytes = d->reader.pos - d->delta_stream + d->total_bytes;
    d->controller_stream = d->reader.pos;
    d->index = 0;
    d->controller = 0;
    d->phase = SONG_PHASE_CONTROLLERS;
}

/* Place the value runs, size and start the output: the step between the
 * passes, all of it bounded by the run count. False: malformed. */
static bool
song_place_runs(struct RSCache_MusicSongDecode* d)
{
    struct song_reader* reader = &d->reader;
    struct song_writer* writer = &d->writer;
    struct RSCache_MusicSong* song;

#define TAKE_RUN(name, length)                                                                     \
    do                                                                                             \
    {                                                                                              \
        (name) = reader->pos;                                                                      \
        reader->pos += (length);                                                                   \
        if( reader->pos > reader->size )                                                           \
            return false;                                                                          \
    } while( 0 )

    TAKE_RUN(d->cursor_switch, d->count_switch);
    TAKE_RUN(d->cursor_poly_pressure, d->count_poly_pressure);
    TAKE_RUN(d->cursor_channel_pressure, d->count_channel_pressure);
    TAKE_RUN(d->cursor_bend_msb, d->count_pitch_bend);
    TAKE_RUN(d->cursor_modwheel_msb, d->count_modwheel_msb);
    TAKE_RUN(d->cursor_volume_msb, d->count_volume_msb);
    TAKE_RUN(d->cursor_pan_msb, d->count_pan_msb);
    TAKE_RUN(d->cursor_note, d->count_note_on + d->count_note_off + d->count_poly_pressure);
    TAKE_RUN(d->cursor_note_on_velocity, d->count_note_on);
    TAKE_RUN(d->cursor_other_controller, d->count_other_controller);
    TAKE_RUN(d->cursor_note_off_velocity, d->count_note_off);
    TAKE_RUN(d->cursor_modwheel_lsb, d->count_modwheel_lsb);
    TAKE_RUN(d->cursor_volume_lsb, d->count_volume_lsb);
    TAKE_RUN(d->cursor_pan_lsb, d->count_pan_lsb);
    TAKE_RUN(d->cursor_program, d->count_program);
    TAKE_RUN(d->cursor_bend_lsb, d->count_pitch_bend);
    TAKE_RUN(d->cursor_nrpn_msb, d->count_nrpn_msb);
    TAKE_RUN(d->cursor_nrpn_lsb, d->count_nrpn_lsb);
    TAKE_RUN(d->cursor_rpn_msb, d->count_rpn_msb);
    TAKE_RUN(d->cursor_rpn_lsb, d->count_rpn_lsb);
    TAKE_RUN(d->cursor_tempo, d->count_tempo * 3);
#undef TAKE_RUN

    if( d->total_bytes <= 0 || d->total_bytes > (1 << 26) )
        return false;

    song = RSCACHE_CALLOC(1, sizeof(*song));
    if( !song )
        return false;
    song->track_count = d->track_count;
    song->division = d->division;
    song->midi = RSCACHE_CALLOC((size_t)d->total_bytes, 1);
    if( !song->midi )
    {
        RSCACHE_FREE(song);
        return false;
    }
    song->midi_size = d->total_bytes;
    d->song = song;

    writer->data = song->midi;
    writer->size = d->total_bytes;
    writer->pos = 0;
    writer->overflow = false;

    sw_u32(writer, MIDI_HEADER_MAGIC);
    sw_u32(writer, 6);
    sw_u16(writer, d->track_count > 1 ? 1 : 0);
    sw_u16(writer, d->track_count);
    sw_u16(writer, d->division);

    reader->pos = d->delta_stream;
    memset(d->controller_value, 0, sizeof(d->controller_value));
    memset(d->channel_bank, 0, sizeof(d->channel_bank));
    memset(d->channel_patch, 0, sizeof(d->channel_patch));
    /* MIDI channel 10 is percussion and starts in bank 1 (patch id 128). */
    d->channel_bank[9] = 128;
    d->channel_patch[9] = 128;
    d->track = 0;
    d->in_track = false;
    return true;
}

/* The controller numbers, one (or, past their end, placing the runs). */
static void
song_controller_one(struct RSCache_MusicSongDecode* d)
{
    if( d->index < d->count_controller )
    {
        int controller = (d->controller + sr_u8(&d->reader)) & 127;

        /* Controller numbers are delta-coded and decide which value run each
         * event draws from, so they have to be counted before the runs can
         * be placed. */
        d->controller = controller;
        d->index++;
        if( controller == 0 || controller == 32 )
            d->count_program++;
        else if( controller == 1 )
            d->count_modwheel_msb++;
        else if( controller == 33 )
            d->count_modwheel_lsb++;
        else if( controller == 7 )
            d->count_volume_msb++;
        else if( controller == 39 )
            d->count_volume_lsb++;
        else if( controller == 10 )
            d->count_pan_msb++;
        else if( controller == 42 )
            d->count_pan_lsb++;
        else if( controller == 99 )
            d->count_nrpn_msb++;
        else if( controller == 98 )
            d->count_nrpn_lsb++;
        else if( controller == 101 )
            d->count_rpn_msb++;
        else if( controller == 100 )
            d->count_rpn_lsb++;
        else if( controller == 64 || controller == 65 || controller == 120 || controller == 121 ||
                 controller == 123 )
            d->count_switch++;
        else
            d->count_other_controller++;
        return;
    }
    if( d->reader.overrun || !song_place_runs(d) )
    {
        song_fail(d);
        return;
    }
    d->phase = SONG_PHASE_EMIT;
}

/* The end of pass two: every track written, and exactly the bytes counted
 * (the reference sizes the output exactly; a short write means a miscount). */
static void
song_finish(struct RSCache_MusicSongDecode* d)
{
    if( d->reader.overrun || d->writer.overflow || d->writer.pos != d->total_bytes )
    {
        song_fail(d);
        return;
    }
    d->phase = SONG_PHASE_DONE;
}

/* Pass two, one event (after a track's header when one starts). */
static void
song_emit_one(struct RSCache_MusicSongDecode* d)
{
    struct song_reader* reader = &d->reader;
    struct song_writer* writer = &d->writer;
    struct RSCache_MusicSong* song = d->song;
    int delta;
    int opcode;
    bool status_changed;
    int kind;

    if( !d->in_track )
    {
        sw_u32(writer, MIDI_TRACK_MAGIC);
        writer->pos += 4; /* length, back-patched at end of track */
        if( writer->pos > writer->size )
        {
            writer->overflow = true;
            song_fail(d);
            return;
        }
        d->body_start = writer->pos;
        d->tick = d->body_start;
        d->previous = -1;
        d->in_track = true;
    }

    delta = sr_varint(reader);
    sw_varint(writer, delta);
    d->tick += delta;
    if( d->opcode_cursor < 0 || d->opcode_cursor >= reader->size )
    {
        song_fail(d);
        return;
    }
    opcode = reader->data[d->opcode_cursor++] & 255;
    status_changed = d->previous != opcode;
    kind = opcode & 15;
    d->previous = kind;

    if( opcode == 7 )
    {
        if( status_changed )
            sw_u8(writer, 255);
        sw_u8(writer, 47);
        sw_u8(writer, 0);
        sw_patch_length(writer, writer->pos - d->body_start);
        if( reader->overrun || writer->overflow )
        {
            song_fail(d);
            return;
        }
        d->in_track = false;
        d->track++;
        if( d->track >= d->track_count )
            song_finish(d);
        return;
    }
    if( opcode == 23 )
    {
        if( status_changed )
            sw_u8(writer, 255);
        sw_u8(writer, 81);
        sw_u8(writer, 3);
        sw_u8(writer, sr_at_s8(reader, &d->cursor_tempo));
        sw_u8(writer, sr_at_s8(reader, &d->cursor_tempo));
        sw_u8(writer, sr_at_s8(reader, &d->cursor_tempo));
    }
    else
    {
        d->channel ^= opcode >> 4;
        d->channel &= 15;
        if( kind == 0 )
        {
            int note;
            int velocity;
            if( status_changed )
                sw_u8(writer, d->channel + 144);
            d->running_note += sr_at_s8(reader, &d->cursor_note);
            d->running_note_on_velocity += sr_at_s8(reader, &d->cursor_note_on_velocity);
            note = d->running_note & 127;
            velocity = d->running_note_on_velocity & 127;
            sw_u8(writer, note);
            sw_u8(writer, velocity);
            if( velocity > 0 )
            {
                struct RSCache_MusicSongPatch* entry = song_patch_for(
                    song, d->channel_patch[d->channel], d->tick, &d->patch_capacity);
                if( !entry )
                {
                    song_fail(d);
                    return;
                }
                entry->notes[note >> 3] |= (uint8_t)(1u << (note & 7));
            }
        }
        else if( kind == 1 )
        {
            if( status_changed )
                sw_u8(writer, d->channel + 128);
            d->running_note += sr_at_s8(reader, &d->cursor_note);
            d->running_note_off_velocity += sr_at_s8(reader, &d->cursor_note_off_velocity);
            sw_u8(writer, d->running_note & 127);
            sw_u8(writer, d->running_note_off_velocity & 127);
        }
        else if( kind == 2 )
        {
            int value;
            int accumulated;
            int masked;
            int rc;

            if( status_changed )
                sw_u8(writer, d->channel + 176);
            d->running_controller =
                (d->running_controller + sr_at_s8(reader, &d->controller_stream)) & 127;
            rc = d->running_controller;
            sw_u8(writer, rc);
            if( rc == 0 || rc == 32 )
                value = sr_at_s8(reader, &d->cursor_program);
            else if( rc == 1 )
                value = sr_at_s8(reader, &d->cursor_modwheel_msb);
            else if( rc == 33 )
                value = sr_at_s8(reader, &d->cursor_modwheel_lsb);
            else if( rc == 7 )
                value = sr_at_s8(reader, &d->cursor_volume_msb);
            else if( rc == 39 )
                value = sr_at_s8(reader, &d->cursor_volume_lsb);
            else if( rc == 10 )
                value = sr_at_s8(reader, &d->cursor_pan_msb);
            else if( rc == 42 )
                value = sr_at_s8(reader, &d->cursor_pan_lsb);
            else if( rc == 99 )
                value = sr_at_s8(reader, &d->cursor_nrpn_msb);
            else if( rc == 98 )
                value = sr_at_s8(reader, &d->cursor_nrpn_lsb);
            else if( rc == 101 )
                value = sr_at_s8(reader, &d->cursor_rpn_msb);
            else if( rc == 100 )
                value = sr_at_s8(reader, &d->cursor_rpn_lsb);
            else if( rc == 64 || rc == 65 || rc == 120 || rc == 121 || rc == 123 )
                value = sr_at_s8(reader, &d->cursor_switch);
            else
                value = sr_at_s8(reader, &d->cursor_other_controller);

            accumulated = d->controller_value[rc] + value;
            d->controller_value[rc] = accumulated;
            masked = accumulated & 127;
            sw_u8(writer, masked);
            if( rc == 0 )
                d->channel_bank[d->channel] =
                    (masked << 14) + (d->channel_bank[d->channel] & ~2080768);
            if( rc == 32 )
                d->channel_bank[d->channel] = (masked << 7) + (d->channel_bank[d->channel] & ~16256);
        }
        else if( kind == 3 )
        {
            int low;
            if( status_changed )
                sw_u8(writer, d->channel + 224);
            low = d->running_bend + sr_at_s8(reader, &d->cursor_bend_lsb);
            d->running_bend = low + (sr_at_s8(reader, &d->cursor_bend_msb) << 7);
            sw_u8(writer, d->running_bend & 127);
            sw_u8(writer, (d->running_bend >> 7) & 127);
        }
        else if( kind == 4 )
        {
            if( status_changed )
                sw_u8(writer, d->channel + 208);
            d->running_channel_pressure += sr_at_s8(reader, &d->cursor_channel_pressure);
            sw_u8(writer, d->running_channel_pressure & 127);
        }
        else if( kind == 5 )
        {
            if( status_changed )
                sw_u8(writer, d->channel + 160);
            d->running_note += sr_at_s8(reader, &d->cursor_note);
            d->running_poly_pressure += sr_at_s8(reader, &d->cursor_poly_pressure);
            sw_u8(writer, d->running_note & 127);
            sw_u8(writer, d->running_poly_pressure & 127);
        }
        else if( kind == 6 )
        {
            int program;
            if( status_changed )
                sw_u8(writer, d->channel + 192);
            program = sr_at_s8(reader, &d->cursor_program);
            d->channel_patch[d->channel] = d->channel_bank[d->channel] + program;
            sw_u8(writer, program);
        }
        else
        {
            song_fail(d);
            return;
        }
    }
    if( reader->overrun || writer->overflow )
        song_fail(d);
}

bool
RSCache_MusicSongDecodeStep(
    struct RSCache_MusicSongDecode* decode,
    int unit_budget)
{
    assert(decode);
    assert(unit_budget > 0);
    for( int units = 0; units < unit_budget; units++ )
    {
        if( decode->phase == SONG_PHASE_COUNT )
            song_count_one(decode);
        else if( decode->phase == SONG_PHASE_DELTAS )
            song_delta_one(decode);
        else if( decode->phase == SONG_PHASE_CONTROLLERS )
            song_controller_one(decode);
        else if( decode->phase == SONG_PHASE_EMIT )
            song_emit_one(decode);
        else
            break;
    }
    return decode->phase == SONG_PHASE_DONE || decode->phase == SONG_PHASE_FAILED;
}

struct RSCache_MusicSong*
RSCache_MusicSongDecodeTake(struct RSCache_MusicSongDecode* decode)
{
    struct RSCache_MusicSong* song;

    assert(decode);
    assert(decode->phase == SONG_PHASE_DONE || decode->phase == SONG_PHASE_FAILED);
    if( decode->phase != SONG_PHASE_DONE )
        return NULL;
    song = decode->song;
    decode->song = NULL;
    return song;
}

struct RSCache_MusicSong*
RSCache_MusicSongNewDecode(
    const char* data,
    int data_size)
{
    struct RSCache_MusicSongDecode* decode = RSCache_MusicSongDecodeNew(data, data_size);
    struct RSCache_MusicSong* song;

    if( !decode )
        return NULL;
    while( !RSCache_MusicSongDecodeStep(decode, 1 << 30) )
        ;
    song = RSCache_MusicSongDecodeTake(decode);
    RSCache_MusicSongDecodeFree(decode);
    return song;
}

/* ---- src/datatypes/music_patch.c @ d77a438d (includes removed) ---- */

/*
 * A direct port of the reference's MusicPatch constructor.
 *
 * Kept in the reference's order and with its variable roles intact, because the
 * format is not self-describing: every read depends on where the last one left
 * the cursor, and there is no field the decoder could re-sync on. Reordering
 * "for clarity" is how a patch ends up plausible and wrong.
 */

struct patch_reader
{
    const uint8_t* data;
    int size;
    int pos;
    bool overrun;
};

static int
pr_u8(struct patch_reader* r)
{
    if( r->pos < 0 || r->pos >= r->size )
    {
        r->overrun = true;
        return 0;
    }
    return r->data[r->pos++];
}

static int
pr_s8(struct patch_reader* r)
{
    return (int8_t)pr_u8(r);
}

/** MIDI-style variable-length quantity (reference Buffer.readVarInt). */
static int
pr_varint(struct patch_reader* r)
{
    int value = 0;
    int byte = pr_s8(r);

    while( byte < 0 )
    {
        value = (value | (byte & 127)) << 7;
        byte = pr_s8(r);
        if( r->overrun )
            return 0;
    }
    return value | byte;
}

/** Length of the NUL-terminated run at the cursor, without consuming it. */
static int
pr_run_length(struct patch_reader* r)
{
    int length = 0;

    while( r->pos + length < r->size && r->data[r->pos + length] != 0 )
        length++;
    if( r->pos + length >= r->size )
    {
        r->overrun = true;
        return 0;
    }
    return length;
}

void
RSCache_MusicPatchFree(struct RSCache_MusicPatch* patch)
{
    if( !patch )
        return;
    for( int i = 0; i < patch->envelope_count; i++ )
    {
        RSCACHE_FREE(patch->envelopes[i].amplitude);
        RSCACHE_FREE(patch->envelopes[i].release);
    }
    RSCACHE_FREE(patch->envelopes);
    RSCACHE_FREE(patch);
}

/**
 * Apply one of the two trailing ramps.
 *
 * The ramp is a list of (note, value) breakpoints; between breakpoints the
 * value is interpolated with the reference's exact integer stepping, which
 * rounds toward zero and biases by half a step. `scale_volume` picks between
 * the two consumers: volume multiplies by value/64, pan adds 2*value and
 * clamps to 0..128.
 */
static void
apply_ramp(
    const uint8_t* ramp,
    int ramp_len,
    void* target,
    bool scale_volume)
{
    int8_t* volume = (int8_t*)target;
    uint8_t* pan = (uint8_t*)target;
    int from;
    int value;

    if( ramp_len < 2 )
        return;
    assert(ramp);
    from = ramp[0];
    value = scale_volume ? (int8_t)ramp[1] : (int8_t)ramp[1] * 2; /* a negative << 1 is undefined */
    if( from > 128 )
        from = 128;

    for( int note = 0; note < from; note++ )
    {
        if( scale_volume )
            volume[note] = (int8_t)((volume[note] * value + 32) >> 6);
        else
        {
            int updated = pan[note] + value;
            pan[note] = (uint8_t)(updated < 0 ? 0 : updated > 128 ? 128 : updated);
        }
    }

    for( int i = 2; i + 1 < ramp_len; i += 2 )
    {
        int to = ramp[i];
        int to_value = scale_volume ? (int8_t)ramp[i + 1] : ((int8_t)ramp[i + 1]) << 1;
        int span = to - from;
        int accumulator;

        if( to > 128 )
            to = 128;
        span = to - from;
        if( span <= 0 )
        {
            from = to;
            value = to_value;
            continue;
        }
        accumulator = span / 2 + span * value;
        for( int note = from; note < to; note++ )
        {
            int sign = (int)((uint32_t)accumulator >> 31);
            int stepped = (accumulator + sign) / span - sign;
            if( scale_volume )
            {
                volume[note] = (int8_t)((volume[note] * stepped + 32) >> 6);
            }
            else
            {
                int updated = pan[note] + stepped;
                pan[note] = (uint8_t)(updated < 0 ? 0 : updated > 128 ? 128 : updated);
            }
            accumulator += to_value - value;
        }
        from = to;
        value = to_value;
    }

    for( int note = from; note < 128; note++ )
    {
        if( scale_volume )
            volume[note] = (int8_t)((volume[note] * value + 32) >> 6);
        else
        {
            int updated = pan[note] + value;
            pan[note] = (uint8_t)(updated < 0 ? 0 : updated > 128 ? 128 : updated);
        }
    }
}

struct RSCache_MusicPatch*
RSCache_MusicPatchNewDecode(
    const char* data,
    int data_size)
{
    struct RSCache_MusicPatch* patch;
    struct patch_reader reader;
    int8_t* group_counts = NULL;
    int8_t* pan_counts = NULL;
    int8_t* envelope_counts = NULL;
    int8_t* sample_counts = NULL;
    uint8_t* envelope_tree = NULL;
    uint8_t* volume_ramp = NULL;
    uint8_t* pan_ramp = NULL;
    int group_count_len = 0;
    int pan_count_len = 0;
    int envelope_count_len = 0;
    int sample_count_len = 0;
    int group_values;
    int pan_values;
    int envelope_set_count = 0;
    int volume_ramp_len = 0;
    int pan_ramp_len = 0;

    if( data_size <= 0 )
        return NULL;
    assert(data);
    patch = RSCACHE_CALLOC(1, sizeof(*patch));
    if( !patch )
        return NULL;
    for( int i = 0; i < 128; i++ )
    {
        patch->envelope_index[i] = -1;
        patch->note_group[i] = -1;
    }

    reader.data = (const uint8_t*)data;
    reader.size = data_size;
    reader.pos = 0;
    reader.overrun = false;

    /* Three (counts, values) stream pairs. The counts are NUL-terminated and
     * read here; the values are the same length and are indexed in place. */
    group_count_len = pr_run_length(&reader);
    if( reader.overrun )
        goto fail;
    group_counts = RSCACHE_MALLOC((size_t)(group_count_len + 1));
    if( !group_counts )
        goto fail;
    for( int i = 0; i < group_count_len; i++ )
        group_counts[i] = (int8_t)pr_s8(&reader);
    reader.pos++;
    group_count_len++;
    group_values = reader.pos;
    reader.pos += group_count_len;

    pan_count_len = pr_run_length(&reader);
    if( reader.overrun )
        goto fail;
    pan_counts = RSCACHE_MALLOC((size_t)(pan_count_len + 1));
    if( !pan_counts )
        goto fail;
    for( int i = 0; i < pan_count_len; i++ )
        pan_counts[i] = (int8_t)pr_s8(&reader);
    reader.pos++;
    pan_count_len++;
    pan_values = reader.pos;
    reader.pos += pan_count_len;

    envelope_count_len = pr_run_length(&reader);
    if( reader.overrun )
        goto fail;
    envelope_counts = RSCACHE_MALLOC((size_t)(envelope_count_len + 1));
    if( !envelope_counts )
        goto fail;
    for( int i = 0; i < envelope_count_len; i++ )
        envelope_counts[i] = (int8_t)pr_s8(&reader);
    reader.pos++;
    envelope_count_len++;

    /*
     * The envelope tree: for each run, which distinct envelope set it uses.
     * Coded as "0 = a new set, otherwise the index of a previous one, biased
     * past the current". Run 0 is implicit and run 1 always uses set 1, which
     * is why the walk starts at 2 with `last = 1` and `count = 2`.
     */
    envelope_tree = RSCACHE_CALLOC((size_t)(envelope_count_len > 0 ? envelope_count_len : 1), 1);
    if( !envelope_tree )
        goto fail;
    if( envelope_count_len > 1 )
    {
        int last = 1;
        envelope_tree[1] = 1;
        envelope_set_count = 2;
        for( int i = 2; i < envelope_count_len; i++ )
        {
            int coded = pr_u8(&reader);
            if( coded == 0 )
            {
                last = envelope_set_count++;
            }
            else
            {
                if( coded <= last )
                    coded--;
                last = coded;
            }
            envelope_tree[i] = (uint8_t)last;
        }
    }
    else
    {
        envelope_set_count = envelope_count_len;
    }
    if( reader.overrun || envelope_set_count < 0 )
        goto fail;

    patch->envelope_count = envelope_set_count;
    if( envelope_set_count > 0 )
    {
        patch->envelopes =
            RSCACHE_CALLOC((size_t)envelope_set_count, sizeof(struct RSCache_MusicPatchEnvelope));
        if( !patch->envelopes )
            goto fail;
    }
    for( int i = 0; i < envelope_set_count; i++ )
    {
        struct RSCache_MusicPatchEnvelope* envelope = &patch->envelopes[i];
        int amplitude_pairs = pr_u8(&reader);
        int release_pairs;

        if( amplitude_pairs > 0 )
        {
            envelope->amplitude_len = amplitude_pairs * 2;
            envelope->amplitude = RSCACHE_CALLOC((size_t)envelope->amplitude_len, 1);
            if( !envelope->amplitude )
                goto fail;
        }
        release_pairs = pr_u8(&reader);
        if( release_pairs > 0 )
        {
            envelope->release_len = release_pairs * 2 + 2;
            envelope->release = RSCACHE_CALLOC((size_t)envelope->release_len, 1);
            if( !envelope->release )
                goto fail;
            envelope->release[1] = 64;
        }
    }
    if( reader.overrun )
        goto fail;

    volume_ramp_len = pr_u8(&reader) * 2;
    if( volume_ramp_len > 0 )
    {
        volume_ramp = RSCACHE_CALLOC((size_t)volume_ramp_len, 1);
        if( !volume_ramp )
            goto fail;
    }
    pan_ramp_len = pr_u8(&reader) * 2;
    if( pan_ramp_len > 0 )
    {
        pan_ramp = RSCACHE_CALLOC((size_t)pan_ramp_len, 1);
        if( !pan_ramp )
            goto fail;
    }

    sample_count_len = pr_run_length(&reader);
    if( reader.overrun )
        goto fail;
    sample_counts = RSCACHE_MALLOC((size_t)(sample_count_len + 1));
    if( !sample_counts )
        goto fail;
    for( int i = 0; i < sample_count_len; i++ )
        sample_counts[i] = (int8_t)pr_s8(&reader);
    reader.pos++;
    sample_count_len++;

    /* Pitch offsets: the low byte and the high byte are two independent delta
     * runs over all 128 notes. */
    {
        int accumulator = 0;
        for( int note = 0; note < 128; note++ )
        {
            accumulator += pr_u8(&reader);
            patch->pitch_offset[note] = (int16_t)accumulator;
        }
        accumulator = 0;
        for( int note = 0; note < 128; note++ )
        {
            accumulator += pr_u8(&reader);
            patch->pitch_offset[note] = (int16_t)(patch->pitch_offset[note] + (accumulator << 8));
        }
    }

    /* Sample references, run-length coded by `sample_counts`. */
    {
        int run = 0;
        int cursor = 0;
        int reference = 0;
        for( int note = 0; note < 128; note++ )
        {
            if( run == 0 )
            {
                run = cursor < sample_count_len - 1 ? sample_counts[cursor++] : -1;
                reference = pr_varint(&reader);
            }
            patch->pitch_offset[note] =
                (int16_t)(patch->pitch_offset[note] + (((reference - 1) & 2) << 14));
            patch->sample_ref[note] = reference;
            run--;
        }
    }

    /* Exclusive groups, run-length coded by `group_counts`, values inline. */
    {
        int run = 0;
        int cursor = 0;
        int value = 0;
        for( int note = 0; note < 128; note++ )
        {
            if( patch->sample_ref[note] == 0 )
                continue;
            if( run == 0 )
            {
                run = cursor < group_count_len - 1 ? group_counts[cursor++] : -1;
                if( group_values >= reader.size )
                    goto fail;
                value = (int8_t)reader.data[group_values++] - 1;
            }
            patch->note_group[note] = (int8_t)value;
            run--;
        }
    }

    /* Pan, run-length coded by `pan_counts`, values inline. */
    {
        int run = 0;
        int cursor = 0;
        int value = 0;
        for( int note = 0; note < 128; note++ )
        {
            if( patch->sample_ref[note] == 0 )
                continue;
            if( run == 0 )
            {
                run = cursor < pan_count_len - 1 ? pan_counts[cursor++] : -1;
                if( pan_values >= reader.size )
                    goto fail;
                value = ((int8_t)reader.data[pan_values++] + 16) << 2;
            }
            patch->pan[note] = (uint8_t)value;
            run--;
        }
    }

    /* Envelope assignment, run-length coded by `envelope_counts` through the
     * tree built above. */
    {
        int run = 0;
        int cursor = 0;
        int selected = -1;
        for( int note = 0; note < 128; note++ )
        {
            if( patch->sample_ref[note] == 0 )
                continue;
            if( run == 0 )
            {
                int tree_index = cursor < envelope_count_len ? envelope_tree[cursor] : 0;
                selected = tree_index < envelope_set_count ? tree_index : -1;
                run = cursor < envelope_count_len - 1 ? envelope_counts[cursor++] : -1;
            }
            patch->envelope_index[note] = selected;
            run--;
        }
    }

    /* Volume, run-length coded by `sample_counts` again with its own cursor. */
    {
        int run = 0;
        int cursor = 0;
        int value = 0;
        for( int note = 0; note < 128; note++ )
        {
            if( run == 0 )
            {
                run = cursor < sample_count_len - 1 ? sample_counts[cursor++] : -1;
                if( patch->sample_ref[note] > 0 )
                    value = pr_u8(&reader) + 1;
            }
            patch->volume[note] = (int8_t)value;
            run--;
        }
    }

    patch->volume_scale = pr_u8(&reader) + 1;
    if( reader.overrun )
        goto fail;

    /* Envelope levels, then ramp levels, then envelope times. The split is the
     * reference's: all levels first, all times after, each delta+1 coded. */
    for( int i = 0; i < envelope_set_count; i++ )
    {
        struct RSCache_MusicPatchEnvelope* envelope = &patch->envelopes[i];
        if( envelope->amplitude )
        {
            for( int j = 1; j < envelope->amplitude_len; j += 2 )
                envelope->amplitude[j] = (uint8_t)pr_s8(&reader);
        }
        if( envelope->release )
        {
            for( int j = 3; j < envelope->release_len - 2; j += 2 )
                envelope->release[j] = (uint8_t)pr_s8(&reader);
        }
    }
    if( volume_ramp )
    {
        for( int j = 1; j < volume_ramp_len; j += 2 )
            volume_ramp[j] = (uint8_t)pr_s8(&reader);
    }
    if( pan_ramp )
    {
        for( int j = 1; j < pan_ramp_len; j += 2 )
            pan_ramp[j] = (uint8_t)pr_s8(&reader);
    }

    for( int i = 0; i < envelope_set_count; i++ )
    {
        struct RSCache_MusicPatchEnvelope* envelope = &patch->envelopes[i];
        int accumulator = 0;
        if( !envelope->release )
            continue;
        for( int j = 2; j < envelope->release_len; j += 2 )
        {
            accumulator = accumulator + 1 + pr_u8(&reader);
            envelope->release[j] = (uint8_t)accumulator;
        }
    }
    for( int i = 0; i < envelope_set_count; i++ )
    {
        struct RSCache_MusicPatchEnvelope* envelope = &patch->envelopes[i];
        int accumulator = 0;
        if( !envelope->amplitude )
            continue;
        for( int j = 2; j < envelope->amplitude_len; j += 2 )
        {
            accumulator = accumulator + 1 + pr_u8(&reader);
            envelope->amplitude[j] = (uint8_t)accumulator;
        }
    }

    if( volume_ramp )
    {
        int accumulator = pr_u8(&reader);
        volume_ramp[0] = (uint8_t)accumulator;
        for( int j = 2; j < volume_ramp_len; j += 2 )
        {
            accumulator = accumulator + 1 + pr_u8(&reader);
            volume_ramp[j] = (uint8_t)accumulator;
        }
        apply_ramp(volume_ramp, volume_ramp_len, patch->volume, true);
    }
    if( pan_ramp )
    {
        int accumulator = pr_u8(&reader);
        pan_ramp[0] = (uint8_t)accumulator;
        for( int j = 2; j < pan_ramp_len; j += 2 )
        {
            accumulator = accumulator + 1 + pr_u8(&reader);
            pan_ramp[j] = (uint8_t)accumulator;
        }
        apply_ramp(pan_ramp, pan_ramp_len, patch->pan, false);
    }

    for( int i = 0; i < envelope_set_count; i++ )
        patch->envelopes[i].decay = pr_u8(&reader);
    for( int i = 0; i < envelope_set_count; i++ )
    {
        struct RSCache_MusicPatchEnvelope* envelope = &patch->envelopes[i];
        if( envelope->amplitude )
            envelope->amplitude_rate = pr_u8(&reader);
        if( envelope->release )
            envelope->release_rate = pr_u8(&reader);
        if( envelope->decay > 0 )
            envelope->decay_rate = pr_u8(&reader);
    }
    for( int i = 0; i < envelope_set_count; i++ )
        patch->envelopes[i].vibrato_speed = pr_u8(&reader);
    for( int i = 0; i < envelope_set_count; i++ )
    {
        if( patch->envelopes[i].vibrato_speed > 0 )
            patch->envelopes[i].vibrato_depth = pr_u8(&reader);
    }
    for( int i = 0; i < envelope_set_count; i++ )
    {
        if( patch->envelopes[i].vibrato_depth > 0 )
            patch->envelopes[i].vibrato_delay = pr_u8(&reader);
    }

    if( reader.overrun )
        goto fail;
    patch->_consumed = reader.pos;

    RSCACHE_FREE(group_counts);
    RSCACHE_FREE(pan_counts);
    RSCACHE_FREE(envelope_counts);
    RSCACHE_FREE(sample_counts);
    RSCACHE_FREE(envelope_tree);
    RSCACHE_FREE(volume_ramp);
    RSCACHE_FREE(pan_ramp);
    return patch;

fail:
    RSCACHE_FREE(group_counts);
    RSCACHE_FREE(pan_counts);
    RSCACHE_FREE(envelope_counts);
    RSCACHE_FREE(sample_counts);
    RSCACHE_FREE(envelope_tree);
    RSCACHE_FREE(volume_ramp);
    RSCACHE_FREE(pan_ramp);
    RSCache_MusicPatchFree(patch);
    return NULL;
}

#undef RSCache_MusicSongNewDecode
#undef RSCache_MusicSongFree
#undef RSCache_MusicSongDecodeNew
#undef RSCache_MusicSongDecodeStep
#undef RSCache_MusicSongDecodeTake
#undef RSCache_MusicSongDecodeFree
#undef RSCache_MusicSongDecode
#undef RSCache_MusicPatchNewDecode
#undef RSCache_MusicPatchFree

/* ========================================================================== */
/* END OF REFERENCE ORACLE                                                     */
/* ========================================================================== */

/* --- rng ------------------------------------------------------------------- */

static uint64_t g_rng = 0x6d75736963666f72ull; /* "musicfor" */

static uint32_t
rng(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 16);
}

static int
rng_below(int n)
{
    return (int)(rng() % (uint32_t)n);
}

/* --- growable byte buffer --------------------------------------------------- */

struct gbuf
{
    uint8_t* data;
    int size;
    int cap;
};

static void
gb_put(
    struct gbuf* b,
    int byte)
{
    if( b->size >= b->cap )
    {
        b->cap = b->cap ? b->cap * 2 : 64;
        b->data = realloc(b->data, (size_t)b->cap);
        assert(b->data);
    }
    b->data[b->size++] = (uint8_t)byte;
}

static void
gb_append(
    struct gbuf* b,
    const struct gbuf* src)
{
    for( int i = 0; i < src->size; i++ )
        gb_put(b, src->data[i]);
}

/** MIDI variable-length quantity, minimal (what the reference's varint reads). */
static void
gb_varint(
    struct gbuf* b,
    uint32_t value)
{
    uint8_t groups[5];
    int n = 0;

    do
    {
        groups[n++] = (uint8_t)(value & 127);
        value >>= 7;
    } while( value != 0 );
    while( n > 1 )
        gb_put(b, groups[--n] | 128);
    gb_put(b, groups[0]);
}

static void
gb_free(struct gbuf* b)
{
    free(b->data);
    memset(b, 0, sizeof(*b));
}

/* --- comparison ------------------------------------------------------------ */

static int g_first_mismatches = 0;

static void
report_mismatch(
    const char* what,
    const uint8_t* data,
    int size)
{
    if( g_first_mismatches++ >= 5 )
        return;
    printf("   mismatch: %s (input %d bytes:", what, size);
    for( int i = 0; i < size && i < 24; i++ )
        printf(" %02x", data[i]);
    printf("%s)\n", size > 24 ? " ..." : "");
}

static bool
songs_equal(
    const struct RSCache_MusicSong* a,
    const struct RSCache_MusicSong* b)
{
    if( !a || !b )
        return a == b;
    if( a->midi_size != b->midi_size || a->track_count != b->track_count ||
        a->division != b->division || a->patch_count != b->patch_count )
        return false;
    if( (a->midi == NULL) != (b->midi == NULL) )
        return false;
    if( a->midi_size > 0 && memcmp(a->midi, b->midi, (size_t)a->midi_size) != 0 )
        return false;
    for( int i = 0; i < a->patch_count; i++ )
    {
        const struct RSCache_MusicSongPatch* pa = &a->patches[i];
        const struct RSCache_MusicSongPatch* pb = &b->patches[i];
        if( pa->patch_id != pb->patch_id || pa->first_tick != pb->first_tick ||
            memcmp(pa->notes, pb->notes, sizeof(pa->notes)) != 0 )
            return false;
    }
    return true;
}

static bool
bytes_equal(
    const uint8_t* a,
    int alen,
    const uint8_t* b,
    int blen)
{
    if( alen != blen || (a == NULL) != (b == NULL) )
        return false;
    return alen <= 0 || memcmp(a, b, (size_t)alen) == 0;
}

static bool
patches_equal(
    const struct RSCache_MusicPatch* a,
    const struct RSCache_MusicPatch* b)
{
    if( !a || !b )
        return a == b;
    if( a->volume_scale != b->volume_scale || a->envelope_count != b->envelope_count ||
        a->_consumed != b->_consumed )
        return false;
    if( memcmp(a->sample_ref, b->sample_ref, sizeof(a->sample_ref)) != 0 ||
        memcmp(a->pitch_offset, b->pitch_offset, sizeof(a->pitch_offset)) != 0 ||
        memcmp(a->volume, b->volume, sizeof(a->volume)) != 0 ||
        memcmp(a->pan, b->pan, sizeof(a->pan)) != 0 ||
        memcmp(a->envelope_index, b->envelope_index, sizeof(a->envelope_index)) != 0 ||
        memcmp(a->note_group, b->note_group, sizeof(a->note_group)) != 0 )
        return false;
    if( (a->envelopes == NULL) != (b->envelopes == NULL) )
        return false;
    for( int i = 0; i < a->envelope_count; i++ )
    {
        const struct RSCache_MusicPatchEnvelope* ea = &a->envelopes[i];
        const struct RSCache_MusicPatchEnvelope* eb = &b->envelopes[i];
        if( !bytes_equal(ea->amplitude, ea->amplitude_len, eb->amplitude, eb->amplitude_len) ||
            !bytes_equal(ea->release, ea->release_len, eb->release, eb->release_len) )
            return false;
        if( ea->decay != eb->decay || ea->amplitude_rate != eb->amplitude_rate ||
            ea->release_rate != eb->release_rate || ea->decay_rate != eb->decay_rate ||
            ea->vibrato_speed != eb->vibrato_speed || ea->vibrato_depth != eb->vibrato_depth ||
            ea->vibrato_delay != eb->vibrato_delay )
            return false;
    }
    return true;
}

/* --- songs: old vs new on one input ---------------------------------------- */

static int g_song_inputs = 0;
static int g_song_accepted = 0;
static int g_song_mismatch = 0;
static int g_song_step_mismatch = 0;

/** The new stepped decode through a form, at one budget. */
static struct RSCache_MusicSong*
song_stepped(
    const struct RSCache_SongForm* form,
    const char* data,
    int size,
    int budget,
    bool* out_new_null)
{
    struct RSCache_MusicSongDecode* decode = form->decode_new(data, size);
    struct RSCache_MusicSong* song;

    *out_new_null = decode == NULL;
    if( !decode )
        return NULL;
    while( !form->decode_step(decode, budget) )
        ;
    song = form->decode_take(decode);
    form->decode_free(decode);
    return song;
}

/** The oracle's stepped decode, to compare "New returned NULL" too. */
static bool
oracle_song_new_is_null(
    const char* data,
    int size)
{
    struct oracle_song_decode* decode = oracle_song_decode_new(data, size);
    bool is_null = decode == NULL;
    oracle_song_decode_free(decode);
    return is_null;
}

static void
compare_song(
    const uint8_t* bytes,
    int size)
{
    static const int budgets[] = { 1, 2, 3, 7, 64, 1000, 16384 };
    const char* data = (const char*)bytes;
    struct RSCache_MusicSong* old_song = oracle_song_new_decode(data, size);
    struct RSCache_MusicSong* new_song = RSCache_MusicSongNewDecode(data, size);
    struct RSCache_MusicSong* form_song = RSCACHE_JMID_V1.new_decode(data, size);
    bool old_new_null = oracle_song_new_is_null(data, size);

    g_song_inputs++;
    if( old_song )
        g_song_accepted++;
    if( !songs_equal(old_song, new_song) || !songs_equal(old_song, form_song) )
    {
        g_song_mismatch++;
        report_mismatch("song one-call decode", bytes, size);
    }

    /* Old one-call vs new stepped (public and through the form) at every
     * budget, and old stepped vs new stepped on whether New refused. */
    for( size_t i = 0; i < sizeof(budgets) / sizeof(budgets[0]); i++ )
    {
        bool new_null = false;
        bool form_null = false;
        struct RSCache_MusicSongDecode* decode = RSCache_MusicSongDecodeNew(data, size);
        struct RSCache_MusicSong* stepped = NULL;
        struct RSCache_MusicSong* via_form;

        new_null = decode == NULL;
        if( decode )
        {
            while( !RSCache_MusicSongDecodeStep(decode, budgets[i]) )
                ;
            stepped = RSCache_MusicSongDecodeTake(decode);
            RSCache_MusicSongDecodeFree(decode);
        }
        via_form = song_stepped(&RSCACHE_JMID_V1, data, size, budgets[i], &form_null);
        if( new_null != old_new_null || form_null != old_new_null ||
            !songs_equal(old_song, stepped) || !songs_equal(old_song, via_form) )
        {
            g_song_step_mismatch++;
            report_mismatch("song stepped decode", bytes, size);
        }
        RSCache_MusicSongFree(stepped);
        RSCache_MusicSongFree(via_form);
    }

    oracle_song_free(old_song);
    RSCache_MusicSongFree(new_song);
    RSCACHE_JMID_V1.free(form_song);
}

/* --- patches: old vs new on one input -------------------------------------- */

static int g_patch_inputs = 0;
static int g_patch_accepted = 0;
static int g_patch_mismatch = 0;

/** Returns the oracle's `_consumed`, or -1 when it rejected the input. */
static int
compare_patch(
    const uint8_t* bytes,
    int size)
{
    const char* data = (const char*)bytes;
    struct RSCache_MusicPatch* old_patch = oracle_patch_new_decode(data, size);
    struct RSCache_MusicPatch* new_patch = RSCache_MusicPatchNewDecode(data, size);
    struct RSCache_MusicPatch* form_patch = RSCACHE_PATCH_V1.new_decode(data, size);
    int consumed = old_patch ? old_patch->_consumed : -1;

    g_patch_inputs++;
    if( old_patch )
        g_patch_accepted++;
    if( !patches_equal(old_patch, new_patch) || !patches_equal(old_patch, form_patch) )
    {
        g_patch_mismatch++;
        report_mismatch("patch decode", bytes, size);
    }
    oracle_patch_free(old_patch);
    RSCache_MusicPatchFree(new_patch);
    RSCACHE_PATCH_V1.free(form_patch);
    return consumed;
}

/* --- a valid column-packed song --------------------------------------------- */

/* jmid_v1's columns, in archive order (src/forms/music/jmid_v1.c). */
enum gen_column
{
    COL_SWITCH,
    COL_POLY_PRESSURE,
    COL_CHANNEL_PRESSURE,
    COL_BEND_MSB,
    COL_MODWHEEL_MSB,
    COL_VOLUME_MSB,
    COL_PAN_MSB,
    COL_NOTE,
    COL_NOTE_ON_VELOCITY,
    COL_OTHER_CONTROLLER,
    COL_NOTE_OFF_VELOCITY,
    COL_MODWHEEL_LSB,
    COL_VOLUME_LSB,
    COL_PAN_LSB,
    COL_PROGRAM,
    COL_BEND_LSB,
    COL_NRPN_MSB,
    COL_NRPN_LSB,
    COL_RPN_MSB,
    COL_RPN_LSB,
    COL_TEMPO,
    COL_COUNT,
};

static enum gen_column
gen_controller_column(int controller)
{
    switch( controller )
    {
    case 0:
    case 32:
        return COL_PROGRAM;
    case 1:
        return COL_MODWHEEL_MSB;
    case 33:
        return COL_MODWHEEL_LSB;
    case 7:
        return COL_VOLUME_MSB;
    case 39:
        return COL_VOLUME_LSB;
    case 10:
        return COL_PAN_MSB;
    case 42:
        return COL_PAN_LSB;
    case 99:
        return COL_NRPN_MSB;
    case 98:
        return COL_NRPN_LSB;
    case 101:
        return COL_RPN_MSB;
    case 100:
        return COL_RPN_LSB;
    case 64:
    case 65:
    case 120:
    case 121:
    case 123:
        return COL_SWITCH;
    default:
        return COL_OTHER_CONTROLLER;
    }
}

static uint32_t
gen_delta(void)
{
    int pick = rng_below(100);
    if( pick < 70 )
        return (uint32_t)rng_below(128);
    if( pick < 90 )
        return (uint32_t)rng_below(1 << 14);
    if( pick < 98 )
        return (uint32_t)rng_below(1 << 21);
    return rng() & 0x0FFFFFFF;
}

/**
 * Encode a random event list in the Jagex layout: the opcode stream (one byte
 * per event, high nibble a channel delta, 7 ends a track, 23 is tempo), the
 * delta stream (a varint per event, end-of-track included), the controller
 * numbers (delta-coded mod 128), the value columns in jmid_v1's order, and the
 * header -- track count, division -- in the last three bytes. Column bytes are
 * random: every value is a delta, so any byte is a valid one.
 */
static void
gen_song(struct gbuf* out)
{
    static const int interesting[] = { 0,  32, 1,  33, 7,   39,  10,  42,  99,
                                       98, 101, 100, 64, 65, 120, 121, 123 };
    struct gbuf opcodes = { 0 };
    struct gbuf deltas = { 0 };
    struct gbuf controllers = { 0 };
    struct gbuf columns[COL_COUNT];
    int track_count = rng_below(20) == 0 ? 1 + rng_below(64) : 1 + rng_below(6);
    int division = rng_below(1 << 16);
    int previous_controller = 0;

    memset(columns, 0, sizeof(columns));
    for( int t = 0; t < track_count; t++ )
    {
        int events = rng_below(10) == 0 ? rng_below(400) : rng_below(40);
        for( int e = 0; e < events; e++ )
        {
            int kind = rng_below(8); /* 7 here means tempo */
            int channel_delta = rng_below(3) == 0 ? rng_below(16) : 0;

            gb_varint(&deltas, gen_delta());
            if( kind == 7 )
            {
                gb_put(&opcodes, 23);
                for( int i = 0; i < 3; i++ )
                    gb_put(&columns[COL_TEMPO], (int)rng());
                continue;
            }
            gb_put(&opcodes, (channel_delta << 4) | kind);
            if( kind == 0 )
            {
                gb_put(&columns[COL_NOTE], (int)rng());
                gb_put(&columns[COL_NOTE_ON_VELOCITY], (int)rng());
            }
            else if( kind == 1 )
            {
                gb_put(&columns[COL_NOTE], (int)rng());
                gb_put(&columns[COL_NOTE_OFF_VELOCITY], (int)rng());
            }
            else if( kind == 2 )
            {
                int controller = rng_below(2) ? interesting[rng_below(17)] : rng_below(128);
                /* Either spelling of the delta: the count pass adds it
                 * unsigned, the emit pass signed, and both mask with 127. */
                int coded = ((controller - previous_controller) & 127) | (rng_below(2) << 7);
                gb_put(&controllers, coded);
                previous_controller = controller;
                gb_put(&columns[gen_controller_column(controller)], (int)rng());
            }
            else if( kind == 3 )
            {
                gb_put(&columns[COL_BEND_LSB], (int)rng());
                gb_put(&columns[COL_BEND_MSB], (int)rng());
            }
            else if( kind == 4 )
            {
                gb_put(&columns[COL_CHANNEL_PRESSURE], (int)rng());
            }
            else if( kind == 5 )
            {
                gb_put(&columns[COL_NOTE], (int)rng());
                gb_put(&columns[COL_POLY_PRESSURE], (int)rng());
            }
            else
            {
                gb_put(&columns[COL_PROGRAM], (int)rng());
            }
        }
        gb_put(&opcodes, 7);
        gb_varint(&deltas, gen_delta());
    }

    out->size = 0;
    gb_append(out, &opcodes);
    gb_append(out, &deltas);
    gb_append(out, &controllers);
    for( int c = 0; c < COL_COUNT; c++ )
        gb_append(out, &columns[c]);
    gb_put(out, track_count);
    gb_put(out, division >> 8);
    gb_put(out, division & 255);

    gb_free(&opcodes);
    gb_free(&deltas);
    gb_free(&controllers);
    for( int c = 0; c < COL_COUNT; c++ )
        gb_free(&columns[c]);
}

/* --- a structured patch ------------------------------------------------------ */

/** `n` non-zero bytes then the NUL that ends the run. Mostly small counts,
 *  sometimes >127 (a negative run in the reference's signed byte). */
static int
gen_count_run(
    struct gbuf* out,
    int n)
{
    for( int i = 0; i < n; i++ )
        gb_put(out, rng_below(8) == 0 ? 1 + rng_below(255) : 1 + rng_below(40));
    gb_put(out, 0);
    return n;
}

static void
gen_patch(struct gbuf* out)
{
    int groups = rng_below(6);
    int pans = rng_below(6);
    int envelope_runs = rng_below(6);
    int envelope_count_len;
    int envelope_sets;
    int tail;

    out->size = 0;
    gen_count_run(out, groups);
    for( int i = 0; i <= groups; i++ )
        gb_put(out, (int)rng());
    gen_count_run(out, pans);
    for( int i = 0; i <= pans; i++ )
        gb_put(out, (int)rng());
    gen_count_run(out, envelope_runs);
    envelope_count_len = envelope_runs + 1;

    /* The envelope tree, and the set count it implies. */
    envelope_sets = envelope_count_len > 1 ? 2 : envelope_count_len;
    for( int i = 2; i < envelope_count_len; i++ )
    {
        int coded = rng_below(3) == 0 ? 0 : rng_below(5);
        gb_put(out, coded);
        if( coded == 0 )
            envelope_sets++;
    }
    for( int i = 0; i < envelope_sets; i++ )
    {
        gb_put(out, rng_below(5)); /* amplitude pairs */
        gb_put(out, rng_below(5)); /* release pairs */
    }
    gb_put(out, rng_below(4)); /* volume ramp pairs */
    gb_put(out, rng_below(4)); /* pan ramp pairs */
    gen_count_run(out, rng_below(6));

    /* Pitch: two runs of 128. */
    for( int i = 0; i < 256; i++ )
        gb_put(out, (int)rng());
    /* Sample references: single-byte varints (some zero = silent notes),
     * now and then a two-byte one. */
    for( int i = 0; i < 128; i++ )
    {
        if( rng_below(16) == 0 )
            gb_varint(out, (uint32_t)rng_below(1 << 14));
        else
            gb_put(out, rng_below(4) == 0 ? 0 : rng_below(128));
    }
    /* Everything after is u8 reads: volumes, the volume scale, envelope and
     * ramp levels and times, decays, rates, vibrato. */
    tail = 64 + rng_below(1200);
    for( int i = 0; i < tail; i++ )
        gb_put(out, (int)rng());
}

/* --- groups ----------------------------------------------------------------- */

/* test_music.c's own synthetic inputs (it has no fixtures beyond these; its
 * real inputs are the caches on disk). */
static void
test_fixtures(void)
{
    static const char zeros[64] = { 0 };
    uint8_t noise[256];

    /* Too short to hold a record: a malformed archive, rejected. */
    RSCACHE_CHECK(RSCache_MusicPatchNewDecode(zeros, 0) == NULL);
    RSCACHE_CHECK(RSCache_MusicSongNewDecode(zeros, 3) == NULL);
    RSCACHE_CHECK(RSCache_MusicSongDecodeNew(zeros, 3) == NULL);

    for( size_t i = 0; i < sizeof(noise); i++ )
        noise[i] = (uint8_t)(i * 37 + 11);
    for( int size = 0; size <= (int)sizeof(noise); size++ )
    {
        compare_song(noise, size);
        compare_patch(noise, size);
    }
    for( int size = 0; size <= (int)sizeof(zeros); size++ )
    {
        compare_song((const uint8_t*)zeros, size);
        compare_patch((const uint8_t*)zeros, size);
    }
}

static void
test_random_blobs(int count)
{
    struct gbuf blob = { 0 };
    int songs_before = g_song_accepted;
    int patches_before = g_patch_accepted;

    for( int n = 0; n < count; n++ )
    {
        int pick = rng_below(4);
        int size = pick == 0 ? rng_below(9) : pick == 1 ? rng_below(65) : rng_below(2048);
        int style = rng_below(4);

        blob.size = 0;
        for( int i = 0; i < size; i++ )
        {
            /* style 1: bytes from the valid opcode alphabet, so the count pass
             * gets somewhere before it trips. */
            if( style == 1 && i < size / 2 )
                gb_put(&blob, rng_below(5) == 0 ? 7 : (rng_below(16) << 4) | rng_below(7));
            else
                gb_put(&blob, (int)rng());
        }
        /* styles 1 and 2: a plausible header in the last three bytes. */
        if( style >= 1 && style <= 2 && blob.size >= 4 )
            blob.data[blob.size - 3] = (uint8_t)(1 + rng_below(style == 1 ? 4 : 64));
        compare_song(blob.data, blob.size);
        compare_patch(blob.data, blob.size);
    }
    printf("   %d blobs: %d accepted as songs, %d as patches (by the oracle)\n", count,
           g_song_accepted - songs_before, g_patch_accepted - patches_before);
    gb_free(&blob);
}

static void
test_valid_songs(int count)
{
    struct gbuf song = { 0 };
    int valid_accepted = 0;
    long midi_bytes = 0;

    for( int n = 0; n < count; n++ )
    {
        struct RSCache_MusicSong* decoded;

        gen_song(&song);
        decoded = oracle_song_new_decode((const char*)song.data, song.size);
        if( decoded )
        {
            valid_accepted++;
            midi_bytes += decoded->midi_size;
        }
        oracle_song_free(decoded);

        compare_song(song.data, song.size);

        /* Damaged copies: truncated, one byte replaced, the header's track
         * count changed. These fail deep in the walk, which random blobs
         * rarely reach. */
        if( song.size > 4 )
        {
            int cut = 1 + rng_below(song.size - 1);
            compare_song(song.data, cut);
        }
        if( song.size > 0 )
        {
            int at = rng_below(song.size);
            uint8_t saved = song.data[at];
            song.data[at] = (uint8_t)rng();
            compare_song(song.data, song.size);
            song.data[at] = saved;
        }
        if( song.size >= 4 )
        {
            uint8_t saved = song.data[song.size - 3];
            song.data[song.size - 3] = (uint8_t)(saved + 1 + rng_below(3));
            compare_song(song.data, song.size);
            song.data[song.size - 3] = saved;
        }
    }
    printf("   %d generated songs, %d decoded by the oracle, %ld MIDI bytes\n", count,
           valid_accepted, midi_bytes);
    /* The encoder makes valid songs: the oracle must take every one, or the
     * coverage claimed above is not real. */
    RSCACHE_CHECK_EQ(valid_accepted, count);
    gb_free(&song);
}

static void
test_structured_patches(int count)
{
    struct gbuf patch = { 0 };
    int accepted = 0;
    int exact = 0;

    for( int n = 0; n < count; n++ )
    {
        int consumed;

        gen_patch(&patch);
        consumed = compare_patch(patch.data, patch.size);
        if( consumed < 0 )
            continue;
        accepted++;
        /* Cut to exactly what it read: still accepted, `_consumed` == size.
         * One byte shorter: the walk runs out. */
        if( compare_patch(patch.data, consumed) == consumed )
            exact++;
        if( consumed > 0 )
            compare_patch(patch.data, consumed - 1);
        /* And one byte replaced somewhere in what it read. */
        if( consumed > 0 )
        {
            int at = rng_below(consumed);
            patch.data[at] = (uint8_t)rng();
            compare_patch(patch.data, patch.size);
        }
    }
    printf("   %d structured patches, %d decoded by the oracle, %d exact when cut to _consumed\n",
           count, accepted, exact);
    RSCACHE_CHECK(accepted * 10 >= count * 9);
    RSCACHE_CHECK_EQ(exact, accepted);
    gb_free(&patch);
}

/* --- slots ------------------------------------------------------------------- */

static void
test_slots(void)
{
    int dat1 = 0;
    int dat2 = 0;

    RSCACHE_CHECK_STR_EQ(RSCACHE_JMID_V1.name, "jmid_v1");
    RSCACHE_CHECK_STR_EQ(RSCACHE_PATCH_V1.name, "patch_v1");
    RSCACHE_CHECK_STR_EQ(RSCACHE_VORBIS_SHARED_V1.name, "vorbis_shared_v1");
    RSCACHE_CHECK(RSCACHE_VORBIS_SHARED_V1.setup_new_decode == RSCache_VorbisSetupNewDecode);
    RSCACHE_CHECK(RSCACHE_VORBIS_SHARED_V1.sample_new_decode == RSCache_VorbisSampleNewDecode);
    RSCACHE_CHECK(RSCACHE_VORBIS_SHARED_V1.sample_decode_step == RSCache_VorbisSampleDecodeStep);

    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* rev = rscache_revs[i];
        const struct RSCache_MusicSlots* music = &rev->music;

        if( rev->epoch == RSCACHE_EPOCH_DAT1 )
        {
            dat1++;
            RSCACHE_CHECK(music->track.form == NULL);
            RSCACHE_CHECK(music->jingle.form == NULL);
            RSCACHE_CHECK(music->patch == NULL);
            RSCACHE_CHECK(music->sample == NULL);
            RSCACHE_CHECK(!RSCache_MusicSlotsHasTracks(music));
            RSCACHE_CHECK(!RSCache_MusicSlotsHasJingles(music));
            RSCACHE_CHECK(!RSCache_MusicSlotsHasPatches(music));
            RSCACHE_CHECK(!RSCache_MusicSlotsHasSamples(music));
            continue;
        }
        RSCACHE_CHECK_EQ(rev->epoch, RSCACHE_EPOCH_DAT2);
        dat2++;
        if( music->track.form != &RSCACHE_JMID_V1 || music->jingle.form != &RSCACHE_JMID_V1 ||
            music->patch != &RSCACHE_PATCH_V1 || music->sample != &RSCACHE_VORBIS_SHARED_V1 )
            printf("   %s: music slots not the dat2 v1 set\n", rev->name);
        RSCACHE_CHECK(music->track.form == &RSCACHE_JMID_V1);
        RSCACHE_CHECK_EQ(music->track.table, RSCACHE_DAT2_TABLE_MUSIC_TRACKS);
        RSCACHE_CHECK(music->jingle.form == &RSCACHE_JMID_V1);
        RSCACHE_CHECK_EQ(music->jingle.table, RSCACHE_DAT2_TABLE_MUSIC_JINGLES);
        RSCACHE_CHECK(music->patch == &RSCACHE_PATCH_V1);
        RSCACHE_CHECK_EQ(music->patch_table, RSCACHE_DAT2_TABLE_MUSIC_PATCHES);
        RSCACHE_CHECK(music->sample == &RSCACHE_VORBIS_SHARED_V1);
        RSCACHE_CHECK_EQ(music->sample_table, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
        RSCACHE_CHECK(RSCache_MusicSlotsHasTracks(music));
        RSCACHE_CHECK(RSCache_MusicSlotsHasJingles(music));
        RSCACHE_CHECK(RSCache_MusicSlotsHasPatches(music));
        RSCACHE_CHECK(RSCache_MusicSlotsHasSamples(music));
    }
    printf("   %d dat1 revisions without music, %d dat2 revisions on the v1 forms\n", dat1, dat2);
    RSCACHE_CHECK_EQ(dat1, 5);
    RSCACHE_CHECK_EQ(dat2, rscache_revs_count - 5);

    /* The five dat1 tables by name, so a reordered registry cannot hide one. */
    {
        static const char* dat1_names[] = { "lc225", "lc245_2", "lc254", "lc289", "rs377" };
        for( size_t i = 0; i < sizeof(dat1_names) / sizeof(dat1_names[0]); i++ )
        {
            const struct RSCache_Rev* rev = RSCache_RevByName(dat1_names[i]);
            RSCACHE_CHECK(rev != NULL);
            if( rev )
                RSCACHE_CHECK(rev->music.track.form == NULL);
        }
    }

    /* A profile made by name carries the table, and its slot decodes. */
    {
        struct RSCache profile;
        RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &profile));
        RSCACHE_CHECK(profile.rev == &RSCACHE_REV_OSRS239);
        RSCACHE_CHECK(RSCACHE_REV_OSRS239.music.jingle.form == &RSCACHE_JMID_V1);
        RSCACHE_CHECK(RSCache_ProfileByName("rs727", &profile));
        RSCACHE_CHECK(profile.rev == &RSCACHE_REV_RS727);
        RSCACHE_CHECK(RSCache_ProfileByName("lc254", &profile));
        RSCACHE_CHECK(profile.rev == &RSCACHE_REV_LC254);
        RSCACHE_CHECK(RSCACHE_REV_LC254.music.jingle.form == NULL);
    }
}

int
main(int argc, char** argv)
{
    int scale = argc > 1 ? atoi(argv[1]) : 1;
    if( scale < 1 )
        scale = 1;

    RSCACHE_TEST_GROUP("fixtures from test_music.c, old vs new");
    test_fixtures();

    RSCACHE_TEST_GROUP("random blobs, old vs new");
    test_random_blobs(4000 * scale);

    RSCACHE_TEST_GROUP("valid column-packed songs, old vs new");
    test_valid_songs(3000 * scale);

    RSCACHE_TEST_GROUP("structured patches, old vs new");
    test_structured_patches(3000 * scale);

    printf("   songs: %d inputs, %d accepted by the oracle, %d one-call mismatches, %d stepped "
           "mismatches\n",
           g_song_inputs, g_song_accepted, g_song_mismatch, g_song_step_mismatch);
    printf("   patches: %d inputs, %d accepted by the oracle, %d mismatches\n", g_patch_inputs,
           g_patch_accepted, g_patch_mismatch);
    RSCACHE_CHECK_EQ(g_song_mismatch, 0);
    RSCACHE_CHECK_EQ(g_song_step_mismatch, 0);
    RSCACHE_CHECK_EQ(g_patch_mismatch, 0);

    RSCACHE_TEST_GROUP("music slots per revision");
    test_slots();

    return rscache_test_report("test_music_forms");
}
