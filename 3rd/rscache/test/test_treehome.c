/*
 * rscache_treehome (the C twin of tools/content_layout.py) against the one
 * table of cases both are held to: test/treehome_cases.tsv (its header says
 * the columns). A row whose answer is "!assert" runs in a child process that
 * must abort. tools/test_content_layout.py holds the Python side to the same
 * rows and runs this binary.
 *
 *   test_treehome [<treehome_cases.tsv>]     (default: test/treehome_cases.tsv,
 *                                              from 3rd/rscache)
 */

#include "rscache_test.h"
#include "rscache_treehome.h"

#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define TREEHOME_PATH 1024

static const char*
case_arg(const char* v)
{
    return strcmp(v, "~") == 0 ? "" : v;
}

/* Runs one row; writes the answer into `got`. Returns 0 for a function the
 * table names that this file does not know. */
static int
case_call(
    const char* func,
    const char* a,
    const char* b,
    const char* c,
    char* got,
    size_t got_cap)
{
    if( strcmp(func, "folder") == 0 )
        RSCache_TreeFolder(case_arg(a), case_arg(b), got, got_cap);
    else if( strcmp(func, "home") == 0 )
        RSCache_TreeHome(case_arg(a), case_arg(b), case_arg(c), got, got_cap);
    else if( strcmp(func, "unpack_dir") == 0 )
        RSCache_TreeUnpackDir(case_arg(a), got, got_cap);
    else if( strcmp(func, "clientscript") == 0 )
        RSCache_TreeClientscript(case_arg(a), case_arg(b), got, got_cap);
    else if( strcmp(func, "build_scripts") == 0 )
        RSCache_TreeBuildScripts(case_arg(a), got, got_cap);
    else if( strcmp(func, "evidence") == 0 )
        RSCache_TreeEvidence(case_arg(a), got, got_cap);
    else if( strcmp(func, "server_pack") == 0 )
        snprintf(got, got_cap, "%s", RSCache_TreeServerPack());
    else if( strcmp(func, "is_dump") == 0 )
        snprintf(got, got_cap, "%d", RSCache_TreeIsDump(case_arg(a)) ? 1 : 0);
    else if( strcmp(func, "split") == 0 )
    {
        const char* worlds[32];
        int world_count = 0;
        char world_buf[512];
        snprintf(world_buf, sizeof(world_buf), "%s", case_arg(b));
        for( char* tok = strtok(world_buf, ","); tok; tok = strtok(NULL, ",") )
        {
            if( world_count < 32 )
                worlds[world_count++] = tok;
        }
        char feature[TREEHOME_PATH], world[TREEHOME_PATH], name[TREEHOME_PATH];
        if( RSCache_TreeSplit(
                case_arg(a),
                worlds,
                world_count,
                feature,
                sizeof(feature),
                world,
                sizeof(world),
                name,
                sizeof(name)) )
            snprintf(got, got_cap, "%s|%s|%s", feature, world, name);
        else
            snprintf(got, got_cap, "None");
    }
    else
        return 0;
    return 1;
}

int
main(
    int argc,
    char** argv)
{
    const char* table = argc > 1 ? argv[1] : "test/treehome_cases.tsv";
    FILE* f = fopen(table, "rb");
    if( !f )
    {
        printf("FAIL cannot open %s\n", table);
        return 1;
    }

    RSCACHE_TEST_GROUP("treehome_cases.tsv");
    char line[2048];
    int line_no = 0;
    int rows = 0;
    int skipped = 0;
    while( fgets(line, sizeof(line), f) )
    {
        line_no++;
        line[strcspn(line, "\r\n")] = '\0';
        if( line[0] == '\0' || line[0] == '#' )
            continue;
        char* col[5];
        int n = 0;
        char* p = line;
        while( n < 5 )
        {
            col[n++] = p;
            char* tab = strchr(p, '\t');
            if( !tab )
                break;
            *tab = '\0';
            p = tab + 1;
        }
        RSCACHE_CHECK_EQ(n, 5);
        if( n != 5 )
            continue;
        rows++;
        char got[TREEHOME_PATH];
        got[0] = '\0';
        if( strcmp(col[4], "!assert") == 0 )
        {
#ifdef _WIN32
            skipped++;
#else
            fflush(stdout);
            pid_t pid = fork();
            if( pid == 0 )
            {
                int devnull = open("/dev/null", O_WRONLY);
                if( devnull >= 0 )
                    dup2(devnull, 2);
                case_call(col[0], col[1], col[2], col[3], got, sizeof(got));
                _exit(0);
            }
            int status = 0;
            waitpid(pid, &status, 0);
            int aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
            if( !aborted )
                printf(
                    "   FAIL %s:%d %s(%s, %s, %s) did not assert\n", table, line_no, col[0], col[1], col[2], col[3]);
            RSCACHE_CHECK(aborted);
#endif
            continue;
        }
        int known = case_call(col[0], col[1], col[2], col[3], got, sizeof(got));
        if( !known )
            printf("   FAIL %s:%d: the C twin has no %s\n", table, line_no, col[0]);
        RSCACHE_CHECK(known);
        if( known && strcmp(got, col[4]) != 0 )
            printf(
                "   FAIL %s:%d %s(%s, %s, %s): got %s, want %s\n",
                table,
                line_no,
                col[0],
                col[1],
                col[2],
                col[3],
                got,
                col[4]);
        RSCACHE_CHECK(!known || strcmp(got, col[4]) == 0);
    }
    fclose(f);
    RSCACHE_CHECK(rows > 0);

    /* A result that does not fit is a contract violation too (no row can say
     * "a buffer of 8 bytes"). */
#ifndef _WIN32
    {
        fflush(stdout);
        pid_t pid = fork();
        if( pid == 0 )
        {
            int devnull = open("/dev/null", O_WRONLY);
            if( devnull >= 0 )
                dup2(devnull, 2);
            char small[8];
            RSCache_TreeHome("areas/area_lumbridge", "osrs243", "hans.rs2", small, sizeof(small));
            _exit(0);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        RSCACHE_CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    }
#endif

    printf("treehome: %d rows, %d assert rows skipped (no fork)\n", rows, skipped);
    return rscache_test_report("treehome");
}
