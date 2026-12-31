#include "jmid_parts.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/*
 * The shared half of the column-packed MIDI decode: a two-pass port of the
 * reference's Song constructor. The layout (jmid_v1.c) reads the header and
 * places the columns; this file does the rest.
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

/* --- reader ---------------------------------------------------------------- */

int
jmid_read_u8(struct jmid_reader* r)
{
    if( r->pos < 0 || r->pos >= r->size )
    {
        r->overrun = true;
        return 0;
    }
    return r->data[r->pos++];
}

static int
jmid_read_s8(struct jmid_reader* r)
{
    return (int8_t)jmid_read_u8(r);
}

int
jmid_read_u16(struct jmid_reader* r)
{
    int high = jmid_read_u8(r);
    return (high << 8) | jmid_read_u8(r);
}

static int
jmid_read_varint(struct jmid_reader* r)
{
    int value = 0;
    int byte = jmid_read_s8(r);
    int guard = 0;

    while( byte < 0 )
    {
        /* Unsigned: a sixth group shifts bits out of the int, which the
         * reference (Java) wraps and C must not overflow into. */
        value = (int)(((uint32_t)value | (uint32_t)(byte & 127)) << 7);
        byte = jmid_read_s8(r);
        if( r->overrun || ++guard > 5 )
            return value;
    }
    return value | byte;
}

/** Byte at an absolute offset, signed, with a bound check. */
static int
jmid_read_at_s8(
    struct jmid_reader* r,
    int* cursor)
{
    if( *cursor < 0 || *cursor >= r->size )
    {
        r->overrun = true;
        return 0;
    }
    return (int8_t)r->data[(*cursor)++];
}

/* --- writer ---------------------------------------------------------------- */

static void
jmid_write_u8(
    struct jmid_writer* w,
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
jmid_write_u16(
    struct jmid_writer* w,
    int value)
{
    jmid_write_u8(w, value >> 8);
    jmid_write_u8(w, value);
}

static void
jmid_write_u32(
    struct jmid_writer* w,
    int value)
{
    jmid_write_u8(w, value >> 24);
    jmid_write_u8(w, value >> 16);
    jmid_write_u8(w, value >> 8);
    jmid_write_u8(w, value);
}

static void
jmid_write_varint(
    struct jmid_writer* w,
    int value)
{
    if( (value & ~0x7F) != 0 )
    {
        if( (value & ~0x3FFF) != 0 )
        {
            if( (value & ~0x1FFFFF) != 0 )
            {
                if( (value & ~0x0FFFFFFF) != 0 )
                    jmid_write_u8(w, (int)((uint32_t)value >> 28) | 128);
                jmid_write_u8(w, (int)((uint32_t)value >> 21) | 128);
            }
            jmid_write_u8(w, (int)((uint32_t)value >> 14) | 128);
        }
        jmid_write_u8(w, (int)((uint32_t)value >> 7) | 128);
    }
    jmid_write_u8(w, value & 127);
}

/** Back-patch a track's length into the four bytes before its body. */
static void
jmid_write_patch_length(
    struct jmid_writer* w,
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

/* --- instrument manifest --------------------------------------------------- */

/** Find (or append) the manifest entry for a banked program. */
static struct RSCache_MusicSongPatch*
jmid_manifest_patch_for(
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
        assert(grown);
        song->patches = grown;
        *capacity = next;
    }
    grown = &song->patches[song->patch_count++];
    memset(grown, 0, sizeof(*grown));
    grown->patch_id = patch_id;
    grown->first_tick = tick;
    return grown;
}

/* --- record and decode lifetime -------------------------------------------- */

void
jmid_song_free(struct RSCache_MusicSong* song)
{
    if( !song )
        return;
    RSCACHE_FREE(song->midi);
    RSCACHE_FREE(song->patches);
    RSCACHE_FREE(song);
}

void
jmid_decode_free(struct RSCache_MusicSongDecode* decode)
{
    if( !decode )
        return;
    jmid_song_free(decode->song);
    RSCACHE_FREE(decode);
}

static void
jmid_fail(struct RSCache_MusicSongDecode* d)
{
    d->phase = JMID_PHASE_FAILED;
}

/* --- pass one -------------------------------------------------------------- */

/* Pass one, one opcode. */
static void
jmid_count_one(struct RSCache_MusicSongDecode* d)
{
    struct jmid_reader* reader = &d->reader;
    int opcode = jmid_read_u8(reader);
    int kind;

    if( reader->overrun )
    {
        jmid_fail(d);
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
        d->phase = JMID_PHASE_DELTAS;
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
        jmid_fail(d);
}

/* The delta stream, one varint (or, past its end, the move to the
 * controller count). */
static void
jmid_delta_one(struct RSCache_MusicSongDecode* d)
{
    if( d->index < d->delta_count )
    {
        jmid_read_varint(&d->reader);
        d->index++;
        return;
    }
    if( d->reader.overrun )
    {
        jmid_fail(d);
        return;
    }
    d->total_bytes = d->reader.pos - d->delta_stream + d->total_bytes;
    d->controller_stream = d->reader.pos;
    d->index = 0;
    d->controller = 0;
    d->phase = JMID_PHASE_CONTROLLERS;
}

/* Size and start the output once the layout has placed its columns. False:
 * the counted size is implausible. */
static bool
jmid_begin_emit(struct RSCache_MusicSongDecode* d)
{
    struct jmid_reader* reader = &d->reader;
    struct jmid_writer* writer = &d->writer;
    struct RSCache_MusicSong* song;

    if( d->total_bytes <= 0 || d->total_bytes > (1 << 26) )
        return false;

    song = RSCACHE_CALLOC(1, sizeof(*song));
    assert(song);
    song->track_count = d->track_count;
    song->division = d->division;
    song->midi = RSCACHE_CALLOC((size_t)d->total_bytes, 1);
    assert(song->midi);
    song->midi_size = d->total_bytes;
    d->song = song;

    writer->data = song->midi;
    writer->size = d->total_bytes;
    writer->pos = 0;
    writer->overflow = false;

    jmid_write_u32(writer, JMID_MIDI_HEADER_MAGIC);
    jmid_write_u32(writer, 6);
    jmid_write_u16(writer, d->track_count > 1 ? 1 : 0);
    jmid_write_u16(writer, d->track_count);
    jmid_write_u16(writer, d->division);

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

/* The controller numbers, one (or, past their end, placing the columns and
 * starting the output). */
static void
jmid_controller_one(struct RSCache_MusicSongDecode* d)
{
    if( d->index < d->count_controller )
    {
        int controller = (d->controller + jmid_read_u8(&d->reader)) & 127;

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
    if( d->reader.overrun || !d->place_columns(d) || !jmid_begin_emit(d) )
    {
        jmid_fail(d);
        return;
    }
    d->phase = JMID_PHASE_EMIT;
}

/* --- pass two: the re-emitter ---------------------------------------------- */

/* The end of pass two: every track written, and exactly the bytes counted
 * (the reference sizes the output exactly; a short write means a miscount). */
static void
jmid_finish(struct RSCache_MusicSongDecode* d)
{
    if( d->reader.overrun || d->writer.overflow || d->writer.pos != d->total_bytes )
    {
        jmid_fail(d);
        return;
    }
    d->phase = JMID_PHASE_DONE;
}

/* Pass two, one event (after a track's header when one starts). */
static void
jmid_emit_one(struct RSCache_MusicSongDecode* d)
{
    struct jmid_reader* reader = &d->reader;
    struct jmid_writer* writer = &d->writer;
    struct RSCache_MusicSong* song = d->song;
    int delta;
    int opcode;
    bool status_changed;
    int kind;

    if( !d->in_track )
    {
        jmid_write_u32(writer, JMID_MIDI_TRACK_MAGIC);
        writer->pos += 4; /* length, back-patched at end of track */
        if( writer->pos > writer->size )
        {
            writer->overflow = true;
            jmid_fail(d);
            return;
        }
        d->body_start = writer->pos;
        d->tick = d->body_start;
        d->previous = -1;
        d->in_track = true;
    }

    delta = jmid_read_varint(reader);
    jmid_write_varint(writer, delta);
    d->tick = (int)((uint32_t)d->tick + (uint32_t)delta); /* wraps, as the reference's */
    if( d->opcode_cursor < 0 || d->opcode_cursor >= reader->size )
    {
        jmid_fail(d);
        return;
    }
    opcode = reader->data[d->opcode_cursor++] & 255;
    status_changed = d->previous != opcode;
    kind = opcode & 15;
    d->previous = kind;

    if( opcode == 7 )
    {
        if( status_changed )
            jmid_write_u8(writer, 255);
        jmid_write_u8(writer, 47);
        jmid_write_u8(writer, 0);
        jmid_write_patch_length(writer, writer->pos - d->body_start);
        if( reader->overrun || writer->overflow )
        {
            jmid_fail(d);
            return;
        }
        d->in_track = false;
        d->track++;
        if( d->track >= d->track_count )
            jmid_finish(d);
        return;
    }
    if( opcode == 23 )
    {
        if( status_changed )
            jmid_write_u8(writer, 255);
        jmid_write_u8(writer, 81);
        jmid_write_u8(writer, 3);
        jmid_write_u8(writer, jmid_read_at_s8(reader, &d->cursor_tempo));
        jmid_write_u8(writer, jmid_read_at_s8(reader, &d->cursor_tempo));
        jmid_write_u8(writer, jmid_read_at_s8(reader, &d->cursor_tempo));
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
                jmid_write_u8(writer, d->channel + 144);
            d->running_note += jmid_read_at_s8(reader, &d->cursor_note);
            d->running_note_on_velocity += jmid_read_at_s8(reader, &d->cursor_note_on_velocity);
            note = d->running_note & 127;
            velocity = d->running_note_on_velocity & 127;
            jmid_write_u8(writer, note);
            jmid_write_u8(writer, velocity);
            if( velocity > 0 )
            {
                struct RSCache_MusicSongPatch* entry = jmid_manifest_patch_for(
                    song, d->channel_patch[d->channel], d->tick, &d->patch_capacity);
                entry->notes[note >> 3] |= (uint8_t)(1u << (note & 7));
            }
        }
        else if( kind == 1 )
        {
            if( status_changed )
                jmid_write_u8(writer, d->channel + 128);
            d->running_note += jmid_read_at_s8(reader, &d->cursor_note);
            d->running_note_off_velocity += jmid_read_at_s8(reader, &d->cursor_note_off_velocity);
            jmid_write_u8(writer, d->running_note & 127);
            jmid_write_u8(writer, d->running_note_off_velocity & 127);
        }
        else if( kind == 2 )
        {
            int value;
            int accumulated;
            int masked;
            int rc;

            if( status_changed )
                jmid_write_u8(writer, d->channel + 176);
            d->running_controller =
                (d->running_controller + jmid_read_at_s8(reader, &d->controller_stream)) & 127;
            rc = d->running_controller;
            jmid_write_u8(writer, rc);
            if( rc == 0 || rc == 32 )
                value = jmid_read_at_s8(reader, &d->cursor_program);
            else if( rc == 1 )
                value = jmid_read_at_s8(reader, &d->cursor_modwheel_msb);
            else if( rc == 33 )
                value = jmid_read_at_s8(reader, &d->cursor_modwheel_lsb);
            else if( rc == 7 )
                value = jmid_read_at_s8(reader, &d->cursor_volume_msb);
            else if( rc == 39 )
                value = jmid_read_at_s8(reader, &d->cursor_volume_lsb);
            else if( rc == 10 )
                value = jmid_read_at_s8(reader, &d->cursor_pan_msb);
            else if( rc == 42 )
                value = jmid_read_at_s8(reader, &d->cursor_pan_lsb);
            else if( rc == 99 )
                value = jmid_read_at_s8(reader, &d->cursor_nrpn_msb);
            else if( rc == 98 )
                value = jmid_read_at_s8(reader, &d->cursor_nrpn_lsb);
            else if( rc == 101 )
                value = jmid_read_at_s8(reader, &d->cursor_rpn_msb);
            else if( rc == 100 )
                value = jmid_read_at_s8(reader, &d->cursor_rpn_lsb);
            else if( rc == 64 || rc == 65 || rc == 120 || rc == 121 || rc == 123 )
                value = jmid_read_at_s8(reader, &d->cursor_switch);
            else
                value = jmid_read_at_s8(reader, &d->cursor_other_controller);

            accumulated = d->controller_value[rc] + value;
            d->controller_value[rc] = accumulated;
            masked = accumulated & 127;
            jmid_write_u8(writer, masked);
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
                jmid_write_u8(writer, d->channel + 224);
            low = d->running_bend + jmid_read_at_s8(reader, &d->cursor_bend_lsb);
            /* `* 128`, not `<< 7`: the msb delta is signed, and a negative
             * left shift is undefined in C. Same value. */
            d->running_bend = low + jmid_read_at_s8(reader, &d->cursor_bend_msb) * 128;
            jmid_write_u8(writer, d->running_bend & 127);
            jmid_write_u8(writer, (d->running_bend >> 7) & 127);
        }
        else if( kind == 4 )
        {
            if( status_changed )
                jmid_write_u8(writer, d->channel + 208);
            d->running_channel_pressure += jmid_read_at_s8(reader, &d->cursor_channel_pressure);
            jmid_write_u8(writer, d->running_channel_pressure & 127);
        }
        else if( kind == 5 )
        {
            if( status_changed )
                jmid_write_u8(writer, d->channel + 160);
            d->running_note += jmid_read_at_s8(reader, &d->cursor_note);
            d->running_poly_pressure += jmid_read_at_s8(reader, &d->cursor_poly_pressure);
            jmid_write_u8(writer, d->running_note & 127);
            jmid_write_u8(writer, d->running_poly_pressure & 127);
        }
        else if( kind == 6 )
        {
            int program;
            if( status_changed )
                jmid_write_u8(writer, d->channel + 192);
            program = jmid_read_at_s8(reader, &d->cursor_program);
            d->channel_patch[d->channel] = d->channel_bank[d->channel] + program;
            jmid_write_u8(writer, program);
        }
        else
        {
            jmid_fail(d);
            return;
        }
    }
    if( reader->overrun || writer->overflow )
        jmid_fail(d);
}

/* --- the stepped decode ---------------------------------------------------- */

bool
jmid_decode_step(
    struct RSCache_MusicSongDecode* decode,
    int unit_budget)
{
    assert(decode);
    assert(unit_budget > 0);
    for( int units = 0; units < unit_budget; units++ )
    {
        if( decode->phase == JMID_PHASE_COUNT )
            jmid_count_one(decode);
        else if( decode->phase == JMID_PHASE_DELTAS )
            jmid_delta_one(decode);
        else if( decode->phase == JMID_PHASE_CONTROLLERS )
            jmid_controller_one(decode);
        else if( decode->phase == JMID_PHASE_EMIT )
            jmid_emit_one(decode);
        else
            break;
    }
    return decode->phase == JMID_PHASE_DONE || decode->phase == JMID_PHASE_FAILED;
}

struct RSCache_MusicSong*
jmid_decode_take(struct RSCache_MusicSongDecode* decode)
{
    struct RSCache_MusicSong* song;

    assert(decode);
    assert(decode->phase == JMID_PHASE_DONE || decode->phase == JMID_PHASE_FAILED);
    if( decode->phase != JMID_PHASE_DONE )
        return NULL;
    song = decode->song;
    decode->song = NULL;
    return song;
}
