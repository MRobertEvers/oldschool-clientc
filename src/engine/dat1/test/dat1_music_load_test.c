/*
 * A song of 2004 made playable (engine/dat1/task_dat1_music_load.c), by the real task, queues
 * and executor, from a web server that is a thread of this test:
 *
 *   - a song of the cache (cache254.lostcity), one that a packet of 225 names, and a jingle
 *     that comes in one;
 *   - the SoundFont is fetched once, and no more when it is beside the cache: neither for the
 *     next song nor by the next client; so is a named song;
 *   - a part of the kept font that is gone, or cut short: it is fetched again, once;
 *   - a file of another checksum than the server said is played, and not kept;
 *   - no SoundFont: no music, one request for it and no more;
 *   - a server that keeps the connection open, or closes it in the middle.
 *
 *   make -C src test-dat1-music-load
 */

#include "audio/test/made_font.u.h"
#include "audio/torirs_music.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_music.h"
#include "engine/dat1/dat1_tasks.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"
#include "task/asyncio.h"
#include "task/task_runner.h"
#include "task/workers/task_workers.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <miniz.h>
#include <pthread.h>
#include <rscache.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* ---- the server ---- */

enum WebAnswer
{
    WEB_HAS_IT_NOT = 0,
    WEB_ANSWERS,
    WEB_KEEPS_OPEN,
    WEB_BREAKS_OFF
};

struct Web
{
    int socket;
    int port;
    /* What it does about a font; set between two loads. */
    enum WebAnswer font;
    int fonts;
    int songs;
    int others;
};
static struct Web g_web;

/* The song of g_midi as the server of 225 stores it. */
static uint8_t g_song[4096];
static int g_song_size;

static void
make_song(int note)
{
    struct Event const events[] = { ON(0, 0, note, 127),
                                    OFF(100, 0, note),
                                    PROGRAM(200, 0, 3),
                                    ON(200, 0, note, 100),
                                    OFF(300, 0, note) };

    make_midi(events, 5, 400);
    g_song[0] = g_song[1] = 0;
    g_song[2] = (uint8_t)(g_midi.size >> 8);
    g_song[3] = (uint8_t)g_midi.size;
    g_song_size = 4 + (int)RSCache_CompressionBzipCompress(
                          g_song + 4, sizeof(g_song) - 4, g_midi.data, g_midi.size);
    assert(g_song_size > 4);
}

static void
send_all(
    int to,
    void const* data,
    int size)
{
    for( int at = 0; at < size; )
    {
        ssize_t const sent = send(to, (char const*)data + at, (size_t)(size - at), 0);

        if( sent <= 0 )
            return;
        at += (int)sent;
    }
}

static void*
serve(void* unused)
{
    (void)unused;
    for( ;; )
    {
        int const to = accept(g_web.socket, NULL, NULL);
        char request[1024];
        char head[256];
        int size = 0;
        void const* body = NULL;
        enum WebAnswer how = WEB_HAS_IT_NOT;
        ssize_t got;

        if( to < 0 )
            return NULL;
        got = recv(to, request, sizeof(request) - 1, 0);
        request[got > 0 ? got : 0] = '\0';
        if( strncmp(request, "GET /client/font.sf2 ", 21) == 0 )
        {
            g_web.fonts++;
            how = g_web.font;
            body = g_font.data;
            size = g_font.size;
        }
        else if( strncmp(request, "GET /harmony_", 13) == 0 )
        {
            g_web.songs++;
            how = WEB_ANSWERS;
            body = g_song;
            size = g_song_size;
        }
        else
            g_web.others++;
        if( how == WEB_HAS_IT_NOT )
            snprintf(head, sizeof(head), "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
        else
            snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n", size);
        send_all(to, head, (int)strlen(head));
        if( how != WEB_HAS_IT_NOT )
            send_all(to, body, how == WEB_BREAKS_OFF ? size / 2 : size);
        if( how != WEB_KEEPS_OPEN )
            close(to);
    }
}

static void
web_start(void)
{
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t size = sizeof(at);
    pthread_t thread;

    g_web.socket = socket(AF_INET, SOCK_STREAM, 0);
    assert(g_web.socket >= 0);
    if( bind(g_web.socket, (struct sockaddr*)&at, sizeof(at)) != 0 ||
        listen(g_web.socket, 8) != 0 ||
        getsockname(g_web.socket, (struct sockaddr*)&at, &size) != 0 ||
        pthread_create(&thread, NULL, serve, NULL) != 0 )
        abort();
    g_web.port = ntohs(at.sin_port);
}

/* ---- a client ---- */

struct Client
{
    struct RSCache profile;
    struct RSCache_Dat1Disk* disk;
    struct PlatformX_IO* px;
    struct Dat1BuildCache* bc;
    struct CacheProvider* provider;
    struct TaskRunner load;
    struct TaskRunner later;
    struct ToriPlatform_WorkerThread* worker;
    struct TaskWorkers* workers;
    struct ToriRS_MusicPlayer* player;
};

static uint64_t
now(void* unused)
{
    struct timespec ts;

    (void)unused;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void
runner_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->pass = ToriRS_Pass_New();
    runner->px = px;
    runner->role = role;
    runner->parallel = 1;
    TaskRunner_SetClock(runner, now, NULL);
}

static void
runner_free(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_Pass_Free(runner->pass);
}

/* `beside`: what the directory of its cache is called; its records are beside that. */
static void
client_open(
    struct Client* c,
    char const* root,
    char const* beside)
{
    char path[1024];

    memset(c, 0, sizeof(*c));
    snprintf(path, sizeof(path), "%s/cache254.lostcity", root);
    c->disk = RSCache_Dat1DiskNewFromDirectory(path);
    if( !RSCache_ProfileByName("lc254", &c->profile) )
        abort();
    c->px = PlatformX_IO_New();
    assert(c->px);
    if( c->disk )
        PlatformX_IO_InitDat1Disk(c->px, c->disk);
    PlatformX_IO_InitCacheId(c->px, RSCACHE_EPOCH_DAT1, RSCACHE_GAME_RS2, 254, 0, beside);
    PlatformX_IO_InitWorldServer(c->px, "127.0.0.1", g_web.port);
    runner_init(&c->load, c->px, TASK_RUNNER_ROLE_LOAD);
    runner_init(&c->later, c->px, TASK_RUNNER_ROLE_LATER);
    c->bc = dat1_buildcache_new();
    c->provider = dat1_buildcache_as_provider(c->bc);
    CacheProvider_SetAudioLoads(c->provider, Dat1_AudioLoadsThreaded());
    CacheProvider_SetProfile(c->provider, &c->profile);
    CacheProvider_SetAssetQueue(c->provider, c->load.queue);
    ToriRS_TaskQueue_SetTriggers(c->later.queue, ToriRS_TaskQueue_Triggers(c->load.queue));
    c->worker = ToriPlatform_WorkerThread_New();
    c->workers = TaskWorkers_New(c->later.queue, c->load.queue, c->worker);
    CacheProvider_SetTaskWorkers(c->provider, c->workers);
    TaskWorkers_Pump(c->workers, 0);
    c->player = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*c->player));
    ToriRS_Music_Init(c->player);
    Dat1_MusicSetFont(c->provider, "/client/font.sf2", "");
}

static void
client_close(struct Client* c)
{
    ToriRS_Music_Free(c->player);
    ToriMem_Free(ToriMem_Audio(), c->player);
    dat1_buildcache_free(c->bc);
    runner_free(&c->load);
    runner_free(&c->later);
    TaskWorkers_Free(c->workers);
    ToriPlatform_WorkerThread_Free(c->worker);
    PlatformX_IO_Free(c->px);
    RSCache_Dat1DiskFree(c->disk);
}

/* What the client's ticks and frames do until song `id` plays, or has failed. The longest
 * frame is returned, ms: none may wait for the server. */
static double
play(
    struct Client* c,
    int id,
    enum ToriRS_MusicSource source)
{
    struct ToriRS_AudioFeedback const feedback = { 0 };
    struct ToriRS_AudioQueue out;
    uint64_t longest = 0;
    int song;
    enum ToriRS_MusicSource from;

    ToriRS_AudioQueue_Reset(&out);
    ToriRS_Music_RequestOld(c->player, id, source, true, 0, 0);
    ToriRS_Music_Tick(c->player, &feedback, &out);
    if( !ToriRS_Music_TakeLoadRequest(c->player, &song, &from) )
        abort();
    ToriRS_TaskQueue_Add(
        c->load.queue, CreateTask_MusicLoad(c->provider, c->player, song, (int)from));
    for( int frame = 0; frame < 5000 && c->load.queue->head; frame++ )
    {
        struct timespec const ts = { 0, 1000000 };
        uint64_t const t0 = now(NULL);
        int steps = 0;

        TaskWorkers_Pump(c->workers, 0);
        (void)TaskRunner_PumpToStandstill(&c->load, 1 << 20, &steps);
        (void)TaskRunner_RunUntil(&c->later, now(NULL) + 1000);
        if( now(NULL) - t0 > longest )
            longest = now(NULL) - t0;
        nanosleep(&ts, NULL);
    }
    CHECK(!c->load.queue->head, "song %d is still loading", id);
    return (double)longest / 1000.0;
}

static void
plays(
    struct Client const* c,
    int id,
    int patches)
{
    static int16_t pcm[RATE / 5 * 2];
    int loudest = 0;

    CHECK(c->player->current_song == id, "song %d plays, not %d", c->player->current_song, id);
    if( c->player->current_song != id )
        return;
    CHECK(c->player->retained_count == patches, "%d instruments", c->player->retained_count);
    ToriRS_MidiSynth_Render(&c->player->synth, pcm, RATE / 5);
    for( int i = 0; i < RATE / 5 * 2; i++ )
        loudest = abs(pcm[i]) > loudest ? abs(pcm[i]) : loudest;
    CHECK(loudest > 5000 || patches == 0, "song %d is silent", id);
}

static uint32_t
crc_of_song(void)
{
    return (uint32_t)mz_crc32(MZ_CRC32_INIT, g_song, (size_t)g_song_size);
}

/* ---- the cases ---- */

static void
test_songs_of_225(
    char const* root,
    char const* beside)
{
    struct Client c;
    double longest;
    int id;

    printf("TEST: 225's songs and jingles; the font is fetched once\n");
    g_web.font = WEB_KEEPS_OPEN;
    make_song(69);
    client_open(&c, root, beside);
    id = Dat1_MusicNamedSong(c.provider, "harmony", crc_of_song(), g_song_size);
    CHECK(
        Dat1_MusicNamedSong(c.provider, "harmony", crc_of_song(), g_song_size) == id,
        "it has two ids");
    longest = play(&c, id, TORIRS_MUSIC_SOURCE_TRACK);
    plays(&c, id, 2);
    CHECK(longest < 100.0, "a frame of %.1f ms", longest);
    CHECK(
        g_web.songs == 1 && g_web.fonts == 1,
        "%d songs and %d fonts were asked for",
        g_web.songs,
        g_web.fonts);

    /* The jingle, whose bytes are the packet's: no file but the font, which is here. */
    id = Dat1_MusicSentJingle(c.provider, g_song + 4, g_song_size - 4, g_midi.size);
    play(&c, id, TORIRS_MUSIC_SOURCE_JINGLE);
    plays(&c, id, 2);
    CHECK(!c.player->current_loop, "a jingle that repeats");
    /* One that another one overtook. */
    id = Dat1_MusicSentJingle(c.provider, g_song + 4, g_song_size - 4, g_midi.size);
    (void)Dat1_MusicSentJingle(c.provider, g_song + 4, g_song_size - 4, g_midi.size);
    play(&c, id, TORIRS_MUSIC_SOURCE_JINGLE);
    CHECK(c.player->current_song == -1, "the overtaken jingle plays");
    /* One that is not bzip2. */
    id = Dat1_MusicSentJingle(c.provider, g_midi.data, g_midi.size, 5000);
    play(&c, id, TORIRS_MUSIC_SOURCE_JINGLE);
    CHECK(c.player->current_song == -1, "bytes that are nothing play");
    /* A name that would lead elsewhere is not asked for. */
    id = Dat1_MusicNamedSong(c.provider, "../harmony", 1, 1);
    play(&c, id, TORIRS_MUSIC_SOURCE_TRACK);
    CHECK(g_web.others == 0, "a wrong path was asked for");
    CHECK(
        g_web.songs == 1 && g_web.fonts == 1,
        "%d songs and %d fonts were asked for",
        g_web.songs,
        g_web.fonts);
    client_close(&c);

    /* The next client, on the same cache. */
    client_open(&c, root, beside);
    id = Dat1_MusicNamedSong(c.provider, "harmony", crc_of_song(), g_song_size);
    play(&c, id, TORIRS_MUSIC_SOURCE_TRACK);
    plays(&c, id, 2);
    CHECK(
        g_web.songs == 1 && g_web.fonts == 1,
        "%d songs and %d fonts were asked for",
        g_web.songs,
        g_web.fonts);

    /* The server has changed it, and says so; then it says one checksum and sends another:
     * that is played too, but fetched again each time. */
    make_song(57);
    for( int i = 0; i < 2; i++ )
    {
        id = Dat1_MusicNamedSong(c.provider, "harmony", crc_of_song() + (uint32_t)i, g_song_size);
        for( int times = 0; times < 2; times++ )
        {
            play(&c, id, TORIRS_MUSIC_SOURCE_TRACK);
            CHECK(c.player->current_song == id, "case %d, time %d", i, times);
        }
        CHECK(g_web.songs == (i == 0 ? 2 : 4), "%d songs were asked for", g_web.songs);
    }
    client_close(&c);
}

/* The font is kept in parts: its tables, and its samples by 64 KB, which are two here. */
static void
test_part_gone(
    char const* root,
    char const* beside)
{
    struct Client c;
    int const fonts = g_web.fonts;
    char path[256];
    int id;

    printf("TEST: a part of the font is gone, or cut short\n");
    make_song(69);
    for( int i = 0; i < 2; i++ )
    {
        snprintf(
            path,
            sizeof(path),
            "%s.derived/soundfont-%08x.000",
            beside,
            (unsigned)mz_crc32(MZ_CRC32_INIT, (uint8_t const*)"/client/font.sf2", 16));
        CHECK(i == 0 ? remove(path) == 0 : truncate(path, 100) == 0, "%s", path);
        for( int times = 0; times < 2; times++ )
        {
            client_open(&c, root, beside);
            id = Dat1_MusicSentJingle(c.provider, g_song + 4, g_song_size - 4, g_midi.size);
            play(&c, id, TORIRS_MUSIC_SOURCE_JINGLE);
            plays(&c, id, 2);
            CHECK(
                c.player->bank.sample_bytes == SAMPLES * 2,
                "%ld bytes of samples",
                c.player->bank.sample_bytes);
            client_close(&c);
            CHECK(g_web.fonts == fonts + i + 1, "it was asked for %d times", g_web.fonts - fonts);
        }
    }
}

static void
test_song_of_the_cache(
    char const* root,
    char const* beside)
{
    struct Client c;

    printf("TEST: a song of the cache\n");
    client_open(&c, root, beside);
    if( !c.disk )
        printf("   SKIP %s/cache254.lostcity: not present\n", root);
    else
    {
        play(&c, 0, TORIRS_MUSIC_SOURCE_TRACK);
        CHECK(c.player->current_song == 0, "song 0 does not play");
        CHECK(c.player->song && c.player->song->midi_size > 10000, "it is a small one");
        /* One that it has not. */
        play(&c, 9999, TORIRS_MUSIC_SOURCE_TRACK);
        CHECK(c.player->current_song == -1, "a song there is not plays");
        CHECK(c.player->state == TORIRS_MUSIC_IDLE, "it waits for it: %d", (int)c.player->state);
    }
    client_close(&c);
}

static void
test_no_font(
    char const* root,
    char const* beside,
    enum WebAnswer how)
{
    struct Client c;
    int const fonts = g_web.fonts;
    int id;

    printf(
        "TEST: no SoundFont: the server %s\n", how == WEB_HAS_IT_NOT ? "has none" : "breaks off");
    g_web.font = how;
    make_song(69);
    client_open(&c, root, beside);
    id = Dat1_MusicNamedSong(c.provider, "harmony", crc_of_song(), g_song_size);
    for( int i = 0; i < 3; i++ )
    {
        play(&c, id, TORIRS_MUSIC_SOURCE_TRACK);
        CHECK(c.player->current_song == -1, "it plays on nothing");
        CHECK(c.player->state == TORIRS_MUSIC_IDLE && !c.player->has_request, "it waits");
    }
    CHECK(g_web.fonts == fonts + 1, "it was asked for %d times", g_web.fonts - fonts);

    /* One on this machine. */
    {
        char path[1100];
        FILE* file;

        snprintf(path, sizeof(path), "%s.local.sf2", beside);
        file = fopen(path, "wb");
        assert(file);
        fwrite(g_font.data, 1, (size_t)g_font.size, file);
        fclose(file);
        Dat1_MusicSetFont(c.provider, "", path);
        play(&c, id, TORIRS_MUSIC_SOURCE_TRACK);
        plays(&c, id, 2);
        remove(path);
    }
    client_close(&c);
}

int
main(
    int argc,
    char** argv)
{
    char const* const root = argc > 1 ? argv[1] : "..";
    char dir[] = "/tmp/dat1_music_XXXXXX";
    char beside[4][64];
    char command[64];

    if( !mkdtemp(dir) )
        abort();
    for( int i = 0; i < 4; i++ )
        snprintf(beside[i], sizeof(beside[i]), "%s/cache%d", dir, i);
    unsetenv("TORIRS_DERIVED_DIR");
    make_font();
    web_start();
    test_songs_of_225(root, beside[0]);
    test_part_gone(root, beside[0]);
    test_song_of_the_cache(root, beside[0]);
    test_no_font(root, beside[1], WEB_HAS_IT_NOT);
    test_no_font(root, beside[2], WEB_BREAKS_OFF);
    snprintf(command, sizeof(command), "rm -r %s", dir);
    if( system(command) != 0 )
        printf("%s is left\n", dir);
    printf("dat1_music_load_test: %d failures\n", g_failures);
    return g_failures != 0;
}
