#ifndef DAT1_MUSIC_H
#define DAT1_MUSIC_H

/*
 * What a world of 2004 plays, besides what is in its cache.
 *
 * Its songs are General MIDI files and its cache has no instruments: the player's own
 * system had them. The instruments here are a SoundFont's, and where that is, the
 * profile says (RevConfig [music]): a file of the server's web port, or of this machine.
 *
 * A build from before on-demand (225) has no songs in its cache either. It names a song,
 * with a checksum, and the file is on the web port ("/<name>_<checksum>.mid"); a jingle
 * comes whole in its packet. Both become ids here, which the music player and
 * CreateTask_MusicLoad take like any other.
 *
 * All this is the provider's (CacheProvider) that the songs are loaded with, which must be
 * a dat1 one. Nothing here knows a client.
 */

#include <stdbool.h>
#include <stdint.h>

struct CacheProvider;
struct Dat1Music;

/* `web_path`: "/client/font.sf2"; `file`: on this machine, and used instead when there is
 * one. "" of both: no music. */
void
Dat1_MusicSetFont(
    struct CacheProvider* provider,
    char const* web_path,
    char const* file);

/* The song that a server of 225 names so (MIDI_SONG): for TORIRS_MUSIC_SOURCE_TRACK.
 * `crc` and `length` are of the file as it is stored. The same three give the same id. */
int
Dat1_MusicNamedSong(
    struct CacheProvider* provider,
    char const* name,
    uint32_t crc,
    int length);

/* The jingle of a packet of 225 (MIDI_JINGLE): bzip2 without its head, of `unpacked`
 * bytes; copied. For TORIRS_MUSIC_SOURCE_JINGLE. Only the last one is kept, until it is
 * loaded. */
int
Dat1_MusicSentJingle(
    struct CacheProvider* provider,
    uint8_t const* packed,
    int size,
    int unpacked);

/* ---- for the loader and the provider ---- */

/* An id from here on is one of the two above; the ids of a cache are below 65536. */
#define DAT1_MUSIC_NAMED 0x10000
#define DAT1_MUSIC_SENT 0x20000

struct Dat1NamedSong
{
    char name[64];
    uint32_t crc;
    int length;
};

struct Dat1Music
{
    char font_path[256];
    char font_file[256];
    /* It was asked for and is not to be had: said once, and no song asks again. */
    bool font_absent;

    struct Dat1NamedSong* songs;
    int song_count;
    int song_capacity;

    int sent_id;
    uint8_t* sent; /* NULL: loaded, or there was none */
    int sent_size;
    int sent_unpacked;
};

/* Of a dat1 provider, made on first use. */
struct Dat1Music*
Dat1_MusicOf(struct CacheProvider* provider);

/* NULL is fine. */
void
Dat1_MusicFree(struct Dat1Music* music);

/* Bytes that bzip2 packed and whose head was left off, unpacked: ToriMem_Assets', or NULL. */
uint8_t*
Dat1_MusicUnpack(
    uint8_t const* packed,
    int size,
    int unpacked);

#endif
