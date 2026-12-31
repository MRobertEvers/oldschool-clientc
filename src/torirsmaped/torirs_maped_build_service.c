/*
 * The development store's build service, as the editor server runs it
 * (src/devstore/devstore.h, "Building: the service"): one long-lived
 * `torirspack serve` per session, which keeps the compiler's and the packer's
 * state between Submits. Requests go to its stdin (a pipe this server holds).
 * Its stdout carries only the answer blocks, into <session>/logs/devstore.out;
 * its stderr the build's own lines, into <session>/logs/devstore.log. Each poll
 * reads both on from where the last stopped -- the native runner's way of
 * reading a child, so no platform has to read a pipe without blocking.
 *
 * The child is this server's own (not the launcher's spawner's: that one
 * gives a child the null device for stdin). It ends with this server: at the
 * end of its input (the pipe closes when this server goes, however it goes),
 * and on Windows through a job object that kills it when the last handle to
 * the job closes.
 *
 * BUILD NOTE: compiled INTO torirs_maped_build.c (an #include), which is
 * compiled into torirs_maped.c. Native platforms only.
 */

#if TORIRSMAPED_JOBS_NATIVE

#include "mem/torirs_mem.h"
#include "devstore/devstore.h"

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/wait.h>
#endif

struct build_service
{
    int running;
#if defined(_WIN32)
    HANDLE process;
    HANDLE job;
    HANDLE in;
#else
    pid_t pid;
    int in;
#endif
    /** What is still to be written to its stdin (a request, a cancel). */
    char* out;
    size_t out_size;
    size_t out_at;
    char log_path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    FILE* log;
    char partial[TORIRSMAPED_BUILD_LINE_MAX];
    size_t partial_length;
    /** Its stdout: the answers. */
    char out_path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    FILE* answers;
    char answer_partial[TORIRSMAPED_BUILD_LINE_MAX];
    size_t answer_partial_length;
    /** The answer block being read (`devstore-answer 1` .. `end`). */
    char* answer;
    size_t answer_size;
    size_t answer_cap;
    int in_answer;
    uint32_t next_id;
    /** When the request in flight was written (jobs_now_ms). */
    int64_t sent_ms;
    /** How it ended (its exit status; -1 while it runs or when unknown):
     *  3 is `tools stale` (devstore.h: the session's tools need a make). */
    int exit_code;
};

/** Start `argv` with stdin a pipe this server writes and stdout/stderr to
 *  `log_path` (truncated). 1 started. */
static int
build_service_spawn(
    struct build_service* service,
    char* const* argv,
    const char* out_path,
    const char* log_path)
{
#if defined(_WIN32)
    SECURITY_ATTRIBUTES inherit = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    HANDLE read_end = NULL;
    HANDLE write_end = NULL;
    HANDLE log;
    HANDLE out;
    char command[8192];
    size_t at = 0;
    BOOL started;

    command[0] = '\0';
    for( int i = 0; argv[i]; i++ )
        at += (size_t)snprintf(command + at, at < sizeof(command) ? sizeof(command) - at : 0, "%s\"%s\"",
            i ? " " : "", argv[i]);
    if( at >= sizeof(command) )
        return 0;
    /* A request names every changed file: room for far more than one. */
    if( !CreatePipe(&read_end, &write_end, &inherit, 1024 * 1024) )
        return 0;
    SetHandleInformation(write_end, HANDLE_FLAG_INHERIT, 0);
    log = CreateFileA(log_path, GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
        NULL);
    out = CreateFileA(out_path, GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
        NULL);
    if( log == INVALID_HANDLE_VALUE || out == INVALID_HANDLE_VALUE )
    {
        if( log != INVALID_HANDLE_VALUE )
            CloseHandle(log);
        if( out != INVALID_HANDLE_VALUE )
            CloseHandle(out);
        CloseHandle(read_end);
        CloseHandle(write_end);
        return 0;
    }
    memset(&startup, 0, sizeof(startup));
    memset(&process, 0, sizeof(process));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = read_end;
    startup.hStdOutput = out;
    startup.hStdError = log;
    /* Out of the job this server runs in when that job allows it, so the
     * service is in this server's job alone and ends with it; inside it
     * otherwise (a nested job holds it all the same). */
    started = CreateProcessA(argv[0], command, NULL, NULL, TRUE,
        CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB, NULL, NULL,
        &startup, &process);
    if( !started )
        started = CreateProcessA(argv[0], command, NULL, NULL, TRUE,
            CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW, NULL, NULL, &startup, &process);
    CloseHandle(log);
    CloseHandle(out);
    CloseHandle(read_end);
    if( !started )
    {
        CloseHandle(write_end);
        return 0;
    }
    service->job = CreateJobObjectA(NULL, NULL);
    if( service->job )
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
        memset(&limits, 0, sizeof(limits));
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(service->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        if( !AssignProcessToJobObject(service->job, process.hProcess) )
            TORIRS_ERR("torirsmaped: build service: not in this server's job (error %lu): it ends at the end of its "
                       "input, or when this server stops it\n",
                (unsigned long)GetLastError());
    }
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    service->process = process.hProcess;
    service->in = write_end;
    return 1;
#else
    int fds[2];
    pid_t pid;

    /* Made here, before the child runs, so this server's readers open them
     * at once (the child's open truncates the same files). */
    {
        FILE* made = fopen(out_path, "wb");
        if( made )
            fclose(made);
        made = fopen(log_path, "wb");
        if( made )
            fclose(made);
    }
    if( pipe(fds) != 0 )
        return 0;
    pid = fork();
    if( pid < 0 )
    {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if( pid == 0 )
    {
        int log = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int out = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        (void)setpgid(0, 0);
        dup2(fds[0], 0);
        if( out >= 0 )
        {
            dup2(out, 1);
            close(out);
        }
        if( log >= 0 )
        {
            dup2(log, 2);
            close(log);
        }
        close(fds[0]);
        close(fds[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(fds[0]);
    (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    (void)fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL) | O_NONBLOCK);
    service->pid = pid;
    service->in = fds[1];
    return 1;
#endif
}

/** 1 while the service process runs. */
static int
build_service_alive(struct build_service* service)
{
    if( !service->running )
        return 0;
#if defined(_WIN32)
    if( WaitForSingleObject(service->process, 0) == WAIT_TIMEOUT )
        return 1;
    {
        DWORD code = 0;
        service->exit_code = GetExitCodeProcess(service->process, &code) ? (int)code : -1;
    }
#else
    {
        int status = 0;
        pid_t const got = waitpid(service->pid, &status, WNOHANG);
        if( got == 0 )
            return 1;
        service->exit_code = got > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if( got > 0 )
            service->pid = 0;
    }
#endif
    service->running = 0;
    return 0;
}

/** Close its stdin (it exits at the end of its input), give it `grace_ms`,
 *  then end it. */
static void
build_service_stop(
    struct build_service* service,
    int grace_ms)
{
    if( !service->running && !service->log )
        return;
#if defined(_WIN32)
    CloseHandle(service->in);
    service->in = NULL;
    if( WaitForSingleObject(service->process, (DWORD)grace_ms) == WAIT_TIMEOUT )
        TerminateProcess(service->process, 1);
    WaitForSingleObject(service->process, 2000);
    CloseHandle(service->process);
    if( service->job )
        CloseHandle(service->job);
    service->process = NULL;
    service->job = NULL;
#else
    close(service->in);
    service->in = -1;
    for( int waited = 0; waited < grace_ms && service->pid > 0; waited += 20 )
    {
        int status = 0;
        if( waitpid(service->pid, &status, WNOHANG) != 0 )
        {
            service->pid = 0;
            break;
        }
        jobs_sleep_ms(20);
    }
    if( service->pid > 0 )
    {
        int status = 0;
        kill(-service->pid, SIGKILL);
        waitpid(service->pid, &status, 0);
        service->pid = 0;
    }
#endif
    service->running = 0;
    if( service->log )
        fclose(service->log);
    service->log = NULL;
    if( service->answers )
        fclose(service->answers);
    service->answers = NULL;
    service->answer_partial_length = 0;
    ToriMem_Free(ToriMem_ServerContent(), service->out);
    service->out = NULL;
    service->out_size = service->out_at = 0;
    service->in_answer = 0;
    service->answer_size = 0;
    service->partial_length = 0;
}

static void
build_service_free(struct build_service* service)
{
    if( !service )
        return;
    build_service_stop(service, 3000);
    ToriMem_Free(ToriMem_Editor(), service->answer);
    ToriMem_Free(ToriMem_Editor(), service);
}

/** The service of `setup` (its session folder, content tree, world and the
 *  session's tools), started when it does not run. `floor`: the lowest
 *  generation a game server or play client of the session runs. 1 running. */
static int
build_service_ensure(
    struct build_service* service,
    const struct ToriRSMapEdSessionSetup* setup,
    uint32_t floor,
    char* why,
    size_t why_size)
{
    char tool[TORIRSMAPED_SETUP_PATH_MAX + 64];
    char cache_base[TORIRSMAPED_SETUP_PATH_MAX + 32];
    char logs[TORIRSMAPED_SETUP_PATH_MAX + 32];
    char floor_text[16];
    char* argv[20];
    int argc = 0;
#ifdef _WIN32
    const char* const exe = ".exe";
#else
    const char* const exe = "";
#endif

    if( build_service_alive(service) )
        return 1;
    if( service->running == 0 && service->log )
        build_service_stop(service, 0);
    snprintf(tool, sizeof(tool), "%s/src/%s_opt/torirspack%s", setup->repo_root,
        setup->obj_base[0] ? setup->obj_base : "build", exe);
    snprintf(cache_base, sizeof(cache_base), "%s/cache.%s", setup->repo_root, setup->rev);
    snprintf(floor_text, sizeof(floor_text), "%u", (unsigned)floor);
    argv[argc++] = tool;
    argv[argc++] = "serve";
    argv[argc++] = "--repo";
    argv[argc++] = (char*)setup->repo_root;
    argv[argc++] = "--content";
    argv[argc++] = (char*)setup->content_dir;
    argv[argc++] = "--world";
    argv[argc++] = (char*)ToriRSMapEd_PairName(setup);
    argv[argc++] = "--session";
    argv[argc++] = (char*)setup->live_dir;
    argv[argc++] = "--cache-base";
    argv[argc++] = cache_base;
    if( floor > 0 )
    {
        argv[argc++] = "--floor";
        argv[argc++] = floor_text;
    }
#ifdef _WIN32
    /* The generators are python; `python3` on Windows can be the Store's
     * alias, which never answers (a world-map regen sat 40 minutes on it). */
    argv[argc++] = "--python";
    argv[argc++] = "python";
#endif
    argv[argc] = NULL;
    snprintf(logs, sizeof(logs), "%s/logs", setup->live_dir);
    jobs_mkdir(logs);
    snprintf(service->log_path, sizeof(service->log_path), "%s/logs/devstore.log", setup->live_dir);
    snprintf(service->out_path, sizeof(service->out_path), "%s/logs/devstore.out", setup->live_dir);
    if( !build_service_spawn(service, argv, service->out_path, service->log_path) )
    {
        snprintf(why, why_size, "the build service %s did not start", tool);
        return 0;
    }
    service->running = 1;
    service->exit_code = -1;
    service->log = fopen(service->log_path, "rb");
    service->answers = fopen(service->out_path, "rb");
    service->partial_length = 0;
    service->answer_partial_length = 0;
    service->in_answer = 0;
    service->answer_size = 0;
    TORIRS_LOG("torirsmaped: build service: %s serve (log %s)\n", tool, service->log_path);
    return 1;
}

/** Write what is queued for its stdin; 0 when the pipe broke. */
static int
build_service_flush(struct build_service* service)
{
    while( service->out && service->out_at < service->out_size )
    {
#if defined(_WIN32)
        DWORD wrote = 0;
        if( !WriteFile(service->in, service->out + service->out_at, (DWORD)(service->out_size - service->out_at),
                &wrote, NULL) )
            return 0;
#else
        ssize_t wrote = write(service->in, service->out + service->out_at, service->out_size - service->out_at);
        if( wrote < 0 )
            return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
        service->out_at += (size_t)wrote;
    }
    ToriMem_Free(ToriMem_ServerContent(), service->out);
    service->out = NULL;
    service->out_size = service->out_at = 0;
    return 1;
}

/** Queue `text` (malloc'd; taken) for its stdin and write what it can. */
static int
build_service_send(
    struct build_service* service,
    char* text,
    size_t size)
{
    if( service->out )
    {
        char* joined = ToriMem_Realloc(ToriMem_ServerContent(), service->out, service->out_size + size);
        assert(joined);
        memcpy(joined + service->out_size, text, size);
        service->out = joined;
        service->out_size += size;
        ToriMem_Free(ToriMem_ServerContent(), text);
    }
    else
    {
        service->out = text;
        service->out_size = size;
        service->out_at = 0;
    }
    service->sent_ms = jobs_now_ms();
    return build_service_flush(service);
}

/** One line of its stdout, part of an answer block. 1 when the line ended an
 *  answer (the block is in service->answer). */
static int
build_service_answer_line(
    struct build_service* service,
    const char* line)
{
    size_t const n = strlen(line);

    if( !service->in_answer && strcmp(line, DEVSTORE_ANSWER_HEADER) == 0 )
    {
        service->in_answer = 1;
        service->answer_size = 0;
    }
    if( !service->in_answer )
        return 0;
    if( service->answer_size + n + 2 > service->answer_cap )
    {
        service->answer_cap = (service->answer_size + n + 2) * 2;
        service->answer = ToriMem_Realloc(ToriMem_Editor(), service->answer, service->answer_cap);
        assert(service->answer);
    }
    memcpy(service->answer + service->answer_size, line, n);
    service->answer_size += n;
    service->answer[service->answer_size++] = '\n';
    service->answer[service->answer_size] = '\0';
    if( strcmp(line, "end") != 0 )
        return 0;
    service->in_answer = 0;
    return 1;
}

/** Read on in `file`, one line at a time into `partial`: each whole line to
 *  `on_line`, until it returns 1 (then what follows is left for the next
 *  call) or the file has no more. 1 when `on_line` stopped it. */
static int
build_service_read_lines(
    FILE* file,
    char* partial,
    size_t partial_size,
    size_t* partial_length,
    int (*on_line)(void* user, const char* line),
    void* user)
{
    char chunk[16384];

    while( file )
    {
        size_t got = fread(chunk, 1, sizeof(chunk), file);
        if( got == 0 )
        {
            clearerr(file);
            return 0;
        }
        for( size_t i = 0; i < got; i++ )
        {
            char const c = chunk[i];
            if( c != '\n' )
            {
                if( *partial_length + 1 < partial_size )
                    partial[(*partial_length)++] = c;
                continue;
            }
            partial[*partial_length] = '\0';
            if( *partial_length > 0 && partial[*partial_length - 1] == '\r' )
                partial[*partial_length - 1] = '\0';
            *partial_length = 0;
            if( on_line(user, partial) )
            {
                long const unread = (long)(got - i - 1);
                if( unread > 0 )
                    fseek(file, -unread, SEEK_CUR);
                return 1;
            }
        }
    }
    return 0;
}

struct build_service_progress
{
    const struct ToriRSMapEdBuildSink* sink;
};

static int
build_service_progress_line(
    void* user,
    const char* line)
{
    const struct ToriRSMapEdBuildSink* sink = ((struct build_service_progress*)user)->sink;
    if( sink->line && line[0] )
        sink->line(sink->user, line);
    return 0;
}

static int
build_service_answer_cb(
    void* user,
    const char* line)
{
    return build_service_answer_line((struct build_service*)user, line);
}

/** Read on in its logs: the build's lines to `sink`; 1 with `*out` decoded
 *  when an answer was read whole (the caller frees it). */
static int
build_service_poll(
    struct build_service* service,
    const struct ToriRSMapEdBuildSink* sink,
    struct DevStore_Answer* out)
{
    struct build_service_progress progress;

    (void)build_service_flush(service);
    if( !service->log )
        service->log = fopen(service->log_path, "rb");
    if( !service->answers )
        service->answers = fopen(service->out_path, "rb");
    progress.sink = sink;
    (void)build_service_read_lines(service->log, service->partial, sizeof(service->partial),
        &service->partial_length, build_service_progress_line, &progress);
    if( build_service_read_lines(service->answers, service->answer_partial, sizeof(service->answer_partial),
            &service->answer_partial_length, build_service_answer_cb, service) )
    {
        char why[256];
        if( DevStore_AnswerDecode(service->answer, service->answer_size, out, why, sizeof(why)) )
            return 1;
        memset(out, 0, sizeof(*out));
        out->outcome = DEVSTORE_FAILED;
        snprintf(out->message, sizeof(out->message), "the build service's answer does not read: %s", why);
        return 1;
    }
    return 0;
}

#endif /* TORIRSMAPED_JOBS_NATIVE */
