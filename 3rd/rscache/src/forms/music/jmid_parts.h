#ifndef RSCACHE_FORMS_MUSIC_JMID_PARTS_H
#define RSCACHE_FORMS_MUSIC_JMID_PARTS_H

/*
 * What every column-packed MIDI ("jmid") layout shares, area-local to the music
 * forms. A layout (jmid_v1.c) reads its header and says where each field's
 * column starts; everything else is here:
 *
 *   - the byte reader and the MIDI writer,
 *   - pass one (count events by kind), the delta skip and the controller
 *     count,
 *   - pass two, the event re-emitter, and the instrument manifest it builds,
 *   - the step loop, take and free of the stepped decode.
 *
 * The seam is the column placement: `place_columns` is the one step that is
 * the layout's. It runs once, between the passes, and sets every `cursor_*`
 * the re-emitter reads from. A later layout that orders the columns
 * differently supplies its own and shares the rest.
 */

#include "music_forms.h"

#include <stdbool.h>
#include <stdint.h>

#define JMID_MIDI_HEADER_MAGIC 1297377380 /* "MThd" */
#define JMID_MIDI_TRACK_MAGIC 1297379947  /* "MTrk" */

struct jmid_reader
{
    const uint8_t* data;
    int size;
    int pos;
    bool overrun;
};

struct jmid_writer
{
    uint8_t* data;
    int size;
    int pos;
    bool overflow;
};

int
jmid_read_u8(struct jmid_reader* r);

int
jmid_read_u16(struct jmid_reader* r);

/*
 * The decode in steps (RSCache_MusicSongDecodeNew). What the reference's
 * constructor keeps in locals across its passes is kept here, and a step does
 * a bounded number of UNITS -- one opcode counted, one delta skipped, one
 * controller counted, one event re-emitted -- so a large track (a few
 * milliseconds in one piece, natively) is spread over a background job's
 * slices. The passes, their order and every byte written are the one-call
 * decode's: that decode is these steps with an unbounded budget.
 */
enum jmid_phase
{
    JMID_PHASE_COUNT = 0,   /* pass one: count events by kind */
    JMID_PHASE_DELTAS,      /* skip the delta stream */
    JMID_PHASE_CONTROLLERS, /* count controller numbers */
    JMID_PHASE_EMIT,        /* pass two: re-emit as a Standard MIDI File */
    JMID_PHASE_DONE,
    JMID_PHASE_FAILED,
};

struct RSCache_MusicSongDecode
{
    /** The layout's column placement, run once between the passes with the
     *  reader at the first column. Sets every `cursor_*` and leaves the
     *  reader past the last column. False: a column runs past the archive. */
    bool (*place_columns)(struct RSCache_MusicSongDecode* d);

    enum jmid_phase phase;
    struct jmid_reader reader; /* borrows the caller's bytes */
    struct jmid_writer writer;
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

#endif
