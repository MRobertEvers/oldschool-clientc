/* What is heard: each packet calls the one function for it (sound_changes.h). */
#include "game/core.h"
#include "game/music_2004.h"
#include "game/sound_changes.h"
#include "net/rev/revpacket.h"

#include <assert.h>

bool
GameCore_HandleSoundPacket(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    assert(core);
    assert(packet);
    switch( packet->packet_type )
    {
    case PKT_NAME_SYNTH_SOUND:
        GameCore_PlaySound(
            core, packet->_synth_sound.id, packet->_synth_sound.loops, packet->_synth_sound.delay);
        return true;
    case PKT_NAME_MIDI_SONG:
        if( GameCore_PlaySong2004(core, &packet->_midi_song) )
            return true;
        GameCore_PlaySong(
            core,
            packet->_midi_song.id,
            -1,
            packet->_midi_song.fade_out_ms,
            packet->_midi_song.fade_in_ms);
        return true;
    case PKT_NAME_MIDI_SONG_WITHSECONDARY:
        GameCore_PlaySong(
            core,
            packet->_midi_song_with_secondary.primary_id,
            packet->_midi_song_with_secondary.secondary_id,
            packet->_midi_song_with_secondary.fade_out_ms,
            packet->_midi_song_with_secondary.fade_in_ms);
        return true;
    case PKT_NAME_MIDI_SWAP:
        GameCore_SwapSong(core, packet->_midi_swap.fade_out_ms, packet->_midi_swap.fade_in_ms);
        return true;
    case PKT_NAME_MIDI_SONG_STOP:
        GameCore_StopSong(core, packet->_midi_song_stop.fade_out_ms);
        return true;
    case PKT_NAME_MIDI_JINGLE:
        if( GameCore_PlayJingle2004(core, &packet->_midi_jingle) )
            return true;
        /* How long it lasts, the packet says too; its notes say it better. */
        GameCore_PlayJingle(core, packet->_midi_jingle.id);
        return true;
    case PKT_NAME_AMBIENTSOUND_START:
        GameCore_SetAmbience(
            core, packet->_ambientsound_start.id, packet->_ambientsound_start.fade_ms);
        return true;
    case PKT_NAME_AMBIENTSOUND_STOP:
        GameCore_SetAmbience(core, -1, packet->_ambientsound_stop.fade_ms);
        return true;
    default:
        return false;
    }
}
