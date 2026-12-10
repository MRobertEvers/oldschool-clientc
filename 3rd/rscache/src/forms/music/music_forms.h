#ifndef RSCACHE_FORMS_MUSIC_FORMS_H
#define RSCACHE_FORMS_MUSIC_FORMS_H

/*
 * The music area's canonical forms (src/forms/README.md): one const struct of
 * function pointers per byte layout. A form takes bytes and hands back the
 * record; it never sees a profile. The revision tables
 * (src/revisions/slots/slots_music.h) say which revision calls which.
 *
 *   RSCACHE_JMID_V1           music tracks (index 6) and jingles (index 11):
 *                             column-packed MIDI, header in the last three
 *                             bytes (jmid_v1.c, sharing jmid_parts.c).
 *   RSCACHE_PATCH_V1          music patches (index 15) (patch_v1.c).
 *   RSCACHE_VORBIS_SHARED_V1  music samples (index 14): archive 0 is a Vorbis
 *                             setup shared by every other archive, which is a
 *                             20-byte header plus laced packets. The decoder
 *                             is the sound area's (src/datatypes/sound_vorbis.*);
 *                             this form only names its entry points.
 *
 * The record types stay the public ones in src/datatypes/ so callers and the
 * public RSCache_MusicSong* / RSCache_MusicPatch* entry points are unchanged.
 */

#include "../../datatypes/music_patch.h"
#include "../../datatypes/music_song.h"
#include "../../datatypes/sound_vorbis.h"

#include <stdbool.h>

/** A song layout: the one-call decode, the stepped decode, and the frees. */
struct RSCache_SongForm
{
    const char* name;

    /** Decode one archive; NULL if it is malformed. */
    struct RSCache_MusicSong* (*new_decode)(
        const char* data,
        int data_size);

    /** The same decode in steps (see RSCache_MusicSongDecodeNew). The archive
     *  is borrowed until decode_free. */
    struct RSCache_MusicSongDecode* (*decode_new)(
        const char* data,
        int data_size);
    bool (*decode_step)(
        struct RSCache_MusicSongDecode* decode,
        int unit_budget);
    struct RSCache_MusicSong* (*decode_take)(struct RSCache_MusicSongDecode* decode);
    /** NULL is accepted. */
    void (*decode_free)(struct RSCache_MusicSongDecode* decode);

    /** NULL is accepted. */
    void (*free)(struct RSCache_MusicSong* song);
};

/** A patch layout. */
struct RSCache_PatchForm
{
    const char* name;

    /** Decode one archive; NULL if it is malformed. */
    struct RSCache_MusicPatch* (*new_decode)(
        const char* data,
        int data_size);
    /** NULL is accepted. */
    void (*free)(struct RSCache_MusicPatch* patch);
};

/** A music-sample packaging: how the setup and the samples are decoded. */
struct RSCache_MusicSampleForm
{
    const char* name;

    /** The shared setup (music samples archive 0). */
    struct RSCache_VorbisSetup* (*setup_new_decode)(
        const char* data,
        int data_size);
    void (*setup_free)(struct RSCache_VorbisSetup* setup);

    /** One sample archive against the shared setup. */
    struct RSCache_AudioSample* (*sample_new_decode)(
        const struct RSCache_VorbisSetup* setup,
        const char* data,
        int data_size);
    struct RSCache_VorbisSampleDecode* (*sample_decode_new)(
        const struct RSCache_VorbisSetup* setup,
        const char* data,
        int data_size);
    bool (*sample_decode_step)(
        struct RSCache_VorbisSampleDecode* decode,
        int frame_budget);
    struct RSCache_AudioSample* (*sample_decode_take)(struct RSCache_VorbisSampleDecode* decode);
    void (*sample_decode_free)(struct RSCache_VorbisSampleDecode* decode);
    void (*sample_free)(struct RSCache_AudioSample* sample);
};

extern const struct RSCache_SongForm RSCACHE_JMID_V1;
extern const struct RSCache_PatchForm RSCACHE_PATCH_V1;
extern const struct RSCache_MusicSampleForm RSCACHE_VORBIS_SHARED_V1;

/* The forms' functions, for the public entry points in src/datatypes/
 * (compiled after the forms) to forward to. */

struct RSCache_MusicSong*
jmid_v1_decode(
    const char* data,
    int data_size);

struct RSCache_MusicSongDecode*
jmid_v1_decode_new(
    const char* data,
    int data_size);

/* Shared by every jmid layout (jmid_parts.c). */
bool
jmid_decode_step(
    struct RSCache_MusicSongDecode* decode,
    int unit_budget);

struct RSCache_MusicSong*
jmid_decode_take(struct RSCache_MusicSongDecode* decode);

void
jmid_decode_free(struct RSCache_MusicSongDecode* decode);

void
jmid_song_free(struct RSCache_MusicSong* song);

struct RSCache_MusicPatch*
patch_v1_decode(
    const char* data,
    int data_size);

/* The patch record's free, shared by every patch layout. */
void
patch_record_free(struct RSCache_MusicPatch* patch);

#endif
