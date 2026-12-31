/*
 * sscompile's scripts-as-blobs writer (ssc_build.h, SSC_BlobsWrite): the files
 * the server's packer packs into the server cache's scripts index.
 *
 *   - a first write lays out blobs/<id>, scripts.pack and scripts.info;
 *   - a second write of the same scripts rewrites nothing (the files keep
 *     their inode and their mtime);
 *   - a changed script's blob is rewritten and the others are not;
 *   - a removed script's blob is removed, and a file that is not a numbered
 *     blob is left alone;
 *   - a blob the caller vouches for (written_before) is not read when the
 *     directory lists it exactly as blobs.stat recorded it and it was old
 *     then; it is read and rewritten when its length or its mtime moved
 *     (backwards too), when it was racy when recorded (other bytes of the
 *     same length under the very same mtime), and always under trust = 0;
 *   - every name, brackets, commas, `:`, `+` and `.` included, reads back from
 *     scripts.pack as written (the pack-file grammar: `<id> = <name>`, `;`
 *     comments, no whitespace, `=`, `@` or `;` in a name), and a name the
 *     grammar cannot hold is refused, not respelled.
 *
 * Writes under $TMPDIR only; no corpus, no cache.
 *
 *   make -C src test-ssc-blobs
 */
#include "mem/torirs_mem.h"
#include "ssc_build.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#endif

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        g_checks++;                                                                    \
        if( !(cond) )                                                                  \
        {                                                                              \
            g_failures++;                                                              \
            fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                              \
    } while( 0 )

static char g_dir[512];

static int
file_is(
    const char* rel,
    const void* bytes,
    size_t length)
{
    char path[1024];
    char buffer[4096];
    FILE* file;
    size_t got;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    file = fopen(path, "rb");
    if( !file )
        return 0;
    got = fread(buffer, 1, sizeof(buffer), file);
    fclose(file);
    return got == length && memcmp(buffer, bytes, length) == 0;
}

static int
exists(const char* rel)
{
    char path[1024];
    struct stat info;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    return stat(path, &info) == 0;
}

/* inode and mtime, so "not rewritten" is observable */
static void
identity(
    const char* rel,
    ino_t* ino,
    time_t* mtime)
{
    char path[1024];
    struct stat info;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    memset(&info, 0, sizeof(info));
    stat(path, &info);
    *ino = info.st_ino;
    *mtime = info.st_mtime;
}

/* Back-date a file so a rewrite would show as a new mtime. */
static void
age(const char* rel)
{
    char path[1024];
    struct utimbuf times;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    times.actime = 1000000000;
    times.modtime = 1000000000;
    utime(path, &times);
}

/* Back-date a file to `when` (seconds). */
static void
age_to(
    const char* rel,
    long when)
{
    char path[1024];
    struct utimbuf times;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    times.actime = when;
    times.modtime = when;
    utime(path, &times);
}

static void
write_bytes(
    const char* rel,
    const void* bytes,
    size_t length)
{
    char path[1024];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if( f )
    {
        fwrite(bytes, 1, length, f);
        fclose(f);
    }
}

/* A file's mtime at full resolution, to be put back exactly. */
struct full_mtime
{
#ifdef _WIN32
    FILETIME time;
#else
    struct timespec time;
#endif
};

static void
read_mtime(
    const char* rel,
    struct full_mtime* out)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
#ifdef _WIN32
    {
        WIN32_FILE_ATTRIBUTE_DATA data;

        CHECK(GetFileAttributesExA(path, GetFileExInfoStandard, &data));
        out->time = data.ftLastWriteTime;
    }
#else
    {
        struct stat info;

        CHECK(stat(path, &info) == 0);
#if defined(__APPLE__)
        out->time = info.st_mtimespec;
#else
        out->time = info.st_mtim;
#endif
    }
#endif
}

static void
set_mtime(
    const char* rel,
    const struct full_mtime* when)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
#ifdef _WIN32
    {
        HANDLE file = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

        CHECK(file != INVALID_HANDLE_VALUE);
        CHECK(SetFileTime(file, NULL, NULL, &when->time));
        CloseHandle(file);
    }
#else
    {
        struct timespec times[2];

        times[0] = when->time;
        times[1] = when->time;
        CHECK(utimensat(AT_FDCWD, path, times, 0) == 0);
    }
#endif
}

/* scripts.pack's `<id> = <name>` lines, read back the way the pack-file
 * parser reads them (rscache_packrevconfig.c: `;` starts a comment, the line
 * is trimmed, the key and value are split at the first `=` and trimmed). */
static int
pack_lines(
    int* ids,
    char names[][96],
    int capacity)
{
    char path[1024];
    char line[512];
    FILE* file;
    int count = 0;

    snprintf(path, sizeof(path), "%s/%s", g_dir, SSC_BLOB_PACK);
    file = fopen(path, "r");
    if( !file )
        return -1;
    while( fgets(line, sizeof(line), file) )
    {
        char* comment = strchr(line, ';');
        char* eq;
        char* value;
        char* end;

        if( comment )
            *comment = '\0';
        end = line + strlen(line);
        while( end > line && (end[-1] == '\n' || end[-1] == ' ' || end[-1] == '\r') )
            *--end = '\0';
        if( !line[0] )
            continue;
        eq = strchr(line, '=');
        if( !eq || count == capacity )
        {
            fclose(file);
            return -1;
        }
        *eq = '\0';
        value = eq + 1;
        while( *value == ' ' )
            value++;
        ids[count] = atoi(line);
        snprintf(names[count], sizeof(names[count]), "%s", value);
        count++;
    }
    fclose(file);
    return count;
}

int
main(void)
{
    const char* tmp = getenv("TMPDIR");
    static const uint8_t a[] = { '[', 'p', ']', 0, 1, 2, 3 };
    static const uint8_t b[] = { 9, 8, 7 };
    static const uint8_t b2[] = { 9, 8, 7, 6 };
    static const uint8_t c[] = { 0, 0, 0 };
    struct SSC_BlobScript scripts[3] = {
        { 0, "[proc,.inzone_coord_pair_table]", a, sizeof(a), 0 },
        { 4, "[if_button,tanner:tanning_a_1]", b, sizeof(b), 0 },
        { 7, "[oploc1,enakh_b+w_arm]", c, sizeof(c), 0 },
    };
    static const uint8_t info[] = { 0, 0, 0, 9, 0, 0, 0, 128 };
    struct SSC_BlobStats stats;
    int ids[8];
    char names[8][96];
    ino_t ino_a, ino_b, ino_c, ino_pack, ino_after;
    time_t mtime_a, mtime_c, mtime_after;
    char command[700];
    char path[1024];
    FILE* stray;

    ToriMem_Init();
    snprintf(g_dir, sizeof(g_dir), "%s/ssc_blobs_test_%d", tmp && *tmp ? tmp : "/tmp",
             (int)getpid());
    mkdir(g_dir, 0755);

    /* first write */
    CHECK(SSC_BlobsWrite(g_dir, scripts, 3, 9, 128, 0, &stats));
    CHECK(stats.written == 3 && stats.unchanged == 0 && stats.removed == 0);
    CHECK(file_is("blobs/0", a, sizeof(a)));
    CHECK(file_is("blobs/4", b, sizeof(b)));
    CHECK(file_is("blobs/7", c, sizeof(c)));
    CHECK(file_is(SSC_BLOB_INFO, info, sizeof(info)));
    CHECK(pack_lines(ids, names, 8) == 3);
    for( int i = 0; i < 3; i++ )
    {
        CHECK(ids[i] == scripts[i].id);
        CHECK(strcmp(names[i], scripts[i].name) == 0);
    }

    /* the same scripts again: nothing is rewritten */
    age("blobs/0");
    age("blobs/4");
    age("blobs/7");
    age(SSC_BLOB_PACK);
    identity("blobs/0", &ino_a, &mtime_a);
    identity("blobs/4", &ino_b, &mtime_a);
    identity("blobs/7", &ino_c, &mtime_c);
    identity(SSC_BLOB_PACK, &ino_pack, &mtime_a);
    CHECK(SSC_BlobsWrite(g_dir, scripts, 3, 9, 128, 0, &stats));
    CHECK(stats.written == 0 && stats.unchanged == 3 && stats.removed == 0);
    identity("blobs/0", &ino_after, &mtime_after);
    CHECK(ino_after == ino_a && mtime_after == 1000000000);
    identity(SSC_BLOB_PACK, &ino_after, &mtime_after);
    CHECK(ino_after == ino_pack && mtime_after == 1000000000);

    /* script 4 changes, script 7 is removed; a stray file stays */
    snprintf(path, sizeof(path), "%s/blobs/notes.txt", g_dir);
    stray = fopen(path, "w");
    if( stray )
    {
        fputs("not a blob\n", stray);
        fclose(stray);
    }
    scripts[1].bytes = b2;
    scripts[1].length = sizeof(b2);
    CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 0, &stats));
    CHECK(stats.written == 1 && stats.unchanged == 1 && stats.removed == 1);
    CHECK(file_is("blobs/4", b2, sizeof(b2)));
    CHECK(!exists("blobs/7"));
    CHECK(exists("blobs/notes.txt"));
    identity("blobs/0", &ino_after, &mtime_after);
    CHECK(ino_after == ino_a && mtime_after == 1000000000);
    identity("blobs/4", &ino_after, &mtime_after);
    CHECK(mtime_after != 1000000000);
    CHECK(pack_lines(ids, names, 8) == 2);
    CHECK(ids[0] == 0 && ids[1] == 4 && strcmp(names[1], "[if_button,tanner:tanning_a_1]") == 0);

    /* vouched for: blobs 0 and 4 hold these bytes. Every write records
     * blobs.stat after it (the writes above did too). */
    {
        static const uint8_t a_other[] = { '[', 'p', ']', 0, 9, 9, 9 };
        struct full_mtime recorded_0;

        age("blobs/0");
        age("blobs/4");
        scripts[0].written_before = 1;
        scripts[1].written_before = 1;
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        CHECK(stats.written == 0 && stats.unchanged == 2);
        CHECK(exists("blobs.stat"));

        /* Listed exactly as recorded, and old when recorded: not opened. The
         * proof it was not read: blob 0 is made to hold other bytes of the
         * same length under the same mtime first, and stays so (the hole the
         * racy rule leaves, which --verify-content closes: trust = 0). */
        write_bytes("blobs/0", a_other, sizeof(a_other));
        age("blobs/0");
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        CHECK(stats.written == 0 && stats.unchanged == 2 && stats.trusted == 2);
        CHECK(file_is("blobs/0", a_other, sizeof(a_other)));
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 0, &stats));
        CHECK(stats.written == 1 && stats.trusted == 0);
        CHECK(file_is("blobs/0", a, sizeof(a)));

        /* Racy: blob 0 was just written (its mtime is now), so blobs.stat
         * recorded it within the margin. Other bytes of the same length under
         * that very mtime (the editor's 7 -> 9 -> 7 within one second) are
         * read and put right. */
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        read_mtime("blobs/0", &recorded_0);
        write_bytes("blobs/0", a_other, sizeof(a_other));
        set_mtime("blobs/0", &recorded_0);
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        CHECK(stats.written == 1 && stats.trusted == 1);
        CHECK(file_is("blobs/0", a, sizeof(a)));

        /* An mtime moved BACKWARDS (an older copy put back: cp -p, a
         * checkout) is a change: compared for inequality, not "newer". */
        age("blobs/0");
        age("blobs/4");
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        write_bytes("blobs/0", a_other, sizeof(a_other));
        age_to("blobs/0", 999999000);
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        CHECK(stats.written == 1 && stats.trusted == 1);
        CHECK(file_is("blobs/0", a, sizeof(a)));

        /* a length the listing does not match: read and rewritten */
        age("blobs/0");
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        write_bytes("blobs/0", a, sizeof(a) - 1);
        age("blobs/0");
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        CHECK(stats.written == 1 && stats.trusted == 1 && stats.unchanged == 1);
        CHECK(file_is("blobs/0", a, sizeof(a)));

        /* gone: written, whatever the caller vouched */
        snprintf(path, sizeof(path), "%s/blobs/0", g_dir);
        remove(path);
        CHECK(SSC_BlobsWrite(g_dir, scripts, 2, 9, 128, 1, &stats));
        CHECK(stats.written == 1);
        CHECK(file_is("blobs/0", a, sizeof(a)));
        scripts[0].written_before = 0;
        scripts[1].written_before = 0;
    }

    /* names the pack-file grammar cannot hold, and ids out of order */
    CHECK(SSC_BlobNameOk("[proc,ShadebronzeDrop]"));
    CHECK(!SSC_BlobNameOk(""));
    CHECK(!SSC_BlobNameOk("[proc,a b]"));
    CHECK(!SSC_BlobNameOk("[proc,a=b]"));
    CHECK(!SSC_BlobNameOk("[proc,a@b]"));
    CHECK(!SSC_BlobNameOk("[proc,a;b]"));
    {
        struct SSC_BlobScript bad[2] = {
            { 5, "[proc,x]", a, sizeof(a), 0 },
            { 3, "[proc,y]", b, sizeof(b), 0 },
        };

        CHECK(!SSC_BlobsWrite(g_dir, bad, 2, 9, 128, 0, &stats));
        bad[1].id = 6;
        bad[1].name = "[proc,y z]";
        CHECK(!SSC_BlobsWrite(g_dir, bad, 2, 9, 128, 0, &stats));
        bad[1].name = "[proc,y]";
        CHECK(!SSC_BlobsWrite(g_dir, bad, 2, 6, 128, 0, &stats)); /* id 6 past 6 entries */
    }

    snprintf(command, sizeof(command), "rm -rf '%s'", g_dir);
    if( system(command) != 0 )
        fprintf(stderr, "could not remove %s\n", g_dir);
    printf("ssc blobs: %d checks, %d failed\n", g_checks, g_failures);
    ToriMem_Shutdown();
    return g_failures ? 1 : 0;
}
