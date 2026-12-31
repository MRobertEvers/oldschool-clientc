/* What is heard: the changes, and the step in which Sound says what the mixer is to be told
 * (sound_changes.h). */
#include "game/sound_changes.h"

#include "audio/torirs_midi_file.h"
#include "audio/torirs_music.h"
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/music_2004.h"
#include "game/rs_cs2_host.h"
#include "game/world_changes.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "sound/sound.h"
#include "world/boats.h"
#include "world/effects.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/sequence_timing.h"

#include <assert.h>
#include <rscache.h>

#define CYCLES_A_SECOND 50

void
GameCore_CreateSound(struct GameCore* core)
{
    assert(core);
    assert(core->scene);
    /* The low memory mode of 2004 plays nothing: then there is no Sound at all. */
    if( !core->host->mixer_commands ||
        (core->revision->lowmem.no_sound && core->revision->lowmem.no_music) )
        return;
    core->sound = Sound_New(Configs_Soundscapes(core->configs));
    GameWorld_EnableSoundEvents(core->world);
    Sound_SetSingleEffectRule(core->sound, core->rules.features.effects_monophonic != 0);
    GameCore_InitMusic2004(core);
}

/* ---- the changes ---- */

void
GameCore_PlaySound(
    struct GameCore* core,
    int effect,
    int loops,
    int delay)
{
    if( core->sound )
        Sound_PlayEffect(core->sound, effect, loops, delay, NULL);
}

void
GameCore_PlaySoundAt(
    struct GameCore* core,
    struct GameWorldTile at,
    struct SoundRange how,
    int effect,
    int loops,
    int delay)
{
    struct World const* const map = GameWorld_GetMap(core->world, at.view);
    struct World const* const root = GameWorld_GetRootMap(core->world);
    int x = (at.x - map->_base_tile_x) * 128 + 64;
    int z = (at.z - map->_base_tile_z) * 128 + 64;
    struct SoundPosition place = { .radius = how.radius,
                                   .full_volume_radius = how.full_volume_radius };

    if( !core->sound )
        return;
    GameWorld_DeckToRootPosition(core->world, at.view, &x, &z);
    place.x = root->_base_tile_x + (x >> 7);
    place.z = root->_base_tile_z + (z >> 7);
    Sound_PlayEffect(core->sound, effect, loops, delay, &place);
}

void
GameCore_PlaySong(
    struct GameCore* core,
    int song,
    int second,
    int fade_out_ms,
    int fade_in_ms)
{
    if( core->sound )
        Sound_PlaySong(core->sound, song, second, fade_out_ms, fade_in_ms);
}

void
GameCore_SwapSong(
    struct GameCore* core,
    int fade_out_ms,
    int fade_in_ms)
{
    if( core->sound )
        Sound_SwapToSecondSong(core->sound, fade_out_ms, fade_in_ms);
}

void
GameCore_StopSong(
    struct GameCore* core,
    int fade_out_ms)
{
    if( core->sound )
        Sound_StopSong(core->sound, fade_out_ms);
}

void
GameCore_PlayJingle(
    struct GameCore* core,
    int jingle)
{
    if( core->sound )
        Sound_PlayJingle(core->sound, jingle);
}

void
GameCore_SetAmbience(
    struct GameCore* core,
    int id,
    int fade_ms)
{
    if( core->sound )
        Sound_SetAmbience(core->sound, id, fade_ms);
}

static int
percent_to_volume(int percent)
{
    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    return (percent * TORIRS_AUDIO_VOLUME_MAX + 50) / 100;
}

void
GameCore_SetVolumes(
    struct GameCore* core,
    struct SoundVolumes const* volumes)
{
    int const master = percent_to_volume(volumes->master);

    if( !core->sound )
        return;
    Sound_SetVolume(
        core->sound,
        TORIRS_AUDIO_BUS_MUSIC,
        percent_to_volume(volumes->music) * master / TORIRS_AUDIO_VOLUME_MAX);
    Sound_SetVolume(
        core->sound,
        TORIRS_AUDIO_BUS_EFFECTS,
        percent_to_volume(volumes->effects) * master / TORIRS_AUDIO_VOLUME_MAX);
    Sound_SetVolume(
        core->sound,
        TORIRS_AUDIO_BUS_AREA,
        percent_to_volume(volumes->area) * master / TORIRS_AUDIO_VOLUME_MAX);
}

void
GameCore_ApplyVolumeSettings(struct GameCore* core)
{
    struct RS_CS2AudioSettings now;

    /* In 2004 the volumes are varps of the server's (component_buttons_2004.c). */
    if( RS_CS2Host_TakeAudioSettings(core->cs2, &now) && !GameCore_Is2004Interface(core) )
        GameCore_SetVolumes(
            core,
            &(struct SoundVolumes){ .master = now.master,
                                    .music = now.music,
                                    .effects = now.sounds,
                                    .area = now.area_sounds });
}

void
GameCore_StopAllSound(struct GameCore* core)
{
    if( core->sound )
        Sound_Reset(core->sound);
}

/* ---- a sequence that sounds ---- */

/* v3's row of numbers, so that a recording sounds the same each time. */
static int
next_random(
    struct GameCore* core,
    int below)
{
    core->sound_random_state = core->sound_random_state * 1664525u + 1013904223u;
    return (int)((core->sound_random_state >> 16) % (uint32_t)below);
}

static int
get_sound_weight(struct RSCache_Dat2ConfigFrameSound const* sound)
{
    return sound->weight > 0 ? sound->weight : 1;
}

/* A frame may have several sounds, in a row: one of them is heard, by their weights. */
void
GameCore_PlaySequenceSound(
    struct GameCore* core,
    int seq,
    int frame,
    int view,
    int x,
    int z)
{
    struct ConfigsSeq const* const of = Configs_Seq(core->configs, seq);
    struct World const* const map = GameWorld_GetMap(core->world, view);
    int const count = of->info.sound_frame_count;
    int first = 0;
    int after;
    int weights = 0;
    int roll;

    if( !core->sound )
        return;
    while( first < count && of->info.sound_frames[first] != frame )
        first++;
    for( after = first; after < count && of->info.sound_frames[after] == frame; after++ )
        weights += get_sound_weight(&of->sounds[after]);
    if( first == after )
        return;
    if( after - first > 1 )
        for( roll = next_random(core, weights); roll >= get_sound_weight(&of->sounds[first]);
             first++ )
            roll -= get_sound_weight(&of->sounds[first]);
    GameCore_PlaySoundAt(
        core,
        (struct GameWorldTile){
            .view = view, .x = map->_base_tile_x + (x >> 7), .z = map->_base_tile_z + (z >> 7) },
        (struct SoundRange){ .radius = of->sounds[first].location },
        of->sounds[first].id,
        of->sounds[first].loops,
        0);
}

/* `cycles` after it began (SequenceTiming_FindFrame). */
static void
play_due_sequence_sound(
    struct GameCore* core,
    int seq,
    bool over,
    int64_t cycles,
    int view,
    int x,
    int z)
{
    struct World_SeqInfo const* const info =
        seq >= 0 && cycles > 0 ? &Configs_Seq(core->configs, seq)->info : NULL;
    int frame;

    /* v3: not of one that moves by bones. */
    if( !info || info->sound_frame_count == 0 || !info->frame_delays )
        return;
    frame = SequenceTiming_FindFrame(info, (uint64_t)cycles, over);
    if( frame >= 0 && frame != SequenceTiming_FindFrame(info, (uint64_t)cycles - 1, over) )
        GameCore_PlaySequenceSound(core, seq, frame, view, x, z);
}

/* Players and npcs World steps, and it says so (World_Events). What only plays its sequence from
 * when it began has no step of its own: a graphic, a projectile, a loc. */
static void
play_spotanim_sounds(
    struct GameCore* core,
    int view)
{
    struct World const* const map = GameWorld_GetMap(core->world, view);
    struct WorldEntity_Spotanim const* g;

    for( int at = -1; (g = GameWorld_NextGraphic(map, &at)); )
    {
        play_due_sequence_sound(
            core,
            Configs_Spotanim(core->configs, g->spotanim_id)->seq,
            true,
            g->active_cycle,
            view,
            (int)g->draw_position.x,
            (int)g->draw_position.z);
    }
}

static void
play_effect_sounds(struct GameCore* core)
{
    struct WorldEntity_Projectile const* p;
    struct EntityModels const* const looks = &core->world->entity_models;

    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( GameWorld_HasView(core->world, view) )
            play_spotanim_sounds(core, view);
    for( int at = -1; (p = GameWorld_NextProjectile(core->world, &at)); )
    {
        play_due_sequence_sound(
            core,
            Configs_Spotanim(core->configs, p->spotanim_id)->seq,
            true,
            p->cycle - p->t1 + 1,
            WORLDVIEW_ROOT,
            (int)p->x,
            (int)p->z);
    }
    for( int i = 0; i < looks->row_count; i++ )
    {
        struct EntityModel const* const look = &looks->rows[i];

        if( look->entity != 0 && look->kind == ENTITY_MODEL_LOC && look->sequence > 0 )
            play_due_sequence_sound(
                core,
                look->sequence,
                false,
                (int64_t)(core->world->cycle - look->sequence_start),
                look->view,
                look->x - GameWorld_GetMap(core->world, look->view)->_base_tile_x * 128,
                look->z - GameWorld_GetMap(core->world, look->view)->_base_tile_z * 128);
    }
}

/* ---- locs that hum ---- */

/* World has the list, as its map was made; here it stays true to what is changed. */
void
GameCore_ReplaceLocSound(
    struct GameCore* core,
    int x,
    int z,
    int level,
    int angle,
    struct ToriRS_Location const* type)
{
    struct World_AreaSound sound;

    if( !type || (type->ambient_sound_id < 0 && type->ambient_sound_id_count <= 0) )
    {
        GameWorld_SetLocAreaSound(core->world, x, z, level, NULL);
        return;
    }
    sound = (struct World_AreaSound){
        .x = x,
        .z = z,
        .size_x = (angle & 1) ? type->size_z : type->size_x,
        .size_z = (angle & 1) ? type->size_x : type->size_z,
        .level = level,
        .loc_id = type->id,
        .sound_id = type->ambient_sound_id,
        .sound_id_count = type->ambient_sound_id_count,
        .ticks_min = type->ambient_sound_ticks_min,
        .ticks_max = type->ambient_sound_ticks_max,
        .distance = type->ambient_sound_distance,
        .inner = type->ambient_sound_retain, /* v3's name for it is wrong */
    };
    GameWorld_SetLocAreaSound(core->world, x, z, level, &sound);
}

/* `sound_ids` of World's list is the type's, which goes when a new map comes: so it is not read. */
static void
add_sound_sources(
    struct GameCore* core,
    int level,
    bool all)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);

    for( int i = 0; i < map->area_sound_count; i++ )
    {
        struct World_AreaSound const* const a = &map->area_sounds[i];

        if( a->level != level && !all )
            continue;
        Sound_AddSource(
            core->sound,
            &(struct SoundSource){
                .loc = a->loc_id,
                .x = map->_base_tile_x + a->x,
                .z = map->_base_tile_z + a->z,
                .level = a->level,
                .size_x = a->size_x > 0 ? a->size_x : 1,
                .size_z = a->size_z > 0 ? a->size_z : 1,
                .radius = a->distance,
                .full_volume_radius = a->inner,
                .loop_sound = a->sound_id,
                .random_sounds = a->sound_id_count > 0
                                     ? Configs_Loc(core->configs, a->loc_id)->ambient_sound_ids
                                     : NULL,
                .random_sound_count = a->sound_id_count,
                .wait_min = a->ticks_min,
                .wait_max = a->ticks_max,
            });
    }
}

/* ---- every 20 ms ---- */

/* The player's own ears, not the camera's: the real client's rule. */
static void
update_listener(struct GameCore* core)
{
    struct GameWorld* const w = core->world;
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(w);
    int x = core->camera.eye.x;
    int z = core->camera.eye.z;
    int level = 0;
    bool const anew = GameWorld_GetRootMap(w)->area_sound_generation != core->sound_source_version;

    if( player )
    {
        x = (int)player->draw_position.x;
        z = (int)player->draw_position.z;
        GameWorld_DeckToRootPosition(w, player->view_placement.view_id, &x, &z);
        level = GameWorld_GetPlayerLevel(w);
    }
    Sound_BeginStep(
        core->sound,
        GameWorld_GetRootMap(w)->_base_tile_x + (x >> 7),
        GameWorld_GetRootMap(w)->_base_tile_z + (z >> 7),
        level,
        anew);
    core->sound_source_version = GameWorld_GetRootMap(w)->area_sound_generation;
    add_sound_sources(core, level, anew);
}

/* When its last note ends. */
static int
measure_song_cycles(struct ToriRS_MusicPlayer const* song)
{
    struct ToriRS_MidiFile notes;
    int64_t end = 0;
    int event;

    if( !ToriRS_MidiFile_Open(&notes, song->song->midi, song->song->midi_size) )
        return 0;
    for( int track; (track = ToriRS_MidiFile_NextTrack(&notes)) >= 0; )
    {
        end = ToriRS_MidiFile_TimeAt(&notes, notes.track_tick[track]);
        (void)ToriRS_MidiFile_ReadEvent(&notes, track, &event);
    }
    end /= notes.division; /* microseconds */
    ToriRS_MidiFile_Close(&notes);
    return (int)(end * CYCLES_A_SECOND / 1000000) + 1;
}

static void
set_clip_loaded(
    struct GameCore const* core,
    struct SoundClip* clip,
    union SceneData const* data)
{
    clip->is_loaded = true;
    if( clip->kind == SOUND_EFFECT )
    {
        clip->lead_cycles = data->sound->queue_delay;
        clip->length_cycles =
            (int)((int64_t)data->sound->sample_count * CYCLES_A_SECOND / data->sound->sample_rate) +
            1;
    }
    else if( clip->kind == SOUND_JINGLE || Sound_HasSongRules2004(core->sound) )
        clip->length_cycles = measure_song_cycles(data->song);
}

/* Sound's clips against Scene's assets: locked, unlocked, here. */
static void
update_clips(struct GameCore* core)
{
    static enum SceneKind const kinds[] = {
        [SOUND_EFFECT] = SCENE_SOUND, [SOUND_SONG] = SCENE_SONG, [SOUND_JINGLE] = SCENE_JINGLE
    };
    int count;
    struct SoundClip* const clips = Sound_ListClips(core->sound, &count);

    for( int i = 0; i < count; i++ )
    {
        struct SoundClip* const clip = &clips[i];
        union SceneData const* data;

        if( !clip->needed )
        {
            if( clip->asset )
                Scene_UnlockAsset(core->scene, clip->asset);
            continue;
        }
        if( !clip->asset )
            clip->asset = Scene_LockAsset(core->scene, kinds[clip->kind], clip->id);
        if( !clip->is_loaded && (data = Scene_GetAsset(core->scene, clip->asset)) )
            set_clip_loaded(core, clip, data);
    }
}

static void
send_sound_command(
    struct GameCore* core,
    struct SoundCommand const* order)
{
    struct SceneVoiceSettings const how = {
        .sound = order->asset,
        .bus = order->bus,
        .volume = order->volume,
        .pan = order->pan,
        .rate = TORIRS_AUDIO_RATE_UNITY,
        .loop_count = order->loops,
        .fade_ms = order->fade_ms,
    };

    if( order->kind == SOUND_PLAY )
        Scene_PlayVoice(core->scene, order->voice, &how);
    else if( order->kind == SOUND_CHANGE )
        Scene_ChangeVoice(core->scene, order->voice, &how);
    else if( order->kind == SOUND_STOP )
        Scene_StopVoice(core->scene, order->voice);
    else
        Scene_SetVolume(core->scene, order->bus, order->volume);
}

void
GameCore_StepSound(struct GameCore* core)
{
    struct SoundCommand const* orders;
    int count;

    assert(core);
    if( !core->sound )
        return;
    play_effect_sounds(core);
    update_listener(core);
    update_clips(core);
    orders = Sound_EndStep(core->sound, &count);
    for( int i = 0; i < count; i++ )
        send_sound_command(core, &orders[i]);
}
