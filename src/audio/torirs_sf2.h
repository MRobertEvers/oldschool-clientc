#ifndef SRC_AUDIO_TORIRS_SF2_H
#define SRC_AUDIO_TORIRS_SF2_H

/*
 * A SoundFont 2 file (".sf2"), read where it lies: which instruments it has, and one of
 * them, for the notes a song plays on it, into the bank the synth plays from. Nothing of
 * the file is kept, so only what a song uses stays in memory when the file is freed.
 *
 * All but a thirtieth of the file is its samples, of which a song plays a tenth. So it can be
 * used in two pieces: its TABLES (ToriRS_Sf2_WriteTables, a hundred kilobytes), and of the
 * samples those that are asked for, from wherever they are kept (ToriRS_Sf2_SampleOf).
 *
 * What a region says of the pitch, the volume and the envelopes is added up as the format
 * has it (SoundFont 2.04, chapters 7 to 9; the limits of each value are TinySoundFont's).
 * Not read: filters, modulators, and samples compressed with Vorbis (".sf3").
 */

#include "audio/torirs_soundbank.h"

#include <stdbool.h>
#include <stdint.h>

/* A list of the file: its first record, and how many. */
struct ToriRS_Sf2List
{
    uint8_t const* data;
    int count;
};

struct ToriRS_Sf2
{
    uint8_t const* samples; /* 16 bits each, the low byte first. NULL: only the tables are here */
    int sample_count;
    struct ToriRS_Sf2List presets;
    struct ToriRS_Sf2List preset_zones;
    struct ToriRS_Sf2List preset_values;
    struct ToriRS_Sf2List instruments;
    struct ToriRS_Sf2List instrument_zones;
    struct ToriRS_Sf2List instrument_values;
    struct ToriRS_Sf2List sample_heads;
};

/* `bytes` is read as long as `font` is used. False: it is no SoundFont, or a broken one. */
bool
ToriRS_Sf2_Open(
    struct ToriRS_Sf2* font,
    uint8_t const* bytes,
    int size);

/* What of it is needed when its samples are kept elsewhere: how many bytes, and those bytes,
 * for ToriRS_Sf2_OpenTables. */
int
ToriRS_Sf2_TablesSize(struct ToriRS_Sf2 const* font);
void
ToriRS_Sf2_WriteTables(
    struct ToriRS_Sf2 const* font,
    uint8_t* to);
bool
ToriRS_Sf2_OpenTables(
    struct ToriRS_Sf2* font,
    uint8_t const* bytes,
    int size);

/* The font's number of the instrument `program` of `bank`, or -1. Drums are in bank 128. */
int
ToriRS_Sf2_FindPreset(
    struct ToriRS_Sf2 const* font,
    int bank,
    int program);

/* The bank's entry `patch_id` becomes preset `preset`, with the regions that `notes` (bit n
 * of the 128: key n) reach. Their samples are the caller's to add. */
void
ToriRS_Sf2_AddPreset(
    struct ToriRS_Sf2 const* font,
    int preset,
    uint8_t const notes[16],
    struct ToriRS_SoundBank* bank,
    int patch_id);

/* A sample that a region of `font` names (ToriRS_FontRegion::sample_id): the first of its
 * `*count` among the font's. */
int
ToriRS_Sf2_SampleOf(
    struct ToriRS_Sf2 const* font,
    int sample_id,
    int* count);

/* `bytes`: that sample's, as the file has them. Copied to the bank. */
void
ToriRS_Sf2_AddSample(
    struct ToriRS_Sf2 const* font,
    int sample_id,
    uint8_t const* bytes,
    struct ToriRS_SoundBank* bank);

/* All that entry `patch_id` of the bank needs and the bank lacks, of a font that is whole. */
void
ToriRS_Sf2_AddSamples(
    struct ToriRS_Sf2 const* font,
    struct ToriRS_SoundBank* bank,
    int patch_id);

/* One of its regions asks for a filter, which is left out. */
bool
ToriRS_Sf2_HasFilters(struct ToriRS_Sf2 const* font);

#endif
