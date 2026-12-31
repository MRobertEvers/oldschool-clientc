#ifndef V4_GAME_SOUND_CHANGES_H
#define V4_GAME_SOUND_CHANGES_H

/*
 * GameCore's work for sound: who hears what. Included by game/ alone.
 *
 *   sound_changes.c   the changes, and the step: Sound says what is to be played, and Scene is told
 *   packets_sound.c   the packets, each of which calls one of them
 *
 * GameCore::sound is NULL when the platform has no mixer. Then all of this does nothing, and
 * nothing is loaded.
 */
#include <stdbool.h>
#include <stdint.h>

struct GameCore;
struct GameWorldTile;
struct RevPacket;
struct ToriRS_Location;
struct World_SeqInfo;

/* At the end of startup, after Scene is there. */
void
GameCore_CreateSound(struct GameCore* core);
/* False: not one of these. (A sound of a zone is the zone's: packets_world.c.) */
bool
GameCore_HandleSoundPacket(
    struct GameCore* core,
    struct RevPacket const* packet);

/* ---- what can change ---- */

/* `delay`: cycles. */
void
GameCore_PlaySound(
    struct GameCore* core,
    int effect,
    int loops,
    int delay);
struct SoundRange
{
    int radius; /* tiles, as in struct PktSoundArea. 0: not said */
    int full_volume_radius;
};
void
GameCore_PlaySoundAt(
    struct GameCore* core,
    struct GameWorldTile at,
    struct SoundRange how,
    int effect,
    int loops,
    int delay);
/* `second` (-1: none): what a MIDI_SWAP changes it for. */
void
GameCore_PlaySong(
    struct GameCore* core,
    int song,
    int second,
    int fade_out_ms,
    int fade_in_ms);
void
GameCore_SwapSong(
    struct GameCore* core,
    int fade_out_ms,
    int fade_in_ms);
void
GameCore_StopSong(
    struct GameCore* core,
    int fade_out_ms);
void
GameCore_PlayJingle(
    struct GameCore* core,
    int jingle);
void
GameCore_SetAmbience(
    struct GameCore* core,
    int id,
    int fade_ms); /* -1: none */

struct SoundVolumes /* 0..100, as the settings have them */
{
    int master;
    int music;
    int effects;
    int area;
};
void
GameCore_SetVolumes(
    struct GameCore* core,
    struct SoundVolumes const* volumes);

/* ---- each told by who changes it ---- */

/* The volumes are among the settings that scripts read and write, and the server by its varps
 * (RS_CS2Host_SyncAudioVarp). After such a change, and before a script's own sound. */
void
GameCore_ApplyVolumeSettings(struct GameCore* core);
/* A frame of an animation with sounds has begun at this position: plays one of them, chosen by
 * weight. */
void
GameCore_PlaySequenceSound(
    struct GameCore* core,
    int seq,
    int frame,
    int view,
    int x,
    int z);
/* What stands on this tile of the map in use is another loc now, `type` as it is shown; NULL:
 * nothing. */
void
GameCore_ReplaceLocSound(
    struct GameCore* core,
    int x,
    int z,
    int level,
    int angle,
    struct ToriRS_Location const* type);
/* The session has ended. */
void
GameCore_StopAllSound(struct GameCore* core);

/* 20 ms. After World's step. */
void
GameCore_StepSound(struct GameCore* core);

/* loc_model_changes.c: the frame of a sequence after so many cycles. `over`: it plays all of it
 * again and again, as a graphic does; else, as a loc does, only its end; -1: it has none, and is
 * over. */
int
GameCore_CalculateSequenceFrame(
    struct World_SeqInfo const* seq,
    uint64_t cycles,
    bool over);

#endif
