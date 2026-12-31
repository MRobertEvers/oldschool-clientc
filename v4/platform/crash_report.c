#include "platform/crash_report.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/crash_signals.h"
#include "platform/crash_text.h"
#include "platform/http_post.h"
#include "platform/run_file.h"
#include "telemetry/telemetry.h"
#include <sys/stat.h>

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum
{
    STDERR_BUFFER_BYTES = 1 << 16
};

/* The file. Each is text, and ends with a zero. */
struct CrashRecord
{
    char client[512];
    char state[512];
    char crash[8192]; /* "": it had not come to one */
};

struct CrashReport
{
    char const* directory;
    struct RunFile* file;
    struct CrashRecord* record; /* what is in it */
    struct HttpPost* post;
};

/* What was printed in this frame. Every client uses it from its first line on, and it is there
 * before anything may allocate. */
static char g_stderr_buffer[STDERR_BUFFER_BYTES];

/* ---- stderr ---- */

void
CrashReport_BufferStderr(void)
{
    setvbuf(stderr, g_stderr_buffer, _IOFBF, STDERR_BUFFER_BYTES);
}

void
CrashReport_FlushStderr(void)
{
    fflush(stderr);
    /* So that what is in it at the end is of the last frame. */
    if( g_stderr_buffer[0] )
        memset(g_stderr_buffer, 0, STDERR_BUFFER_BYTES);
}

/* ---- the one before ---- */

/* Without what was said in the chat. */
static void
remove_chat_lines(char* text)
{
    char* to = text;

    for( char* line = text; *line; )
    {
        size_t const length = strcspn(line, "\n") + (strchr(line, '\n') != NULL);

        if( strncmp(line, "message_game:", 13) != 0 )
        {
            memmove(to, line, length);
            to += length;
        }
        line += length;
    }
    *to = '\0';
}

/* What stands between quotes. */
static void
append_json_string(
    struct CrashText* w,
    char const* text)
{
    for( ; *text; text++ )
        if( *text == '\n' )
            CrashText_AppendText(w, "\\n");
        else if( *text == '"' || *text == '\\' )
        {
            CrashText_AppendText(w, "\\");
            CrashText_AppendBytes(w, text, 1);
        }
        else if( (unsigned char)*text >= ' ' )
            CrashText_AppendBytes(w, text, 1);
}

static void
send_report(
    struct CrashReport* run,
    char const* report_to,
    char const* name,
    struct CrashRecord const* dead,
    long long died)
{
    size_t const size = sizeof(*dead) * 2 + 1024;
    char* const body = ToriMem_Calloc(ToriMem_Process(), 1, size);
    struct CrashText w = { body, 0, size };
    char numbers[256];

    assert(body);
    snprintf(
        numbers,
        sizeof(numbers),
        "{\"v\":1,\"sid\":\"v4-%d-%lld\",\"reason\":\"previous_unclean\",\"wall\":%lld,",
        (int)getpid(),
        (long long)time(NULL),
        (long long)time(NULL) * 1000);
    CrashText_AppendText(&w, numbers);
    CrashText_AppendText(&w, "\"device\":{\"ua\":\"ToriRS v4\"},\"previous\":{\"sid\":\"v4-");
    append_json_string(&w, name);
    snprintf(
        numbers,
        sizeof(numbers),
        "\",\"visible\":true,\"clean\":false,\"last_wall\":%lld,\"events\":[{\"n\":1,\"t\":0,"
        "\"k\":\"%s\",\"d\":{\"who\":\"",
        died * 1000,
        dead->crash[0] ? "native_death" : "native_killed");
    CrashText_AppendText(&w, numbers);
    append_json_string(&w, dead->client);
    CrashText_AppendText(&w, "\",\"state\":\"");
    append_json_string(&w, dead->state);
    CrashText_AppendText(&w, "\",\"end\":\"");
    append_json_string(&w, dead->crash);
    CrashText_AppendText(&w, "\"}}]}}");
    run->post = HttpPost_New(report_to, "text/plain", NULL, body);
    ToriMem_Free(ToriMem_Process(), body);
}

static void
write_dead_record(
    struct CrashRecord const* dead,
    char const* path)
{
    FILE* const to = fopen(path, "w");

    if( !to )
        return;
    fprintf(to, "%s\n%s\n%s", dead->client, dead->state, dead->crash[0] ? dead->crash : "killed\n");
    fclose(to);
}

/* `file` is of a run that is over. */
static void
handle_crashed_run(
    struct CrashReport* run,
    char const* report_to,
    char const* name,
    struct RunFile* file)
{
    struct CrashRecord* const dead = RunFile_GetMemory(file, sizeof(*dead));
    char kept[768];

    if( !dead )
        return;
    dead->client[sizeof(dead->client) - 1] = '\0';
    dead->state[sizeof(dead->state) - 1] = '\0';
    dead->crash[sizeof(dead->crash) - 1] = '\0';
    remove_chat_lines(dead->crash);
    snprintf(kept, sizeof(kept), "%s/died-%s", run->directory, name + strlen("run-"));
    TORIRS_ERR(
        "torirs4: an earlier run did not end well: %.*s (%s); see %s\n",
        (int)strcspn(dead->crash, "\n"),
        dead->crash[0] ? dead->crash : "it was killed",
        dead->state,
        kept);
    write_dead_record(dead, kept);
    /* One a start: the others keep their file here. */
    if( report_to && ToriTelemetry_Master() && !run->post )
        send_report(run, report_to, name, dead, RunFile_GetWriteTime(file));
}

static void
find_crashed_runs(
    struct CrashReport* run,
    char const* report_to)
{
    DIR* const directory = opendir(run->directory);
    struct dirent const* entry;

    while( directory && (entry = readdir(directory)) )
    {
        char path[768];
        struct RunFile* file;

        if( strncmp(entry->d_name, "run-", 4) != 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", run->directory, entry->d_name);
        file = RunFile_OpenAbandoned(path);
        if( file )
            handle_crashed_run(run, report_to, entry->d_name, file);
        RunFile_CloseAndDelete(file);
    }
    if( directory )
        closedir(directory);
}

/* ---- this one ---- */

/* Every directory of it. */
static bool
make_directory(char const* directory)
{
    char path[512];

    snprintf(path, sizeof(path), "%s", directory);
    for( char* at = path + 1; *at; at++ )
        if( *at == '/' )
        {
            *at = '\0';
            (void)mkdir(path, 0755);
            *at = '/';
        }
    return mkdir(path, 0755) == 0 || errno == EEXIST;
}

static bool
open_file(struct CrashReport* run)
{
    char path[768];

    snprintf(
        path,
        sizeof(path),
        "%s/run-%lld-%d.txt",
        run->directory,
        (long long)time(NULL),
        (int)getpid());
    run->file = RunFile_CreateLocked(path, sizeof(*run->record));
    if( run->file )
        run->record = RunFile_GetMemory(run->file, sizeof(*run->record));
    return run->file != NULL;
}

struct CrashReport*
CrashReport_Begin(
    char const* directory,
    char const* report_to)
{
    struct CrashReport* run;

    if( !directory )
        return NULL;
    run = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*run));
    assert(run);
    run->directory = directory;
    if( make_directory(directory) )
        find_crashed_runs(run, report_to);
    if( !open_file(run) )
    {
        TORIRS_ERR("torirs4: %s: nothing can be written: a crash leaves no report\n", directory);
        HttpPost_Free(run->post);
        ToriMem_Free(ToriMem_Process(), run);
        return NULL;
    }
    snprintf(
        run->record->client,
        sizeof(run->record->client),
        "torirs4, pid %d, built %s %s, begun %lld",
        (int)getpid(),
        __DATE__,
        __TIME__,
        (long long)time(NULL));
    CrashReport_SetStatus(run, "at its start");
    CrashSignals_InstallHandlers(
        run->record->crash, sizeof(run->record->crash), g_stderr_buffer, STDERR_BUFFER_BYTES);
    return run;
}

void
CrashReport_SetStatus(
    struct CrashReport* run,
    char const* state)
{
    assert(state);
    if( run )
        snprintf(run->record->state, sizeof(run->record->state), "%s", state);
}

void
CrashReport_SendPending(struct CrashReport* run)
{
    if( !run || !run->post || !HttpPost_Step(run->post) )
        return;
    if( HttpPost_GetReply(run->post)[0] )
        TORIRS_REPORT(
            "torirs4: the report of that run was sent: %.*s\n",
            (int)strcspn(HttpPost_GetReply(run->post), "\r\n"),
            HttpPost_GetReply(run->post));
    HttpPost_Free(run->post);
    run->post = NULL;
}

void
CrashReport_End(struct CrashReport* run)
{
    if( !run )
        return;
    CrashSignals_RemoveHandlers();
    RunFile_CloseAndDelete(run->file);
    HttpPost_Free(run->post);
    ToriMem_Free(ToriMem_Process(), run);
}
