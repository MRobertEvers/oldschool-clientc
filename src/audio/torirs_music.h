#ifndef SRC_AUDIO_TORIRS_MUSIC_H
#define SRC_AUDIO_TORIRS_MUSIC_H

#include "audio/torirs_audio.h"
#include "audio/torirs_midi_synth.h"
#include "audio/torirs_soundbank.h"

#include <stdbool.h>
#include <stdint.h>

struct RSCache_MusicSong;
struct RSCache_VorbisSetup;

/*
 * The music player: what song is playing, what is loading, and how loud.
 *
 * The server names a song; everything else is the client's problem. Getting
 * from an id to sound means decoding a column-packed MIDI, reading the
 * instrument manifest it carries, loading each of those patches and each sample
 * each patch's *used* notes reference, and only then starting the sequencer.
 * That is a dozen or more cache reads, so it is asynchronous and lives in a
 * task; this holds the state that task fills and the state playback needs.
 *
 * ## An asset the backend pulls
 *
 * A four-minute track at 22050 stereo is ~21MB of PCM, so it cannot be resident
 * the way an effect is. It is still an *asset*: ASSET_LOAD publishes the synth
 * as a `ToriRS_AudioSource`, VOICE_START plays it with a loop condition,
 * VOICE_UPDATE fades it and ASSET_UNLOAD retires it -- the same four verbs a
 * sound effect uses. Only where the samples come from differs: the backend
 * pulls each block out of the synth as it plays it.
 *
 * It used to be a push stream, with the synth run once per tick into a scratch
 * block and the game sizing its own lookahead from a headroom number. That made
 * the game a real-time producer feeding a consumer on a different clock, so a
 * slow frame was an audible gap. Pulling deletes the buffer that was being
 * under-filled: the backend asks for exactly the frames it is about to play, at
 * the moment it plays them, and there is nothing left to run dry.
 *
 * ## Jingles
 *
 * A jingle is a short track from a different cache index that interrupts the
 * song and hands back when it ends. The song's id is remembered rather than its
 * state -- the reference restarts the song from the top afterwards, and so does
 * this, because nothing in the song format records a resume point.
 */

enum ToriRS_MusicState
{
    TORIRS_MUSIC_IDLE = 0,
    /** A load task is walking the cache for this song. */
    TORIRS_MUSIC_LOADING,
    TORIRS_MUSIC_PLAYING,
    /** Fading the old song out before the new one starts. */
    TORIRS_MUSIC_FADING,
};

/** Which cache index a song id refers to. */
enum ToriRS_MusicSource
{
    TORIRS_MUSIC_SOURCE_TRACK = 0,
    TORIRS_MUSIC_SOURCE_JINGLE,
};

/** Patch ids retained for the song currently loaded. */
#define TORIRS_MUSIC_MAX_PATCHES 64

/* The generator-backed music player owns one dedicated mixer asset and voice.
 * Keep their ids public to its regression tests; ordinary game code still goes
 * through ToriRS_Music_* rather than issuing commands against them directly. */
#define TORIRS_MUSIC_ASSET_ID 0x40000000
#define TORIRS_MUSIC_VOICE_ID 0x40000000

struct ToriRS_MusicPlayer
{
    struct ToriRS_SoundBank bank;
    struct ToriRS_MidiSynth synth;

    /**
     * The backend's render exclusion, or a zeroed handle where the backend has
     * no device thread.
     *
     * The player is a pull source: the mixer holds `music_source_render` with
     * this player as its ctx, so on a callback backend the device thread is
     * inside `synth` whenever a song is sounding. Every path here that tears
     * the synth down or rewires it therefore holds this first. Set once, by
     * ToriRS_Music_SetExclusion, before any song is installed.
     */
    struct ToriRS_AudioExclusion exclusion;


    enum ToriRS_MusicState state;

    /** What is sounding now. -1 when nothing is. */
    int current_song;
    enum ToriRS_MusicSource current_source;
    bool current_loop;
    /** Owned; the synth reads its `midi` bytes for as long as it plays. */
    struct RSCache_MusicSong* song;
    int retained_patches[TORIRS_MUSIC_MAX_PATCHES];
    int retained_count;

    /** What has been asked for but not started. */
    bool has_request;
    int request_song;
    enum ToriRS_MusicSource request_source;
    bool request_loop;
    int request_fade_out_ms;
    int request_fade_in_ms;
    /** Not 0: the fade-out goes down by so many decibels, as many in each
     *  part of its time, rather than in a straight line to silence. */
    int request_fade_out_db;
    /** A stop with no fade-out, waiting for the tick to retire the song. A
     *  stop request carries no song, so neither the fade path nor the
     *  retire-before-load path would ever act on it. */
    bool stop_pending;

    /** Song to return to when a jingle ends. -1 for none. */
    int resume_song;
    bool resume_loop;

    /**
     * The tonal variant MIDI_SWAP crossfades to. -1 when none is queued.
     *
     * Pre-queued by MIDI_SONG_WITHSECONDARY so the variant's soundfont can be
     * loaded before the swap is asked for. A swap exchanges this with
     * `current_song`, so swapping twice returns to where it started -- the
     * reference calls it hot-swapping "at any point", not a one-way move.
     */
    int secondary_song;
    /**
     * Tick the next installed song should start at rather than 0.
     *
     * The point of a swap is that the phrase does not restart, so the incoming
     * variant has to pick up where the outgoing one had got to. Cleared once
     * consumed, because an ordinary song change must start from the top.
     */
    int request_resume_tick;

    /** Stream id in the mixer, and whether it is open. */
    int stream_id;
    bool stream_open;
    /** The stream was closed where there was no command queue (an install
     *  from the load task): the next tick queues its ASSET_UNLOAD, before
     *  anything opens it again. */
    bool unload_pending;
    /** 0..TORIRS_AUDIO_VOLUME_MAX, the music setting. */
    int volume;
    /** Ticks left of a fade-out before the pending request starts. */
    int fade_ticks;
    /** Fade-in the next stream open should use. Recorded at install time
     *  because the loader has no command queue to open the stream with. */
    int pending_fade_in_ms;

    /* Counters for the debug readout. */
    int reported_drops;
    int songs_started;
    int songs_failed;
    int frames_pushed;
};

void
ToriRS_Music_Init(struct ToriRS_MusicPlayer* player);

/**
 * Hand the player the backend's render exclusion.
 *
 * Call once at startup with `PlatformAudio_Exclusion(audio)`. Without it the
 * player keeps a zeroed handle, which is correct only for a backend that
 * renders on the frame loop; on SDL2 or Android, leaving it unset races the
 * device thread against every song change.
 */
void
ToriRS_Music_SetExclusion(
    struct ToriRS_MusicPlayer* player,
    struct ToriRS_AudioExclusion exclusion);

/**
 * Size the synth's render scratch for a device block of `frames`.
 *
 * The synth is pulled from inside the backend's render, so on a callback
 * backend growing it happens on the device thread. Call once at startup with
 * the device's block size.
 */
void
ToriRS_Music_Reserve(
    struct ToriRS_MusicPlayer* player,
    int frames);

/** Free the bank, the synth, the song and the scratch. */
void
ToriRS_Music_Free(struct ToriRS_MusicPlayer* player);

/**
 * Ask for a song.
 *
 * `fade_out_ms` fades whatever is playing before the switch; `fade_in_ms` fades
 * the new one up. Asking for the song already playing is a no-op, which is what
 * makes it safe for the server to resend the same id on every region change.
 */
void
ToriRS_Music_Request(
    struct ToriRS_MusicPlayer* player,
    int song_id,
    enum ToriRS_MusicSource source,
    bool loop,
    int fade_out_ms,
    int fade_in_ms);

/**
 * The same for a client that decides itself when a jingle is over (2004,
 * game/rs_old_music.h): whatever plays goes down by `fade_out_db` first (0: it
 * ends at once), in decibels, and the new song begins at its full volume.
 * Asked for in the middle of such a fade, the fade goes on. And a song that
 * plays, asked for again right after another one (a server that repeats it: it
 * sends a song of silence, and in the same tick the song again, when it thinks
 * the song is over, which is as many seconds too soon as the fade before the
 * song took), is played to its end and then once more. No song comes
 * back by itself after a jingle, and a jingle that plays begins again.
 */
void
ToriRS_Music_RequestOld(
    struct ToriRS_MusicPlayer* player,
    int song_id,
    enum ToriRS_MusicSource source,
    bool loop,
    int fade_out_db,
    int fade_out_ms);

/** What is installed from now on is General MIDI, on a SoundFont. */
void
ToriRS_Music_SetGeneralMidi(struct ToriRS_MusicPlayer* player);

/** Stop, with an optional fade. */
void
ToriRS_Music_Stop(
    struct ToriRS_MusicPlayer* player,
    int fade_out_ms);

/** Set the music volume, 0..TORIRS_AUDIO_VOLUME_MAX. */
/**
 * Pre-queue a tonal variant of the current song for a later MIDI_SWAP.
 *
 * Recording it does not load it; the load happens when the swap is asked for.
 * Pass -1 to forget the variant.
 */
void
ToriRS_Music_SetSecondary(
    struct ToriRS_MusicPlayer* player,
    int song_id);

/**
 * Crossfade to the pre-queued variant, keeping the playback position.
 *
 * A no-op when nothing is queued or nothing is playing, which is what the
 * reference does. The outgoing song becomes the new secondary, so a second
 * swap comes back.
 */
void
ToriRS_Music_Swap(
    struct ToriRS_MusicPlayer* player,
    int fade_out_ms,
    int fade_in_ms);

void
ToriRS_Music_SetVolume(
    struct ToriRS_MusicPlayer* player,
    int volume,
    struct ToriRS_AudioQueue* out);

/**
 * True when a request is due to load now: one is held, it names a song, and
 * no fade-out is still running. Asked every tick; the caller wants the song
 * through the assets table (ASSET_KIND_MUSIC), which holds the one loader of
 * the kind -- a newer request replaces an older one whose loader runs, and
 * the older's install is refused below.
 */
bool
ToriRS_Music_TakeLoadRequest(
    struct ToriRS_MusicPlayer* player,
    int* out_song,
    enum ToriRS_MusicSource* out_source);

/**
 * Install a loaded song and start it.
 *
 * Takes ownership of `song`. `patch_ids`/`patch_count` are what the loader
 * retained in the bank, so the player can release them when the song ends.
 * A song that is no longer the one requested (a newer request came while it
 * loaded) is not installed: it is freed and its patches released. `out` may
 * be NULL (the load task has no queue): a stream that had to close then
 * queues its ASSET_UNLOAD on the next tick.
 */
void
ToriRS_Music_Installed(
    struct ToriRS_MusicPlayer* player,
    int song_id,
    enum ToriRS_MusicSource source,
    struct RSCache_MusicSong* song,
    const int* patch_ids,
    int patch_count,
    struct ToriRS_AudioQueue* out);

/** Report that the load failed, so the request is not retried forever. */
void
ToriRS_Music_LoadFailed(
    struct ToriRS_MusicPlayer* player,
    int song_id);

/**
 * One tick: run fades, synthesise into the stream, retire a finished song.
 *
 * `feedback` says how much room the host has; pass a zeroed struct to
 * synthesise nothing (no device, or a headless run).
 */
void
ToriRS_Music_Tick(
    struct ToriRS_MusicPlayer* player,
    const struct ToriRS_AudioFeedback* feedback,
    struct ToriRS_AudioQueue* out);

#endif
