#include "main/main_internal.h"

#if MAIN_LAUNCH_SERVICE
static struct LaunchSessions* g_launch_sessions;
static long long g_launch_next_tick_ms;
/* The sessions this process opened: their session= and token= lines, for
 * the heartbeat. */
enum
{
    MAIN_LAUNCH_OPENED_MAX = 8,
};
static char g_launch_opened[MAIN_LAUNCH_OPENED_MAX][160];

static void
main_launch_remember_open(char const* answer)
{
    char const* session = strstr(answer, "\nsession=");
    char const* token = strstr(answer, "\ntoken=");
    int slot = -1;

    if( strncmp(answer, "ok", 2) != 0 || !session || !token )
        return;
    for( int i = 0; i < MAIN_LAUNCH_OPENED_MAX && slot < 0; i++ )
        if( !g_launch_opened[i][0] )
            slot = i;
    if( slot < 0 )
        slot = 0;
    snprintf(g_launch_opened[slot], sizeof(g_launch_opened[slot]), "session=%.*s\ntoken=%.*s\n",
             (int)strcspn(session + 9, "\n"), session + 9, (int)strcspn(token + 7, "\n"), token + 7);
}

static char*
main_launch_answer(void* context, char const* verb, char const* body, int body_size, int* out_size)
{
    char* answer;

    assert(context == g_launch_sessions);
    (void)context;
    answer = LaunchSessions_Answer(g_launch_sessions, verb, body, body_size, "local", out_size);
    if( strcmp(verb, "open") == 0 )
        main_launch_remember_open(answer);
    return answer;
}

#if defined(TORIRS_EMBED_SERVER)
static char*
main_launch_mail(void* context, char const* body, int size, int* out_size)
{
    assert(context == g_launch_sessions);
    (void)context;
    /* Another process on this machine, over the loopback party link. */
    return LaunchSessions_Answer(g_launch_sessions, "mail", body, size, "127.0.0.1", out_size);
}
#endif

/* Once a second: heartbeat what this process opened, then the reaper. */
void
main_launch_tick(void)
{
    long long const now = (long long)LaunchSessions_MonotonicMs(NULL);

    if( !g_launch_sessions || now < g_launch_next_tick_ms )
        return;
    g_launch_next_tick_ms = now + 1000;
    for( int i = 0; i < MAIN_LAUNCH_OPENED_MAX; i++ )
    {
        int size = 0;
        char* answer;

        if( !g_launch_opened[i][0] )
            continue;
        answer = LaunchSessions_Answer(g_launch_sessions, "heartbeat", g_launch_opened[i],
                                       (int)strlen(g_launch_opened[i]), "local", &size);
        if( strncmp(answer, "ok\nstate=open", 13) != 0 )
            g_launch_opened[i][0] = '\0';
        ToriMem_Free(ToriMem_Net(), answer); /* LaunchSessions_Answer\'s */
        /* Every fifth second the session's own `launch/status` answer goes to
         * the log: each seat's pid, alive, exit and the status its member
         * last posted over the link -- what a headless proof reads back. */
        if( g_launch_opened[i][0] && (now / 1000) % 5 == 0 )
        {
            answer = LaunchSessions_Answer(g_launch_sessions, "status", g_launch_opened[i],
                                           (int)strlen(g_launch_opened[i]), "local", &size);
            for( char* line = strtok(answer, "\n"); line; line = strtok(NULL, "\n") )
                if( strncmp(line, "ok", 2) != 0 )
                    TORIRS_REPORT("launch: status: %.400s\n", line);
            ToriMem_Free(ToriMem_Net(), answer); /* LaunchSessions_Answer\'s */
        }
    }
    (void)LaunchSessions_Reap(g_launch_sessions);
}

void
main_launch_free(void)
{
    LaunchSessions_Free(g_launch_sessions);
    g_launch_sessions = NULL;
}

void
main_launch_init(char const* argv0, char const* manifest_path)
{
    static char binary[LAUNCH_SESSIONS_PATH_MAX];
    static char manifest[LAUNCH_SESSIONS_PATH_MAX];
    struct LaunchSessions_Config config;
    char const* reason = LaunchSessions_PartyUnsupportedReason();

    assert(argv0);
    memset(&config, 0, sizeof(config));
    if( LaunchSessions_OwnBinaryPath(argv0, binary, (int)sizeof(binary)) != 0 )
    {
        TORIRS_REPORT("launch: cannot resolve this binary's path from %s: no launch service\n",
                      argv0);
        return;
    }
    config.binary_path = binary;
    if( manifest_path )
    {
        snprintf(manifest, sizeof(manifest), "%s", manifest_path);
        config.manifest_path = manifest;
    }
    config.launch_directory = "build/launch";
    config.spawner = LaunchSessions_SystemSpawner();
    config.clock_ms = LaunchSessions_MonotonicMs;
    if( !config.spawner )
    {
        TORIRS_REPORT("launch: no spawner on this platform: no launch service\n");
        return;
    }
    g_launch_sessions = LaunchSessions_New(&config);
    PlatformX_IO_SetLaunchAnswer(main_launch_answer, g_launch_sessions);
#if defined(TORIRS_EMBED_SERVER)
    ToriRSServer_EmbedPartySetMailAnswer(main_launch_mail, g_launch_sessions);
#endif
    atexit(main_launch_free);
    TORIRS_REPORT("launch: the embedded IO server's launch service is up (members run %s%s%s)%s%s\n",
                  binary, manifest_path ? " --manifest " : "", manifest_path ? manifest_path : "",
                  reason ? "; its party verbs answer unsupported: " : "", reason ? reason : "");
}
#endif /* MAIN_LAUNCH_SERVICE */

