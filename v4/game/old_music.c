#include "game/old_music.h"

#include "configs/configs.h"
#include "engine/dat1/dat1_music.h"
#include "game/core.h"
#include "game/rs_old_music.h"
#include "net/rev/revpacket.h"
#include "revconfig/revconfig_profile.h"
#include "revision/revision.h"
#include "sound/sound.h"

#include <assert.h>
#include <stdlib.h>

enum
{
    NO_SONG = 65535, /* as the server says it */
    /* What the client of 225 says of the title's song, before a server has told it of any. */
    TITLE_CRC = 12345678,
    TITLE_LENGTH = 40000
};

static bool
has_old_music(struct GameCore const* core)
{
    struct RevConfigMusicItem const* const music = &core->revision->profile.music;

    return core->sound && core->revision->cache.epoch == RSCACHE_EPOCH_DAT1 &&
           !core->revision->lowmem.on && (music->soundfont[0] || music->soundfont_file[0]);
}

void
GameCore_OpenOldMusic(struct GameCore* core)
{
    struct RevConfigMusicItem const* const music = &core->revision->profile.music;

    if( !has_old_music(core) )
        return;
    RevConfigProfile_RequireMusic(&core->revision->profile);
    Dat1_MusicSetFont(Configs_Provider(core->configs), music->soundfont, music->soundfont_file);
    Sound_UseOldSongs(
        core->sound,
        &(struct OldMusicRules){ .song_waits_for_jingle = music->song_waits_for_jingle == 1,
                                 .songs_repeat = music->songs_repeat == 1 });
    Sound_SetMusicLevel(
        core->sound, 0); /* until the server says his setting: the title has a song */
}

void
GameCore_PlayTitleSong(struct GameCore* core)
{
    char const* const song = core->revision->profile.music.title_song;
    int id;

    assert(core);
    if( !has_old_music(core) || !song[0] )
        return;
    /* A number of the cache's songs, or the name of a file. */
    if( song[0] >= '0' && song[0] <= '9' )
        id = atoi(song);
    else
        id = Dat1_MusicNamedSong(Configs_Provider(core->configs), song, TITLE_CRC, TITLE_LENGTH);
    Sound_PlayTitleSong(core->sound, id);
}

bool
GameCore_PlayOldSong(
    struct GameCore* core,
    struct PktMidiSong const* packet)
{
    if( !has_old_music(core) )
        return false;
    if( packet->name )
        Sound_PlayOldSong(
            core->sound,
            Dat1_MusicNamedSong(
                Configs_Provider(core->configs), packet->name, packet->crc, packet->length));
    else
        Sound_PlayOldSong(core->sound, packet->id == NO_SONG ? -1 : packet->id);
    return true;
}

bool
GameCore_PlayOldJingle(
    struct GameCore* core,
    struct PktMidiJingle const* packet)
{
    if( !has_old_music(core) )
        return false;
    Sound_PlayOldJingle(
        core->sound,
        packet->data ? Dat1_MusicSentJingle(
                           Configs_Provider(core->configs),
                           packet->data,
                           packet->data_size,
                           packet->unpacked)
                     : packet->id,
        packet->delay);
    return true;
}

void
GameCore_SetOldMusicLevel(
    struct GameCore* core,
    int level)
{
    if( has_old_music(core) )
        Sound_SetMusicLevel(core->sound, level);
}
