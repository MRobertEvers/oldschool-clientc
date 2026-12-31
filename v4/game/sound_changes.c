/* What is heard: the changes, and the step in which Sound says what the mixer is to be told
 * (sound_changes.h). */
#include "game/sound_changes.h"

#include "audio/torirs_midi_file.h"
#include "audio/torirs_music.h"
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/old_music.h"
#include "game/rs_cs2_host.h"
#include "game/world_changes.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "sound/sound.h"
#include "world/game_world.h"

#include <assert.h>
#include <rscache.h>

#define CYCLES_A_SECOND 50

void
GameCore_OpenSound(struct GameCore* core)
{
    assert(core);
    assert(core->scene);
    if( !core->host->mixer_commands )
        return;
    core->sound = Sound_New(Configs_Soundscapes(core->configs));
    Sound_SetOneEffect(core->sound, core->rules.features.effects_monophonic != 0);
    GameCore_OpenOldMusic(core);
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
        Sound_Play(core->sound, effect, loops, delay, NULL);
}

void
GameCore_PlaySoundAt(
    struct GameCore* core,
    struct GameWorldTile at,
    struct SoundAt how,
    int effect,
    int loops,
    int delay)
{
    struct WorldviewRegistry const* const views = &core->world->views;
    struct World const* const map = views->views[at.view].world;
    struct World const* const root = core->world->root;
    int x = (at.x - map->_base_tile_x) * 128 + 64;
    int z = (at.z - map->_base_tile_z) * 128 + 64;
    struct SoundPlace place = { .radius = how.radius, .inner = how.inner };

    if( !core->sound )
        return;
    GameWorld_DeckToMap(core->world, at.view, &x, &z);
    place.x = root->_base_tile_x + (x >> 7);
    place.z = root->_base_tile_z + (z >> 7);
    Sound_Play(core->sound, effect, loops, delay, &place);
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
        Sound_SwapSong(core->sound, fade_out_ms, fade_in_ms);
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
of_255(int percent)
{
    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    return (percent * TORIRS_AUDIO_VOLUME_MAX + 50) / 100;
}

void
GameCore_SetVolumes(
    struct GameCore* core,
    struct SoundVolumes const* volumes)
{
    int const master = of_255(volumes->master);

    if( !core->sound )
        return;
    Sound_SetVolume(
        core->sound,
        TORIRS_AUDIO_BUS_MUSIC,
        of_255(volumes->music) * master / TORIRS_AUDIO_VOLUME_MAX);
    Sound_SetVolume(
        core->sound,
        TORIRS_AUDIO_BUS_EFFECTS,
        of_255(volumes->effects) * master / TORIRS_AUDIO_VOLUME_MAX);
    Sound_SetVolume(
        core->sound,
        TORIRS_AUDIO_BUS_AREA,
        of_255(volumes->area) * master / TORIRS_AUDIO_VOLUME_MAX);
}

void
GameCore_ApplyVolumeSettings(struct GameCore* core)
{
    struct RS_CS2AudioSettings now;

    /* In 2004 the volumes are varps of the server's (old_buttons.c). */
    if( RS_CS2Host_TakeAudioSettings(core->cs2, &now) && !GameCore_HasOldInterfaces(core) )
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
        Sound_Clear(core->sound);
}

/* ---- a sequence that sounds ---- */

/* v3's row of numbers, so that a recording sounds the same each time. */
static int
next_random(
    struct GameCore* core,
    int below)
{
    core->sound_dice = core->sound_dice * 1664525u + 1013904223u;
    return (int)((core->sound_dice >> 16) % (uint32_t)below);
}

static int
weight_of(struct RSCache_Dat2ConfigFrameSound const* sound)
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
    struct World const* const map = core->world->views.views[view].world;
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
        weights += weight_of(&of->sounds[after]);
    if( first == after )
        return;
    if( after - first > 1 )
        for( roll = next_random(core, weights); roll >= weight_of(&of->sounds[first]); first++ )
            roll -= weight_of(&of->sounds[first]);
    GameCore_PlaySoundAt(
        core,
        (struct GameWorldTile){
            .view = view, .x = map->_base_tile_x + (x >> 7), .z = map->_base_tile_z + (z >> 7) },
        (struct SoundAt){ .radius = of->sounds[first].location },
        of->sounds[first].id,
        of->sounds[first].loops,
        0);
}

/* `cycles` after it began (GameCore_SequenceFrameAt). */
static void
sound_of_sequence(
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
    frame = GameCore_SequenceFrameAt(info, (uint64_t)cycles, over);
    if( frame >= 0 && frame != GameCore_SequenceFrameAt(info, (uint64_t)cycles - 1, over) )
        GameCore_PlaySequenceSound(core, seq, frame, view, x, z);
}

/* Players and npcs World steps, and it says so (World_Events). What only plays its sequence from
 * when it began has no step of its own: a graphic, a projectile, a loc. */
static void
sounds_of_graphics(
    struct GameCore* core,
    int view)
{
    struct World_EntityPool const* const graphics =
        &core->world->views.views[view].world->entities.spotanim;

    for( int i = World_EntityPoolHead(graphics); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(graphics, i) )
    {
        struct WorldEntity_Spotanim const* const g = World_EntityPoolGet(graphics, i);

        sound_of_sequence(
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
sounds_of_things(struct GameCore* core)
{
    struct WorldviewRegistry const* const views = &core->world->views;
    struct World_EntityPool const* const projectiles = &core->world->root->entities.projectile;
    struct Looks const* const looks = &core->world->looks;

    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( WorldviewRegistry_IsLive(views, view) )
            sounds_of_graphics(core, view);
    for( int i = World_EntityPoolHead(projectiles); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(projectiles, i) )
    {
        struct WorldEntity_Projectile const* const p = World_EntityPoolGet(projectiles, i);

        sound_of_sequence(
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
        struct WorldLook const* const look = &looks->rows[i];

        if( look->entity != 0 && look->of == LOOK_OF_LOC && look->sequence > 0 )
            sound_of_sequence(
                core,
                look->sequence,
                false,
                (int64_t)(core->world->cycle - look->since),
                look->view,
                look->x - views->views[look->view].world->_base_tile_x * 128,
                look->z - views->views[look->view].world->_base_tile_z * 128);
    }
}

/* ---- locs that hum ---- */

/* World has the list, as its map was made; here it stays true to what is changed. */
void
GameCore_SetLocSound(
    struct GameCore* core,
    int x,
    int z,
    int level,
    int angle,
    struct ToriRS_Location const* type)
{
    struct World* const map = core->world->root;

    (void)World_RemoveAreaSoundAt(map, x, z, level);
    if( !type || (type->ambient_sound_id < 0 && type->ambient_sound_id_count <= 0) )
        return;
    World_AddAreaSound(
        map,
        &(struct World_AreaSound){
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
        });
}

/* `sound_ids` of World's list is the type's, which goes when a new map comes: so it is not read. */
static void
log_sound_sources(
    struct GameCore* core,
    int level,
    bool all)
{
    struct World const* const map = core->world->root;

    for( int i = 0; i < map->area_sound_count; i++ )
    {
        struct World_AreaSound const* const a = &map->area_sounds[i];

        if( a->level != level && !all )
            continue;
        Sound_FindNearby(
            core->sound,
            &(struct SoundSource){
                .loc = a->loc_id,
                .x = map->_base_tile_x + a->x,
                .z = map->_base_tile_z + a->z,
                .level = a->level,
                .size_x = a->size_x > 0 ? a->size_x : 1,
                .size_z = a->size_z > 0 ? a->size_z : 1,
                .radius = a->distance,
                .inner = a->inner,
                .hum = a->sound_id,
                .others = a->sound_id_count > 0
                              ? Configs_Loc(core->configs, a->loc_id)->ambient_sound_ids
                              : NULL,
                .other_count = a->sound_id_count,
                .wait_min = a->ticks_min,
                .wait_max = a->ticks_max,
            });
    }
}

/* ---- every 20 ms ---- */

/* The player's own ears, not the camera's: the real client's rule. */
static void
listen(struct GameCore* core)
{
    struct GameWorld* const w = core->world;
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(w);
    int x = core->camera.eye.x;
    int z = core->camera.eye.z;
    int level = 0;
    bool const anew = w->root->area_sound_generation != core->sound_places;

    if( player )
    {
        x = (int)player->draw_position.x;
        z = (int)player->draw_position.z;
        GameWorld_DeckToMap(w, player->view_placement.view_id, &x, &z);
        level = GameWorld_PlayerFloor(w);
    }
    Sound_Begin(
        core->sound,
        w->root->_base_tile_x + (x >> 7),
        w->root->_base_tile_z + (z >> 7),
        level,
        anew);
    core->sound_places = w->root->area_sound_generation;
    log_sound_sources(core, level, anew);
}

/* When its last note ends. */
static int
cycles_of_song(struct ToriRS_MusicPlayer const* song)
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
clip_is_here(
    struct GameCore const* core,
    struct SoundClip* clip,
    union SceneData const* data)
{
    clip->here = true;
    if( clip->kind == SOUND_EFFECT )
    {
        clip->lead = data->sound->queue_delay;
        clip->length =
            (int)((int64_t)data->sound->sample_count * CYCLES_A_SECOND / data->sound->sample_rate) +
            1;
    }
    else if( clip->kind == SOUND_JINGLE || Sound_HasOldSongs(core->sound) )
        clip->length = cycles_of_song(data->song);
}

/* Sound's clips against Scene's assets: locked, unlocked, here. */
static void
settle_clips(struct GameCore* core)
{
    static enum SceneKind const kinds[] = {
        [SOUND_EFFECT] = SCENE_SOUND, [SOUND_SONG] = SCENE_SONG, [SOUND_JINGLE] = SCENE_JINGLE
    };
    int count;
    struct SoundClip* const clips = Sound_Clips(core->sound, &count);

    for( int i = 0; i < count; i++ )
    {
        struct SoundClip* const clip = &clips[i];
        union SceneData const* data;

        if( !clip->needed )
        {
            if( clip->asset )
                Scene_Unlock(core->scene, clip->asset);
            continue;
        }
        if( !clip->asset )
            clip->asset = Scene_Lock(core->scene, kinds[clip->kind], clip->id);
        if( !clip->here && (data = Scene_Get(core->scene, clip->asset)) )
            clip_is_here(core, clip, data);
    }
}

static void
carry_out(
    struct GameCore* core,
    struct SoundOrder const* order)
{
    struct SceneHow const how = {
        .sound = order->asset,
        .bus = order->bus,
        .volume = order->volume,
        .pan = order->pan,
        .rate = TORIRS_AUDIO_RATE_UNITY,
        .loop_count = order->loops,
        .fade_ms = order->fade_ms,
    };

    if( order->what == SOUND_PLAY )
        Scene_PlayVoice(core->scene, order->voice, &how);
    else if( order->what == SOUND_CHANGE )
        Scene_ChangeVoice(core->scene, order->voice, &how);
    else if( order->what == SOUND_STOP )
        Scene_StopVoice(core->scene, order->voice);
    else
        Scene_SetVolume(core->scene, order->bus, order->volume);
}

void
GameCore_StepSound(struct GameCore* core)
{
    struct SoundOrder const* orders;
    int count;

    assert(core);
    if( !core->sound )
        return;
    World_SetFrameSoundEvents(core->world->root, true); /* a World that is new after a login too */
    sounds_of_things(core);
    listen(core);
    settle_clips(core);
    orders = Sound_Step(core->sound, &count);
    for( int i = 0; i < count; i++ )
        carry_out(core, &orders[i]);
}
