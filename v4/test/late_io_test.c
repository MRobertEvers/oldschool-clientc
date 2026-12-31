/*
 * A platform that answers as a browser does: `make -C v4 test-late_io`. No request is answered in
 * the call that takes it, but one to three rounds later, and not in their order; or for many frames
 * not at all. The whole client, played to by a recording:
 *
 *     No loop spins:     GameCore_Step asks once for each request, so with nothing answered it
 *                        returns false all the same, and there is a picture.
 *     Nothing waits:     every server tick ends in the same cycle.
 *     Nothing is lost:   the state after each tick is what it is with a disk that answers at once;
 *                        what stands in a map, whenever every map that is wanted is in.
 *     The end:           what the player has set last is written.
 *
 * $V4_RECORDINGS: other files, with ':' between them, under $HOME.
 */
#include "compare/digest.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/rs_cs2_host.h"
#include "game/rs_prefs.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/platform_x.h"
#include "session/session.h"
#include "test/run_frame.h"
#include "world/game_world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
/* The login; many interfaces; teleports. */
#define RECORDINGS                                                                                 \
    ".rsprox-index-cache/bin/idx4737.bin:.rsprox-index-cache/bin/idx4732.bin:"                     \
    ".rsprox-index-cache/bin/idx4684.bin"
#define TICKS_MOST 4096

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

/* ---- the platform ---- */

static struct PlatformX* g_px;
static enum { AT_ONCE, LATER, NOT_AT_ALL } g_answers;
static bool g_was_asked; /* GameCore_Step or GameCore_RunUntilDeadline has returned true */
static int g_asked;      /* requests */
static int g_most_rounds;

/* A platform that answers at once says nothing before this frame: so its startup is as long as that
 * of the other one, and what turns by the clock since then is at the same place. */
static int g_silent_until;
static int g_frame;

static void
pump_platform(struct IoQueue* io)
{
    PlatformX_PumpIO(g_px, io);
}

/* Taken, and that is all. */
enum
{
    IN_SILENCE = IO_PLATFORM_NUMBERS - 1
};

static void
pump_nothing(struct IoQueue* io)
{
    for( struct ToriRS_IOItem* item = NULL; (item = IoQueue_NextRequest(io, item)); )
        item->pending = IN_SILENCE;
}

static void
pump(struct IoQueue* io)
{
    int fresh = 0;

    for( struct ToriRS_IOItem* item = NULL; (item = IoQueue_NextRequest(io, item)); )
        fresh += item->pending != IO_IN_PROGRESS;
    /* The game is heard only when it has something new: so its loop ends. */
    CHECK(!g_was_asked || fresh > 0);
    g_asked += fresh;
    if( g_answers == LATER )
        (void)pump_late(io, pump_platform);
    else if( g_answers == AT_ONCE && g_frame > g_silent_until )
        pump_platform(io);
    else
        pump_nothing(io);
}

static void
answer_all_that_is_held(struct IoQueue* io)
{
    for( struct ToriRS_IOItem* item; (item = IoQueue_FindRequest(io, IN_SILENCE)); )
        item->pending = IO_REQUESTED;
}

/* As in main.c; `see`: the moment of compare/digest.h. */
static void
frame(
    struct GameCore* core,
    uint64_t began,
    void (*see)(struct GameCore* core))
{
    int rounds = 0;

    if( g_frame++ == g_silent_until )
        answer_all_that_is_held(the_queue());
    g_was_asked = false;
    pump(the_queue());
    g_was_asked = true;
    for( ; GameCore_Step(core, the_queue(), began, began + 20000); rounds++ )
        pump(the_queue());
    if( see )
        see(core);
    PlatformX_PresentPicture(g_px, GameCore_GetPicture(core));
    GameCore_EndFrame(core, began + 20000);
    for( ; GameCore_RunUntilDeadline(core, the_queue(), began + 20000); rounds++ )
        pump(the_queue());
    g_most_rounds = rounds > g_most_rounds ? rounds : g_most_rounds;
}

/* ---- a recording ---- */

struct Run
{
    struct Digest ticks[TICKS_MOST]; /* from 1 on */
    uint64_t cycle[TICKS_MOST];
    bool whole[TICKS_MOST]; /* every map that is wanted is in */
    int count;
    int frames;
    int startup_frames;
    int late_frames; /* without a map that is wanted */
};

static bool
is_whole(struct GameWorld const* w)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( WorldviewRegistry_IsLive(&w->views, view) && GameWorld_GetRequestedMap(w, view) )
            return false;
    return true;
}

static struct PlatformConfig g_config;

static struct GameCore*
open_client(char const* recording)
{
    char* argv[] = { "late_io",    "--manifest", MANIFEST,   "--replay", (char*)recording,
                     "--renderer", "null",       "--digest", "--window", "1066x523" };

    CHECK(PlatformConfig_ReadCommandLine(&g_config, (int)(sizeof(argv) / sizeof(argv[0])), argv));
    g_px = PlatformX_Open(&g_config);
    CHECK(g_px);
    g_late_answer_count = g_frame = g_silent_until = 0;
    return GameCore_New(&g_config.game, PlatformX_GetHost(g_px));
}

static void
close_client(struct GameCore* core)
{
    g_pumps = pump;
    g_was_asked = false;
    free_game(core);
    PlatformX_Close(g_px);
    PlatformConfig_Free(&g_config);
}

static uint64_t
collect(struct GameCore* core)
{
    return PlatformX_CollectInput(
        g_px, GameCore_CommandBus(core), GameCore_GetNetwork(core), GameCore_GetCycle(core));
}

/* V4_DUMP_TICK=<T>, V4_DUMP=<path>: the state at that tick, to <path>.0 and <path>.1. */
static FILE*
dump_of(int tick)
{
    char path[1024];

    if( !getenv("V4_DUMP") || !getenv("V4_DUMP_TICK") || atoi(getenv("V4_DUMP_TICK")) != tick )
        return NULL;
    snprintf(path, sizeof(path), "%s.%d", getenv("V4_DUMP"), g_answers == LATER);
    return fopen(path, "w");
}

static struct Run* g_run;

static void
see_tick(struct GameCore* core)
{
    struct Run* const run = g_run;
    FILE* dump;

    if( GameCore_ServerTickCount(core) == run->count )
        return;
    run->count++;
    CHECK(run->count == GameCore_ServerTickCount(core) && run->count < TICKS_MOST);
    dump = dump_of(run->count);
    run->ticks[run->count] = GameCore_CalculateDigest(core, dump);
    if( dump )
        fclose(dump);
    run->cycle[run->count] = core->step_count;
    run->whole[run->count] = is_whole(core->world);
}

/* `silent_for`: frames at the start. */
static struct Run*
play(
    char const* recording,
    int silent_for)
{
    struct Run* const run = g_run = calloc(1, sizeof(*run));
    struct GameCore* const core = open_client(recording);

    CHECK(run);
    g_most_rounds = g_asked = 0;
    g_silent_until = silent_for;
    for( ; PlatformX_IsRunning(g_px); run->frames++ )
    {
        frame(core, collect(core), see_tick);
        run->startup_frames += core->starting;
        run->late_frames += !is_whole(core->world);
    }
    printf(
        "     %s: %d ticks, %d frames (%d of the startup), %d requests, at most %d rounds in a "
        "frame, %d frames without a map\n",
        g_answers == AT_ONCE ? "at once" : "later  ",
        run->count,
        run->frames,
        run->startup_frames,
        g_asked,
        g_most_rounds,
        run->late_frames);
    close_client(core);
    return run;
}

/* False: it said where they differ. */
static bool
same(
    struct Run const* a,
    struct Run const* b)
{
    int differ[DIGEST_COUNT] = { 0 };
    int first[DIGEST_COUNT] = { 0 };
    int compared = 0;
    bool equal = true;

    CHECK(a->count > 0 && a->count == b->count);
    for( int tick = 1; tick <= a->count; tick++ )
    {
        CHECK(a->cycle[tick] == b->cycle[tick]); /* no packet has waited */
        compared += b->whole[tick];
        for( int i = 0; i < DIGEST_COUNT; i++ )
        {
            /* What is said of npcs before their map is here waits for it (maploading/). */
            bool const of_the_map = i == DIGEST_ZONES || i == DIGEST_SCENE || i == DIGEST_NPCS;

            if( a->ticks[tick].v[i] == b->ticks[tick].v[i] || (of_the_map && !b->whole[tick]) )
                continue;
            first[i] = differ[i]++ ? first[i] : tick;
        }
    }
    printf("     %d ticks compared, %d of them with every map in:", a->count, compared);
    for( int i = 0; i < DIGEST_COUNT; i++ )
        if( differ[i] )
        {
            printf(" %s differs in %d, first in %d;", Digest_Name(i), differ[i], first[i]);
            equal = false;
        }
    printf(equal ? " all the same\n" : "\n");
    return equal;
}

static void
test_recordings(void)
{
    char const* list = getenv("V4_RECORDINGS") ? getenv("V4_RECORDINGS") : RECORDINGS;
    bool equal = true;

    for( ; *list; list += strcspn(list, ":"), list += *list == ':' )
    {
        char path[1024];
        struct Run* runs[2];

        snprintf(path, sizeof(path), "%s/%.*s", getenv("HOME"), (int)strcspn(list, ":"), list);
        g_answers = LATER;
        runs[1] = play(path, 0);
        CHECK(runs[1]->startup_frames > 10);
        g_answers = AT_ONCE;
        runs[0] = play(path, runs[1]->startup_frames);
        CHECK(runs[1]->startup_frames == runs[0]->startup_frames);
        equal &= same(runs[0], runs[1]);
        free(runs[0]);
        free(runs[1]);
    }
    CHECK(equal);
    printf("ok   answers one to three rounds later, not in their order: the same state\n");
}

/* For two seconds nothing is answered: each frame ends, and has its picture, the loading bar. */
static void
test_silence(void)
{
    char path[1024];
    struct GameCore* core;
    int frames = 0;

    snprintf(path, sizeof(path), "%s/.rsprox-index-cache/bin/idx4737.bin", getenv("HOME"));
    core = open_client(path);
    g_most_rounds = g_asked = 0;
    g_answers = NOT_AT_ALL;
    for( ; frames < 100; frames++ )
        frame(core, collect(core), NULL);
    CHECK(core->starting);
    CHECK(GameCore_GetPicture(core) || frames > 1);
    CHECK(core->loading_percent >= 0);
    CHECK(g_asked > 0 && g_asked < 100);
    CHECK(g_most_rounds < 10);
    printf("     100 frames of silence: %d requests, %d rounds at most\n", g_asked, g_most_rounds);
    /* They come after all. */
    g_answers = LATER;
    answer_all_that_is_held(g_io);
    for( ; core->starting; frames++ )
    {
        CHECK(frames < 20000);
        frame(core, collect(core), NULL);
    }
    close_client(core);
    printf("ok   nothing is answered: no loop spins, and each frame ends; then all goes on\n");
}

/* Without a recording: what a recording sets is its player's. */
static void
test_save_at_the_end(void)
{
    static struct RS_Prefs is;
    static char text[65536];
    char file[512];
    struct GameConfig config = {
        .canvas_width = 1066, .canvas_height = 523, .frame_locked = true, .settings = file
    };
    char recording[1024]; /* whose player this is not */
    char* argv[] = { "late_io", "--manifest", MANIFEST, "--replay",
                     recording, "--renderer", "null",   "--digest" };
    struct GameCore* core;
    uint64_t at = 1;
    FILE* written;
    size_t size;

    snprintf(file, sizeof(file), "%s/v4_late_io_%d.ini", getenv("TMPDIR"), (int)getpid());
    snprintf(
        recording, sizeof(recording), "%s/.rsprox-index-cache/bin/idx4737.bin", getenv("HOME"));
    CHECK(PlatformConfig_ReadCommandLine(&g_config, 8, argv));
    g_px = PlatformX_Open(&g_config);
    CHECK(g_px);
    g_answers = LATER;
    g_late_answer_count = g_frame = g_silent_until = 0;
    config.revision = g_config.revision;
    core = GameCore_New(&config, PlatformX_GetHost(g_px));
    for( int i = 0; i < 20000 && core->starting; i++, at += 20000 )
        frame(core, at, NULL);
    CHECK(!core->starting);
    for( int i = 0; i < 10; i++, at += 20000 )
        frame(core, at, NULL);
    RS_CS2Host_SetOption(core->cs2, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME, 37);
    CHECK(access(file, F_OK) != 0);
    /* A page that is hidden: it may be gone in the next moment, or go on. */
    GameCore_SaveLastChanges(core);
    CHECK(!GameCore_IsEverythingSaved(core));
    g_was_asked = false;
    for( int i = 0; i < 10 && !GameCore_IsEverythingSaved(core); i++, at += 20000 )
        frame(core, at, NULL);
    CHECK(GameCore_IsEverythingSaved(core));
    CHECK(access(file, F_OK) == 0);
    unlink(file);
    /* And the end. */
    RS_CS2Host_SetOption(core->cs2, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME, 38);
    close_client(core);
    written = fopen(file, "rb");
    CHECK(written);
    size = fread(text, 1, sizeof(text), written);
    fclose(written);
    unlink(file);
    CHECK(RS_Prefs_Decode(&is, text, (int)size));
    CHECK(is.options[RS_CS2_OPTION_GAME][RS_CS2_GAMEOPTION_MUSIC_VOLUME] == 38);
    printf("ok   what was set last is written, when the page is hidden and at the end\n");
}

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    setenv("TORIRS_PLUGINS", "none", 1);
    setenv("TORIRS_PREFS", "", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    g_pumps = pump;
    test_silence();
    test_save_at_the_end();
    test_recordings();
    ToriMem_PagePoolRelease();
    ToriMem_Shutdown();
    printf("late_io: PASS\n");
    return 0;
}
