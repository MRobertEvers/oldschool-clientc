#include "torirs_server_reportfile.h"

#include "mem/torirs_mem.h"
#include "torirs_server_savefile.h"
#include <sys/stat.h>

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#define report_rmdir(p) _rmdir(p)
#define report_mkdir_private(p) _mkdir(p)
#else
#include <unistd.h>
#define report_rmdir(p) rmdir(p)
#define report_mkdir_private(p) mkdir(p, 0700)
#endif

/* Two 500-character texts at three bytes each, ten chat lines, the rest. */
#define REPORT_FILE_BYTES 8192

static const char* const k_kind_names[TORIRSSERVER_REPORT_KINDS] = { "bug", "abuse" };

/* cp1252's 0x80..0x9f, where it differs from Latin-1; 0 for the five it does
 * not define. */
static const unsigned short k_cp1252_high[32] = {
    0x20ac, 0,      0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
    0x2039, 0x0152, 0,      0x017d, 0,      0,      0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
    0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0,      0x017e, 0x0178,
};

/* What a character of the client's text is kept as: a space for a control
 * character, an undefined one, and the no-break space of a player's name. */
static unsigned
report_codepoint(unsigned char c)
{
    if( c < 0x20 || c == 0x7f || c == 0xa0 )
        return ' ';
    if( c >= 0x80 && c < 0xa0 )
        return k_cp1252_high[c - 0x80] ? k_cp1252_high[c - 0x80] : ' ';
    return c;
}

void
ToriRSServer_ReportCleanText(
    const char* text,
    int max_chars,
    char* out,
    size_t cap)
{
    size_t at = 0;

    assert(text);
    assert(max_chars > 0);
    assert(out);
    assert(cap >= (size_t)TORIRSSERVER_REPORT_UTF8(max_chars));
    (void)cap;
    for( int chars = 0; *text && chars < max_chars; text++ )
    {
        unsigned const c = report_codepoint((unsigned char)*text);

        if( c == ' ' && at == 0 )
            continue;
        chars++;
        if( c < 0x80 )
            out[at++] = (char)c;
        else if( c < 0x800 )
        {
            out[at++] = (char)(0xc0 | (c >> 6));
            out[at++] = (char)(0x80 | (c & 0x3f));
        }
        else
        {
            out[at++] = (char)(0xe0 | (c >> 12));
            out[at++] = (char)(0x80 | ((c >> 6) & 0x3f));
            out[at++] = (char)(0x80 | (c & 0x3f));
        }
    }
    while( at > 0 && out[at - 1] == ' ' )
        at--;
    out[at] = '\0';
}

/* --- names ---------------------------------------------------------------- */

/* Days since 1970-01-01 of a date of the Gregorian calendar. */
static long long
report_days(
    int year,
    int month,
    int day)
{
    long long const y = month <= 2 ? year - 1 : year;
    long long const era = y / 400;
    long long const yoe = y - era * 400;
    long long const doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;

    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/* A directory of `reports/`: a save name, or it is not one of ours (and no
 * path is made of it). */
static int
report_account_ok(const char* account)
{
    size_t const len = strlen(account);

    if( len == 0 || len >= TORIRSSERVER_REPORT_KEY_MAX )
        return 0;
    for( size_t i = 0; i < len; i++ )
    {
        unsigned char const c = (unsigned char)account[i];

        if( !islower(c) && !isdigit(c) && c != '_' )
            return 0;
    }
    return 1;
}

/* "20261231-141502-bug.ini": its time and kind. 0 for any other name. */
static int
report_file_name_parse(
    const char* file,
    long long* time_out,
    enum ToriRSServerReportKind* kind_out)
{
    int part[6];
    static const int k_digits[6] = { 4, 2, 2, 2, 2, 2 };
    const char* scan = file;

    for( int i = 0; i < 6; i++ )
    {
        part[i] = 0;
        if( i == 3 && *scan++ != '-' )
            return 0;
        for( int d = 0; d < k_digits[i]; d++, scan++ )
        {
            if( !isdigit((unsigned char)*scan) )
                return 0;
            part[i] = part[i] * 10 + (*scan - '0');
        }
    }
    if( *scan++ != '-' )
        return 0;
    for( int kind = 0; kind < TORIRSSERVER_REPORT_KINDS; kind++ )
    {
        size_t const len = strlen(k_kind_names[kind]);

        if( strncmp(scan, k_kind_names[kind], len) != 0 || strcmp(scan + len, ".ini") != 0 )
            continue;
        *time_out = report_days(part[0], part[1], part[2]) * 86400 + part[3] * 3600 + part[4] * 60 +
                    part[5];
        *kind_out = (enum ToriRSServerReportKind)kind;
        return 1;
    }
    return 0;
}

static void
report_path(
    const char* account,
    const char* file,
    char* path,
    size_t cap)
{
    snprintf(path, cap, "%s/reports/%s/%s", ToriRSServer_SaveDir(), account, file);
}

/* --- write ---------------------------------------------------------------- */

struct ReportText
{
    char text[REPORT_FILE_BYTES];
    size_t len;
};

static void
report_put(
    struct ReportText* t,
    const char* format,
    ...)
    __attribute__((format(
        printf,
        2,
        3)));

static void
report_put(
    struct ReportText* t,
    const char* format,
    ...)
{
    va_list args;
    int wrote;

    va_start(args, format);
    wrote = vsnprintf(t->text + t->len, sizeof(t->text) - t->len, format, args);
    va_end(args);
    assert(wrote >= 0);
    t->len += (size_t)wrote;
    /* Every field has its bound, and the buffer holds all of them. */
    assert(t->len < sizeof(t->text));
}

int
ToriRSServer_ReportFileWrite(const struct ToriRSServerReport* report)
{
    struct ReportText t;
    char stamp[24];
    char file[TORIRSSERVER_REPORT_FILE_MAX];
    char path[1200];
    time_t secs;
    struct tm tm_utc;
    struct stat info;

    assert(report);
    assert(report->kind >= 0);
    assert(report->kind < TORIRSSERVER_REPORT_KINDS);
    assert(report_account_ok(report->account));
    assert(report->said_count >= 0);
    assert(report->said_count <= TORIRSSERVER_REPORT_SAID_MAX);

    t.len = 0;
    report_put(
        &t,
        "[report]\nkind=%s\ntime=%lld\naccount=%s\nname=%s\nstaff=%d\n",
        k_kind_names[report->kind],
        report->time,
        report->account,
        report->name,
        report->staff);
    report_put(
        &t,
        "x=%d\nz=%d\nlevel=%d\nrevision=%d\n",
        report->x,
        report->z,
        report->level,
        report->revision);
    if( report->kind == TORIRSSERVER_REPORT_BUG )
        report_put(
            &t, "description=%s\ninstructions=%s\n", report->description, report->instructions);
    else
    {
        report_put(
            &t,
            "reported=%s\nreported_account=%s\nrule=%d\nmute=%d\n",
            report->reported,
            report->reported_account,
            report->rule,
            report->mute);
        for( int i = 0; i < report->said_count; i++ )
            report_put(&t, "said=%lld %s\n", report->said[i].time, report->said[i].text);
    }

    /* What players said in chat is for the server's own user: nobody else on
     * the machine gets past this directory. */
    snprintf(path, sizeof(path), "%s/reports", ToriRSServer_SaveDir());
    ToriRSServer_SaveMkdirParent(path);
    report_mkdir_private(path);

    /* The next free second: after a clock set back a second comes twice, and
     * the write would replace the report that has it. */
    secs = (time_t)report->time;
    do
    {
#ifdef _WIN32
        gmtime_s(&tm_utc, &secs);
#else
        gmtime_r(&secs, &tm_utc);
#endif
        strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm_utc);
        snprintf(file, sizeof(file), "%s-%s.ini", stamp, k_kind_names[report->kind]);
        report_path(report->account, file, path, sizeof(path));
        secs++;
    } while( stat(path, &info) == 0 );
    return ToriRSServer_SaveWriteText(path, t.text);
}

/* --- read ----------------------------------------------------------------- */

static void
report_field(
    struct ToriRSServerReport* r,
    const char* key,
    const char* value)
{
    if( strcmp(key, "name") == 0 )
        snprintf(r->name, sizeof(r->name), "%s", value);
    else if( strcmp(key, "staff") == 0 )
        r->staff = atoi(value);
    else if( strcmp(key, "x") == 0 )
        r->x = atoi(value);
    else if( strcmp(key, "z") == 0 )
        r->z = atoi(value);
    else if( strcmp(key, "level") == 0 )
        r->level = atoi(value);
    else if( strcmp(key, "revision") == 0 )
        r->revision = atoi(value);
    else if( strcmp(key, "description") == 0 )
        snprintf(r->description, sizeof(r->description), "%s", value);
    else if( strcmp(key, "instructions") == 0 )
        snprintf(r->instructions, sizeof(r->instructions), "%s", value);
    else if( strcmp(key, "reported") == 0 )
        snprintf(r->reported, sizeof(r->reported), "%s", value);
    else if( strcmp(key, "reported_account") == 0 )
        snprintf(r->reported_account, sizeof(r->reported_account), "%s", value);
    else if( strcmp(key, "rule") == 0 )
        r->rule = atoi(value);
    else if( strcmp(key, "mute") == 0 )
        r->mute = atoi(value);
    else if( strcmp(key, "said") == 0 && r->said_count < TORIRSSERVER_REPORT_SAID_MAX )
    {
        struct ToriRSServerReportSaid* said = &r->said[r->said_count++];
        char* text;

        said->time = strtoll(value, &text, 10);
        snprintf(said->text, sizeof(said->text), "%s", *text == ' ' ? text + 1 : text);
    }
}

int
ToriRSServer_ReportFileRead(
    const char* account,
    const char* file,
    struct ToriRSServerReport* report)
{
    char text[REPORT_FILE_BYTES];
    char path[1200];
    size_t len;
    FILE* f;

    assert(account);
    assert(file);
    assert(report);
    memset(report, 0, sizeof(*report));
    if( !report_account_ok(account) || !report_file_name_parse(file, &report->time, &report->kind) )
        return 0;
    snprintf(report->account, sizeof(report->account), "%s", account);
    report_path(account, file, path, sizeof(path));
    f = fopen(path, "rb");
    if( !f )
        return 0;
    len = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[len] = '\0';
    for( char* line = text; *line; )
    {
        char* const end = line + strcspn(line, "\n");
        char* const next = *end ? end + 1 : end;
        char* const equals = strchr(line, '=');

        *end = '\0';
        if( equals && equals < end )
        {
            *equals = '\0';
            report_field(report, line, equals + 1);
        }
        line = next;
    }
    return 1;
}

/* --- list and sweep ------------------------------------------------------- */

static int
report_file_cmp(
    const void* a,
    const void* b)
{
    const struct ToriRSServerReportFile* x = a;
    const struct ToriRSServerReportFile* y = b;

    if( x->time != y->time )
        return x->time < y->time ? 1 : -1;
    return strcmp(x->account, y->account);
}

int
ToriRSServer_ReportFiles(
    const char* account,
    struct ToriRSServerReportFile** out)
{
    char root[1100];
    DIR* top;
    struct dirent* entry;
    struct ToriRSServerReportFile* list;
    int cap = 64;
    int count = 0;

    assert(account);
    assert(out);
    list = ToriMem_Alloc(ToriMem_Net(), (size_t)cap * sizeof(*list));
    assert(list);
    *out = list;
    snprintf(root, sizeof(root), "%s/reports", ToriRSServer_SaveDir());
    top = opendir(root);
    /* No directory: nobody has reported anything. */
    if( !top )
        return 0;
    while( (entry = readdir(top)) != NULL )
    {
        char dir[1200];
        DIR* files;
        struct dirent* file;

        if( !report_account_ok(entry->d_name) )
            continue;
        if( account[0] && strcmp(account, entry->d_name) != 0 )
            continue;
        snprintf(dir, sizeof(dir), "%s/%s", root, entry->d_name);
        files = opendir(dir);
        if( !files )
            continue;
        while( (file = readdir(files)) != NULL )
        {
            struct ToriRSServerReportFile found;

            if( !report_file_name_parse(file->d_name, &found.time, &found.kind) )
                continue;
            snprintf(found.account, sizeof(found.account), "%s", entry->d_name);
            snprintf(found.file, sizeof(found.file), "%s", file->d_name);
            if( count == cap )
            {
                cap *= 2;
                list = ToriMem_Realloc(ToriMem_Net(), list, (size_t)cap * sizeof(*list));
                assert(list);
                *out = list;
            }
            list[count++] = found;
        }
        closedir(files);
    }
    closedir(top);
    qsort(list, (size_t)count, sizeof(*list), report_file_cmp);
    return count;
}

int
ToriRSServer_ReportFilesSweep(long long now)
{
    struct ToriRSServerReportFile* list;
    int const count = ToriRSServer_ReportFiles("", &list);
    int gone = 0;

    for( int i = 0; i < count; i++ )
    {
        char path[1200];

        if( now - list[i].time < TORIRSSERVER_REPORT_KEEP_DAYS * 86400LL )
            continue;
        report_path(list[i].account, list[i].file, path, sizeof(path));
        if( remove(path) != 0 )
        {
            fprintf(
                stderr,
                "torirsserver: cannot delete %s, %d days old\n",
                path,
                (int)((now - list[i].time) / 86400));
            continue;
        }
        gone++;
        /* Goes only when it is empty: rmdir refuses the others. */
        snprintf(path, sizeof(path), "%s/reports/%s", ToriRSServer_SaveDir(), list[i].account);
        report_rmdir(path);
    }
    ToriMem_Free(ToriMem_Net(), list);
    return gone;
}
