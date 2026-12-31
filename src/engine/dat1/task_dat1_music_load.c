#include "audio/torirs_midi_song.h"
#include "audio/torirs_music.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_music.h"
#include "engine/dat1/dat1_soundfont.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/dat1/web_file.h"
#include "engine/store_read.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"

#include <assert.h>
#include <miniz.h>
#include <rscache.h>
#include <stdio.h>
#include <string.h>

/*
 * Make a song of 2004 playable: the MIDI file, then the instruments it plays, out of a
 * SoundFont (engine/dat1/dat1_music.h says where each of the two may be; dat1_soundfont.h
 * how little of the second is read). It is little work: a third of a millisecond for the
 * largest song there is.
 */

/* The server of 225 states the checksum of a song. The client knows that of the title's
 * song before any server has spoken, and says this number. */
#define DAT1_CRC_UNKNOWN 12345678u

static bool
has_crc(
    struct WebFile const* file,
    uint8_t const* data,
    int size)
{
    return file->crc == DAT1_CRC_UNKNOWN ||
           (uint32_t)mz_crc32(MZ_CRC32_INIT, data, (size_t)size) == file->crc;
}

/* ---- one song ------------------------------------------------------------------- */

struct Task_Dat1MusicLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    struct ToriRS_MusicPlayer* player;
    int song_id;
    enum ToriRS_MusicSource source;

    struct StoreRead read;
    struct WebFile file;
    struct RSCache_MusicSong* song;
    struct Dat1SoundFont font;
    /* The parts of the font that were kept are not all there: it is fetched again. */
    bool missed;

    int retained[TORIRS_MUSIC_MAX_PATCHES];
    int retained_count;
};

static struct RSCache_MusicSong*
song_of_packed(
    uint8_t const* packed,
    int size,
    int unpacked)
{
    struct RSCache_MusicSong* song = NULL;
    uint8_t* const midi = Dat1_MusicUnpack(packed, size, unpacked);

    if( midi )
        song = ToriRS_MidiSong_New(midi, unpacked);
    ToriMem_Free(ToriMem_Assets(), midi);
    return song;
}

/* A song's file on the web port: how long it is unpacked, four bytes, then bzip2. */
static struct RSCache_MusicSong*
song_of_web_file(struct WebFile const* file)
{
    uint8_t const* const data = file->data;

    if( !data || file->size <= 4 || data[0] >= 0x80 )
        return NULL;
    return song_of_packed(
        data + 4, file->size - 4, data[0] << 24 | data[1] << 16 | data[2] << 8 | data[3]);
}

static struct RSCache_MusicSong*
song_of_packet(
    struct Dat1Music* music,
    int song_id)
{
    struct RSCache_MusicSong* song;

    /* Another jingle came since. */
    if( !music->sent || music->sent_id != song_id - DAT1_MUSIC_SENT )
        return NULL;
    song = song_of_packed(music->sent, music->sent_size, music->sent_unpacked);
    ToriMem_Free(ToriMem_Assets(), music->sent);
    music->sent = NULL;
    return song;
}

static struct RSCache_MusicSong*
song_of_cache(struct StoreRead const* read)
{
    int size = 0;
    char const* const midi = StoreRead_Dat1(read, &size);

    return midi ? ToriRS_MidiSong_New((uint8_t const*)midi, size) : NULL;
}

/* A letter, a digit or '_'? The rest of a name may not be part of a path. */
static bool
is_plain_name(char const* name)
{
    if( !name[0] )
        return false;
    for( ; *name; name++ )
        if( !((*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z') ||
              (*name >= '0' && *name <= '9') || *name == '_') )
            return false;
    return true;
}

static void
web_file_of_song(
    struct Dat1NamedSong const* song,
    struct WebFile* file)
{
    memset(file, 0, sizeof(*file));
    snprintf(file->path, sizeof(file->path), "/%s_%d.mid", song->name, (int)song->crc);
    snprintf(file->record, sizeof(file->record), "song-%.40s-%08x.mid", song->name, song->crc);
    file->is_good = has_crc;
    file->crc = song->crc;
}

/* The instruments the song plays, into the player's bank, but for their samples. */
static void
take_instruments(struct Task_Dat1MusicLoad* task)
{
    struct ToriRS_Sf2 const* const font = &task->font.font;
    struct ToriRS_SoundBank* const bank = &task->player->bank;

    for( int i = 0; i < task->song->patch_count && task->retained_count < TORIRS_MUSIC_MAX_PATCHES;
         i++ )
    {
        struct RSCache_MusicSongPatch const* const played = &task->song->patches[i];
        int const preset = ToriRS_MidiSong_PresetOf(font, played->patch_id);

        if( preset < 0 )
            continue;
        ToriRS_Sf2_AddPreset(font, preset, played->notes, bank, played->patch_id);
        ToriRS_SoundBank_RetainPatch(bank, played->patch_id);
        task->retained[task->retained_count++] = played->patch_id;
    }
}

static void
bind_samples(struct Task_Dat1MusicLoad* task)
{
    struct ToriRS_SoundBank* const bank = &task->player->bank;

    for( int i = 0; i < task->retained_count; i++ )
        ToriRS_SoundBank_ResolvePatch(bank, ToriRS_SoundBank_FindPatch(bank, task->retained[i]));
}

static enum ToriRS_TaskStep
Task_Dat1MusicLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat1MusicLoad* const task = (struct Task_Dat1MusicLoad*)task_base;
    struct Dat1Music* const music = Dat1_MusicOf(&task->bc->base);

    PT_BEGIN(&task->pt);

    if( music->font_absent || (!music->font_path[0] && !music->font_file[0]) )
        goto done;

    /* 1. The song. */
    if( task->song_id >= DAT1_MUSIC_SENT )
        task->song = song_of_packet(music, task->song_id);
    else if( task->song_id >= DAT1_MUSIC_NAMED )
    {
        assert(task->song_id - DAT1_MUSIC_NAMED < music->song_count);
        if( is_plain_name(music->songs[task->song_id - DAT1_MUSIC_NAMED].name) )
        {
            web_file_of_song(&music->songs[task->song_id - DAT1_MUSIC_NAMED], &task->file);
            TASK_AWAIT_TASK(task, CreateTask_WebFileLoad(&task->file));
            task->song = song_of_web_file(&task->file);
            ToriMem_Free(ToriMem_Net(), task->file.data);
            task->file.data = NULL;
        }
    }
    else
    {
        TASK_AWAIT_STORE(
            task,
            &task->bc->base,
            &task->read,
            TaskArchiveBytes_SpaceKey(
                TASK_ARCHIVE_DAT1, RSCACHE_DAT1_DISK_TABLE_SOUNDS, task->song_id));
        task->song = song_of_cache(&task->read);
        StoreRead_End(&task->read);
    }
    if( !task->song )
    {
        TORIRS_LOG("music: song %d did not load\n", task->song_id);
        goto done;
    }

    /* 2. The font, and what the song plays of it. */
    TASK_AWAIT_TASK(task, CreateTask_SoundFontOpen(&task->font, music, false));
    if( task->font.bytes )
    {
        take_instruments(task);
        TASK_AWAIT_TASK(
            task,
            CreateTask_SoundFontSamples(
                &task->font,
                &task->player->bank,
                task->retained,
                task->retained_count,
                &task->missed));
    }
    if( task->missed )
    {
        Dat1SoundFont_Clear(&task->font);
        TASK_AWAIT_TASK(task, CreateTask_SoundFontOpen(&task->font, music, true));
        if( task->font.bytes )
            TASK_AWAIT_TASK(
                task,
                CreateTask_SoundFontSamples(
                    &task->font,
                    &task->player->bank,
                    task->retained,
                    task->retained_count,
                    &task->missed));
    }
    if( !task->font.bytes )
    {
        music->font_absent = true;
        TORIRS_REPORT(
            "music: no instruments (%s), so no music\n",
            music->font_path[0] ? music->font_path : music->font_file);
        goto done;
    }
    if( task->font.is_new && ToriRS_Sf2_HasFilters(&task->font.font) )
        TORIRS_LOG("music: this SoundFont has filters, which are left out\n");
    bind_samples(task);

done:
    if( task->song && task->font.bytes && task->retained_count > 0 )
    {
        ToriRS_Music_SetGeneralMidi(task->player);
        ToriRS_Music_Installed(
            task->player,
            task->song_id,
            task->source,
            task->song,
            task->retained,
            task->retained_count,
            NULL);
        task->song = NULL; /* the player's */
    }
    else
    {
        /* So that the samples that did come go with them. */
        bind_samples(task);
        for( int i = 0; i < task->retained_count; i++ )
            ToriRS_SoundBank_ReleasePatch(&task->player->bank, task->retained[i]);
        ToriRS_Music_LoadFailed(task->player, task->song_id);
    }
    /* It plays; only then this. */
    if( task->font.is_new )
        TASK_AWAIT_TASK(task, CreateTask_SoundFontKeep(&task->font));

    PT_END(&task->pt);
}

static void
Task_Dat1MusicLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat1MusicLoad* const task = (struct Task_Dat1MusicLoad*)task_base;

    StoreRead_End(&task->read);
    ToriMem_Free(ToriMem_Net(), task->file.data);
    Dat1SoundFont_Clear(&task->font);
    RSCache_MusicSongFree(task->song);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat1MusicLoad_VTable = {
    .step = Task_Dat1MusicLoad_Step,
    .free = Task_Dat1MusicLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat1MusicLoad(
    struct CacheProvider* provider,
    struct ToriRS_MusicPlayer* player,
    int song_id,
    int source)
{
    struct Task_Dat1MusicLoad* task;

    assert(provider);
    assert(player);
    if( song_id < 0 )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat1MusicLoad_VTable;
    strcpy(task->task.name, "Dat1MusicLoad");
    task->bc = (struct Dat1BuildCache*)provider;
    task->player = player;
    task->song_id = song_id;
    task->source = (enum ToriRS_MusicSource)source;
    PT_INIT(&task->pt);
    return &task->task;
}
