#include "audio/torirs_midi_song.h"

#include "audio/torirs_midi_file.h"
#include "audio/torirs_midi_synth.h"
#include "mem/torimem_rscache.h"

#include <assert.h>
#include <rscache.h>
#include <string.h>

enum
{
    DRUM_CHANNEL = 9,
    DRUM_BANK = 128,
    /* Where the synth has a channel's drums: bank 1 of the low controller. */
    DRUM_PATCHES = 1 << 7
};

/* What is played on each channel. */
struct SongChannel
{
    int bank;
    int patch_id;
};

static void
note_played(
    struct RSCache_MusicSong* song,
    int* capacity,
    int patch_id,
    int note,
    int tick)
{
    struct RSCache_MusicSongPatch* patch = NULL;

    for( int i = 0; i < song->patch_count && !patch; i++ )
        if( song->patches[i].patch_id == patch_id )
            patch = &song->patches[i];
    if( !patch )
    {
        if( song->patch_count == *capacity )
        {
            *capacity = *capacity ? *capacity * 2 : 16;
            song->patches =
                RSCACHE_REALLOC(song->patches, (size_t)*capacity * sizeof(*song->patches));
            assert(song->patches);
        }
        patch = &song->patches[song->patch_count++];
        memset(patch, 0, sizeof(*patch));
        patch->patch_id = patch_id;
        patch->first_tick = tick;
    }
    patch->notes[note >> 3] |= (uint8_t)(1u << (note & 7));
}

/* A MIDI file may lie in a RIFF one ("RMID", its first chunk "data"), and one of the songs of
 * LostCity does: past what is around it. */
static uint8_t const*
unwrapped(
    uint8_t const* midi,
    int* size)
{
    if( *size < 20 || memcmp(midi, "RIFF", 4) != 0 || memcmp(midi + 8, "RMIDdata", 8) != 0 )
        return midi;
    *size -= 20;
    return midi + 20;
}

struct RSCache_MusicSong*
ToriRS_MidiSong_New(
    uint8_t const* midi,
    int size)
{
    struct ToriRS_MidiFile file;
    struct SongChannel channels[TORIRS_MIDI_CHANNELS];
    struct RSCache_MusicSong* song;
    int capacity = 0;
    int track;

    assert(midi);
    midi = unwrapped(midi, &size);
    if( !ToriRS_MidiFile_Open(&file, midi, size) )
        return NULL;
    song = RSCACHE_CALLOC(1, sizeof(*song));
    assert(song);
    song->midi = RSCACHE_MALLOC((size_t)size);
    assert(song->midi);
    memcpy(song->midi, midi, (size_t)size);
    song->midi_size = size;
    song->track_count = file.track_count;
    song->division = file.division;

    for( int i = 0; i < TORIRS_MIDI_CHANNELS; i++ )
        channels[i].bank = channels[i].patch_id = i == DRUM_CHANNEL ? DRUM_PATCHES : 0;
    while( (track = ToriRS_MidiFile_NextTrack(&file)) >= 0 )
    {
        int const tick = file.track_tick[track];
        int event = 0;
        struct SongChannel* channel;
        int first;
        int second;

        if( ToriRS_MidiFile_ReadEvent(&file, track, &event) != TORIRS_MIDI_EVENT_CHANNEL )
            continue;
        channel = &channels[event & 15];
        first = event >> 8 & 127;
        second = event >> 16 & 127;
        /* As the synth's dispatch_event and dispatch_controller. */
        if( (event & 0xF0) == 0x90 && second > 0 )
            note_played(song, &capacity, channel->patch_id, first, tick);
        else if( (event & 0xF0) == 0xC0 )
            channel->patch_id = channel->bank + first;
        else if( (event & 0xF0) == 0xB0 && first == 0 )
            channel->bank = (second << 14) + (channel->bank & ~(127 << 14));
        else if( (event & 0xF0) == 0xB0 && first == 32 )
            channel->bank = (second << 7) + (channel->bank & ~(127 << 7));
    }
    return song;
}

int
ToriRS_MidiSong_PresetOf(
    struct ToriRS_Sf2 const* font,
    int patch_id)
{
    int const program = patch_id & 127;
    int const variation = patch_id >> 14;
    int preset;

    assert(font);
    assert(patch_id >= 0);
    if( (patch_id >> 7 & 127) == DRUM_PATCHES >> 7 )
    {
        preset = ToriRS_Sf2_FindPreset(font, DRUM_BANK, program);
        return preset >= 0 ? preset : ToriRS_Sf2_FindPreset(font, DRUM_BANK, 0);
    }
    preset = ToriRS_Sf2_FindPreset(font, variation, program);
    return preset >= 0 ? preset : ToriRS_Sf2_FindPreset(font, 0, program);
}
