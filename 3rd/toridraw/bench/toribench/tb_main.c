/*
 * toribench: which ToriDraw kernel is fastest on this machine?
 *
 * The parent process times nothing. It runs itself several times over, one
 * after another, and each child runs every contest once; see tb_contest.h for
 * why one process is not enough.
 */

#include "tb_report.h"
#include "tb_scene.h"
#include "tb_suite.h"
#include "tb_timer.h"
#include "tb_window.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#if defined(TB_STATIC_LANE)
/* One lane, linked in: boards, phones and the web. */
#elif defined(_WIN32)
#include <windows.h>
#define TB_LIBRARY_SUFFIX ".dll"
#else
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#define TB_LIBRARY_SUFFIX ".dylib"
#else
#include <unistd.h>
#define TB_LIBRARY_SUFFIX ".so"
#endif
#endif

#if defined(_WIN32)
#define popen _popen
#define pclose _pclose
#endif

/* ---- Lanes ------------------------------------------------------------- */

#if !defined(TB_STATIC_LANE)
static bool
cpu_can_run(const char* lane)
{
#if defined(__x86_64__) || defined(__i386__)
    if( strcmp(lane, "avx2") == 0 )
        return __builtin_cpu_supports("avx2");
    if( strcmp(lane, "sse41") == 0 )
        return __builtin_cpu_supports("sse4.1");
#else
    (void)lane;
#endif
    return true;
}

static void
own_directory(
    char* out,
    size_t size,
    const char* argv0)
{
    char* slash;
#if defined(__APPLE__)
    uint32_t n = (uint32_t)size;
    (void)argv0;
    if( _NSGetExecutablePath(out, &n) != 0 )
        out[0] = '\0';
#elif defined(_WIN32)
    (void)argv0;
    GetModuleFileNameA(NULL, out, (DWORD)size);
#elif defined(__linux__)
    ssize_t const n = readlink("/proc/self/exe", out, size - 1);
    (void)argv0;
    out[n > 0 ? n : 0] = '\0';
#else
    snprintf(out, size, "%s", argv0);
#endif
    slash = strrchr(out, '/');
#if defined(_WIN32)
    if( !slash )
        slash = strrchr(out, '\\');
#endif
    if( slash )
        *slash = '\0';
    else
        snprintf(out, size, ".");
}

static const struct TbLaneApi* (*open_lane(const char* path))(void)
{
    union
    {
        void* object;
        const struct TbLaneApi* (*function)(void);
    } symbol = { NULL };
#if defined(_WIN32)
    HMODULE const library = LoadLibraryA(path);
    if( library )
        symbol.function = (const struct TbLaneApi* (*)(void))GetProcAddress(library, "tb_lane_get");
#else
    /* Local: the lanes define the same thousand symbols as each other. */
    void* const library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if( library )
        symbol.object = dlsym(library, "tb_lane_get");
#endif
    return symbol.function;
}
#endif

/* Slowest first: the first lane found is every job's reference. */
static void
load_lanes(
    struct TbLanes* out,
    const char* only,
    bool self_test,
    const char* argv0)
{
    memset(out, 0, sizeof(*out));
#if defined(TB_STATIC_LANE)
    (void)only;
    (void)self_test;
    (void)argv0;
    out->lane[out->count++] = tb_lane_get();
#if defined(TB_STATIC_LANE_2)
    /* A second lane, whose every global name has this suffix; see Makefile. */
    {
        const struct TbLaneApi* TB_STATIC_LANE_2(void);
        out->lane[out->count++] = TB_STATIC_LANE_2();
    }
#endif
#else
    static const char* const names[] = { "scalar", "sse-float", "sse2", "sse2-asm",
                                         "sse41",  "avx2",      "neon", "neon-asm" };
    /* Four files with one lane in them. Four files and not one lane under four
     * names: copies that share their code share its place in the branch
     * predictor, and hide what that does to a contest. */
    static const char* const copies[] = { "copy-1", "copy-2", "copy-3", "copy-4" };
    static struct TbLaneApi renamed[4];
    const char* const* const list = self_test ? copies : names;
    int const list_count = self_test ? 4 : (int)(sizeof(names) / sizeof(names[0]));
    char directory[1024];
    own_directory(directory, sizeof(directory), argv0);
    for( int i = 0; i < list_count; i++ )
    {
        char path[1200];
        const struct TbLaneApi* (*get)(void);
        /* Scalar stays: it is what the scores are measured from. */
        if( only && !self_test && i > 0 && !strstr(only, list[i]) )
            continue;
        if( !cpu_can_run(list[i]) )
            continue;
        snprintf(path, sizeof(path), "%s/lane-%s" TB_LIBRARY_SUFFIX, directory, list[i]);
        get = open_lane(path);
        if( !get )
            continue;
        assert(out->count < TB_LANES_MAX);
        if( self_test )
        {
            renamed[i] = *get();
            renamed[i].name = copies[i];
            out->lane[out->count++] = &renamed[i];
        }
        else
            out->lane[out->count++] = get();
    }
#endif
    for( int i = 0; i < out->count; i++ )
    {
        if( out->lane[i]->abi != TB_LANE_ABI )
        {
            fprintf(stderr, "toribench: lane %s is from another build\n", out->lane[i]->name);
            exit(1);
        }
        out->lane[i]->init();
    }
    if( out->count == 0 )
    {
        fprintf(stderr, "toribench: no lanes beside the program; run its Makefile\n");
        exit(1);
    }
}

/* ---- The machine ------------------------------------------------------- */

static void
cpu_name(
    char* out,
    size_t size)
{
    FILE* f = NULL;
    snprintf(out, size, "unknown CPU");
#if defined(__APPLE__)
    f = popen("sysctl -n machdep.cpu.brand_string", "r");
    if( f && fgets(out, (int)size, f) )
        out[strcspn(out, "\n")] = '\0';
    if( f )
        pclose(f);
#elif defined(__linux__)
    char line[256];
    f = fopen("/proc/cpuinfo", "r");
    while( f && fgets(line, sizeof(line), f) )
        if( strncmp(line, "model name", 10) == 0 || strncmp(line, "Hardware", 8) == 0 )
        {
            const char* colon = strchr(line, ':');
            snprintf(out, size, "%.100s", colon ? colon + 2 : line);
            out[strcspn(out, "\n")] = '\0';
            break;
        }
    if( f )
        fclose(f);
#elif defined(__x86_64__) || defined(__i386__)
    unsigned int brand[13] = { 0 };
    for( unsigned int i = 0; i < 3; i++ )
        __get_cpuid(
            0x80000002u + i,
            &brand[i * 4],
            &brand[i * 4 + 1],
            &brand[i * 4 + 2],
            &brand[i * 4 + 3]);
    if( brand[0] )
        snprintf(out, size, "%s", (const char*)brand);
#endif
    (void)f;
}

static void
describe(
    char* out,
    size_t size,
    const struct TbLanes* lanes)
{
    struct TbTimer timer;
    char cpu[128];
    size_t used;
    cpu_name(cpu, sizeof(cpu));
    tb_timer_calibrate(&timer);
    snprintf(
        out,
        size,
        "%s\nclock: %s, smallest step %.1f ns%s\n%s\nlanes:",
        cpu,
        TB_TIMER_NAME,
        timer.resolution_ns,
        tb_timer_invariant() ? "" : " (NOT invariant: trust ratios, not ns)",
        tb_pin_to_one_core());
    for( int i = 0; i < lanes->count; i++ )
    {
        used = strlen(out);
        snprintf(out + used, size - used, " %s", lanes->lane[i]->name);
    }
    used = strlen(out);
    snprintf(out + used, size - used, "\n");
}

/* ---- Running ----------------------------------------------------------- */

static bool
is_plain(const char* s)
{
    /* Goes through a shell. Refuse what could mean something to one. */
    for( ; *s; s++ )
        if( !strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_,", *s) )
            return false;
    return true;
}

static FILE*
start_child(
    const char* self,
    const struct TbOptions* o)
{
    char command[2048];
    size_t used;
#if defined(_WIN32)
    snprintf(command, sizeof(command), "\"\"%s\" --child %d", self, o->process);
#else
    snprintf(command, sizeof(command), "'%s' --child %d", self, o->process);
#endif
    used = strlen(command);
    snprintf(
        command + used,
        sizeof(command) - used,
        " --placements %d --rounds %d --triangles %d%s",
        o->placements,
        o->rounds,
        o->triangles,
        o->full ? " --full" : "");
    used = strlen(command);
    if( o->self_test )
        snprintf(command + used, sizeof(command) - used, " --self-test");
    used = strlen(command);
    if( o->job )
        snprintf(command + used, sizeof(command) - used, " --job %s", o->job);
    used = strlen(command);
    if( o->lane )
        snprintf(command + used, sizeof(command) - used, " --lane %s", o->lane);
    used = strlen(command);
    if( o->scene >= 0 )
        snprintf(command + used, sizeof(command) - used, " --scene %s", tb_scene_name(o->scene));
#if defined(_WIN32)
    used = strlen(command);
    snprintf(command + used, sizeof(command) - used, "\"");
#endif
    return popen(command, "r");
}

static int
run_all(
    const char* self,
    struct TbOptions* o,
    const struct TbLanes* lanes)
{
    struct TbReport* report = tb_report_new();
    char heading[1024];
    int const most = o->processes * 3 < TB_PROCESSES_MAX ? o->processes * 3 : TB_PROCESSES_MAX;
    bool ok = true;

    describe(heading, sizeof(heading), lanes);
    if( o->from )
    {
        char cpu[128];
        int p = 0;
        cpu_name(cpu, sizeof(cpu));
        snprintf(heading, sizeof(heading), "%s\nread from %s\n", cpu, o->from);
        for( ; p < TB_PROCESSES_MAX && ok; p++ )
        {
            char path[1200];
            FILE* saved;
            snprintf(path, sizeof(path), "%s/process-%d.txt", o->from, p);
            saved = fopen(path, "r");
            if( !saved )
                break;
            ok = tb_report_read(report, saved, p);
            fclose(saved);
        }
        o->processes = p;
        ok = ok && p > 0;
    }
    else
#if defined(TB_STATIC_LANE)
    /* No shell to start children with. The report says what that costs. */
    {
        FILE* lines = tmpfile();
        assert(lines);
        o->process = 0;
        tb_suite_run(lanes, o, lines);
        rewind(lines);
        ok = tb_report_read(report, lines, 0);
        fclose(lines);
        (void)self;
        (void)most;
    }
#else
    for( int p = 0; p < most && ok; p++ )
    {
        FILE* child;
        if( p >= o->processes && (!o->settle || tb_report_settled(report)) )
            break;
        fprintf(
            stderr,
            "process %d of %d%s\n",
            p + 1,
            o->processes,
            p >= o->processes ? " (extra: something is still too close to call)" : "");
        o->process = p;
        child = start_child(self, o);
        ok = child && tb_report_read(report, child, p);
        if( child && pclose(child) != 0 )
            ok = false;
    }
#endif
    if( !ok )
    {
        fprintf(stderr, "toribench: a run failed or timed nothing; no report\n");
        tb_report_free(report);
        return 1;
    }
    tb_report_print(report, heading, o->full || o->job);
    if( o->json )
        ok = tb_report_json(report, heading, o->json);
    tb_report_free(report);
    return ok ? 0 : 1;
}

static void
usage(void)
{
    printf(
        "toribench [mode] [options]\n"
        "\n"
        "  --quick            three scenes, whole pipelines and stages (default)\n"
        "  --full             every scene, and every kernel by direct replay\n"
        "  --window           look at the scenes and time them by eye (SDL)\n"
        "  --check            draw everything once; fail if a kernel draws nothing\n"
        "  --self-test        time one lane against itself; every job should tie\n"
        "  --list             jobs, kernels, scenes and lanes\n"
        "  --shot FILE.bmp    draw one picture (--scene, --camera, --pipeline)\n"
        "\n"
        "  --job TEXT         only jobs whose name contains TEXT\n"
        "  --scene NAME       only this scene\n"
        "  --lane A,B         only these lanes, and scalar\n"
        "  --processes N      how many times to start over (default 5; quick 3)\n"
        "  --settle           add processes, to 15, while results are too close to call\n"
        "  --json FILE        write the results as JSON too\n"
        "  --from DIR         report on what web/tb_web_run.py saved, and time nothing\n"
        "  --frames N         close the window after N frames\n"
        "  --placements N --rounds N --triangles N\n");
}

int
main(
    int argc,
    char** argv)
{
    enum
    {
        MODE_RUN,
        MODE_CHILD,
        MODE_LIST,
        MODE_CHECK,
        MODE_WINDOW,
        MODE_SHOT,
    } mode = MODE_RUN;
    struct TbOptions o = { .scene = -1 };
    struct TbLanes lanes;
    const char *shot = NULL, *pipeline = "painter";
    int camera = 0;

    for( int i = 1; i < argc; i++ )
    {
        const char* a = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : NULL;
        if( strcmp(a, "--quick") == 0 )
            o.full = false;
        else if( strcmp(a, "--full") == 0 )
            o.full = true;
        else if( strcmp(a, "--settle") == 0 )
            o.settle = true;
        else if( strcmp(a, "--self-test") == 0 )
            o.self_test = true;
        else if( strcmp(a, "--window") == 0 )
            mode = MODE_WINDOW;
        else if( strcmp(a, "--check") == 0 )
            mode = MODE_CHECK;
        else if( strcmp(a, "--list") == 0 )
            mode = MODE_LIST;
        else if( strcmp(a, "--help") == 0 )
        {
            usage();
            return 0;
        }
        else if( !value )
        {
            usage();
            return 2;
        }
        else
        {
            i++;
            if( strcmp(a, "--child") == 0 )
            {
                mode = MODE_CHILD;
                o.process = atoi(value);
            }
            else if( strcmp(a, "--shot") == 0 )
            {
                mode = MODE_SHOT;
                shot = value;
            }
            else if( strcmp(a, "--job") == 0 && is_plain(value) )
                o.job = value;
            else if( strcmp(a, "--lane") == 0 && is_plain(value) )
                o.lane = value;
            else if( strcmp(a, "--scene") == 0 && tb_scene_find(value) >= 0 )
                o.scene = tb_scene_find(value);
            else if( strcmp(a, "--json") == 0 )
                o.json = value;
            else if( strcmp(a, "--from") == 0 )
                o.from = value;
            else if( strcmp(a, "--pipeline") == 0 )
                pipeline = value;
            else if( strcmp(a, "--camera") == 0 )
                camera = atoi(value);
            else if( strcmp(a, "--processes") == 0 && atoi(value) > 0 )
                o.processes = atoi(value);
            else if( strcmp(a, "--frames") == 0 && atoi(value) > 0 )
                o.frames = atoi(value);
            else if( strcmp(a, "--placements") == 0 && atoi(value) > 0 )
                o.placements = atoi(value);
            else if( strcmp(a, "--rounds") == 0 && atoi(value) > 0 )
                o.rounds = atoi(value);
            else if( strcmp(a, "--triangles") == 0 && atoi(value) > 0 )
                o.triangles = atoi(value);
            else
            {
                fprintf(stderr, "toribench: %s %s?\n", a, value);
                return 2;
            }
        }
    }
    if( !o.processes )
        o.processes = o.full || o.job ? 5 : 3;
    if( !o.placements )
        o.placements = 3;
    if( !o.rounds )
        o.rounds = 5;
    if( !o.triangles )
        o.triangles = 6000;
    if( o.rounds > TB_ROUNDS_MAX )
        o.rounds = TB_ROUNDS_MAX;
    if( o.processes > TB_PROCESSES_MAX )
        o.processes = TB_PROCESSES_MAX;

    load_lanes(&lanes, o.lane, o.self_test, argv[0]);
    switch( mode )
    {
    case MODE_LIST:
        tb_suite_list(&lanes);
        return 0;
    case MODE_CHECK:
        return tb_suite_check(&lanes) ? 0 : 1;
    case MODE_CHILD:
        tb_pin_to_one_core();
        tb_suite_run(&lanes, &o, stdout);
        return 0;
    case MODE_WINDOW:
        return tb_window_run(&lanes, &o);
    case MODE_SHOT:
        return tb_shot(&lanes, o.scene < 0 ? 0 : o.scene, camera, pipeline, shot);
    case MODE_RUN:
        break;
    }
    return run_all(argv[0], &o, &lanes);
}
