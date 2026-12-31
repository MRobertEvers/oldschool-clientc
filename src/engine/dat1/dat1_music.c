#include "engine/dat1/dat1_music.h"

#include "engine/dat1/dat1_buildcache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <string.h>

/* No song is as large (the 2004 client takes none of more than 2 MB either). */
#define DAT1_SONG_BYTES_MAX (2 * 1000 * 1000)

struct Dat1Music*
Dat1_MusicOf(struct CacheProvider* provider)
{
    struct Dat1BuildCache* const bc = (struct Dat1BuildCache*)provider;

    assert(provider);
    if( !bc->music )
    {
        bc->music = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*bc->music));
        assert(bc->music);
    }
    return bc->music;
}

void
Dat1_MusicFree(struct Dat1Music* music)
{
    if( !music )
        return;
    ToriMem_Free(ToriMem_Assets(), music->songs);
    ToriMem_Free(ToriMem_Assets(), music->sent);
    ToriMem_Free(ToriMem_Assets(), music);
}

void
Dat1_MusicSetFont(
    struct CacheProvider* provider,
    char const* web_path,
    char const* file)
{
    struct Dat1Music* const music = Dat1_MusicOf(provider);

    assert(web_path);
    assert(file);
    snprintf(music->font_path, sizeof(music->font_path), "%s", web_path);
    snprintf(music->font_file, sizeof(music->font_file), "%s", file);
    music->font_absent = false;
}

int
Dat1_MusicNamedSong(
    struct CacheProvider* provider,
    char const* name,
    uint32_t crc,
    int length)
{
    struct Dat1Music* const music = Dat1_MusicOf(provider);
    struct Dat1NamedSong* song;

    assert(name);
    for( int i = 0; i < music->song_count; i++ )
        if( music->songs[i].crc == crc && music->songs[i].length == length &&
            strcmp(music->songs[i].name, name) == 0 )
            return DAT1_MUSIC_NAMED + i;
    if( music->song_count == music->song_capacity )
    {
        music->song_capacity = music->song_capacity ? music->song_capacity * 2 : 16;
        music->songs = ToriMem_Realloc(
            ToriMem_Assets(), music->songs, (size_t)music->song_capacity * sizeof(*music->songs));
        assert(music->songs);
    }
    song = &music->songs[music->song_count];
    snprintf(song->name, sizeof(song->name), "%s", name);
    song->crc = crc;
    song->length = length;
    return DAT1_MUSIC_NAMED + music->song_count++;
}

int
Dat1_MusicSentJingle(
    struct CacheProvider* provider,
    uint8_t const* packed,
    int size,
    int unpacked)
{
    struct Dat1Music* const music = Dat1_MusicOf(provider);

    assert(packed);
    assert(size >= 0);
    ToriMem_Free(ToriMem_Assets(), music->sent);
    music->sent = ToriMem_Memdup(ToriMem_Assets(), packed, (size_t)size);
    music->sent_size = size;
    music->sent_unpacked = unpacked;
    music->sent_id = (music->sent_id + 1) & 0xFFFF;
    return DAT1_MUSIC_SENT + music->sent_id;
}

uint8_t*
Dat1_MusicUnpack(
    uint8_t const* packed,
    int size,
    int unpacked)
{
    uint8_t* data;

    assert(packed);
    if( size <= 0 || unpacked <= 0 || unpacked > DAT1_SONG_BYTES_MAX )
        return NULL;
    data = ToriMem_Alloc(ToriMem_Assets(), (size_t)unpacked);
    assert(data);
    if( (int)RSCache_CompressionBzipDecompress(data, unpacked, (uint8_t*)packed, size) == unpacked )
        return data;
    ToriMem_Free(ToriMem_Assets(), data);
    return NULL;
}
