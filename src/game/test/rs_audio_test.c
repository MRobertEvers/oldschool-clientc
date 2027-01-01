/*
 * Sound, end to end: cache bytes -> synth render -> game queue -> platform.
 *
 * The parts each have their own tests (rscache's test_sound covers the codec and
 * the renderer), so what is checked here is the wiring between them, which is
 * where a sound system usually fails silently:
 *
 *   - a SYNTH_SOUND packet reaches the platform as *audible* PCM, from a real
 *     cache, on both a dat1 (254) and a dat2 (230) boot. Audible is the point: a
 *     buffer of pure silence would satisfy every other assertion here.
 *   - the queue's timing is the reference's — the server's delay counts down on
 *     client ticks, and the effect's own trim lead-in is added to it.
 *   - the overlap rule drops a short sound landing under a long one, rather than
 *     cutting it off.
 *   - loop repeats lengthen the clip by whole loop spans.
 *   - the volume varp maps to the levels the reference uses.
 *
 * The platform side is the silent backend, so this runs headless and asserts what
 * the game *asked* to be played.
 */

#include "audio/torirs_audio.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/dat1/dat1_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include <toridraw.h>
#include <toridraw_scene.h>
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/torirs_sound_from_rscache.h"
#include "engine/torirs_lowmem.h"
#include "game/rs_audio.h"
#include "game/rs_cs2_host.h"
#include "game/rs_prefs.h"
#include "features/features.h"
#include "platform/platform_audio_null.h"
#include "platform/platform_x_io.h"
#include "varp/varp_manager.h"
#include "task/workers/task_workers.h"
#include "platform/platform_worker_thread.h"
#include "task/task_runner.h"
#include "engine/asset_load_task.h"
#include "engine/asset_requests.h"

#include <rscache.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define REPO_ROOT "/Users/matthewevers/Documents/git_repos/3draster"

static int g_fail = 0;

/*
 * Frame budget for "this effect should play".
 *
 * Not RS_AUDIO_LATE_LIMIT_TICKS: that is how late an effect may be *before it
 * is discarded*, and an effect queued with a delay may legitimately take
 * `delay + trim` frames to come due. This is just a generous ceiling for a test
 * that would otherwise loop forever.
 */
#define RS_AUDIO_EFFECT_TEST_FRAMES 64

#define CHECK(cond, msg)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( cond )                                                                                 \
            printf("  ok: %s\n", msg);                                                             \
        else                                                                                       \
        {                                                                                          \
            printf("  FAIL: %s\n", msg);                                                           \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

static void
test_audio_settings_snapshot(void)
{
    struct RS_CS2Host host;
    struct RS_CS2AudioSettings settings;
    struct VarPManager varps;
    struct VarPType* types;

    printf("CS2 audio settings snapshot\n");
    memset(&host, 0, sizeof(host));
    host.device_options[RS_CS2_DEVICEOPTION_MASTER_VOLUME] = 80;
    host.game_options[RS_CS2_GAMEOPTION_MUSIC_VOLUME] = 25;
    host.game_options[RS_CS2_GAMEOPTION_SOUND_VOLUME] = 50;
    host.game_options[RS_CS2_GAMEOPTION_AREA_VOLUME] = 75;
    host.audio_settings_dirty = true;
    CHECK(RS_CS2Host_TakeAudioSettings(&host, &settings), "dirty settings snapshot available");
    CHECK(settings.master == 80, "master option preserved");
    CHECK(settings.music == 25, "music option preserved");
    CHECK(settings.sounds == 50, "effects option preserved");
    CHECK(settings.area_sounds == 75, "area option preserved");
    CHECK(!RS_CS2Host_TakeAudioSettings(&host, &settings), "snapshot coalesces until next write");

    /* Mute icons write only the backing varp. The varp side effect must update
     * the same option snapshot as a slider's GAMEOPTION/DEVICEOPTION opcode. */
    VarPManager_Init(&varps);
    types = calloc(RS_CS2_VARP_AREA_OVERRIDE_VOLUME + 1, sizeof(*types));
    CHECK(types != NULL, "audio varp test types allocated");
    if( types )
    {
        CHECK(
            VarPManager_SetVarpTypes(
                &varps, types, RS_CS2_VARP_AREA_OVERRIDE_VOLUME + 1),
            "audio varp test store initialized");
        host.varps = &varps;
        host.audio_settings_dirty = false;
        VarPManager_SetVarpOptimistic(&varps, RS_CS2_VARP_MASTER_VOLUME, 0);
        RS_CS2Host_SyncAudioVarp(&host, RS_CS2_VARP_MASTER_VOLUME);
        CHECK(RS_CS2Host_TakeAudioSettings(&host, &settings), "master mute varp dirties settings");
        CHECK(settings.master == 0, "master mute varp reaches device option");

        VarPManager_SetVarpOptimistic(&varps, RS_CS2_VARP_MUSIC_VOLUME, 57);
        RS_CS2Host_SyncAudioVarp(&host, RS_CS2_VARP_MUSIC_VOLUME);
        CHECK(RS_CS2Host_TakeAudioSettings(&host, &settings), "music mute varp dirties settings");
        CHECK(settings.music == 57, "music varp reaches game option");

        VarPManager_SetVarpOptimistic(&varps, RS_CS2_VARP_AREA_OVERRIDE_ENABLED, 1);
        VarPManager_SetVarpOptimistic(&varps, RS_CS2_VARP_AREA_OVERRIDE_VOLUME, 42);
        RS_CS2Host_SyncAudioVarp(&host, RS_CS2_VARP_AREA_OVERRIDE_VOLUME);
        CHECK(RS_CS2Host_TakeAudioSettings(&host, &settings), "area override dirties settings");
        CHECK(settings.area_sounds == 42, "active area override reaches game option");
    }
    free(types);
    VarPManager_Free(&varps);
}

/*
 * A fresh client boots muted.
 *
 * One value does it, and three subsystems read it: RS_CS2Host_Init seeds its
 * option tables from RS_CS2Host_OptionDefault, App_Init pushes the master at
 * the mixer from that same table, and the boot task seeds interface 116's
 * varps from it. Restate the default anywhere else and the client is audibly
 * one thing while the panel draws the other.
 *
 * Only the master is silenced. The three per-bus volumes keep the reference's
 * full default, which is what makes unmuting one click rather than four drags.
 */
static void
test_boot_muted(void)
{
    struct RS_CS2Host host;
    struct RS_Prefs prefs;
    struct RS_Prefs reloaded;
    void* data = NULL;
    int size = 0;

    printf("a fresh client boots muted\n");

    CHECK(
        RS_CS2Host_OptionDefault(RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) == 0,
        "the master gain defaults to silence");
    CHECK(
        RS_CS2Host_OptionDefault(RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME) == 100 &&
            RS_CS2Host_OptionDefault(RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_SOUND_VOLUME) == 100 &&
            RS_CS2Host_OptionDefault(RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_AREA_VOLUME) == 100,
        "the per-bus volumes keep their full default, so one unmute restores the mix");

    /* The boot path with no file to read: defaults into the option store, which
     * is what the App pushes at the mixer and what the panel's varps copy. */
    memset(&host, 0, sizeof(host));
    RS_Prefs_Defaults(&prefs);
    RS_Prefs_ApplyToHost(&prefs, &host);
    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) == 0,
        "a first launch reaches the option store muted");
    CHECK(host.audio_settings_dirty, "the boot state is a snapshot the App will push");
    CHECK(host.volume_music == 100, "GETVOLUMEMUSIC still reports the full per-bus volume");

    /* Unmuting has to outlive the launch, or this is not a default but a
     * setting the client re-imposes every time it starts. */
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME, 100);
    CHECK(RS_Prefs_CaptureFromHost(&prefs, &host), "unmuting is a change worth saving");
    CHECK(RS_Prefs_Encode(&prefs, &data, &size), "preferences encoded");
    CHECK(RS_Prefs_Decode(&reloaded, data, size), "preferences decoded");
    CHECK(
        reloaded.options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_MASTER_VOLUME] == 100,
        "an unmuted client stays unmuted across a relaunch");
    ToriMem_Free(ToriMem_Process(), data); /* RS_Prefs_Encode allocates from PROCESS */
}

/*
 * A preferences file written while plugins could provide a gameframe carries
 * `preferred_frame` and `frame_migration_version`. Nothing reads either now:
 * the file still loads, and a save drops both rather than carrying them on.
 */
static void
test_retired_frame_keys_are_dropped(void)
{
    static char const old_file[] =
        "[preferences]\n"
        "version=1\n"
        "preferred_frame=gameframe-layout/classic-fixed\n"
        "frame_migration_version=1\n"
        "default_window_mode=1\n";
    struct RS_Prefs prefs;
    void* data = NULL;
    int size = 0;

    printf("retired gameframe preference keys\n");

    RS_Prefs_Defaults(&prefs);
    CHECK(
        RS_Prefs_Decode(&prefs, old_file, (int)strlen(old_file)),
        "a file carrying the retired frame keys still decodes");
    CHECK(prefs.default_window_mode == 1, "and the settings beside them are read");
    CHECK(RS_Prefs_Encode(&prefs, &data, &size), "the decoded preferences encode");
    CHECK(
        strstr((char const*)data, "preferred_frame=") == NULL &&
            strstr((char const*)data, "frame_migration_version=") == NULL,
        "the retired keys are not written back");
    ToriMem_Free(ToriMem_Process(), data); /* RS_Prefs_Encode allocates from PROCESS */
}

/*
 * Settings that outlive the process.
 *
 * The bug this covers is not subtle in effect and was invisible in code: the
 * volumes lived only in the option store, nothing wrote them anywhere, and
 * every launch re-seeded them to 100 — so "turn the music down" lasted until
 * the client closed. What is asserted is the whole round trip a relaunch makes,
 * option store -> file -> option store, plus the two values a naive writer
 * loses: a deliberate zero (mute), and a default that must survive a file that
 * never mentioned the option.
 */
static void
test_prefs_persistence(void)
{
    char const* path = "prefs_test_tmp.ini";
    struct RS_Prefs saved;
    struct RS_Prefs loaded;
    struct RS_CS2Host host;
    struct PlatformX_IO* px;
    struct ToriRS_Pass* pass;
    struct ToriRS_Task* task;

    printf("client preferences round trip\n");
    remove(path);

    /* A client whose player has dragged music to 30 and muted area sounds. */
    memset(&host, 0, sizeof(host));
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME, 30);
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_SOUND_VOLUME, 100);
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_AREA_VOLUME, 0);
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME, 60);
    RS_CS2Host_SetOption(
        &host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE_MODE,
        RS_CS2_UI_SCALE_MODE_LINEAR);
    /* Brightness (device option 6) and the default window mode are the two
     * other things the player can move here. The reference keeps one and not
     * the other; see RS_CS2Host_OptionPersists. */
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS, 25);
    /* Hide roofs is a game option like the volumes, and the world render reads
     * it every frame — so it has to come back on the next launch too. */
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_HIDE_ROOFS, 1);
    /* The Client Settings page's Telemetry toggle, turned off: a player who
     * turned it off expects it off at the next launch (telemetry.h). */
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF, 7);
    CHECK(RS_CS2Host_GetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF) == 1,
        "telemetry off is stored as 1");
    host.default_window_mode = 1;
    host.default_window_mode_from_script = true;

    RS_Prefs_Defaults(&saved);
    CHECK(RS_Prefs_CaptureFromHost(&saved, &host), "a changed option is seen as a change");
    CHECK(!RS_Prefs_CaptureFromHost(&saved, &host), "an unchanged store is not a change");

    /* Through the real seam, not a private fopen: the file the next launch
     * reads is the one the platform wrote. */
    px = PlatformX_IO_New();
    CHECK(px != NULL, "platform io available");
    pass = ToriRS_Pass_New();
    task = CreateTask_PrefsSave(&saved, path);
    while( task_step(task, pass) != TORIRS_STEP_DONE )
    {
        PlatformX_IO_Process(px, pass->door);
        ToriRS_IO_Sent(pass->door);
    }
    task_free(task);
    CHECK(access(path, F_OK) == 0, "preferences written");

    /* The next launch: a fresh host, defaults everywhere, then the file. */
    memset(&host, 0, sizeof(host));
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME, 100);
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_SOUND_VOLUME, 100);
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_AREA_VOLUME, 100);
    RS_CS2Host_SetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME, 100);
    task = CreateTask_PrefsLoad(&loaded, path);
    while( task_step(task, pass) != TORIRS_STEP_DONE )
    {
        PlatformX_IO_Process(px, pass->door);
        ToriRS_IO_Sent(pass->door);
    }
    task_free(task);
    RS_Prefs_ApplyToHost(&loaded, &host);

    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME) == 30,
        "music volume survives a relaunch");
    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) ==
            60,
        "master volume survives a relaunch");
    CHECK(
        RS_CS2Host_UiScaleMode(&host) == RS_CS2_UI_SCALE_MODE_LINEAR,
        "interface scaling mode survives a relaunch");
    /* Zero is a choice, not an absence: a writer that skipped falsy values
     * would come back at full blast on the one setting the player silenced. */
    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_AREA_VOLUME) == 0,
        "a muted volume stays muted");
    /* Untouched sound effects were never written, so this is the default path,
     * and the default is full volume rather than the zero a memset gives. */
    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_SOUND_VOLUME) == 100,
        "an option the file omits keeps its default");
    CHECK(host.volume_music == 30, "GETVOLUMEMUSIC agrees with the restored option");
    CHECK(host.audio_settings_dirty, "a restore leaves the mixer a snapshot to apply");
    /* The reference's gamma helper ends with the preferences' setter. */
    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS) == 25,
        "the brightness survives a relaunch");
    {
        int percent = 0;

        CHECK(
            RS_CS2Host_TakeBrightness(&host, &percent) && percent == 25,
            "a restored brightness is one to apply");
        CHECK(!RS_CS2Host_TakeBrightness(&host, &percent), "it is said once");
        RS_CS2Host_SetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS, 25);
        CHECK(!RS_CS2Host_TakeBrightness(&host, &percent), "the same one again is no change");
        RS_CS2Host_SetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS, 101);
        CHECK(
            RS_CS2Host_TakeBrightness(&host, &percent) && percent == 100,
            "the brightness ends at 100");
        CHECK(
            RS_CS2Host_OptionDefault(RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS) == 40,
            "the default brightness is the exponent 0.8");
    }
    CHECK(host.default_window_mode == 1, "the default window mode survives a relaunch");
    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_HIDE_ROOFS) == 1,
        "hide roofs survives a relaunch");
    CHECK(
        RS_CS2Host_GetOption(&host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF) == 1,
        "telemetry off survives a relaunch");
    /* A boot config states a window mode on every fixed-mode launch. Saving
     * that would turn one run's configuration into the player's setting. */
    {
        struct RS_Prefs from_config = saved;
        struct RS_CS2Host config_host;

        memset(&config_host, 0, sizeof(config_host));
        config_host.default_window_mode = 2;
        config_host.default_window_mode_from_script = false;
        RS_Prefs_CaptureFromHost(&from_config, &config_host);
        CHECK(
            from_config.default_window_mode == 1,
            "a config-set window mode is not captured as a preference");
    }

    /* CLIENTOPTION (3209/3210) names no table: the reference resolves the id
     * against the device table and then the game table. Id 7 is the music
     * volume, so setting it generically must be audible and must read back
     * through GAMEOPTION_GET — it used to land in a private third array that
     * nothing else could see. */
    CHECK(
        RS_CS2Host_ClientOptionKind(RS_CS2_GAMEOPTION_MUSIC_VOLUME) == RS_CS2_OPTION_GAME,
        "a game-table id resolves to the game table");
    CHECK(
        RS_CS2Host_ClientOptionKind(RS_CS2_DEVICEOPTION_MASTER_VOLUME) ==
            RS_CS2_OPTION_DEVICE,
        "a device-table id resolves to the device table");
    CHECK(RS_CS2Host_ClientOptionKind(60) == -1, "an id in neither table resolves to neither");
    RS_CS2Host_SetOption(
        &host, RS_CS2Host_ClientOptionKind(RS_CS2_GAMEOPTION_MUSIC_VOLUME),
        RS_CS2_GAMEOPTION_MUSIC_VOLUME, 12);
    CHECK(host.volume_music == 12, "a generic client-option write reaches the music volume");

    /* No file at all is a first launch, not an error, and must read as
     * defaults rather than leaving whatever was in the struct. */
    remove(path);
    memset(&loaded, 0, sizeof(loaded));
    task = CreateTask_PrefsLoad(&loaded, path);
    while( task_step(task, pass) != TORIRS_STEP_DONE )
    {
        PlatformX_IO_Process(px, pass->door);
        ToriRS_IO_Sent(pass->door);
    }
    task_free(task);
    CHECK(
        loaded.options[RS_CS2_OPTION_GAME][RS_CS2_GAMEOPTION_MUSIC_VOLUME] == 100,
        "a missing file leaves defaults, not zeroes");
    CHECK(
        loaded.options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_UI_SCALE_MODE] ==
            RS_CS2_UI_SCALE_MODE_NEAREST,
        "a missing file uses the Nearest scaling default");

    RS_CS2Host_SetOption(
        &host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE_MODE, 99);
    CHECK(
        RS_CS2Host_UiScaleMode(&host) == RS_CS2_UI_SCALE_MODE_BICUBIC,
        "an invalid scaling mode is clamped to the dropdown domain");
    ToriRS_Pass_Free(pass);
    PlatformX_IO_Free(px);
}

/** One frame: tick the game's sound queue, pump async loads, hand the platform
 *  whatever came out. Exactly the order main.c uses. */
static struct ToriDraw_Scene* g_scene = NULL;
/* The harness's assets table: its SOUND loader queues the provider's load on
 * the harness runner, which `frame` drains. NULL with no cache. */
static struct Assets* g_assets = NULL;
/* The harness's later queue: a dat2 effect is rendered in its time
 * (task_dat2_sound_load.c). NULL with no cache. */
static struct TaskRunner* g_compute = NULL;
/* The harness's sealed tasks. NULL with no cache. */
static struct TaskWorkers* g_task_workers = NULL;

/* Settle what the loads need, as a frame does: the asset queue drained, then
 * the later queue, until neither has work (a load joined on a render
 * resumes on the asset queue once the render ends). */
static void
drain_loads(struct TaskRunner* runner)
{
    assert(runner);
    TaskRunner_Drain(runner);
    while( g_compute && (g_compute->queue->head || runner->queue->head) )
    {
        /* What the worker thread has made comes back here and nowhere else. */
        TaskWorkers_Pump(g_task_workers, 1);
        TaskRunner_Drain(g_compute);
        TaskRunner_Drain(runner);
    }
}

static void
frame(
    struct RS_Audio* audio,
    struct CacheProvider* provider,
    struct TaskRunner* runner,
    struct ToriRS_AudioQueue* queue,
    struct PlatformAudio* platform)
{
    struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
    int count;

    /* No world and no device: the listener is the origin and the music player
     * synthesises nothing, which is what a headless run looks like. */
    RS_Audio_Tick(audio, provider, runner ? g_assets : NULL, g_scene, NULL, 0, 0, 0, NULL, queue);
    /* Loads the tick queued must complete before the next tick can see them. */
    if( runner )
        drain_loads(runner);
    count = ToriRS_AudioQueue_Drain(queue, commands, TORIRS_AUDIO_QUEUE_MAX);
    PlatformAudio_SubmitAll(platform, commands, count);
    /* Mixing is what turns an accepted command into audible samples, and the
     * peak this leaves behind is what the audibility checks read. */
    PlatformAudio_Update(platform);
}

/** Run frames until `audio->played` grows, or `limit` frames pass. */
static bool
frames_until_play(
    struct RS_Audio* audio,
    struct CacheProvider* provider,
    struct TaskRunner* runner,
    struct ToriRS_AudioQueue* queue,
    struct PlatformAudio* platform,
    int limit)
{
    int before = audio->played;
    for( int i = 0; i < limit; i++ )
    {
        frame(audio, provider, runner, queue, platform);
        if( audio->played > before )
            return true;
    }
    return false;
}

/** Let whatever is playing finish, so the overlap rule does not reject the next
 *  clip for reasons the caller did not intend to test. */
static void
frames_until_silent(
    struct RS_Audio* audio,
    struct CacheProvider* provider,
    struct TaskRunner* runner,
    struct ToriRS_AudioQueue* queue,
    struct PlatformAudio* platform)
{
    while( audio->tick <= audio->last_play_tick + audio->last_play_length_ticks )
        frame(audio, provider, runner, queue, platform);
}

/* --- queue behaviour, no cache ------------------------------------------- */

static void
test_queue_without_cache(void)
{
    struct RS_Audio audio;
    struct ToriRS_AudioQueue queue;
    struct PlatformAudio* platform = PlatformAudio_New();

    printf("queue (no cache)\n");
    PlatformAudio_Init(platform, TORIRS_AUDIO_SAMPLE_RATE);
    RS_Audio_Init(&audio);
    ToriRS_AudioQueue_Reset(&queue);

    CHECK(audio.enabled, "sound starts enabled");
    CHECK(
        audio.effect_volume == RS_AUDIO_DEFAULT_VOLUME,
        "effect volume starts at the reference default");

    /* An effect that will never become resident is dropped, not leaked -- and
     * dropped on the reference's schedule, ten ticks past its due time rather
     * than whenever a load timeout expires. */
    RS_Audio_Synth(&audio, 12345, 1, 0);
    CHECK(audio.count == 1, "synth packet queued");
    for( int i = 0; i < RS_AUDIO_LATE_LIMIT_TICKS; i++ )
        frame(&audio, NULL, NULL, &queue, platform);
    CHECK(audio.count == 1, "still queued inside the late window");
    frame(&audio, NULL, NULL, &queue, platform);
    CHECK(audio.count == 0, "entry dropped once past the late window");
    CHECK(audio.dropped_absent == 1, "drop counted as absent");
    CHECK(audio.played == 0, "nothing played");

    /* Volume levels: the reference's 128/96/64/32/mute ladder. The mixer bus
     * gets the level times the master gain, and a fresh client's master is
     * silence (test_boot_muted); open the master fully first, with no queue
     * so no command is pushed, so the bus below carries the level itself. */
    RS_Audio_SetMasterVolume(&audio, TORIRS_AUDIO_VOLUME_MAX, NULL);
    RS_Audio_SetVolumeLevel(&audio, 0, &queue);
    CHECK(audio.effect_volume == 255 && audio.enabled, "level 0 -> full");
    RS_Audio_SetVolumeLevel(&audio, 3, &queue);
    CHECK(audio.effect_volume == 64 && audio.enabled, "level 3 -> quarter");
    RS_Audio_SetVolumeLevel(&audio, 4, &queue);
    CHECK(!audio.enabled, "level 4 -> muted");
    RS_Audio_Synth(&audio, 0, 1, 0);
    CHECK(audio.count == 0, "muted: packets are not queued at all");
    RS_Audio_SetVolumeLevel(&audio, 2, &queue);
    CHECK(audio.effect_volume == 128 && audio.enabled, "level 2 -> half, re-enabled");
    RS_Audio_SetVolumeLevel(&audio, 9, &queue);
    CHECK(audio.effect_volume == 128, "unknown level ignored");

    /* The volume commands reached the platform. */
    {
        struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
        int count = ToriRS_AudioQueue_Drain(&queue, commands, TORIRS_AUDIO_QUEUE_MAX);
        PlatformAudio_SubmitAll(platform, commands, count);
        /* Two buses per accepted level change; the unknown level pushed none. */
        CHECK(count == 8, "effects and area buses set on every accepted level change");
        CHECK(
            PlatformAudio_Stats(platform).bus_volume[TORIRS_AUDIO_BUS_EFFECTS] == 128,
            "platform ended at half volume on the effects bus");
    }

    /* Interface sliders are independent percentages under one master gain.
     * Stored bus values remain pre-master so unmuting restores them exactly. */
    ToriRS_AudioQueue_Reset(&queue);
    RS_Audio_SetMasterVolume(&audio, 128, &queue);
    RS_Audio_SetBusVolume(&audio, TORIRS_AUDIO_BUS_EFFECTS, 200, &queue);
    RS_Audio_SetBusVolume(&audio, TORIRS_AUDIO_BUS_AREA, 100, &queue);
    RS_Audio_SetBusVolume(&audio, TORIRS_AUDIO_BUS_MUSIC, 50, &queue);
    {
        struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
        int count = ToriRS_AudioQueue_Drain(&queue, commands, TORIRS_AUDIO_QUEUE_MAX);
        struct PlatformAudioStats stats;
        PlatformAudio_SubmitAll(platform, commands, count);
        stats = PlatformAudio_Stats(platform);
        CHECK(audio.master_volume == 128, "master setting retained");
        CHECK(audio.effect_volume == 200, "effects setting retained before master");
        CHECK(stats.bus_volume[TORIRS_AUDIO_BUS_EFFECTS] == 100, "master scales effects once");
        CHECK(stats.bus_volume[TORIRS_AUDIO_BUS_AREA] == 50, "master scales area once");
        CHECK(stats.bus_volume[TORIRS_AUDIO_BUS_MUSIC] == 25, "master scales music once");
    }
    ToriRS_AudioQueue_Reset(&queue);
    RS_Audio_SetMasterVolume(&audio, 0, &queue);
    {
        struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
        int count = ToriRS_AudioQueue_Drain(&queue, commands, TORIRS_AUDIO_QUEUE_MAX);
        struct PlatformAudioStats stats;
        PlatformAudio_SubmitAll(platform, commands, count);
        stats = PlatformAudio_Stats(platform);
        CHECK(stats.bus_volume[TORIRS_AUDIO_BUS_EFFECTS] == 0, "master mute silences effects");
        CHECK(stats.bus_volume[TORIRS_AUDIO_BUS_AREA] == 0, "master mute silences area");
        CHECK(stats.bus_volume[TORIRS_AUDIO_BUS_MUSIC] == 0, "master mute silences music");
    }

    /* Queue cap is the reference's 50. */
    RS_Audio_Init(&audio);
    for( int i = 0; i < RS_AUDIO_QUEUE_MAX + 5; i++ )
        RS_Audio_Synth(&audio, i, 1, 0);
    CHECK(audio.count == RS_AUDIO_QUEUE_MAX, "queue caps at RS_AUDIO_QUEUE_MAX");
    CHECK(audio.dropped_queue_full == 5, "overflow counted");

    RS_Audio_Shutdown(&audio);
    PlatformAudio_Free(platform);
}

/* --- the scene-event drain across a frame end --------------------------- */

/*
 * The audio drain (rs_audio.c, drain_scene_events) reads the scene's event
 * queue with its own cursor; the host empties that queue every frame
 * (ToriDraw_SceneFrameEnd). The question: after a frame end, can
 * events that arrive before the next tick, in at least the old cursor's
 * number, be skipped -- sound loads among them?
 */

static struct ToriRS_Sound*
drain_test_sound(int id)
{
    struct ToriRS_Sound* sound = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sound));
    int const frames = 64;

    assert(sound);
    sound->id = id;
    sound->pcm16 = ToriMem_Calloc(ToriMem_Assets(), (size_t)frames, sizeof(int16_t));
    assert(sound->pcm16);
    for( int i = 0; i < frames; i++ )
        sound->pcm16[i] = (int16_t)((i & 1) ? 8000 : -8000);
    sound->sample_count = frames;
    sound->sample_rate = 22050;
    sound->channels = 1;
    sound->loop_start = -1;
    sound->loop_end = -1;
    return sound;
}

/* A scene clip made outside the audio tick, as the scene's own API makes
 * one (SoundAdd emits SOUND_LOAD). */
static void
drain_test_scene_clip(
    struct ToriDraw_Scene* scene,
    int id)
{
    int16_t* pcm = TORIDRAW_MALLOC(64 * sizeof(int16_t));

    assert(pcm);
    memset(pcm, 0, 64 * sizeof(int16_t));
    ToriDraw_SceneSoundAdd(scene, id, ToriDraw_SoundNew(pcm, 64, 22050, -1, -1, false, 0));
}

/* One audio tick; how many asset commands of `kind` it queued for `asset_id`
 * (-1: any). */
static int
drain_test_tick(
    struct RS_Audio* audio,
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    enum ToriRS_AudioCommandKind kind,
    int asset_id)
{
    struct ToriRS_AudioQueue queue;
    struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
    int count;
    int seen = 0;

    ToriRS_AudioQueue_Reset(&queue);
    RS_Audio_Tick(audio, provider, NULL, scene, NULL, 0, 0, 0, NULL, &queue);
    count = ToriRS_AudioQueue_Drain(&queue, commands, TORIRS_AUDIO_QUEUE_MAX);
    for( int i = 0; i < count; i++ )
        if( commands[i].kind == kind && (asset_id < 0 || commands[i].asset_id == asset_id) )
            seen++;
    return seen;
}

static void
test_scene_event_drain_across_frame_end(void)
{
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct RS_Audio audio;
    int loads;

    printf("scene-event drain across a frame end\n");
    assert(scene);
    memset(&provider, 0, sizeof(provider));
    memset(&vtable, 0, sizeof(vtable));
    provider.vtable = &vtable;
    CacheProvider_InitEngineCaches(&provider);
    RS_Audio_Init(&audio);

    /* 1. The client's own producers. Every sound event the client makes is
     *    made inside the audio tick, by publish_sound, which drains right
     *    after: effects 1..6 published in one tick put the cursor at 6. */
    for( int id = 1; id <= 6; id++ )
    {
        CacheProvider_SoundAdd(&provider, id, drain_test_sound(id));
        RS_Audio_Synth(&audio, id, 1, 0);
    }
    loads = drain_test_tick(&audio, &provider, scene, TORIRS_AUDIO_CMD_ASSET_LOAD, -1);
    CHECK(loads == 6, "six clips published in one tick, six ASSET_LOADs");
    /* The renderer ends its frame; before the next tick the scene takes more
     * events than the cursor's number that are not the audio's (sprite loads
     * here, as a frame's models, textures and sprites do). */
    ToriDraw_SceneFrameEnd(scene);
    for( int id = 1; id <= 10; id++ )
    {
        uint32_t* argb = TORIDRAW_MALLOC(4 * sizeof(uint32_t));
        struct ToriDraw_Sprite** sprites = TORIDRAW_MALLOC(sizeof(*sprites));
        assert(argb);
        assert(sprites);
        memset(argb, 0, 4 * sizeof(uint32_t));
        sprites[0] = ToriDraw_SpriteNewFromArgbOwned(argb, 2, 2);
        assert(sprites[0]);
        ToriDraw_SceneSpriteAdd(scene, id, sprites, 1);
    }
    CacheProvider_SoundAdd(&provider, 7, drain_test_sound(7));
    RS_Audio_Synth(&audio, 7, 1, 0);
    CHECK(drain_test_tick(&audio, &provider, scene, TORIRS_AUDIO_CMD_ASSET_LOAD, 7) == 1,
        "a clip published by the next tick still reaches the backend (made after the drain)");

    /* 2. A sound event made OUTSIDE the tick, after a frame end, with at least
     *    the old cursor's number of events before the tick: the scene's own
     *    API does this (SoundRemove's UNLOAD, SoundAdd's LOAD). Every one of
     *    them must reach the backend. */
    ToriDraw_SceneFrameEnd(scene);
    ToriDraw_SceneSoundRemove(scene, 1);
    for( int id = 101; id <= 110; id++ )
        drain_test_scene_clip(scene, id);
    {
        struct ToriRS_AudioQueue queue;
        struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
        int count;
        int unloads = 0;
        int scene_loads = 0;

        ToriRS_AudioQueue_Reset(&queue);
        RS_Audio_Tick(&audio, &provider, NULL, scene, NULL, 0, 0, 0, NULL, &queue);
        count = ToriRS_AudioQueue_Drain(&queue, commands, TORIRS_AUDIO_QUEUE_MAX);
        for( int i = 0; i < count; i++ )
        {
            if( commands[i].kind == TORIRS_AUDIO_CMD_ASSET_UNLOAD && commands[i].asset_id == 1 )
                unloads++;
            if( commands[i].kind == TORIRS_AUDIO_CMD_ASSET_LOAD && commands[i].asset_id >= 101 &&
                commands[i].asset_id <= 110 )
                scene_loads++;
        }
        CHECK(unloads == 1, "an UNLOAD made between frames reaches the backend");
        CHECK(scene_loads == 10, "every LOAD made between frames reaches the backend");
    }

    /* 3. The queue emptied with no tick since the event: a frame that ran none,
     *    or the second of two between ticks. Whoever empties it lets the audio
     *    read it first (App_EmptySceneEvents), once and not again. */
    ToriDraw_SceneSoundRemove(scene, 101);
    {
        struct ToriRS_AudioQueue queue;
        struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
        int count;

        ToriRS_AudioQueue_Reset(&queue);
        RS_Audio_TakeSceneEvents(&audio, scene, &queue);
        ToriDraw_SceneFrameEnd(scene);
        count = ToriRS_AudioQueue_Drain(&queue, commands, TORIRS_AUDIO_QUEUE_MAX);
        CHECK(count == 1, "the UNLOAD is read before the queue is emptied");
        CHECK(count == 1 && commands[0].kind == TORIRS_AUDIO_CMD_ASSET_UNLOAD && commands[0].asset_id == 101,
            "and it is the one");
        CHECK(drain_test_tick(&audio, &provider, scene, TORIRS_AUDIO_CMD_ASSET_UNLOAD, -1) == 0,
            "the next tick does not read it again");
    }

    RS_Audio_Shutdown(&audio);
    CacheProvider_FreeEngineCaches(&provider);
    ToriDraw_SceneFree(scene);
}

/* --- against a real cache ------------------------------------------------ */

struct harness
{
    struct RS_Audio audio;
    struct ToriRS_AudioQueue queue;
    struct PlatformAudio* platform;
    struct CacheProvider* provider;
    struct TaskRunner runner;
    struct TaskRunner compute;
    struct ToriRS_Pass* pass;
    struct ToriRS_TaskQueue* task_queue;
    struct PlatformX_IO* px;
    struct Dat1BuildCache* dat1_bc;
    struct Dat2BuildCache* dat2_bc;
    struct RSCache_Dat1Disk* dat1_disk;
    struct RSCache_Dat2Disk* dat2_disk;
    /* Where the sound loaders start their sealed renders. */
    struct ToriPlatform_WorkerThread* worker;
    struct TaskWorkers* task_workers;
};

static void
harness_free(struct harness* harness)
{
    if( g_assets )
        Assets_Close(g_assets);
    RS_Audio_Shutdown(&harness->audio);
    PlatformAudio_Free(harness->platform);
    if( harness->task_queue )
        ToriRS_TaskQueue_Free(harness->task_queue);
    if( harness->compute.queue )
        ToriRS_TaskQueue_Free(harness->compute.queue);
    if( harness->compute.pass )
        ToriRS_Pass_Free(harness->compute.pass);
    g_compute = NULL;
    Assets_Free(g_assets);
    g_assets = NULL;
    if( harness->pass )
        ToriRS_Pass_Free(harness->pass);
    /* After the queues: their loaders let their renders go. */
    TaskWorkers_Free(harness->task_workers);
    ToriPlatform_WorkerThread_Free(harness->worker);
    PlatformX_IO_Free(harness->px);
    if( harness->dat1_bc )
        dat1_buildcache_free(harness->dat1_bc);
    if( harness->dat2_bc )
        dat2_buildcache_free(harness->dat2_bc);
    if( harness->dat1_disk )
        RSCache_Dat1DiskFree(harness->dat1_disk);
    if( harness->dat2_disk )
        RSCache_Dat2DiskFree(harness->dat2_disk);
    memset(harness, 0, sizeof(*harness));
}

/* The client's SOUND loader, on the harness runner. */
static bool
harness_sound_resident(
    void* data,
    struct AssetKey key)
{
    struct harness* harness = data;
    return CacheProvider_SoundHas(harness->provider, key.id) != 0;
}

static enum AssetStart
harness_sound_start(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    struct harness* harness = data;
    struct AssetLoadTask* task = AssetLoadTask_New(assets, key, harness_sound_resident, harness);
    return AssetLoadTask_Start(
        task, CreateTask_SoundLoad(harness->provider, key.id), harness->provider);
}

static bool
harness_init(
    struct harness* harness,
    const char* cache_dir,
    bool dat1,
    const struct RSCache* profile)
{
    struct stat info;

    memset(harness, 0, sizeof(*harness));
    if( stat(cache_dir, &info) != 0 )
    {
        printf("  SKIP: %s not present\n", cache_dir);
        return false;
    }

    /* A scene per harness, like a scene per boot: assets from one cache must
     * not be visible to the next, or "how many assets are live" means nothing. */
    ToriDraw_SceneFree(g_scene);
    g_scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);

    harness->platform = PlatformAudio_New();
    PlatformAudio_Init(harness->platform, TORIRS_AUDIO_SAMPLE_RATE);
    RS_Audio_Init(&harness->audio);
    /* State the era the cache belongs to: audio behaviour depends on it, and a
     * harness that leaves it unstated tests whichever default happens to be
     * compiled in rather than what either era does. */
    RS_Audio_SetFeatures(
        &harness->audio, dat1 ? ToriRS_Features_LostCity() : ToriRS_Features_OSRS());
    ToriRS_AudioQueue_Reset(&harness->queue);

    harness->pass = ToriRS_Pass_New();
    harness->task_queue = ToriRS_TaskQueue_New();
    harness->px = PlatformX_IO_New();

    if( dat1 )
    {
        harness->dat1_disk = RSCache_Dat1DiskNewFromDirectory(cache_dir);
        if( !harness->dat1_disk )
        {
            printf("  SKIP: could not open dat1 cache %s\n", cache_dir);
            harness_free(harness);
            return false;
        }
        PlatformX_IO_InitDat1Disk(harness->px, harness->dat1_disk);
        harness->dat1_bc = dat1_buildcache_new();
        harness->provider = dat1_buildcache_as_provider(harness->dat1_bc);
        CacheProvider_SetAudioLoads(harness->provider, Dat1_AudioLoadsThreaded());
    }
    else
    {
        harness->dat2_disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
        if( !harness->dat2_disk )
        {
            printf("  SKIP: could not open dat2 cache %s\n", cache_dir);
            harness_free(harness);
            return false;
        }
        RSCache_Dat2DiskSetProfile(harness->dat2_disk, profile);
        PlatformX_IO_InitDat2Disk(harness->px, harness->dat2_disk);
        harness->dat2_bc = dat2_buildcache_new();
        harness->provider = dat2_buildcache_as_provider(harness->dat2_bc);
        CacheProvider_SetAudioLoads(harness->provider, Dat2_AudioLoadsThreaded());
    }
    CacheProvider_SetProfile(harness->provider, profile);
    CacheProvider_SetAssetQueue(harness->provider, harness->task_queue);
    harness->compute.queue = ToriRS_TaskQueue_New();
    /* One runner with the load queue: a load joins its compute half. */
    ToriRS_TaskQueue_SetTriggers(harness->compute.queue, ToriRS_TaskQueue_Triggers(harness->task_queue));
    harness->compute.pass = ToriRS_Pass_New();
    harness->compute.px = harness->px;
    harness->compute.role = TASK_RUNNER_ROLE_LATER;
    harness->compute.parallel = 1;
    g_compute = &harness->compute;

    harness->runner.queue = harness->task_queue;
    harness->runner.pass = harness->pass;
    harness->runner.px = harness->px;
    /* As the client's: a load waits for reads that are behind it here. */
    harness->runner.role = TASK_RUNNER_ROLE_LOAD;
    harness->runner.parallel = 1;
    harness->worker = ToriPlatform_WorkerThread_New();
    ToriPlatform_WorkerThread_Start(harness->worker);
    harness->task_workers = TaskWorkers_New(harness->compute.queue, harness->task_queue, harness->worker);
    CacheProvider_SetTaskWorkers(harness->provider, harness->task_workers);
    g_task_workers = harness->task_workers;
    {
        struct AssetLoader loader = { harness_sound_start, harness_sound_resident, harness };
        g_assets = Assets_New(ToriRS_TaskQueue_Triggers(harness->task_queue));
        Assets_SetLoader(g_assets, ASSET_KIND_SOUND, &loader);
    }
    return true;
}

/**
 * The core claim: a packet in, an audible clip out.
 *
 * Three effects are played one after another (waiting for each to finish) rather
 * than one, because a single id that happened to be an empty program would make
 * a broken pipeline look fine.
 */
static void
test_cache_pipeline(
    const char* label,
    const char* cache_dir,
    bool dat1,
    const struct RSCache* profile)
{
    struct harness harness;
    int played_ids[3] = { -1, -1, -1 };
    int audible = 0;

    printf("pipeline: %s\n", label);
    if( !harness_init(&harness, cache_dir, dat1, profile) )
        return;

    for( int index = 0; index < 3; index++ )
    {
        int sound_id = index;
        char message[96];

        frames_until_silent(
            &harness.audio, harness.provider, &harness.runner, &harness.queue, harness.platform);
        RS_Audio_Synth(&harness.audio, sound_id, 1, 0);

        snprintf(message, sizeof(message), "%s: effect %d played", label, sound_id);
        CHECK(
            frames_until_play(
                &harness.audio,
                harness.provider,
                &harness.runner,
                &harness.queue,
                harness.platform,
                RS_AUDIO_EFFECT_TEST_FRAMES),
            message);

        played_ids[index] = PlatformAudioNull_LastVoiceSource(harness.platform);
        if( PlatformAudioNull_LastPeak(harness.platform) > 0 )
            audible++;
    }

    CHECK(played_ids[0] == 0 && played_ids[1] == 1 && played_ids[2] == 2,
          "the platform saw each effect id in order");
    CHECK(audible == 3, "every clip mixed to non-silent samples");
    CHECK(PlatformAudio_Stats(harness.platform).voices_started == 3, "three voices started");
    CHECK(
        PlatformAudio_Stats(harness.platform).voices_rejected == 0,
        "no voice named an asset the backend lacked");
    CHECK(
        PlatformAudio_Stats(harness.platform).assets_live == 3,
        "one retained asset per distinct effect");

    /* Delay: the server's tick count is honoured, plus the effect's own trim. */
    {
        struct ToriDraw_Sound* sound;
        int before;

        frames_until_silent(
            &harness.audio, harness.provider, &harness.runner, &harness.queue, harness.platform);
        sound = ToriDraw_SceneSoundGet(g_scene, 0);
        CHECK(sound != NULL, "effect 0 is a published scene asset after playing");
        RS_Audio_Synth(&harness.audio, 0, 1, 10);
        before = harness.audio.tick;
        CHECK(
            frames_until_play(
                &harness.audio,
                harness.provider,
                &harness.runner,
                &harness.queue,
                harness.platform,
                200),
            "delayed effect eventually played");
        /* The reference's schedule exactly: a queue pass with delay > 0
         * decrements and does nothing, so a delay of D plays on pass D + 1. */
        CHECK(
            harness.audio.tick - before == 10 + (sound ? sound->queue_delay : 0) + 1,
            "played on pass delay + trim + 1");
    }

    /*
     * Loop repeats are now the mixer's job rather than a pre-expanded buffer,
     * so what is checked here is that the clip's loop span survived the trip
     * into the scene asset -- which is what the mixer loops on.
     */
    {
        struct ToriDraw_Sound* published = NULL;
        for( int id = 0; id < 200 && !published; id++ )
        {
            struct ToriDraw_Sound* candidate;
            struct ToriRS_Task* task = CreateTask_SoundLoad(harness.provider, id);
            if( task )
            {
                ToriRS_TaskQueue_Add(harness.runner.queue, task);
                drain_loads(&harness.runner);
            }
            RS_Audio_Synth(&harness.audio, id, 1, 0);
            frame(
                &harness.audio,
                harness.provider,
                &harness.runner,
                &harness.queue,
                harness.platform);
            candidate = ToriDraw_SceneSoundGet(g_scene, id);
            if( candidate && candidate->loop_start >= 0 &&
                candidate->loop_end > candidate->loop_start )
                published = candidate;
        }
        if( !published )
            printf("  SKIP: %s has no looping effect in the first 200 ids\n", label);
        else
            CHECK(
                published->loop_end > published->loop_start &&
                    published->loop_end <= published->sample_count,
                "the published asset carries a usable loop span");
    }

    harness_free(&harness);
}

/**
 * The overlap rule: a short clip arriving while a long one plays is dropped.
 *
 * Reference behaviour, and worth its own test because the alternative — cutting
 * the long sound off — is what a naive queue does and sounds obviously wrong.
 */
static void
test_overlap_rule(
    const char* cache_dir,
    const struct RSCache* profile)
{
    struct harness harness;
    int longest_id = -1;
    int shortest_id = -1;
    int longest_samples = 0;
    int shortest_samples = 1 << 30;

    printf("overlap rule\n");
    if( !harness_init(&harness, cache_dir, true, profile) )
        return;

    /* Find a long effect and a short one to collide. */
    for( int id = 0; id < 60; id++ )
    {
        struct ToriRS_Sound* sound;
        struct ToriRS_Task* task = CreateTask_SoundLoad(harness.provider, id);
        if( task )
        {
            ToriRS_TaskQueue_Add(harness.runner.queue, task);
            drain_loads(&harness.runner);
        }
        sound = CacheProvider_SoundGet(harness.provider, id);
        if( !sound )
            continue;
        if( sound->sample_count > longest_samples )
        {
            longest_samples = sound->sample_count;
            longest_id = id;
        }
        if( sound->sample_count < shortest_samples )
        {
            shortest_samples = sound->sample_count;
            shortest_id = id;
        }
    }

    if( longest_id < 0 || shortest_id < 0 || longest_id == shortest_id )
    {
        printf("  SKIP: no long/short pair available\n");
        harness_free(&harness);
        return;
    }

    RS_Audio_Synth(&harness.audio, longest_id, 1, 0);
    CHECK(
        frames_until_play(
            &harness.audio,
            harness.provider,
            &harness.runner,
            &harness.queue,
            harness.platform,
            50),
        "long effect played");

    RS_Audio_Synth(&harness.audio, shortest_id, 1, 0);
    frame(&harness.audio, harness.provider, &harness.runner, &harness.queue, harness.platform);
    CHECK(harness.audio.dropped_overlap == 1, "short effect refused under the long one");
    CHECK(PlatformAudioNull_LastVoiceSource(harness.platform) == longest_id,
          "the platform's last voice is still the long clip");

    /* Once it has finished, the short one is welcome. */
    frames_until_silent(
        &harness.audio, harness.provider, &harness.runner, &harness.queue, harness.platform);
    RS_Audio_Synth(&harness.audio, shortest_id, 1, 0);
    CHECK(
        frames_until_play(
            &harness.audio,
            harness.provider,
            &harness.runner,
            &harness.queue,
            harness.platform,
            50),
        "short effect plays once the long one ends");
    CHECK(PlatformAudioNull_LastVoiceSource(harness.platform) == shortest_id,
          "the platform saw the short clip");

    harness_free(&harness);
}

/**
 * The same collision on the modern era: both sounds play.
 *
 * The counterpart to the rule above, and the reason the rule is gated. The
 * modern client's mixer holds eight priority lists and mixes all of them;
 * applying the 2004 monophony to it silently drops most of a combat tick, where
 * a hit splat, a block and a special land within a few ticks of each other.
 */
static void
test_polyphonic_era(
    const char* cache_dir,
    const struct RSCache* profile)
{
    struct harness harness;

    printf("polyphony (modern era)\n");
    if( !harness_init(&harness, cache_dir, false, profile) )
        return;

    RS_Audio_Synth(&harness.audio, 0, 1, 0);
    CHECK(
        frames_until_play(
            &harness.audio, harness.provider, &harness.runner, &harness.queue, harness.platform,
            RS_AUDIO_EFFECT_TEST_FRAMES),
        "first effect played");
    RS_Audio_Synth(&harness.audio, 1, 1, 0);
    CHECK(
        frames_until_play(
            &harness.audio, harness.provider, &harness.runner, &harness.queue, harness.platform,
            RS_AUDIO_EFFECT_TEST_FRAMES),
        "second effect played over the first");
    CHECK(harness.audio.dropped_overlap == 0, "nothing refused for overlapping");
    CHECK(
        PlatformAudio_Stats(harness.platform).voices_live >= 1,
        "the backend is sounding at least one voice");

    harness_free(&harness);
}

/*
 * The one that matters for combat: an effect whose clip is not resident when it
 * comes due must play the moment it arrives, not `delay` ticks after it arrives.
 *
 * Every other test here publishes its clip before it queues anything, which is
 * why they all passed while the countdown was paused during the load -- for a
 * resident clip a paused countdown and a running one give the same answer. The
 * whole defect lives in the not-yet-resident case, so this test has to hold the
 * loader back on purpose: `frame` drains the task runner, so a frame that skips
 * the drain is a frame in which the clip cannot become resident.
 */
static void
test_late_load_timing(
    const char* cache_dir,
    const struct RSCache* profile)
{
    struct harness harness;
    const int stall_frames = 4;
    int played_after;

    printf("timing under a slow load\n");
    if( !harness_init(&harness, cache_dir, false, profile) )
        return;

    /* A delay of 2 with the clip withheld for 4 ticks: by the time it lands the
     * effect is already 2 ticks overdue and must fire at once. */
    RS_Audio_Synth(&harness.audio, 0, 1, 2);
    for( int i = 0; i < stall_frames; i++ )
    {
        struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
        int count;
        RS_Audio_Tick(
            &harness.audio, harness.provider, g_assets, g_scene, NULL, 0, 0, 0, NULL,
            &harness.queue);
        /* No TaskRunner_Drain: the load stays outstanding. */
        count = ToriRS_AudioQueue_Drain(&harness.queue, commands, TORIRS_AUDIO_QUEUE_MAX);
        PlatformAudio_SubmitAll(harness.platform, commands, count);
        PlatformAudio_Update(harness.platform);
    }
    CHECK(harness.audio.played == 0, "nothing played while the clip was withheld");
    /* Asked every tick of the stall, loaded once: the table holds the load
     * (an effect asked once through a flag; an ambient loop or an emitter
     * queued a load every tick until the clip landed). */
    CHECK(Assets_LoadsStarted(g_assets, ASSET_KIND_SOUND) == 1,
        "one load for every tick that asked");
    CHECK(harness.audio.count == 1, "the entry survived the stall");

    /* One frame with the drain: the load completes and the effect is overdue. */
    drain_loads(&harness.runner);
    played_after = harness.audio.played;
    frame(&harness.audio, harness.provider, &harness.runner, &harness.queue, harness.platform);
    CHECK(
        harness.audio.played == played_after + 1,
        "an overdue effect plays on the tick its clip arrives");

    /*
     * And the other half of the rule: a clip that never arrives inside the late
     * window is discarded rather than played arbitrarily late. Sound id -1 can
     * never resolve, so this measures the window and nothing else.
     */
    {
        int dropped_before = harness.audio.dropped_absent;
        RS_Audio_Synth(&harness.audio, 999999, 1, 0);
        CHECK(harness.audio.count == 1, "unresolvable effect queued");
        for( int i = 0; i < RS_AUDIO_LATE_LIMIT_TICKS + 2; i++ )
            frame(
                &harness.audio, harness.provider, &harness.runner, &harness.queue,
                harness.platform);
        CHECK(harness.audio.count == 0, "unresolvable effect discarded");
        CHECK(
            harness.audio.dropped_absent == dropped_before + 1,
            "the discard was counted, not silently forgotten");
    }

    harness_free(&harness);
}

/* Where the store lives is not a setting: resetting the options or reading a
 * file over them keeps the path the boot stated, and the file never carries
 * it. */
static void
test_prefs_file_survives_load(void)
{
    struct RS_Prefs prefs;
    struct RS_Prefs other;
    void* data = NULL;
    int size = 0;

    printf("the prefs path survives a reset and a load\n");

    memset(&prefs, 0, sizeof(prefs));
    CHECK(RS_Prefs_File(&prefs) == NULL, "a zeroed store is not persisted");
    RS_Prefs_SetFile(&prefs, "scratch/preferences.ini");
    RS_Prefs_Defaults(&prefs);
    CHECK(RS_Prefs_File(&prefs) != NULL, "defaults keep the path");
    CHECK(
        RS_Prefs_File(&prefs) && strcmp(RS_Prefs_File(&prefs), "scratch/preferences.ini") == 0,
        "defaults keep the same path");

    memset(&other, 0, sizeof(other));
    RS_Prefs_Defaults(&other);
    CHECK(RS_Prefs_Encode(&other, &data, &size), "a store with no path encodes");
    RS_Prefs_Decode(&prefs, data, size);
    CHECK(
        RS_Prefs_File(&prefs) && strcmp(RS_Prefs_File(&prefs), "scratch/preferences.ini") == 0,
        "a load keeps the path");
    RS_Prefs_Decode(&other, data, size);
    CHECK(RS_Prefs_File(&other) == NULL, "and a file does not carry one");
    ToriMem_Free(ToriMem_Process(), data); /* RS_Prefs_Encode allocates from PROCESS */
}

/* The music of a 2004 world, as far as RS_Audio has it: which song the player holds, how loud,
 * and that the low-memory mode asks for none. When what begins is rs_old_music_test.c's. */
static void
test_old_music(void)
{
    struct OldMusicRules const rules = { .song_waits_for_jingle = true };
    struct RS_Audio audio;
    struct ToriRS_AudioQueue queue;
    struct PlatformAudio* platform = PlatformAudio_New();
    struct ToriRS_LowMem lowmem;
    static int const volumes[] = { 255, 161, 102, 64 };

    printf("the music of a 2004 world\n");
    PlatformAudio_Init(platform, TORIRS_AUDIO_SAMPLE_RATE);
    ToriRS_AudioQueue_Reset(&queue);
    RS_Audio_Init(&audio);
    RS_Audio_SetOldMusic(&audio, &rules);
    CHECK(audio.master_volume == TORIRS_AUDIO_VOLUME_MAX, "it does not start muted");

    RS_Audio_TitleSong(&audio, 0);
    CHECK(audio.music.has_request && audio.music.request_song == 0, "the title's song");
    CHECK(!audio.music.request_loop, "the server repeats it, not the client");
    for( int level = 0; level < 4; level++ )
    {
        RS_Audio_SetMusicLevel(&audio, level, &queue);
        CHECK(audio.music_volume == volumes[level], "a level's volume");
        CHECK(audio.music.volume == volumes[level], "a level's volume, in the player");
    }
    RS_Audio_Song(&audio, 76, true, 0, 0);
    CHECK(audio.music.request_song == 76, "the server's song");
    RS_Audio_Jingle(&audio, 233, 100);
    CHECK(
        audio.music.request_song == 233 && audio.music.request_source == TORIRS_MUSIC_SOURCE_JINGLE,
        "the jingle");
    for( int i = 0; i < 4; i++ )
        frame(&audio, NULL, NULL, &queue, platform);
    CHECK(audio.music.request_song == 233, "the jingle has its time");
    frame(&audio, NULL, NULL, &queue, platform);
    CHECK(
        audio.music.request_song == 76 && audio.music.request_source == TORIRS_MUSIC_SOURCE_TRACK,
        "then the song is back");
    RS_Audio_SetMusicLevel(&audio, 4, &queue);
    CHECK(!audio.music.has_request, "off");
    RS_Audio_SetMusicLevel(&audio, 0, &queue);
    CHECK(audio.music.has_request && audio.music.request_song == 76, "on again");
    RS_Audio_StopAll(&audio, &queue);
    CHECK(!audio.music.has_request, "a logout");
    RS_Audio_Shutdown(&audio);

    /* Low memory: none, whatever asks for it. */
    memset(&lowmem, 0, sizeof(lowmem));
    lowmem.no_music = 1;
    RS_Audio_Init(&audio);
    RS_Audio_SetLowMem(&audio, &lowmem);
    RS_Audio_SetOldMusic(&audio, &rules);
    RS_Audio_TitleSong(&audio, 0);
    RS_Audio_SetMusicLevel(&audio, 4, &queue);
    RS_Audio_SetMusicLevel(&audio, 0, &queue);
    RS_Audio_Song(&audio, 76, true, 0, 0);
    RS_Audio_Jingle(&audio, 233, 20);
    frame(&audio, NULL, NULL, &queue, platform);
    CHECK(!audio.music.has_request, "low memory asks for a song");
    RS_Audio_Shutdown(&audio);
    PlatformAudio_Free(platform);
}

int
main(void)
{
    struct RSCache dat1_profile;
    struct RSCache dat2_profile;

    /* Clips are scene assets now, so the game layer needs a scene to publish
     * into even with nothing to draw. */
    g_scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);

    test_audio_settings_snapshot();
    test_boot_muted();
    test_retired_frame_keys_are_dropped();
    test_prefs_persistence();
    test_prefs_file_survives_load();
    test_queue_without_cache();
    test_old_music();
    test_scene_event_drain_across_frame_end();

    if( !RSCache_ProfileByName("lc254", &dat1_profile) )
    {
        printf("SKIP: lc254 profile unavailable\n");
        return g_fail != 0;
    }
    if( !RSCache_ProfileByName("osrs230", &dat2_profile) )
    {
        printf("SKIP: osrs230 profile unavailable\n");
        return g_fail != 0;
    }

    test_cache_pipeline("dat1 254", REPO_ROOT "/cache254.lostcity", true, &dat1_profile);
    test_cache_pipeline("dat2 230", REPO_ROOT "/cache.osrs230", false, &dat2_profile);
    test_overlap_rule(REPO_ROOT "/cache254.lostcity", &dat1_profile);
    test_polyphonic_era(REPO_ROOT "/cache.osrs230", &dat2_profile);
    test_late_load_timing(REPO_ROOT "/cache.osrs230", &dat2_profile);

    ToriDraw_SceneFree(g_scene);
    g_scene = NULL;

    if( g_fail )
        printf("rs_audio_test: %d FAILED\n", g_fail);
    else
        printf("rs_audio_test: all checks passed\n");
    return g_fail != 0;
}
