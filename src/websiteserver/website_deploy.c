/*
 * What is live, and deploying what is next. See website_deploy.h.
 */
#include "website_deploy.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

/* A deploy that says it is still queued or running this long after it
 * started has died without saying so (a power cut, a kill -9): another may
 * start. A real one is ~5 minutes of build and a minute of restart. */
#define DEPLOY_STALE_SECONDS (2 * 60 * 60)
#define DEPLOY_LOG_TAIL_MAX 6000

static char const*
state_dir(void)
{
    char const* dir = getenv("TORIRS_DEPLOY_STATE");

    return dir && dir[0] ? dir : "logs/deploy";
}

/* `key=value` lines of `path`: each value whose key is in `keys` goes to the
 * matching `outs[i]` (cap `caps[i]`). 1 when the file was read. */
static int
read_pairs(
    char const* path,
    char const* const* keys,
    char* const* outs,
    size_t const* caps,
    int count)
{
    char line[512];
    FILE* f = fopen(path, "r");

    if( !f )
        return 0;
    while( fgets(line, sizeof(line), f) )
    {
        char* eq = strchr(line, '=');
        size_t len;

        line[strcspn(line, "\r\n")] = '\0';
        if( !eq )
            continue;
        *eq = '\0';
        for( int i = 0; i < count; i++ )
        {
            if( strcmp(line, keys[i]) != 0 )
                continue;
            len = strlen(eq + 1);
            if( len >= caps[i] )
                len = caps[i] - 1;
            memcpy(outs[i], eq + 1, len);
            outs[i][len] = '\0';
        }
    }
    fclose(f);
    return 1;
}

void
WebsiteDeploy_Version(struct WebsiteDeployVersion* out)
{
    char const* path = getenv("TORIRS_VERSION_FILE");
    char const* keys[] = { "commit", "content", "lane", "built" };
    char* outs[4];
    size_t caps[4];
    FILE* f;

    assert(out);
    memset(out, 0, sizeof(*out));
    outs[0] = out->commit;
    caps[0] = sizeof(out->commit);
    outs[1] = out->content;
    caps[1] = sizeof(out->content);
    outs[2] = out->lane;
    caps[2] = sizeof(out->lane);
    outs[3] = out->built;
    caps[3] = sizeof(out->built);
    if( !path || !path[0] )
        path = "VERSION.txt";
    out->found = read_pairs(path, keys, outs, caps, 4);
    /* Its first line is the package's name, with no `=`. */
    f = fopen(path, "r");
    if( f )
    {
        if( fgets(out->package, sizeof(out->package), f) && !strchr(out->package, '=') )
            out->package[strcspn(out->package, "\r\n")] = '\0';
        else
            out->package[0] = '\0';
        fclose(f);
    }
}

void
WebsiteDeploy_Status(struct WebsiteDeployStatus* out)
{
    char path[1024];
    char epoch[24] = "";
    char const* keys[] = { "state",  "step",   "message", "by",       "client",
                           "from",   "target", "started", "finished", "started_epoch" };
    char* outs[10];
    size_t caps[10];

    assert(out);
    memset(out, 0, sizeof(*out));
    outs[0] = out->state;
    caps[0] = sizeof(out->state);
    outs[1] = out->step;
    caps[1] = sizeof(out->step);
    outs[2] = out->message;
    caps[2] = sizeof(out->message);
    outs[3] = out->by;
    caps[3] = sizeof(out->by);
    outs[4] = out->client;
    caps[4] = sizeof(out->client);
    outs[5] = out->from;
    caps[5] = sizeof(out->from);
    outs[6] = out->target;
    caps[6] = sizeof(out->target);
    outs[7] = out->started;
    caps[7] = sizeof(out->started);
    outs[8] = out->finished;
    caps[8] = sizeof(out->finished);
    outs[9] = epoch;
    caps[9] = sizeof(epoch);
    snprintf(path, sizeof(path), "%s/status.txt", state_dir());
    out->found = read_pairs(path, keys, outs, caps, 10);
    out->started_epoch = atoll(epoch);
}

void
WebsiteDeploy_LogTail(
    char* out,
    size_t cap)
{
    char path[1024];
    FILE* f;
    long size;
    long start;
    size_t got;

    assert(out);
    assert(cap > 1);
    out[0] = '\0';
    snprintf(path, sizeof(path), "%s/current.log", state_dir());
    f = fopen(path, "rb");
    if( !f )
        return;
    if( fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 )
    {
        fclose(f);
        return;
    }
    start = size > (long)(cap - 1) ? size - (long)(cap - 1) : 0;
    fseek(f, start, SEEK_SET);
    got = fread(out, 1, cap - 1, f);
    fclose(f);
    out[got] = '\0';
    /* From a whole line, unless that leaves nothing. */
    if( start > 0 )
    {
        char* nl = strchr(out, '\n');

        if( nl && nl[1] )
            memmove(out, nl + 1, strlen(nl + 1) + 1);
    }
}

int
WebsiteDeploy_Configured(void)
{
    char const* cmd = getenv("TORIRS_DEPLOY_CMD");

    return cmd && cmd[0];
}

static int
status_busy(struct WebsiteDeployStatus const* s)
{
    if( !s->found )
        return 0;
    if( strcmp(s->state, "queued") != 0 && strcmp(s->state, "running") != 0 )
        return 0;
    return s->started_epoch <= 0 || (long long)time(NULL) - s->started_epoch < DEPLOY_STALE_SECONDS;
}

#ifndef _WIN32
/* The launcher returns at once (it hands the work to systemd-run); reap it
 * whenever the website next looks, so it never stays a zombie. */
static pid_t g_launcher;

static void
launcher_reap(void)
{
    int status;

    if( g_launcher > 0 && waitpid(g_launcher, &status, WNOHANG) != 0 )
        g_launcher = 0;
}
#endif

char const*
WebsiteDeploy_Start(
    char const* who,
    char const* client,
    int kick_players)
{
#ifdef _WIN32
    (void)who;
    (void)client;
    (void)kick_players;
    return "Deploys run only on a Linux or macOS server.";
#else
    static char reason[256];
    char const* cmd = getenv("TORIRS_DEPLOY_CMD");
    char dir[PATH_MAX];
    char abs_dir[PATH_MAX];
    char launch_log[PATH_MAX + 32];
    char env_by[96];
    char env_client[112];
    char env_kick[32];
    char env_state[PATH_MAX + 32];
    char const* argv[3];
    char** env;
    size_t n = 0;
    size_t count = 0;
    struct WebsiteDeployStatus status;
    posix_spawn_file_actions_t actions;
    pid_t pid;
    int rc;

    assert(who);
    assert(client);
    launcher_reap();
    if( !cmd || !cmd[0] )
        return "Deploys are not set up on this server (no TORIRS_DEPLOY_CMD).";
    WebsiteDeploy_Status(&status);
    if( status_busy(&status) )
        return "A deploy is already running.";

    /* The state directory as an absolute path: the command runs elsewhere. */
    snprintf(dir, sizeof(dir), "%s", state_dir());
    for( char* at = dir + 1; *at; at++ )
    {
        if( *at != '/' )
            continue;
        *at = '\0';
        mkdir(dir, 0755);
        *at = '/';
    }
    mkdir(dir, 0755);
    if( !realpath(dir, abs_dir) )
    {
        snprintf(reason, sizeof(reason), "No deploy state directory %s: %s.", dir, strerror(errno));
        return reason;
    }

    snprintf(env_by, sizeof(env_by), "TORIRS_DEPLOY_BY=%s", who);
    snprintf(env_client, sizeof(env_client), "TORIRS_DEPLOY_CLIENT=%s", client);
    snprintf(env_kick, sizeof(env_kick), "TORIRS_DEPLOY_KICK=%d", kick_players ? 1 : 0);
    snprintf(env_state, sizeof(env_state), "TORIRS_DEPLOY_STATE=%s", abs_dir);
    while( environ[count] )
        count++;
    env = ToriMem_Alloc(ToriMem_Net(), (count + 5) * sizeof(char*));
    assert(env);
    for( size_t i = 0; i < count; i++ )
    {
        if( strncmp(environ[i], "TORIRS_DEPLOY_", 14) == 0 && strncmp(environ[i], "TORIRS_DEPLOY_CMD=", 18) != 0 )
            continue;
        env[n++] = environ[i];
    }
    env[n++] = env_by;
    env[n++] = env_client;
    env[n++] = env_kick;
    env[n++] = env_state;
    env[n] = NULL;

    argv[0] = cmd;
    argv[1] = "start";
    argv[2] = NULL;
    snprintf(launch_log, sizeof(launch_log), "%s/launch.log", abs_dir);
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 1, launch_log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    rc = posix_spawn(&pid, cmd, &actions, NULL, (char* const*)argv, env);
    posix_spawn_file_actions_destroy(&actions);
    ToriMem_Free(ToriMem_Net(), env);
    if( rc != 0 )
    {
        snprintf(reason, sizeof(reason), "Could not start %s: %s.", cmd, strerror(rc));
        return reason;
    }
    g_launcher = pid;
    fprintf(stderr, "website_server: '%s' (%s) started a deploy%s: %s start (pid %d)\n", who, client,
            kick_players ? ", players may be kicked" : "", cmd, (int)pid);
    return NULL;
#endif
}

/* Append `text` to `b` as the inside of a JSON string. */
static void
json_str(
    char* b,
    size_t cap,
    size_t* used,
    char const* text)
{
    for( ; *text && *used + 8 < cap; text++ )
    {
        unsigned char ch = (unsigned char)*text;

        if( ch == '"' || ch == '\\' )
        {
            b[(*used)++] = '\\';
            b[(*used)++] = (char)ch;
        }
        else if( ch == '\n' )
        {
            b[(*used)++] = '\\';
            b[(*used)++] = 'n';
        }
        else if( ch < 0x20 )
            *used += (size_t)snprintf(b + *used, cap - *used, "\\u%04x", ch);
        else
            b[(*used)++] = (char)ch;
    }
    b[*used] = '\0';
}

static void
json_pair(
    char* b,
    size_t cap,
    size_t* used,
    char const* key,
    char const* value,
    int comma)
{
    *used += (size_t)snprintf(b + *used, cap - *used, "%s\"%s\":\"", comma ? "," : "", key);
    json_str(b, cap, used, value);
    *used += (size_t)snprintf(b + *used, cap - *used, "\"");
}

char*
WebsiteDeploy_Json(int* out_len)
{
    /* Every byte of the tail could be a control byte, six escaped. */
    size_t const cap = DEPLOY_LOG_TAIL_MAX * 6 + 4096;
    char* b = ToriMem_Alloc(ToriMem_Net(), cap);
    char* tail = ToriMem_Alloc(ToriMem_Net(), DEPLOY_LOG_TAIL_MAX);
    struct WebsiteDeployVersion v;
    struct WebsiteDeployStatus s;
    size_t used = 0;

    assert(out_len);
    assert(b);
    assert(tail);
#ifndef _WIN32
    launcher_reap();
#endif
    WebsiteDeploy_Version(&v);
    WebsiteDeploy_Status(&s);
    WebsiteDeploy_LogTail(tail, DEPLOY_LOG_TAIL_MAX);

    used += (size_t)snprintf(b + used, cap - used, "{\"live\":{");
    json_pair(b, cap, &used, "package", v.package, 0);
    json_pair(b, cap, &used, "commit", v.commit, 1);
    json_pair(b, cap, &used, "content", v.content, 1);
    json_pair(b, cap, &used, "lane", v.lane, 1);
    json_pair(b, cap, &used, "built", v.built, 1);
    used += (size_t)snprintf(b + used, cap - used, "},\"configured\":%s,\"busy\":%s,\"deploy\":",
                             WebsiteDeploy_Configured() ? "true" : "false",
                             status_busy(&s) ? "true" : "false");
    if( s.found )
    {
        used += (size_t)snprintf(b + used, cap - used, "{");
        json_pair(b, cap, &used, "state", s.state, 0);
        json_pair(b, cap, &used, "step", s.step, 1);
        json_pair(b, cap, &used, "message", s.message, 1);
        json_pair(b, cap, &used, "by", s.by, 1);
        json_pair(b, cap, &used, "client", s.client, 1);
        json_pair(b, cap, &used, "from", s.from, 1);
        json_pair(b, cap, &used, "target", s.target, 1);
        json_pair(b, cap, &used, "started", s.started, 1);
        json_pair(b, cap, &used, "finished", s.finished, 1);
        used += (size_t)snprintf(b + used, cap - used, "}");
    }
    else
        used += (size_t)snprintf(b + used, cap - used, "null");
    json_pair(b, cap, &used, "log_tail", tail, 1);
    used += (size_t)snprintf(b + used, cap - used, "}");
    assert(used < cap);
    ToriMem_Free(ToriMem_Net(), tail);
    *out_len = (int)used;
    return b;
}
