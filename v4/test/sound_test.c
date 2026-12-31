/*
 * Sound, from the packet to the samples: `make -C v4 test-sound`. Silent: the device is made up
 * here, and SDL's own is opened with its "dummy" driver alone.
 *
 * v3 runs beside it: its RS_Audio is told what GameCore tells Sound, there and then, and its mixer
 * runs what comes of it. Of each recording the two lists (what starts, when, how loud, from which
 * side, how often; what is changed and stopped) must be the same, and of all but the song every
 * sample.
 *
 * Each recording is played twice. COLD: sounds are loaded as they are needed, and it is counted how
 * late that makes them. WARM: all of them are here before, for both; then the lists are compared,
 * cycle by cycle.
 *
 * V4_RECORDINGS: other files (recorded_server.h). V4_SOUND_TRACE=<file>: what was asked for, by
 * server tick.
 */
#include "audio/torirs_mixer.h"
#include "audio/torirs_music.h"
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_tasks.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "game/rs_audio.h"
#include "game/rs_soundscape.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/io.h"
#include "platform/net_replay.h"
#include "platform/net_transport.h"
#include "platform/transport.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "sound/sound.h"
#include "sound/sound_internal.h"
#include "toridraw.h"
#include "toridraw_alloc.h"
#include "toridraw_model.h"
#include "world/game_world.h"

#include <SDL.h>
#include <pthread.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define FULL TORIRS_AUDIO_VOLUME_MAX
enum
{
    CYCLE_FRAMES = TORIRS_AUDIO_SAMPLE_RATE / 50,
    NO_SUCH_ID = 999999
};

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

/* ---- the device, made up: platform/sound.c and sound_sdl.c as they are, with a lock and a
 * callback of this file's ---- */

static pthread_mutex_t g_device = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_holder;
static bool g_held;
static bool g_threaded; /* two threads: from here on whoever touches the mixer must hold the lock */
static int g_touches;

static void
device_lock(void)
{
    pthread_mutex_lock(&g_device);
    g_holder = pthread_self();
    g_held = true;
}

static void
device_unlock(void)
{
    g_held = false;
    pthread_mutex_unlock(&g_device);
}

/* The thread sanitizer does not run on this macOS (an empty program crashes), so this stands in for
 * it. */
static struct ToriRS_Mixer*
held(struct ToriRS_Mixer* mixer)
{
    CHECK(!g_threaded || (g_held && pthread_equal(g_holder, pthread_self())));
    g_touches++;
    return mixer;
}
static SDL_AudioSpec g_wanted;

static SDL_AudioDeviceID
made_open(
    SDL_AudioSpec const* want,
    SDL_AudioSpec* have)
{
    g_wanted = *want;
    *have = *want;
    return 1;
}

static void
pull(
    int16_t* out,
    int frames)
{
    device_lock();
    g_wanted.callback(g_wanted.userdata, (Uint8*)out, frames * 4);
    device_unlock();
}

#define PlatformSound MadeSound
#define PlatformSound_Open MadeSound_Open
#define PlatformSound_Close MadeSound_Close
#define PlatformSound_ReadCommands MadeSound_ReadCommands
#define PlatformSound_Update MadeSound_Frame
#define PlatformSound_CountVoices MadeSound_CountVoices
#define SoundDevice MadeDevice
#define SoundDevice_Open MadeDevice_Open
#define SoundDevice_Close MadeDevice_Close
#define SoundDevice_GetBlockFrames MadeDevice_BlockFrames
#define SoundDevice_SubmitCommands MadeDevice_Submit
#define SoundDevice_AddSamples MadeDevice_Samples
#define SoundDevice_Update MadeDevice_Frame
#define SoundDevice_CountVoices MadeDevice_CountVoices
#define SDL_InitSubSystem(what) 0
#define SDL_OpenAudioDevice(name, capture, want, have, changes) made_open(want, have)
#define SDL_CloseAudioDevice(device) ((void)(device))
#define SDL_PauseAudioDevice(device, pause) ((void)(device))
#define SDL_LockAudioDevice(device) device_lock()
#define SDL_UnlockAudioDevice(device) device_unlock()
#define ToriRS_Mixer_Apply(mixer, command) ToriRS_Mixer_Apply(held(mixer), command)
#define ToriRS_Mixer_Render(mixer, out, frames) ToriRS_Mixer_Render(held(mixer), out, frames)
#define ToriRS_Mixer_Stats(mixer) ToriRS_Mixer_Stats(held(mixer))
#define SDL_GetError() ""
#define SDL_GetPerformanceCounter() clock_gettime_nsec_np(CLOCK_MONOTONIC)
#define SDL_GetPerformanceFrequency() 1000000000u
#include "platform/sound.c"
#include "platform/sound_sdl.c"
#undef ToriRS_Mixer_Apply
#undef ToriRS_Mixer_Render
#undef ToriRS_Mixer_Stats
#undef PlatformSound
#undef PlatformSound_Open
#undef PlatformSound_Close
#undef PlatformSound_ReadCommands
#undef PlatformSound_Update
#undef PlatformSound_CountVoices
#undef SoundDevice

/* ---- under the sanitizers nothing links SDL, so the platform is compiled here without it ---- */

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define NO_SDL 1
#include "platform/cache_download.c"
#include "platform/config.c"
#include "platform/io.c"
#include "platform/page_cache.c"
#define play play_recorded /* sound.c has one */
#include "platform/net_replay.c"
#undef play
#include "platform/renderer.h"
#include "platform/transport.c"
struct Renderer const Renderer_GL3 = { .name = "gl3" };
struct Renderer const Renderer_Soft = { .name = "soft" };
struct Renderer const Renderer_Null = { .name = "null" };
struct Renderer const*
Renderer_FindByName(char const* name)
{
    return &Renderer_Null;
}
#endif
#endif
#ifndef NO_SDL
#include "platform/sound.h" /* the real one */
struct PlatformSound*
PlatformSound_Open(struct MixerCommands* commands);
void
PlatformSound_Close(struct PlatformSound* sound);
void
PlatformSound_ReadCommands(struct PlatformSound* sound);
#endif

/* ---- what is played, as a list ---- */

enum
{
    VOICES = 1 << 20,
    LINES = 1 << 20
};

struct Line
{
    int cycle;
    char what; /* p: play, c: change, s: stop (faded or not) */
    int voice; /* of its own client */
    int id;    /* the cache's: of a change, that of its voice */
    int bus;
    int volume;
    int pan;
    int loops;
};

struct TableList
{
    struct Line* lines;
    int count;
    struct Line* last; /* by voice */
};

static void
list_reset(struct TableList* l)
{
    if( !l->lines )
    {
        l->lines = calloc(LINES, sizeof(*l->lines));
        l->last = calloc(VOICES, sizeof(*l->last));
    }
    l->count = 0;
    memset(l->last, 0, VOICES * sizeof(*l->last));
}

static void
list_add(
    struct TableList* l,
    struct Line line)
{
    CHECK(l->count < LINES);
    CHECK(line.voice >= 0 && line.voice < VOICES);
    /* What v3 says again each cycle, though nothing has changed. */
    if( line.what == 'c' && l->last[line.voice].volume == line.volume &&
        l->last[line.voice].pan == line.pan )
        return;
    if( line.what != 'p' )
    {
        line.id = l->last[line.voice].id;
        line.bus = l->last[line.voice].bus;
        line.loops = l->last[line.voice].loops;
    }
    if( line.what == 's' )
        line.volume = line.pan = 0;
    l->last[line.voice] = line;
    l->lines[l->count++] = line;
}

/* In one cycle the order is nobody's concern. */
static int
line_order(
    void const* a,
    void const* b)
{
    struct Line const* const x = a;
    struct Line const* const y = b;
    int const keys[][2] = {
        { x->cycle,  y->cycle  },
        { x->what,   y->what   },
        { x->id,     y->id     },
        { x->bus,    y->bus    },
        { x->volume, y->volume },
        { x->pan,    y->pan    },
        { x->loops,  y->loops  }
    };

    for( size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++ )
        if( keys[i][0] != keys[i][1] )
            return keys[i][0] < keys[i][1] ? -1 : 1;
    return 0;
}

static void
line_print(
    char const* who,
    struct Line const* l)
{
    printf(
        "  %s cycle %d: %c %d, bus %d, volume %d, pan %d, loops %d\n",
        who,
        l->cycle,
        l->what,
        l->id,
        l->bus,
        l->volume,
        l->pan,
        l->loops);
}

/* ---- both clients, side by side ---- */

static struct Both
{
    struct GameCore* core;
    struct MadeSound* made;
    struct MixerCommands* written;   /* by Scene */
    struct MixerCommands* passed_on; /* to the made-up device */
    int cycle;
    bool warm;
    struct TableList v4;

    /* v3 */
    struct RS_Audio audio;
    struct ToriRS_AudioQueue queue;
    struct ToriRS_Mixer mixer;
    struct ToriDraw_Scene* scene; /* of its sounds */
    struct World* world;          /* only its list of what sounds, in absolute tiles */
    int x;
    int z;
    int level;
    struct TableList v3;
    int samples_other;
    int64_t samples_same;

    /* Every sound that may be asked for. */
    bool* known;

    /* Counted. */
    int asked;                     /* effects */
    int dropped;                   /* v4: too late, or not in the cache */
    int late[MAX_CYCLES_LATE + 1]; /* started so many cycles after they were due, by their load */
    int near_most;
    int songs;
    int assets_most;
    double mix_ns;
    double mix_ns_most;
    int64_t blocks;
    FILE* trace;
} g;

static void
knows(int id)
{
    if( id >= 0 && id < NO_SUCH_ID )
        g.known[id] = true;
}

/* ---- what GameCore tells Sound, told to v3 as well: game/sound_changes.c, compiled here ---- */

static void
both_play(
    struct Sound* s,
    int effect,
    int loops,
    int delay,
    struct SoundPosition const* at)
{
    knows(effect);
    g.asked++;
    if( g.trace )
        fprintf(
            g.trace,
            "%d %d %d %d %d\n",
            g.core->server_tick_count,
            effect,
            loops,
            at ? at->radius : 0,
            at != NULL);
    Sound_PlayEffect(s, effect, loops, delay, at);
    if( at )
        RS_Audio_SynthAt(
            &g.audio, effect, loops, delay, at->x, at->z, at->radius, at->full_volume_radius);
    else
        RS_Audio_Synth(&g.audio, effect, loops, delay);
}

static void
both_song(
    struct Sound* s,
    int song,
    int second,
    int fade_out_ms,
    int fade_in_ms)
{
    Sound_PlaySong(s, song, second, fade_out_ms, fade_in_ms);
    if( second >= 0 )
        RS_Audio_SongWithSecondary(&g.audio, song, second, fade_out_ms, fade_in_ms);
    else
        RS_Audio_Song(&g.audio, song, true, fade_out_ms, fade_in_ms);
}

static void
both_swap(
    struct Sound* s,
    int fade_out_ms,
    int fade_in_ms)
{
    Sound_SwapToSecondSong(s, fade_out_ms, fade_in_ms);
    RS_Audio_SongSwap(&g.audio, fade_out_ms, fade_in_ms);
}

static void
both_stop(
    struct Sound* s,
    int fade_out_ms)
{
    Sound_StopSong(s, fade_out_ms);
    RS_Audio_SongStop(&g.audio, fade_out_ms);
}

static void
both_jingle(
    struct Sound* s,
    int jingle)
{
    Sound_PlayJingle(s, jingle);
    RS_Audio_Jingle(&g.audio, jingle, 0);
}

static void
both_ambience(
    struct Sound* s,
    int id,
    int fade_ms)
{
    struct RS_Soundscape const* const scape =
        id >= 0 ? RS_Soundscapes_Get(s->soundscapes, id) : NULL;

    for( int i = 0; scape && i < scape->loop_count; i++ )
        knows(scape->loop_ids[i]);
    for( int i = 0; scape && i < scape->set_count; i++ )
        for( int k = 0; k < scape->sets[i].id_count; k++ )
            knows(scape->sets[i].ids[k]);
    if( id >= 0 && !scape )
        knows(id);
    Sound_SetAmbience(s, id, fade_ms);
    RS_Audio_SetAmbient(&g.audio, id, fade_ms);
}

/* Whatever the recording's player had them at: all is to be heard. */
static void
both_volume(
    struct Sound* s,
    enum ToriRS_AudioBus bus,
    int volume)
{
    Sound_SetVolume(s, bus, FULL);
}

static void
both_clear(struct Sound* s)
{
    Sound_Reset(s);
    RS_Audio_StopAll(&g.audio, &g.queue);
}

/* World's list, for v3 as well. In absolute tiles: in those of the map in use every hum would stop
 * and begin again with each new map, though it stands where it stood (v3 does that: it is the one
 * difference that is wanted). */
static void
v3_places(void)
{
    struct World const* const map = g.core->world->root;

    if( g.world->area_sound_generation == map->area_sound_generation )
        return;
    g.world->area_sound_count = 0;
    for( int i = 0; i < map->area_sound_count; i++ )
    {
        struct World_AreaSound source = map->area_sounds[i];

        source.x += map->_base_tile_x;
        source.z += map->_base_tile_z;
        source.sound_ids = source.sound_id_count > 0
                               ? Configs_Loc(g.core->configs, source.loc_id)->ambient_sound_ids
                               : NULL;
        World_AddAreaSound(g.world, &source);
    }
    g.world->area_sound_generation = map->area_sound_generation;
}

static void
both_begin(
    struct Sound* s,
    int x,
    int z,
    int level,
    bool anew)
{
    g.x = x;
    g.z = z;
    g.level = level;
    v3_places();
    Sound_BeginStep(s, x, z, level, anew);
}

static void
both_near(
    struct Sound* s,
    struct SoundSource const* source)
{
    knows(source->loop_sound);
    for( int i = 0; i < source->random_sound_count; i++ )
        knows(source->random_sounds[i]);
    Sound_AddSource(s, source);
}

static struct SoundCommand const*
both_step(
    struct Sound* s,
    int* count);

#define Sound_PlayEffect both_play
#define Sound_PlaySong both_song
#define Sound_SwapToSecondSong both_swap
#define Sound_StopSong both_stop
#define Sound_PlayJingle both_jingle
#define Sound_SetAmbience both_ambience
#define Sound_SetVolume both_volume
#define Sound_Reset both_clear
#define Sound_BeginStep both_begin
#define Sound_AddSource both_near
#define Sound_EndStep both_step
#define listen listen_there /* a socket's, under the sanitizers */
#include "game/scene_loads.h"
#include "game/sound_changes.c"
#include "test/run_frame.h"
#undef listen
#undef Sound_PlayEffect
#undef Sound_PlaySong
#undef Sound_SwapToSecondSong
#undef Sound_StopSong
#undef Sound_PlayJingle
#undef Sound_SetAmbience
#undef Sound_SetVolume
#undef Sound_Reset
#undef Sound_BeginStep
#undef Sound_AddSource
#undef Sound_EndStep

/* ---- v3's cycle ---- */

/* What Scene has, v3's scene has too: the same samples, at the same cycle. */
static void
v3_sound(
    int id,
    struct ToriDraw_Sound const* from)
{
    int16_t* samples;

    if( ToriDraw_SceneSoundGet(g.scene, id) )
        return;
    samples = TORIDRAW_MALLOC((size_t)from->sample_count * sizeof(*samples));
    memcpy(samples, from->samples, (size_t)from->sample_count * sizeof(*samples));
    ToriDraw_SceneSoundAdd(
        g.scene,
        id,
        ToriDraw_SoundNew(
            samples,
            from->sample_count,
            from->sample_rate,
            from->loop_start,
            from->loop_end,
            from->ping_pong,
            from->queue_delay));
}

static void
v3_run_queue(void)
{
    CHECK(g.queue.dropped == 0);
    for( int i = 0; i < g.queue.count; i++ )
    {
        struct ToriRS_AudioCommand const* const c = &g.queue.commands[i];
        bool const song = c->voice_id == TORIRS_MUSIC_VOICE_ID;
        struct Line const line = { .cycle = g.cycle,
                                   .voice = song ? 0 : c->voice_id,
                                   .id = c->source_id,
                                   .bus = c->bus,
                                   .volume = c->volume,
                                   .pan = c->pan,
                                   .loops = c->loop_count };

        ToriRS_Mixer_Apply(&g.mixer, c);
        if( c->kind != TORIRS_AUDIO_CMD_VOICE_START && c->kind != TORIRS_AUDIO_CMD_VOICE_UPDATE &&
            c->kind != TORIRS_AUDIO_CMD_VOICE_STOP )
            continue;
        if( song )
            continue; /* compared by themselves: test_songs */
        list_add(
            &g.v3,
            (struct Line){ line.cycle,
                           c->kind == TORIRS_AUDIO_CMD_VOICE_START    ? 'p'
                           : c->kind == TORIRS_AUDIO_CMD_VOICE_UPDATE ? 'c'
                                                                      : 's',
                           line.voice,
                           line.id,
                           line.bus,
                           line.volume,
                           line.pan,
                           line.loops });
    }
    ToriRS_AudioQueue_Reset(&g.queue);
}

/* The song that v3's player wants, loaded by its own Task before anything else happens. */
static void
v3_load_song(
    struct ToriRS_MusicPlayer* player,
    struct GameCoreScheduler* scheduler,
    struct Background* background,
    struct CacheProvider* provider)
{
    int song;
    enum ToriRS_MusicSource source;

    if( !ToriRS_Music_TakeLoadRequest(player, &song, &source) )
        return;
    GameCoreScheduler_StartTask(
        scheduler, CreateTask_MusicLoad(provider, player, song, (int)source));
    while( player->has_request && player->request_song == song )
    {
        run_frame_alone(scheduler, background, now_us(NULL) + 1000000);
    }
}

static void
v3_cycle(void)
{
    struct ToriRS_AudioFeedback const device = { .device_open = true };
    struct SoundClip const* const clips = g.core->sound->clips;

    for( int i = 0; i < g.core->sound->clip_count; i++ )
        if( clips[i].is_loaded && clips[i].kind == SOUND_EFFECT )
            v3_sound(clips[i].id, Scene_GetAsset(g.core->scene, clips[i].asset)->sound);
    RS_Audio_Tick(&g.audio, NULL, NULL, g.scene, g.world, g.x, g.z, g.level, &device, &g.queue);
    v3_run_queue();
    ToriDraw_SceneFrameEnd(g.scene);
}

/* ---- what v4's mixer is to do: written down, and on to the made-up device ---- */

static int
cache_id_of(SceneId asset)
{
    struct Sound const* const s = g.core->sound;

    for( int i = 0; i < s->clip_count; i++ )
        if( s->clips[i].asset == asset )
            return s->clips[i].id;
    CHECK(!"a sound that is not needed is played");
    return -1;
}

static void
note_play(struct MixerCommand const* c)
{
    struct SceneVoiceSettings const* const how = &c->u.settings;

    if( how->bus != TORIRS_AUDIO_BUS_MUSIC )
        list_add(
            &g.v4,
            (struct Line){ g.cycle,
                           'p',
                           c->voice,
                           cache_id_of(how->sound),
                           how->bus,
                           how->volume,
                           how->pan,
                           how->loop_count });
    else
        g.songs++;
}

static void
note_change(struct MixerCommand const* c)
{
    struct SceneVoiceSettings const* const how = &c->u.settings;

    if( g.v4.last[c->voice].what )
        list_add(
            &g.v4,
            (struct Line){
                g.cycle, how->volume > 0 ? 'c' : 's', c->voice, 0, 0, how->volume, how->pan, 0 });
}

static void
read_game(void)
{
    struct MixerCommand const* c;

    while( (c = MixerCommands_TakeNext(g.written)) )
    {
        struct MixerCommand next = *c;

        if( c->kind == MIXER_PLAY_VOICE )
            note_play(c);
        else if( c->kind == MIXER_CHANGE_VOICE )
            note_change(c);
        /* The song is mixed, but not heard: its samples are compared in test_songs. */
        else if( c->kind == MIXER_SET_BUS_VOLUME && c->u.volume.bus == TORIRS_AUDIO_BUS_MUSIC )
            next.u.volume.level = 0;
        (void)CommandBuffer_WriteCommand(&g.passed_on->buffer, &next);
    }
    MadeSound_ReadCommands(g.made);
}

/* How late each effect is by its load, which is to play now: it was due as its delay went below
 * 0. */
static void
count_late(struct Sound* s)
{
    for( int i = 0; i < s->effect_count; i++ )
    {
        struct SoundEffect const* const e = &s->effects[i];
        struct SoundClip const* const clip = SoundClip_FindLoaded(s, SOUND_EFFECT, e->id);
        int const delay = e->delay - 1 + (clip && !e->lead_added ? clip->lead_cycles : 0);

        if( e->delay - 1 < -MAX_CYCLES_LATE )
            g.dropped++;
        else if( clip && delay < 0 )
            g.late[-delay - 1]++;
    }
}

static struct SoundCommand const*
both_step(
    struct Sound* s,
    int* count)
{
    int heard = 0;

    for( int i = 0; i < MAX_SOURCES; i++ )
        heard += s->sources[i].is_heard;
    g.near_most = heard > g.near_most ? heard : g.near_most;
    g.cycle++;
    v3_cycle();
    count_late(s);
    return Sound_EndStep(s, count);
}

/* One cycle of both, mixed: all but the song must be the same, bit for bit. */
static void
mix_both(void)
{
    static int16_t ours[CYCLE_FRAMES * 2];
    static int16_t theirs[CYCLE_FRAMES * 2];
    uint64_t const began = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    double took;

    pull(ours, CYCLE_FRAMES);
    took = (double)(clock_gettime_nsec_np(CLOCK_MONOTONIC) - began);
    g.mix_ns += took;
    g.mix_ns_most = took > g.mix_ns_most ? took : g.mix_ns_most;
    g.blocks++;
    ToriRS_Mixer_Render(&g.mixer, theirs, CYCLE_FRAMES);
    for( int i = 0; i < CYCLE_FRAMES * 2; i++ )
        if( ours[i] == theirs[i] )
            g.samples_same += ours[i] != 0;
        else
            g.samples_other++;
}

/* ---- a recording ---- */

static int
clip_bytes(
    struct Scene* scene,
    struct Sound const* s)
{
    int bytes = 0;

    for( int i = 0; i < s->clip_count; i++ )
        if( s->clips[i].is_loaded && s->clips[i].kind == SOUND_EFFECT )
            bytes += Scene_GetAsset(scene, s->clips[i].asset)->sound->sample_count * 2;
    return bytes;
}

static struct PlatformIo* g_platform_io;

static void
pump_platform(struct IoQueue* io)
{
    if( g_reads_commands )
        g_reads_commands();
    PlatformIo_PumpIO(g_platform_io, io);
}

static IoPump g_pumps = pump_platform;

static void
frame(
    struct GameCore* core,
    struct PlatformIo* io,
    struct NetTransport* wire)
{
    if( wire )
        Transport_PumpNetwork(
            wire, GameCore_GetNetwork(core), GameCore_CommandBus(core), GameCore_GetCycle(core));
    PlatformIo_PumpCacheDownload(io, 1000);
    run_frame(core, 1, 2);
    g_reads_commands(); /* what the step has written, before the device mixes on */
}

/* All that the cold run has met is here before the first packet, and stays. */
static void
warm_up(
    struct GameCore* core,
    struct PlatformIo* io)
{
    int count = 0;
    int here = 0;

    for( int id = 0; id < NO_SUCH_ID; id++ )
        if( g.known[id] )
        {
            Scene_LockAsset(core->scene, SCENE_SOUND, id);
            count++;
        }
    do
        frame(core, io, NULL);
    /* The login waits for the recording, which is not connected yet. */
    while( GameCoreScheduler_CountTasks(core->scheduler) > (GameCore_IsLoggingIn(core) ? 1 : 0) );
    for( int id = 0; id < NO_SUCH_ID; id++ )
        if( g.known[id] )
        {
            union SceneData const* const data =
                Scene_GetAsset(core->scene, Scene_LockAsset(core->scene, SCENE_SOUND, id));

            if( !data )
                continue;
            v3_sound(id, data->sound);
            here++;
        }
    printf("     warm: %d of %d sounds that it may ask for are in the cache\n", here, count);
}

/* Before the game is gone: the device plays from what is Scene's. */
static void
close_made(void)
{
    MadeSound_Close(g.made);
}

static void
play_recording(
    char const* path,
    bool warm,
    int ticks_most)
{
    char const* const argv[] = { "sound_test", "--manifest", MANIFEST,
                                 "--replay",   path,         "--unlocked" };
    static struct PlatformConfig config;
    struct PlatformIo* io;
    struct NetTransport* wire;
    struct GameCore* core;
    struct GameHost host = { .now_us = now_us };
    int bytes_most = 0;

    CHECK(PlatformConfig_ReadCommandLine(&config, 6, (char**)argv));
    io = PlatformIo_New(&config.revision->manifest, false);
    CHECK(io);
    g_platform_io = io;
    wire = Transport_Open(&config);
    g.written = MixerCommands_New();
    g.passed_on = MixerCommands_New();
    g.made = MadeSound_Open(g.passed_on);
    host.mixer_commands = g.written;
    core = GameCore_New(&config.game, &host);
    g_reads_commands = read_game;

    g.core = core;
    g.warm = warm;
    g.cycle = g.asked = g.dropped = g.near_most = g.songs = g.samples_other = 0;
    g.samples_same = g.blocks = 0;
    g.mix_ns = g.mix_ns_most = 0;
    memset(g.late, 0, sizeof(g.late));
    list_reset(&g.v4);
    list_reset(&g.v3);
    RS_Audio_Init(&g.audio);
    ToriRS_AudioQueue_Reset(&g.queue);
    ToriRS_Mixer_Init(&g.mixer, TORIRS_AUDIO_SAMPLE_RATE);
    RS_Audio_SetMasterVolume(&g.audio, FULL, &g.queue);
    for( int bus = 0; bus < TORIRS_AUDIO_BUS_COUNT; bus++ )
        RS_Audio_SetBusVolume(&g.audio, bus, FULL, &g.queue);
    v3_run_queue();
    ToriRS_Mixer_Apply(
        &g.mixer,
        &(struct ToriRS_AudioCommand){ .kind = TORIRS_AUDIO_CMD_BUS_VOLUME,
                                       .target_bus = TORIRS_AUDIO_BUS_MUSIC });
    g.scene = ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    g.world = World_New();
    g.world->area_sound_generation = -1;

    while( !core->sound )
        frame(core, io, NULL);
    RS_Audio_SetSoundscapes(&g.audio, Configs_Soundscapes(core->configs));
    for( int bus = 0; bus < TORIRS_AUDIO_BUS_COUNT; bus++ )
        Sound_SetVolume(core->sound, bus, FULL);
    if( warm )
        warm_up(core, io);
    while( !NetReplay_HasEnded(wire) && core->server_tick_count < ticks_most )
    {
        int bytes;

        frame(core, io, wire);
        mix_both();
        bytes = clip_bytes(core->scene, core->sound);
        bytes_most = bytes > bytes_most ? bytes : bytes_most;
        g.assets_most = g.made->device->mixer.stats.assets_live > g.assets_most
                            ? g.made->device->mixer.stats.assets_live
                            : g.assets_most;
    }
    printf(
        "     %s: %d ticks, %d cycles: %d effects asked for, %d not played; %d plays in all, %d "
        "songs; at most %d "
        "places at once, %.1f MB of samples in use, %d sounds in the mixer\n",
        warm ? "warm" : "cold",
        core->server_tick_count,
        g.cycle,
        g.asked,
        g.dropped,
        g.made->device->mixer.stats.voices_started,
        g.songs,
        g.near_most,
        bytes_most / 1048576.0,
        g.assets_most);
    printf(
        "     %s: mixing 20 ms took %.0f us on average, %.0f us at most\n",
        warm ? "warm" : "cold",
        g.mix_ns / (double)g.blocks / 1000.0,
        g.mix_ns_most / 1000.0);

    g_ends_output = close_made;
    free_game(core);
    g_ends_output = NULL;
    g_reads_commands = NULL;
    MixerCommands_Free(g.written);
    MixerCommands_Free(g.passed_on);
    NetTransport_Free(wire);
    PlatformIo_Free(io);
    PlatformConfig_Free(&config);
    ToriRS_Mixer_Free(&g.mixer);
    RS_Audio_Shutdown(&g.audio);
    ToriDraw_SceneFree(g.scene);
    World_Free(g.world);
}

static void
compare_lists(void)
{
    int kinds[128] = { 0 };

    qsort(g.v4.lines, (size_t)g.v4.count, sizeof(struct Line), line_order);
    qsort(g.v3.lines, (size_t)g.v3.count, sizeof(struct Line), line_order);
    for( int i = 0; i < g.v4.count || i < g.v3.count; i++ )
    {
        if( i < g.v4.count && i < g.v3.count && line_order(&g.v4.lines[i], &g.v3.lines[i]) == 0 )
        {
            kinds[(int)g.v4.lines[i].what]++;
            continue;
        }
        printf("FAIL line %d of the lists (v4 has %d, v3 %d):\n", i, g.v4.count, g.v3.count);
        for( int k = i > 3 ? i - 3 : 0; k < i + 6; k++ )
        {
            if( k < g.v4.count )
                line_print("v4", &g.v4.lines[k]);
            if( k < g.v3.count )
                line_print("v3", &g.v3.lines[k]);
        }
        exit(1);
    }
    CHECK(kinds['p'] > 0);
    printf(
        "ok   the same as v3: %d started, %d changed, %d stopped\n",
        kinds['p'],
        kinds['c'],
        kinds['s']);
    printf(
        "%s %lld samples that are not silent are v3's, %d are not\n",
        g.samples_other ? "FAIL" : "ok  ",
        (long long)g.samples_same,
        g.samples_other);
    CHECK(g.samples_same > 0);
    CHECK(g.samples_other == 0);
}

#ifndef RECORDINGS
#define RECORDINGS "idx4683.bin:idx4732.bin:idx4708.bin:idx4684.bin:idx4752.bin"
#endif

static void
test_recordings(void)
{
    char const* list = getenv("V4_RECORDINGS") ? getenv("V4_RECORDINGS") : RECORDINGS;
    int const most = getenv("V4_SOUND_TICKS") ? atoi(getenv("V4_SOUND_TICKS")) : 1 << 30;
    int compared = 0;

    while( list && list[0] )
    {
        char path[1024];
        int const length = (int)strcspn(list, ":");

        snprintf(
            path,
            sizeof(path),
            "%s%s%.*s",
            list[0] == '/' ? "" : getenv("HOME"),
            list[0] == '/' ? "" : "/.rsprox-index-cache/bin/",
            length,
            list);
        printf("---- %.*s\n", length, list);
        memset(g.known, 0, NO_SUCH_ID);
        g.trace = getenv("V4_SOUND_TRACE") ? fopen(getenv("V4_SOUND_TRACE"), "w") : NULL;
        play_recording(path, false, most);
        if( g.trace )
            fclose(g.trace);
        g.trace = NULL;
        printf("     cold: cycles late:");
        for( int i = 0; i <= MAX_CYCLES_LATE; i++ )
            printf(" %d", g.late[i]);
        printf("\n");
        play_recording(path, true, most);
        compare_lists();
        compared++;
        list += length;
        list += list[0] == ':';
    }
    CHECK(compared > 0);
}

/* ---- Sound's own rules, with nothing behind it ---- */

/* A cycle in which those that are needed are here, or not. Returns how many orders of that sort
 * there were. */
static int
cycle_of(
    struct Sound* s,
    bool here,
    unsigned what)
{
    struct SoundCommand const* orders;
    struct SoundClip* clips;
    int count;
    int of_it = 0;

    clips = Sound_ListClips(s, &count);
    for( int i = 0; i < count; i++ )
        if( clips[i].needed && here )
        {
            clips[i].asset = 100 + clips[i].id;
            clips[i].is_loaded = true;
            clips[i].length_cycles = 20;
        }
    orders = Sound_EndStep(s, &count);
    for( int i = 0; i < count; i++ )
        of_it += orders[i].kind == what;
    return of_it;
}

static int
clip_count(struct Sound* s)
{
    int count;
    int needed = 0;
    struct SoundClip const* const clips = Sound_ListClips(s, &count);

    for( int i = 0; i < count; i++ )
        needed += clips[i].needed;
    return needed;
}

/* By v3's row of numbers. A frame with one sound draws none. */
static void
test_frame_sounds(void)
{
    static struct RS_Soundscapes const none = { 0 };
    struct RSCache_Dat2ConfigFrameSound const three[] = {
        { .id = 1, .weight = 5 },
        { .id = 2 },
        { .id = 3, .weight = 4 }
    };
    struct Sound* const s = Sound_New(&none);
    uint32_t state = 0x9e3779b9u;
    int heard[4] = { 0 };

    for( int i = 0; i < 1000; i++ )
    {
        int const id = Sound_ChooseFrameSound(s, three, 3)->id;
        int roll;

        CHECK(Sound_ChooseFrameSound(s, &three[1], 1)->id == 2);
        state = state * 1664525u + 1013904223u;
        roll = (int)((state >> 16) % 10u);
        CHECK(id == (roll < 5 ? 1 : roll < 6 ? 2 : 3));
        heard[id]++;
    }
    CHECK(heard[1] > heard[3]);
    CHECK(heard[3] > heard[2]);
    CHECK(heard[2] > 0);
    Sound_Free(s);
}

static void
test_rules(void)
{
    static struct RS_Soundscapes const none = { 0 };
    struct Sound* s = Sound_New(&none);
    struct SoundSource const fire = {
        .loc = 5, .x = 10, .z = 10, .size_x = 1, .size_z = 1, .radius = 8, .loop_sound = 7
    };

    /* Muted: nothing is asked for. */
    Sound_BeginStep(s, 10, 10, 0, true);
    Sound_AddSource(s, &fire);
    Sound_PlayEffect(s, 1, 1, 0, NULL);
    Sound_PlaySong(s, 2, -1, 0, 0);
    Sound_SetAmbience(s, 3, 0);
    CHECK(clip_count(s) == 0);
    CHECK(cycle_of(s, true, SOUND_PLAY) == 0);
    /* The song and the ambience were not forgotten: they begin when they can be heard. The effect
     * was. */
    for( int bus = 0; bus < TORIRS_AUDIO_BUS_COUNT; bus++ )
        Sound_SetVolume(s, bus, FULL);
    Sound_BeginStep(s, 10, 10, 0, false);
    CHECK(clip_count(s) == 2);
    CHECK(cycle_of(s, true, SOUND_PLAY) == 2);
    Sound_Reset(s);
    Sound_BeginStep(s, 10, 10, 0, false);
    CHECK(cycle_of(s, true, SOUND_STOP) == 2);
    Sound_BeginStep(s, 10, 10, 0, false);
    CHECK(clip_count(s) == 0);

    /* Here in the tenth cycle after its time it is played; in the eleventh no more. */
    for( int late = MAX_CYCLES_LATE - 1; late <= MAX_CYCLES_LATE; late++ )
    {
        int played = 0;

        Sound_PlayEffect(s, 1 + late, 1, 3, NULL);
        for( int i = 0; i < 3 + late; i++ )
        {
            Sound_BeginStep(s, 10, 10, 0, false);
            CHECK(cycle_of(s, false, SOUND_PLAY) == 0);
        }
        for( int i = 0; i < 2; i++ )
        {
            Sound_BeginStep(s, 10, 10, 0, false);
            played += cycle_of(s, true, SOUND_PLAY);
        }
        CHECK(played == (late < MAX_CYCLES_LATE));
    }
    /* Its sound stays locked as long as it plays: 20 cycles, twice, and a block. */
    Sound_Reset(s);
    Sound_PlayEffect(s, 60, 2, 0, NULL);
    Sound_BeginStep(s, 10, 10, 0, false);
    CHECK(cycle_of(s, true, SOUND_PLAY) == 1);
    for( int i = 1; i < 2 * 20 + MIXER_BLOCK_CYCLES; i++ )
    {
        Sound_BeginStep(s, 10, 10, 0, false);
        CHECK(clip_count(s) == 1);
        (void)cycle_of(s, true, SOUND_PLAY);
    }
    Sound_BeginStep(s, 10, 10, 0, false);
    CHECK(clip_count(s) == 0);
    (void)cycle_of(s, true, SOUND_PLAY);

    /* No more than the real client keeps. And 0 loops is nothing. */
    for( int i = 0; i < MAX_EFFECTS + 10; i++ )
        Sound_PlayEffect(s, 70, 1, 0, NULL);
    Sound_PlayEffect(s, 71, 0, 0, NULL);
    Sound_BeginStep(s, 10, 10, 0, false);
    CHECK(cycle_of(s, true, SOUND_PLAY) == MAX_EFFECTS);

    /* It hums; it is told once when he has taken a step, and not when he stands; it fades as he
     * leaves. */
    Sound_Reset(s);
    Sound_BeginStep(s, 10, 10, 0, true);
    Sound_AddSource(s, &fire);
    CHECK(cycle_of(s, true, SOUND_PLAY) == 1);
    Sound_BeginStep(s, 12, 10, 0, false);
    Sound_AddSource(s, &fire);
    CHECK(cycle_of(s, true, SOUND_CHANGE) == 1);
    Sound_BeginStep(s, 12, 10, 0, false);
    Sound_AddSource(s, &fire);
    CHECK(cycle_of(s, true, SOUND_CHANGE) == 0);
    Sound_BeginStep(s, 30, 10, 0, false);
    Sound_AddSource(s, &fire);
    CHECK(cycle_of(s, true, SOUND_CHANGE) == 1);
    Sound_Free(s);
    printf(
        "ok   muted, late, locked while it plays, no more than %d, told when he moves\n",
        MAX_EFFECTS);
}

/* 2004: one that would be over before the last one is not played, but the last one again is. Every
 * sound here is 20 cycles long. */
static void
test_one_effect(void)
{
    static struct RS_Soundscapes const none = { 0 };
    static struct
    {
        int id;
        int loops;
        bool plays;
    } const k_row[] = {
        { 60, 3, true  }, /* until 60 */
        { 61, 1, false },
        { 60, 3, true  }, /* again */
        { 60, 1, false }, /* the same one, but not as often */
        { 61, 4, true  }, /* until 84: longer than what sounds */
        { 60, 3, false },
    };
    struct Sound* const s = Sound_New(&none);

    Sound_SetVolume(s, TORIRS_AUDIO_BUS_EFFECTS, FULL);
    for( int one = 1; one >= 0; one-- )
    {
        Sound_SetSingleEffectRule(s, one != 0);
        for( size_t i = 0; i < sizeof(k_row) / sizeof(k_row[0]); i++ )
        {
            Sound_PlayEffect(s, k_row[i].id, k_row[i].loops, 0, NULL);
            Sound_BeginStep(s, 10, 10, 0, false);
            CHECK(cycle_of(s, true, SOUND_PLAY) == (one ? k_row[i].plays : 1));
        }
        for( int i = 0; i < 100; i++ )
        {
            Sound_BeginStep(s, 10, 10, 0, false);
            (void)cycle_of(s, true, SOUND_PLAY);
        }
    }
    Sound_Free(s);
    printf("ok   2004: an effect that ends before the last one is not played\n");
}

/* ---- the songs of 2004 ---- */

enum
{
    OLD_SONG_CYCLES = 1000,
    OLD_JINGLE_CYCLES = 80
};

struct Heard
{
    int plays; /* the song or jingle that begins; -1: none */
    int stops;
    int volume; /* of what plays, when it is changed; -1: it is not */
};

/* One cycle; all sounds are here. */
static struct Heard
old_cycle(struct Sound* s)
{
    struct Heard heard = { .plays = -1, .volume = -1 };
    struct SoundCommand const* orders;
    struct SoundClip* clips;
    int count;

    Sound_BeginStep(s, 10, 10, 0, false);
    clips = Sound_ListClips(s, &count);
    for( int i = 0; i < count; i++ )
        if( clips[i].needed )
        {
            clips[i].asset = 100 + clips[i].id;
            clips[i].is_loaded = true;
            clips[i].length_cycles =
                clips[i].kind == SOUND_SONG ? OLD_SONG_CYCLES : OLD_JINGLE_CYCLES;
        }
    orders = Sound_EndStep(s, &count);
    for( int i = 0; i < count; i++ )
        if( orders[i].kind == SOUND_PLAY )
        {
            CHECK(orders[i].loops == 0);
            CHECK(heard.plays < 0);
            heard.plays = orders[i].asset - 100;
        }
        else if( orders[i].kind == SOUND_STOP )
            heard.stops++;
        else if( orders[i].kind == SOUND_CHANGE )
            heard.volume = orders[i].volume;
    return heard;
}

/* Nothing begins or ends, and nothing is changed. */
static void
old_quiet(
    struct Sound* s,
    int cycles)
{
    while( cycles-- > 0 )
    {
        struct Heard const heard = old_cycle(s);

        CHECK(heard.plays < 0);
        CHECK(heard.stops == 0);
        CHECK(heard.volume < 0);
    }
}

static void
test_old_songs(void)
{
    static struct RS_Soundscapes const none = { 0 };
    struct OldMusicRules const rules = { .song_waits_for_jingle = true };
    struct Sound* const s = Sound_New(&none);
    struct Heard heard;
    int const fade = OLD_MUSIC_FADE_DB * 50 / OLD_MUSIC_FADE_DB_PER_SECOND;
    int volume = FULL;

    Sound_UseSongRules2004(s, &rules);
    Sound_SetMusicLevel2004(s, 0);
    Sound_PlayTitleSong(s, 1);
    CHECK(old_cycle(s).plays == 1);
    old_quiet(s, 50);
    /* The world's song: the title's goes down first. */
    Sound_PlaySong2004(s, 2);
    for( int i = 1; i < fade; i++ )
    {
        heard = old_cycle(s);
        CHECK(heard.plays < 0);
        CHECK(heard.stops == 0);
        CHECK((heard.volume >= 0) == (i % 5 == 1));
        CHECK(heard.volume <= volume);
        volume = heard.volume >= 0 ? heard.volume : volume;
    }
    CHECK(volume == 4); /* 36 dB below 255 */
    heard = old_cycle(s);
    CHECK(heard.plays == 2);
    CHECK(heard.stops == 1);
    Sound_PlaySong2004(s, 2);
    old_quiet(s, 600);
    printf(
        "ok   2004: a song goes down for %d cycles before the next; the same again is none\n",
        fade);

    /* The LOOP button: silence and the song again, before it is over. */
    Sound_PlaySong2004(s, 9);
    Sound_PlaySong2004(s, 2);
    old_quiet(s, OLD_SONG_CYCLES + MIXER_BLOCK_CYCLES - 601);
    CHECK(old_cycle(s).plays == 2);
    old_quiet(s, OLD_SONG_CYCLES + MIXER_BLOCK_CYCLES - 1);
    old_quiet(s, 400); /* that was the last time */
    CHECK(clip_count(s) == 0);
    printf("ok   2004: a song that the server repeats is played to its end, and once more\n");

    /* A jingle breaks it off, at once; what the server names meanwhile waits. */
    Sound_PlaySong2004(s, 3);
    CHECK(old_cycle(s).plays == 3);
    Sound_PlayJingle2004(s, 7, 1000);
    heard = old_cycle(s);
    CHECK(heard.plays == 7);
    CHECK(heard.stops == 1);
    Sound_PlaySong2004(s, 4);
    old_quiet(s, 48);
    CHECK(old_cycle(s).stops == 1); /* the 50th: before its notes are over */
    CHECK(old_cycle(s).plays == 4); /* now it is here */
    printf("ok   2004: a jingle at once, and the song when the packet's time is over\n");

    Sound_SetMusicLevel2004(s, 4);
    CHECK(old_cycle(s).stops == 1);
    Sound_PlaySong2004(s, 5);
    old_quiet(s, 30);
    Sound_SetMusicLevel2004(s, 3);
    CHECK(s->volume[TORIRS_AUDIO_BUS_MUSIC] == 64); /* 12 dB below 255 */
    CHECK(old_cycle(s).plays == 5);
    Sound_Reset(s);
    CHECK(old_cycle(s).stops >= 1); /* and what has ended a moment ago, once more */
    old_quiet(s, 30);
    Sound_Free(s);
    printf("ok   2004: none, and back again; and silence after a logout\n");
}

/* ---- songs ---- */

/* A cache, a scheduler and a Scene, without a game. */
struct Rig
{
    struct PlatformConfig config;
    struct PlatformIo* io;
    struct GameHost host;
    struct GameCoreScheduler* scheduler;
    struct Background* background;
    struct Revision const* revision; /* the config's */
    struct CacheReader* cache_reader;
    struct Configs* configs;
    uint32_t longest_us; /* one turn of all Tasks */
};

struct Startup
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Rig* rig;
};

static enum ToriRS_TaskStep
startup_step_of_rig(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Startup* const self = (struct Startup*)task;
    struct Rig* const r = self->rig;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_ReadConfigs(r->cache_reader, r->configs));
    PT_END(&self->pt);
}

static void
startup_free_of_rig(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_rig_startup = { .step = startup_step_of_rig,
                                                        .free = startup_free_of_rig };

/* `us` 0: a turn for each Task, and no more. */
static void
rig_frame(
    struct Rig* r,
    struct Scene* s,
    uint64_t us)
{
    struct ToriRS_Task* load;

    while( s && (load = SceneLoads_CreateNextTask(s, Configs_Provider(r->configs))) )
        GameCoreScheduler_StartTask(r->scheduler, load);
    PlatformIo_PumpCacheDownload(r->io, 1000);
    run_frame_alone(r->scheduler, r->background, now_us(NULL) + us);
}

static void
rig_settle(
    struct Rig* r,
    struct Scene* s)
{
    for( int i = 0; i < 3; i++ )
        do
            rig_frame(r, s, 1000000);
        while( GameCoreScheduler_CountTasks(r->scheduler) > 0 );
}

static void
rig_open(struct Rig* r)
{
    char const* const argv[] = { "sound_test", "--manifest", MANIFEST };
    struct Startup* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    memset(r, 0, sizeof(*r));
    CHECK(PlatformConfig_ReadCommandLine(&r->config, 3, (char**)argv));
    r->io = PlatformIo_New(&r->config.revision->manifest, false);
    CHECK(r->io);
    g_platform_io = r->io;
    r->host = (struct GameHost){ .now_us = now_us };
    r->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&r->host), false);
    r->background = Background_New(r->scheduler, r->host.worker, false);
    r->revision = r->config.revision;
    r->cache_reader = CacheReader_New(
        &r->revision->cache,
        RevisionRules_CacheLimits(&r->revision->profile),
        GameCoreScheduler_GetTaskQueue(r->scheduler),
        Background_Workers(r->background));
    r->configs = Configs_New(r->cache_reader->provider);
    task->task.vtable = &k_rig_startup;
    task->rig = r;
    PT_INIT(&task->pt);
    GameCoreScheduler_StartTask(r->scheduler, &task->task);
    rig_settle(r, NULL);
}

static void
rig_close(struct Rig* r)
{
    GameCoreScheduler_FreeTasks(r->scheduler);
    Background_Free(r->background);
    r->background = NULL;
    Configs_Free(r->configs);
    CacheReader_Free(r->cache_reader);
    GameCoreScheduler_Free(r->scheduler);
    PlatformIo_Free(r->io);
    PlatformConfig_Free(&r->config);
}

/* What the mixer is told of songs, and that they are whole while it has them. */
static char g_said[4096];
static struct ToriRS_MusicPlayer* g_song[1024];

static void
said(
    char const* what,
    int id)
{
    size_t const at = strlen(g_said);

    CHECK(at < sizeof(g_said) - 64);
    snprintf(g_said + at, sizeof(g_said) - at, "%s %d;", what, id);
}

static void
hold_song(
    SceneId id,
    struct ToriRS_MusicPlayer* song)
{
    said("song", id);
    CHECK(id < 1024 && !g_song[id]);
    CHECK(song->song && song->song->midi_size > 0);
    CHECK(song->bank.patch_count > 0 && song->bank.sample_count > 0);
    g_song[id] = song;
}

static void
let_go(SceneId id)
{
    said("removed", id);
    CHECK(id < 1024 && g_song[id]);
    /* It is not freed yet. */
    CHECK(g_song[id]->song->midi_size > 0 && ToriMem_GroupOf(g_song[id]) == ToriMem_Audio());
    g_song[id] = NULL;
}

static struct MixerCommands* g_commands;
static struct MadeSound* g_reader; /* NULL: the songs are held, and not played */

static void
read_rig(void)
{
    struct MixerCommand const* c;

    MadeSound_ReadCommands(g_reader);
    while( !g_reader && (c = MixerCommands_TakeNext(g_commands)) )
        if( c->kind == MIXER_ADD_SONG )
            hold_song(c->id, c->u.song);
        else if( c->kind == MIXER_REMOVE )
            let_go(c->id);
}

static void
expect(
    char const* format,
    int a,
    int b)
{
    char line[256];

    read_rig();
    snprintf(line, sizeof(line), format, a, b);
    if( strcmp(line, g_said) != 0 )
    {
        printf("FAIL the mixer was told \"%s\", not \"%s\"\n", g_said, line);
        exit(1);
    }
    g_said[0] = '\0';
}

/* With a mixer that holds what it is given (`plays`: that plays it), or with none. */
static struct Scene*
scene_open(
    struct Rig* r,
    bool plays,
    size_t keep)
{
    g_commands = MixerCommands_New();
    g_reader = plays ? MadeSound_Open(g_commands) : NULL;
    g_reads_commands = read_rig;
    return Scene_New(
        NULL,
        (struct SceneRendererNeeds){ 0 },
        g_commands,
        r->revision->profile.memory.model_scratch,
        keep);
}

/* The mixer ends first, for it plays from what is Scene's. */
static void
scene_close(struct Scene* s)
{
    MadeSound_Close(g_reader);
    SceneLoads_FreeScene(s);
    MixerCommands_Free(g_commands);
    memset(g_song, 0, sizeof(g_song));
    g_reader = NULL;
    g_reads_commands = NULL;
}

/* What scene_test.c asks of every other kind. */
static void
test_song_asset(
    struct Rig* r,
    enum SceneKind kind,
    int cache_id)
{
    struct Scene* s = scene_open(r, false, 0);
    struct ToriRS_Task* load;
    SceneId id;
    SceneId other;

    /* Before the load: an empty id, the same for the same song, and one Load for both locks. The
     * other table's song of that number is another one. */
    id = Scene_LockAsset(s, kind, cache_id);
    CHECK(id > 0 && !Scene_GetAsset(s, id));
    CHECK(Scene_LockAsset(s, kind, cache_id) == id);
    other = Scene_LockAsset(s, kind == SCENE_SONG ? SCENE_JINGLE : SCENE_SONG, cache_id);
    CHECK(other != id);
    Scene_UnlockAsset(s, other);
    load = SceneLoads_CreateNextTask(s, Configs_Provider(r->configs));
    CHECK(load);
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    GameCoreScheduler_StartTask(r->scheduler, load);
    /* While it runs. */
    rig_frame(r, NULL, 0);
    CHECK(!Scene_GetAsset(s, id));
    CHECK(Scene_LockAsset(s, kind, cache_id) == id);
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    expect("", 0, 0);
    rig_settle(r, s);
    /* After it. */
    CHECK(Scene_GetAsset(s, id));
    read_rig();
    CHECK(Scene_GetAsset(s, id)->song == g_song[id]);
    CHECK(Scene_LockAsset(s, kind, cache_id) == id);
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    expect("song %d;", id, 0);
    /* The renderer's loss is not the mixer's: it is told nothing again, and has the song still. */
    GameCoreScheduler_StartTask(r->scheduler, CreateTask_SceneResend(s));
    rig_settle(r, s);
    CHECK(Scene_GetAsset(s, id)->song == g_song[id]);
    expect("", 0, 0);
    /* Four locks. The last unlock takes it from the mixer first, and then frees it. */
    for( int i = 0; i < 3; i++ )
        Scene_UnlockAsset(s, id);
    CHECK(Scene_GetAsset(s, id));
    expect("", 0, 0);
    Scene_UnlockAsset(s, id);
    expect("removed %d;", id, 0);

    /* Unlocked while it loads, sooner and later: it is loaded first, and goes. */
    for( int turns = 1; turns < 8; turns++ )
    {
        id = Scene_LockAsset(s, kind, cache_id);
        for( int i = 0; i < turns; i++ )
            rig_frame(r, s, 0);
        Scene_UnlockAsset(s, id);
        rig_settle(r, s);
        CHECK(!g_song[id]);
        expect("song %d;removed %d;", id, id);
    }
    /* Unlocked and locked again: it stays. */
    id = Scene_LockAsset(s, kind, cache_id);
    rig_frame(r, s, 0);
    Scene_UnlockAsset(s, id);
    CHECK(Scene_LockAsset(s, kind, cache_id) == id);
    rig_settle(r, s);
    CHECK(Scene_GetAsset(s, id));
    expect("song %d;", id, 0);
    /* What the cache has not stays empty, and is not asked for again. */
    other = Scene_LockAsset(s, kind, NO_SUCH_ID);
    rig_settle(r, s);
    CHECK(!Scene_GetAsset(s, other));
    Scene_UnlockAsset(s, other);
    CHECK(Scene_LockAsset(s, kind, NO_SUCH_ID) == other);
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    expect("", 0, 0);
    scene_close(s);

    /* Within the budget it stays, and is here at once. */
    s = scene_open(r, false, 64u << 20);
    id = Scene_LockAsset(s, kind, cache_id);
    rig_settle(r, s);
    Scene_UnlockAsset(s, id);
    CHECK(Scene_LockAsset(s, kind, cache_id) == id);
    CHECK(Scene_GetAsset(s, id));
    expect("song %d;", id, 0);
    scene_close(s);
}

/* Without what the process keeps for the next model or archive. */
static size_t
live_bytes(void)
{
    ToriDraw_NormalsPoolDrain();
    ToriMem_PagePoolRelease();
    return (size_t)ToriMem_LiveTotal();
}

/* What v3's loader leaves when it is freed as an instrument has been read and not yet taken: it
 * does not end the read (Task_Dat2MusicPatchLoad_Free, src/engine/dat2/task_dat2_music_load.c). So
 * it is counted, not checked. */
static size_t g_left_by_v3;

/* Freed in the middle of its loads, however far they are. */
static void
test_song_dropped(void)
{
    int whole = 0;

    for( int turns = 0; turns < 12; turns++ )
    {
        size_t const before = live_bytes();
        size_t left;

        struct PlatformIo* const outer = g_platform_io;
        struct Rig other;
        struct Scene* s;

        rig_open(&other);
        s = scene_open(&other, false, 0);
        Scene_LockAsset(s, SCENE_SONG, 76);
        Scene_LockAsset(s, SCENE_JINGLE, 77);
        for( int i = 0; i < turns; i++ )
            rig_frame(&other, s, 0);
        GameCoreScheduler_FreeTasks(other.scheduler);
        Background_Free(other.background);
        other.background = NULL;
        scene_close(s);
        rig_close(&other);
        g_platform_io = outer;
        g_said[0] = '\0';
        left = live_bytes() - before;
        g_left_by_v3 += left;
        whole += left == 0;
    }
    CHECK(whole > 6);
}

/* ---- the mixer's own thread ---- */

static bool g_plays_on;

static void*
device_thread(void* user)
{
    static int16_t block[1024 * 2];
    int64_t* const sum = user;

    while( __atomic_load_n(&g_plays_on, __ATOMIC_ACQUIRE) )
    {
        pull(block, 1024);
        for( int i = 0; i < 2048; i++ )
            *sum += block[i] != 0;
        usleep(200);
    }
    return NULL;
}

/* As many commands as can be while a thread mixes: songs and sounds come, play and go under
 * it. And it allocates nothing: what the song's synth and the mixer had for a block before, they
 * have after. */
static void
test_thread(struct Rig* r)
{
    struct Scene* const s = scene_open(r, true, 0);
    struct MadeSound* const made = g_reader;
    pthread_t thread;
    int64_t sum = 0;
    int32_t* const accumulator = made->device->mixer.accumulator;
    int16_t* const scratch = made->device->mixer.source_scratch;
    int voice = 0;
    uint64_t longest = 0;
    struct SoundVoiceCounts counts;
    int most_playing = 0;

    CHECK(accumulator && scratch);
    g_threaded = true;
    g_touches = 0;
    __atomic_store_n(&g_plays_on, true, __ATOMIC_RELEASE);
    CHECK(pthread_create(&thread, NULL, device_thread, &sum) == 0);
    for( int round = 0; round < 6; round++ )
    {
        SceneId const song =
            Scene_LockAsset(s, round % 2 ? SCENE_JINGLE : SCENE_SONG, round % 2 ? 152 : 76);
        SceneId const sound = Scene_LockAsset(s, SCENE_SOUND, 2000 + round);
        struct SceneVoiceSettings how = { .bus = TORIRS_AUDIO_BUS_MUSIC,
                                          .volume = 255,
                                          .pan = 8192,
                                          .rate = 256,
                                          .loop_count = -1,
                                          .sound = song,
                                          .fade_ms = 100 };
        int32_t* notes;
        uint64_t began;

        rig_settle(r, s);
        CHECK(Scene_GetAsset(s, song) && Scene_GetAsset(s, sound));
        notes = Scene_GetAsset(s, song)->song->synth.accumulator;
        CHECK(notes);
        Scene_PlayVoice(s, ++voice, &how);
        for( int i = 0; i < 300; i++ )
        {
            struct SceneVoiceSettings const effect = { .bus = i % 2 ? TORIRS_AUDIO_BUS_EFFECTS
                                                                    : TORIRS_AUDIO_BUS_AREA,
                                                       .volume = 1 + i % 255,
                                                       .pan = i * 50,
                                                       .rate = 256,
                                                       .loop_count = i % 3 - 1,
                                                       .sound = sound };

            Scene_PlayVoice(s, ++voice, &effect);
            Scene_ChangeVoice(s, voice - i % 7, &effect);
            Scene_SetVolume(s, i % 3, 100 + i % 100);
            if( i % 4 == 0 )
                Scene_StopVoice(s, voice);
            read_rig();
            MadeSound_CountVoices(made, &counts); /* for the page "Status": under the lock too */
            most_playing = counts.playing > most_playing ? counts.playing : most_playing;
            usleep(100);
        }
        CHECK(Scene_GetAsset(s, song)->song->synth.accumulator == notes);
        began = now_us(NULL);
        Scene_UnlockAsset(s, song); /* it plays still */
        Scene_UnlockAsset(s, sound);
        read_rig();
        longest = now_us(NULL) - began > longest ? now_us(NULL) - began : longest;
    }
    CHECK(
        made->device->mixer.accumulator == accumulator &&
        made->device->mixer.source_scratch == scratch);
    __atomic_store_n(&g_plays_on, false, __ATOMIC_RELEASE);
    pthread_join(thread, NULL);
    g_threaded = false;
    CHECK(g_touches > 2000);
    MadeSound_CountVoices(made, &counts);
    CHECK(counts.playing == ToriRS_Mixer_LiveVoiceCount(&made->device->mixer));
    CHECK(counts.stolen == made->device->mixer.stats.voices_stolen);
    CHECK(most_playing > 1 && most_playing <= TORIRS_MIXER_MAX_VOICES);
    CHECK(sum > 0);
    CHECK(made->device->block_count > 100);
    printf(
        "ok   a thread mixed %d blocks meanwhile, the longest %.2f ms; to take away a song that "
        "plays, and a sound: "
        "%.2f ms at most\n",
        made->device->block_count,
        (double)made->device->longest_block / 1000000.0,
        (double)longest / 1000.0);
    scene_close(s);
}

/* SDL's own device, silent: its "dummy" driver takes the blocks at the pace of a real one. */
static void
test_sdl(struct Rig* r)
{
#ifndef NO_SDL
    struct MixerCommands* const commands = MixerCommands_New();
    struct PlatformSound* sound;
    struct Scene* s;
    SceneId song;

    CHECK(setenv("SDL_AUDIODRIVER", "dummy", 1) == 0);
    sound = PlatformSound_Open(commands);
    CHECK(sound);
    CHECK(strcmp(SDL_GetCurrentAudioDriver(), "dummy") == 0);
    s = Scene_New(
        NULL,
        (struct SceneRendererNeeds){ 0 },
        commands,
        r->revision->profile.memory.model_scratch,
        0);
    song = Scene_LockAsset(s, SCENE_SONG, 76);
    rig_settle(r, s);
    Scene_PlayVoice(
        s,
        1,
        &(struct SceneVoiceSettings){ .bus = TORIRS_AUDIO_BUS_MUSIC,
                                      .volume = 255,
                                      .pan = 8192,
                                      .rate = 256,
                                      .loop_count = -1,
                                      .sound = song });
    for( int i = 0; i < 10; i++ )
    {
        usleep(
            100000); /* a frame that is much too late, ten times: the device does not wait for it */
        Scene_ChangeVoice(
            s,
            1,
            &(struct SceneVoiceSettings){
                .bus = TORIRS_AUDIO_BUS_MUSIC, .volume = 200 + i, .pan = 8192 });
        PlatformSound_ReadCommands(sound);
    }
    CHECK(Scene_GetAsset(s, song)->song->synth.stats.notes_started > 0);
    PlatformSound_Close(sound);
    SceneLoads_FreeScene(s);
    MixerCommands_Free(commands);
    printf("ok   SDL's device, with its dummy driver\n");
#endif
}

/* ---- a song, heard ---- */

enum
{
    SEGMENTS = 16
};

/* One client's sound of a whole scene, and where in it each song begins. */
struct Tape
{
    int16_t* samples;
    int frames;
    int from[SEGMENTS];
    int id[SEGMENTS];
    int count;
};

struct Step
{
    int cycle;
    enum
    {
        SONG,
        JINGLE,
        STOP,
        SWAP
    } what;
    int id;
    int second;
    int fade_out_ms;
    int fade_in_ms;
};

static void
tape_begins(
    struct Tape* t,
    int id)
{
    CHECK(t->count < SEGMENTS);
    t->from[t->count] = t->frames;
    t->id[t->count++] = id;
}

static void
play_v3(
    struct Rig* r,
    struct Step const* steps,
    int count,
    int cycles,
    struct Tape* t)
{
    static struct RS_Audio audio;
    static struct ToriRS_AudioQueue queue;
    static struct ToriRS_Mixer mixer;
    struct ToriRS_AudioFeedback const device = { .device_open = true };
    struct ToriDraw_Scene* const scene =
        ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    int started = 0;

    RS_Audio_Init(&audio);
    ToriRS_AudioQueue_Reset(&queue);
    ToriRS_Mixer_Init(&mixer, TORIRS_AUDIO_SAMPLE_RATE);
    /* One cycle before the tape begins: so that the first song, once it is loaded, begins with it,
     * as v4's does. */
    for( int cycle = -1; cycle < cycles; cycle++ )
    {
        for( int i = 0; i < count; i++ )
            if( steps[i].cycle != (cycle < 0 ? 0 : cycle) || (cycle == 0 && steps[i].cycle == 0) )
                continue;
            else if( steps[i].what == SONG && steps[i].second < 0 )
                RS_Audio_Song(&audio, steps[i].id, true, steps[i].fade_out_ms, steps[i].fade_in_ms);
            else if( steps[i].what == SONG )
                RS_Audio_SongWithSecondary(
                    &audio,
                    steps[i].id,
                    steps[i].second,
                    steps[i].fade_out_ms,
                    steps[i].fade_in_ms);
            else if( steps[i].what == JINGLE )
                RS_Audio_Jingle(&audio, steps[i].id, 0);
            else if( steps[i].what == STOP )
                RS_Audio_SongStop(&audio, steps[i].fade_out_ms);
            else
                RS_Audio_SongSwap(&audio, steps[i].fade_out_ms, steps[i].fade_in_ms);
        RS_Audio_Tick(&audio, NULL, NULL, scene, NULL, 0, 0, 0, &device, &queue);
        for( int i = 0; i < queue.count; i++ )
        {
            ToriRS_Mixer_Apply(&mixer, &queue.commands[i]);
            if( queue.commands[i].kind == TORIRS_AUDIO_CMD_VOICE_START )
                tape_begins(t, queue.commands[i].source_id);
        }
        started += queue.count;
        ToriRS_AudioQueue_Reset(&queue);
        v3_load_song(&audio.music, r->scheduler, r->background, Configs_Provider(r->configs));
        if( cycle < 0 )
            continue;
        ToriRS_Mixer_Render(&mixer, t->samples + t->frames * 2, CYCLE_FRAMES);
        t->frames += CYCLE_FRAMES;
    }
    CHECK(started > 0);
    ToriRS_Mixer_Free(&mixer);
    RS_Audio_Shutdown(&audio);
    ToriDraw_SceneFree(scene);
}

static void
play_v4(
    struct Rig* r,
    struct Step const* steps,
    int count,
    int cycles,
    struct Tape* t)
{
    static struct RS_Soundscapes const none = { 0 };
    struct Scene* const scene = scene_open(r, true, 64u << 20);
    struct GameCore core = { .scene = scene, .configs = r->configs, .sound = Sound_New(&none) };

    for( int bus = 0; bus < TORIRS_AUDIO_BUS_COUNT; bus++ )
        Sound_SetVolume(core.sound, bus, FULL);
    /* As when it was heard before: the length of a load is no difference between the two. */
    for( int i = 0; i < count; i++ )
    {
        if( steps[i].what == SONG && steps[i].second >= 0 )
            Scene_LockAsset(scene, SCENE_SONG, steps[i].second);
        if( steps[i].what == SONG || steps[i].what == JINGLE )
            Scene_LockAsset(scene, steps[i].what == SONG ? SCENE_SONG : SCENE_JINGLE, steps[i].id);
    }
    rig_settle(r, scene);
    for( int cycle = 0; cycle < cycles; cycle++ )
    {
        struct SoundCommand const* orders;
        int order_count;

        for( int i = 0; i < count; i++ )
            if( steps[i].cycle == cycle && steps[i].what == SONG )
                Sound_PlaySong(
                    core.sound,
                    steps[i].id,
                    steps[i].second,
                    steps[i].fade_out_ms,
                    steps[i].fade_in_ms);
            else if( steps[i].cycle == cycle && steps[i].what == JINGLE )
                Sound_PlayJingle(core.sound, steps[i].id);
            else if( steps[i].cycle == cycle && steps[i].what == STOP )
                Sound_StopSong(core.sound, steps[i].fade_out_ms);
            else if( steps[i].cycle == cycle )
                Sound_SwapToSecondSong(core.sound, steps[i].fade_out_ms, steps[i].fade_in_ms);
        Sound_BeginStep(core.sound, 0, 0, 0, false);
        update_clips(&core);
        orders = Sound_EndStep(core.sound, &order_count);
        for( int i = 0; i < order_count; i++ )
        {
            for( int k = 0; orders[i].kind == SOUND_PLAY && k < core.sound->clip_count; k++ )
                if( core.sound->clips[k].asset == orders[i].asset )
                    tape_begins(t, core.sound->clips[k].id);
            send_sound_command(&core, &orders[i]);
        }
        read_rig();
        pull(t->samples + t->frames * 2, CYCLE_FRAMES);
        t->frames += CYCLE_FRAMES;
    }
    Sound_Free(core.sound);
    scene_close(scene);
}

/* The frame of the next request after this one's start, or its end. */
static int
asked_next(
    struct Step const* steps,
    int count,
    int from,
    int end)
{
    for( int i = 0; i < count; i++ )
        if( steps[i].cycle * CYCLE_FRAMES > from && steps[i].cycle * CYCLE_FRAMES < end )
            return steps[i].cycle * CYCLE_FRAMES;
    return end;
}

/* The same songs in the same order, and each of them the same samples. The first begins at the same
 * moment in both and is compared to its end, with its fade. A later one begins a cycle or two
 * sooner than in v3, which loads it only then: it is compared until something else is asked for. v3
 * cuts a song off in the last cycle of its fade, for it has counted the first one twice; v4 lets it
 * end. That one cycle may be silent in v3. */
static void
test_heard(
    struct Rig* r,
    char const* what,
    struct Step const* steps,
    int count,
    int cycles)
{
    enum
    {
        APART = 6 * CYCLE_FRAMES
    };
    struct Tape v3 = { .samples = calloc((size_t)cycles * CYCLE_FRAMES, 4) };
    struct Tape v4 = { .samples = calloc((size_t)cycles * CYCLE_FRAMES, 4) };

    play_v3(r, steps, count, cycles, &v3);
    play_v4(r, steps, count, cycles, &v4);
    CHECK(v3.count > 0);
    if( v3.count != v4.count )
        printf("FAIL %s: v3 began %d songs, v4 %d\n", what, v3.count, v4.count);
    CHECK(v3.count == v4.count);
    for( int i = 0; i < v4.count; i++ )
    {
        int const ends3 = i + 1 < v3.count ? v3.from[i + 1] : v3.frames;
        int const ends4 = i + 1 < v4.count ? v4.from[i + 1] : v4.frames;
        int const long3 = ends3 - v3.from[i];
        int const long4 = ends4 - v4.from[i];
        int const next3 = asked_next(steps, count, v3.from[i], ends3) - v3.from[i];
        int const next4 = asked_next(steps, count, v4.from[i], ends4) - v4.from[i];
        int const both = v3.from[i] == v4.from[i] ? (long3 < long4 ? long3 : long4)
                                                  : (next3 < next4 ? next3 : next4);
        int other = 0;
        int first = -1;
        int heard = 0;
        int cut = -1; /* v3's, in frames */

        CHECK(v3.id[i] == v4.id[i]);
        for( int k = 0; k < both * 2; k++ )
        {
            int16_t const a = v3.samples[v3.from[i] * 2 + k];
            int16_t const b = v4.samples[v4.from[i] * 2 + k];

            heard += a != 0;
            if( a == b )
                continue;
            if( a == 0 && cut < 0 )
                cut = k / 2;
            if( a == 0 && k / 2 < cut + CYCLE_FRAMES )
                continue;
            other++;
            first = first < 0 ? k / 2 : first;
        }
        printf(
            "%s %s: song %d: %.2f s (v3 %.2f), begins %+d cycles from v3; %.2f s compared: %d "
            "samples not silent, "
            "%d are not v3's%s",
            other || abs(long3 - long4) > APART ? "FAIL" : "ok  ",
            what,
            v4.id[i],
            (double)long4 / TORIRS_AUDIO_SAMPLE_RATE,
            (double)long3 / TORIRS_AUDIO_SAMPLE_RATE,
            (v4.from[i] - v3.from[i]) / CYCLE_FRAMES,
            (double)both / TORIRS_AUDIO_SAMPLE_RATE,
            heard,
            other,
            other ? ", first at frame " : "\n");
        if( other )
            printf("%d of %d\n", first, both);
        for( int k = cut < 0 ? both * 2 : (cut + CYCLE_FRAMES) * 2; k < both * 2; k++ )
            CHECK(v3.samples[v3.from[i] * 2 + k] == 0 && v4.samples[v4.from[i] * 2 + k] == 0);
        CHECK(heard > 0);
        CHECK(other == 0);
        CHECK(abs(long3 - long4) <= APART);
    }
    free(v3.samples);
    free(v4.samples);
}

static void
test_songs(void)
{
    static struct Rig rig;
    /* A jingle breaks a song off, plays to its end, and the song begins again. Then another, faded;
     * then none. */
    struct Step const jingle[] = {
        { 0,    SONG,   76,  -1, 0,   0    },
        { 200,  JINGLE, 152, -1, 0,   0    },
        { 1500, SONG,   2,   -1, 500, 1000 },
        { 1700, SONG,   2,   -1, 500, 1000 }, /* it plays already */
        { 1900, STOP,   -1,  -1, 400, 0    },
    };
    /* Two jingles one after the other: the song is still what they broke off. */
    struct Step const twice[] = {
        { 0,    SONG,   76,  -1, 0,   600 },
        { 100,  JINGLE, 77,  -1, 0,   0   },
        { 150,  JINGLE, 152, -1, 0,   0   },
        { 1200, SONG,   2,   76, 0,   0   },
        { 1300, SWAP,   -1,  -1, 200, 200 },
        { 1500, SWAP,   -1,  -1, 0,   0   },
        { 1600, STOP,   -1,  -1, 0,   0   }
    };

    struct Step const fades[] = {
        { 0,   SONG, 76, -1, 0,   1000 },
        { 300, STOP, -1, -1, 600, 0    }
    };

    rig_open(&rig);
    test_song_asset(&rig, SCENE_SONG, 76);
    test_song_asset(&rig, SCENE_JINGLE, 77);
    printf("ok   a song and a jingle as assets of Scene\n");
    test_song_dropped();
    printf("ok   freed in the middle of their loads\n");
    test_heard(&rig, "comes up and fades", fades, 2, 400);
    test_heard(&rig, "a jingle", jingle, 5, 2000);
    test_heard(&rig, "two jingles, a swap", twice, 7, 1700);
    test_thread(&rig);
    test_sdl(&rig);
    rig_close(&rig);
    free_queue();
}

/* How long a song's load is, and its pieces: a turn a frame. */
static void
test_song_loads(void)
{
    static int const ids[] = { 0, 2, 76, 151, 327, 543, 718 };
    static struct Rig rig;
    struct Scene* s;
    uint32_t longest = 0;
    int over = 0;

    rig_open(&rig);
    s = scene_open(&rig, false, 0);
    for( size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++ )
    {
        SceneId const id = Scene_LockAsset(s, SCENE_SONG, ids[i]);
        uint32_t most = 0;
        uint64_t all = 0;
        int frames = 0;

        do
        {
            rig_frame(&rig, s, 0);
            frames++;
            all += GameCoreScheduler_GuaranteedTurnsUs(rig.scheduler);
            most = GameCoreScheduler_GuaranteedTurnsUs(rig.scheduler) > most
                       ? GameCoreScheduler_GuaranteedTurnsUs(rig.scheduler)
                       : most;
        } while( GameCoreScheduler_CountTasks(rig.scheduler) > 0 );
        if( Scene_GetAsset(s, id) )
            printf(
                "     song %d: %.1f ms of work in %d frames of one turn for each Task, the longest "
                "%.2f ms; "
                "%ld KB of samples, %d KB of notes, %d KB for the synth\n",
                ids[i],
                (double)all / 1000.0,
                frames,
                most / 1000.0,
                Scene_GetAsset(s, id)->song->bank.sample_bytes / 1024,
                Scene_GetAsset(s, id)->song->song->midi_size / 1024,
                (int)(sizeof(struct ToriRS_MusicPlayer) / 1024));
        longest = most > longest ? most : longest;
        over += most > 1000;
        Scene_UnlockAsset(s, id);
    }
    printf(
        "     the longest frame of a song's load %.2f ms; %d of %zu had one over 1 ms\n",
        longest / 1000.0,
        over,
        sizeof(ids) / sizeof(ids[0]));
    scene_close(s);
    rig_close(&rig);
    free_queue();
}

int
main(void)
{
    size_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    before = live_bytes();
    g.known = calloc(NO_SUCH_ID, 1);
    if( !getenv("V4_SOUND_RECORDINGS_ONLY") )
    {
        test_frame_sounds();
        test_rules();
        test_one_effect();
        test_old_songs();
        test_songs();
        test_song_loads();
    }
    if( !getenv("V4_SOUND_SONGS_ONLY") )
        test_recordings();
    if( live_bytes() != before + g_left_by_v3 )
    {
        ToriMem_DumpTree(stdout);
        printf("FAIL %ld bytes are left\n", (long)(ToriMem_LiveTotal() - before - g_left_by_v3));
        return 1;
    }
    printf("sound: PASS\n");
    return 0;
}
