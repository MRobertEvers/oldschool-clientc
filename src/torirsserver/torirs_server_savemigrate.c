/*
 * The one-shot save migration. See torirs_server_savemigrate.h.
 */

#include "torirs_server_savemigrate.h"

#include "torirs_server.h"
#include "torirs_server_bank.h"
#include "torirs_server_boot.h"
#include "torirs_server_container.h"
#include "torirs_server_friendchat.h"
#include "torirs_server_friends.h"
#include "torirs_server_save.h"
#include "torirs_server_savefile.h"

#include "3rd/ini/ini.h"
#include "content/content_register.h"
#include "mem/torirs_mem.h"
#include "net/jbase37.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <process.h>
#include <sys/utime.h>
#define migrate_mkdir(p) _mkdir(p)
#define migrate_getpid() _getpid()
#else
#include <unistd.h>
#include <utime.h>
#define migrate_mkdir(p) mkdir(p, 0755)
#define migrate_getpid() getpid()
#endif

/* The marker's first line: what form the saves beside it are in. A later
 * format bumps the number, and a run finding an older marker migrates again. */
#define MIGRATE_MARKER "save-format.txt"
#define MIGRATE_FORMAT "format = names 1"
/* Where the originals go: a directory nothing that walks `saves/` reads
 * (the account server reads `accounts/`, a world its own `worlds/<world>/`,
 * the hiscores and website imports the top level's `*.ini` only). */
#define MIGRATE_KEEP_DIR "pre-names-migration"
/* The new text beside the save until it is renamed over it: not `*.ini`, so
 * no walker of the directory takes it for a save. */
#define MIGRATE_TEMP_SUFFIX ".migrating"
/* Differences printed per save; the rest are counted. */
#define MIGRATE_DIFF_SHOWN 12

enum MigrateMode
{
    MIGRATE_RUN = 0,
    MIGRATE_DRY_RUN,
    MIGRATE_COMPARE,
};

static struct
{
    enum MigrateMode mode;
    int force;
    char dir[1024];
    /* --compare-saves: the second directory. */
    char other[1024];
    /* TORIRSSERVER_SAVES for this process: nothing it writes is a save. */
    char scratch[1024];
    /* TORIRS_MIGRATE_KEEP_SCRATCH=1: the scratch directory, with each save's
     * first and second writes, stays for a person to read. */
    int keep_scratch;
} g_opt;

/* ------------------------------------------------------------------ */
/* Small file things                                                   */
/* ------------------------------------------------------------------ */

static int
is_dir(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static int
is_file(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static int
ends_with(
    const char* text,
    const char* suffix)
{
    size_t a = strlen(text);
    size_t b = strlen(suffix);

    return a >= b && strcmp(text + a - b, suffix) == 0;
}

/* The whole file, NUL-terminated, in `*out` (ToriMem_ServerPlayers); its size
 * in `*size`. 0 when it cannot be read. */
static int
read_all(
    const char* path,
    uint8_t** out,
    long* size)
{
    FILE* file = fopen(path, "rb");
    long length;
    uint8_t* data;

    assert(out);
    assert(size);
    if( !file )
        return 0;
    fseek(file, 0, SEEK_END);
    length = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( length < 0 )
    {
        fclose(file);
        return 0;
    }
    data = (uint8_t*)ToriMem_Alloc(ToriMem_ServerPlayers(), (size_t)length + 1);
    assert(data);
    if( fread(data, 1, (size_t)length, file) != (size_t)length )
    {
        fclose(file);
        ToriMem_Free(ToriMem_ServerPlayers(), data);
        return 0;
    }
    fclose(file);
    data[length] = '\0';
    *out = data;
    *size = length;
    return 1;
}

/* Write `data` to `path` through a temp and a rename, flushed to the disk
 * before the rename. 1 on success. */
static int
write_durable(
    const char* path,
    const uint8_t* data,
    long size)
{
    char temp[1200];
    FILE* file;
    int ok;

    snprintf(temp, sizeof(temp), "%s.tmp", path);
    ToriRSServer_SaveMkdirParent(path);
    file = fopen(temp, "wb");
    if( !file )
        return 0;
    ok = fwrite(data, 1, (size_t)size, file) == (size_t)size && fflush(file) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(file)) == 0;
#else
    ok = ok && fsync(fileno(file)) == 0;
#endif
    ok = fclose(file) == 0 && ok;
    if( !ok || ToriRSServer_SaveReplace(temp, path) != 0 )
    {
        remove(temp);
        return 0;
    }
    return 1;
}

/* `to` takes `from`'s modification time: a rewritten save keeps the time its
 * player last logged out, which the hiscores and website imports read. */
static void
keep_mtime(
    const char* from,
    const char* to)
{
    struct stat info;

    if( stat(from, &info) != 0 )
        return;
#ifdef _WIN32
    {
        struct _utimbuf times = { info.st_atime, info.st_mtime };

        _utime(to, &times);
    }
#else
    {
        struct utimbuf times = { info.st_atime, info.st_mtime };

        utime(to, &times);
    }
#endif
}

/* Flush an existing file to the disk. */
static int
sync_file(const char* path)
{
#ifdef _WIN32
    (void)path;
    return 1;
#else
    FILE* file = fopen(path, "rb");
    int ok;

    if( !file )
        return 0;
    ok = fsync(fileno(file)) == 0;
    fclose(file);
    return ok;
#endif
}

/* Remove `path` and everything under it: only ever this run's scratch. */
static void
remove_tree(const char* path)
{
    DIR* dir = opendir(path);
    struct dirent* entry;

    if( !dir )
    {
        remove(path);
        return;
    }
    while( (entry = readdir(dir)) != NULL )
    {
        char child[1600];

        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if( is_dir(child) )
            remove_tree(child);
        else
            remove(child);
    }
    closedir(dir);
#ifdef _WIN32
    _rmdir(path);
#else
    rmdir(path);
#endif
}

/* Remove a file this run wrote: kept when it is in the scratch directory and
 * TORIRS_MIGRATE_KEEP_SCRATCH asks for it. */
static void
remove_written(const char* path)
{
    if( g_opt.keep_scratch && strncmp(path, g_opt.scratch, strlen(g_opt.scratch)) == 0 )
        return;
    remove(path);
}

/* The new save `temp`, before it is renamed over `path`: on the disk, and
 * with the original's modification time. */
static int
new_save_ready(
    const char* temp,
    const char* path)
{
    keep_mtime(path, temp);
    return sync_file(temp);
}

static int
same_bytes(
    const uint8_t* a,
    long a_size,
    const uint8_t* b,
    long b_size)
{
    return a_size == b_size && memcmp(a, b, (size_t)a_size) == 0;
}

/* ------------------------------------------------------------------ */
/* Arguments                                                           */
/* ------------------------------------------------------------------ */

static int
usage(const char* argv0)
{
    fprintf(stderr,
            "usage: %s --migrate-saves <saves dir> [--dry-run] [--force]\n"
            "       %s --compare-saves <saves dir a> <saves dir b>\n",
            argv0, argv0);
    return 2;
}

/* The marker in `dir` names the current format. */
static int
marker_current(const char* dir)
{
    char path[1200];
    char line[128];
    FILE* file;
    int current = 0;

    snprintf(path, sizeof(path), "%s/%s", dir, MIGRATE_MARKER);
    file = fopen(path, "rb");
    if( !file )
        return 0;
    if( fgets(line, sizeof(line), file) )
    {
        line[strcspn(line, "\r\n")] = '\0';
        current = strcmp(line, MIGRATE_FORMAT) == 0;
    }
    fclose(file);
    return current;
}

int
ToriRSServer_SaveMigratePrepare(
    int argc,
    char** argv)
{
    const char* tmp;
    char base[900];

    assert(argv);
    assert(argc >= 2);
    memset(&g_opt, 0, sizeof(g_opt));
    if( strcmp(argv[1], "--compare-saves") == 0 )
    {
        if( argc < 4 )
            return usage(argv[0]);
        g_opt.mode = MIGRATE_COMPARE;
        snprintf(g_opt.dir, sizeof(g_opt.dir), "%s", argv[2]);
        snprintf(g_opt.other, sizeof(g_opt.other), "%s", argv[3]);
    }
    else
    {
        assert(strcmp(argv[1], "--migrate-saves") == 0);
        if( argc < 3 || strncmp(argv[2], "--", 2) == 0 )
            return usage(argv[0]);
        snprintf(g_opt.dir, sizeof(g_opt.dir), "%s", argv[2]);
        for( int i = 3; i < argc; i++ )
        {
            if( strcmp(argv[i], "--dry-run") == 0 )
                g_opt.mode = MIGRATE_DRY_RUN;
            else if( strcmp(argv[i], "--force") == 0 )
                g_opt.force = 1;
            else if( strcmp(argv[i], "--rev") == 0 && i + 1 < argc )
                i++; /* main's */
            else
                return usage(argv[0]);
        }
    }
    /* A trailing slash would double in every path printed. */
    for( size_t n = strlen(g_opt.dir); n > 1 && (g_opt.dir[n - 1] == '/' || g_opt.dir[n - 1] == '\\');
         n-- )
        g_opt.dir[n - 1] = '\0';
    if( !is_dir(g_opt.dir) )
    {
        /* A world that has never saved anyone: nothing to migrate. */
        fprintf(stderr, "migrate-saves: %s is not a directory; no saves to migrate\n", g_opt.dir);
        return g_opt.mode == MIGRATE_COMPARE ? 1 : 0;
    }
    if( g_opt.mode == MIGRATE_COMPARE && !is_dir(g_opt.other) )
    {
        fprintf(stderr, "migrate-saves: %s is not a directory\n", g_opt.other);
        return 1;
    }
    if( g_opt.mode != MIGRATE_COMPARE && !g_opt.force && marker_current(g_opt.dir) )
    {
        fprintf(stderr,
                "migrate-saves: %s/%s says the saves are in the name form already; nothing to "
                "do (--force runs it again)\n",
                g_opt.dir, MIGRATE_MARKER);
        return 0;
    }

    /* Whatever the boot or the world writes under TORIRSSERVER_SAVES (a
     * spool, a lock, a display-name reservation) goes to a scratch directory,
     * never into the saves being migrated. */
    tmp = getenv("TMPDIR");
    if( !tmp || !tmp[0] )
        tmp = getenv("TEMP");
    if( !tmp || !tmp[0] )
        tmp = "/tmp";
    snprintf(base, sizeof(base), "%s", tmp);
    snprintf(g_opt.scratch, sizeof(g_opt.scratch), "%s/torirs-migrate-saves-%d", base,
             (int)migrate_getpid());
    g_opt.keep_scratch = getenv("TORIRS_MIGRATE_KEEP_SCRATCH") &&
                         strcmp(getenv("TORIRS_MIGRATE_KEEP_SCRATCH"), "1") == 0;
    migrate_mkdir(g_opt.scratch);
    if( !is_dir(g_opt.scratch) )
    {
        fprintf(stderr, "migrate-saves: cannot make the scratch directory %s\n", g_opt.scratch);
        return 1;
    }
#ifdef _WIN32
    _putenv_s("TORIRSSERVER_SAVES", g_opt.scratch);
#else
    setenv("TORIRSSERVER_SAVES", g_opt.scratch, 1);
#endif
    fprintf(stderr, "migrate-saves: %s %s (scratch %s)\n",
            g_opt.mode == MIGRATE_RUN       ? "migrating"
            : g_opt.mode == MIGRATE_DRY_RUN ? "dry run over"
                                            : "comparing",
            g_opt.dir, g_opt.scratch);
    return -1;
}

/* ------------------------------------------------------------------ */
/* The saves in a directory                                            */
/* ------------------------------------------------------------------ */

struct SaveList
{
    /* Paths relative to the saves directory: `x.ini`, `worlds/w/x.ini`. */
    char (*rel)[512];
    int count;
    int capacity;
    int skipped;
    int stale_temps;
};

static void
list_push(
    struct SaveList* list,
    const char* rel)
{
    if( list->count == list->capacity )
    {
        int capacity = list->capacity ? list->capacity * 2 : 64;

        list->rel = ToriMem_Realloc(ToriMem_ServerPlayers(), list->rel,
                                    (size_t)capacity * sizeof(*list->rel));
        assert(list->rel);
        list->capacity = capacity;
    }
    snprintf(list->rel[list->count++], sizeof(list->rel[0]), "%s", rel);
}

static int
rel_compare(
    const void* a,
    const void* b)
{
    return strcmp((const char*)a, (const char*)b);
}

/* The `*.ini` saves of `dir/sub` (sub "" for the top). A `.migrating` file is
 * an interrupted run's: removed when `remove_stale` (the real run), else
 * counted. Everything else is skipped and counted. */
static void
list_dir(
    struct SaveList* list,
    const char* root,
    const char* sub,
    int remove_stale)
{
    char dir_path[1200];
    DIR* dir;
    struct dirent* entry;

    snprintf(dir_path, sizeof(dir_path), "%s%s%s", root, sub[0] ? "/" : "", sub);
    dir = opendir(dir_path);
    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        const char* name = entry->d_name;
        char path[1800];
        char rel[1024];

        if( strcmp(name, ".") == 0 || strcmp(name, "..") == 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir_path, name);
        snprintf(rel, sizeof(rel), "%s%s%s", sub, sub[0] ? "/" : "", name);
        if( !sub[0] && strcmp(name, "worlds") == 0 && is_dir(path) )
        {
            DIR* worlds = opendir(path);
            struct dirent* world;

            if( !worlds )
                continue;
            while( (world = readdir(worlds)) != NULL )
            {
                char world_rel[1100];
                char world_path[2000];

                if( world->d_name[0] == '.' )
                    continue;
                snprintf(world_rel, sizeof(world_rel), "worlds/%s", world->d_name);
                snprintf(world_path, sizeof(world_path), "%s/%s", path, world->d_name);
                if( is_dir(world_path) )
                    list_dir(list, root, world_rel, remove_stale);
                else
                    list->skipped++;
            }
            closedir(worlds);
            continue;
        }
        if( strstr(name, ".ini" MIGRATE_TEMP_SUFFIX) && is_file(path) )
        {
            list->stale_temps++;
            if( remove_stale )
            {
                fprintf(stderr, "migrate-saves: removing %s, left by an interrupted run\n", rel);
                remove(path);
            }
            continue;
        }
        if( ends_with(name, ".ini") && strlen(name) > 4 && is_file(path) && strlen(rel) < 500 )
        {
            list_push(list, rel);
            continue;
        }
        list->skipped++;
    }
    closedir(dir);
}

static void
list_saves(
    struct SaveList* list,
    const char* root,
    int remove_stale)
{
    memset(list, 0, sizeof(*list));
    list_dir(list, root, "", remove_stale);
    if( list->count > 1 )
        qsort(list->rel, (size_t)list->count, sizeof(list->rel[0]), rel_compare);
}

/* ------------------------------------------------------------------ */
/* The original file's own words                                       */
/* ------------------------------------------------------------------ */

/* The held lines a file states, and the account its [player] names. */
struct SaveFacts
{
    struct ToriRSServerSaveKept kept;
    char name[64];
};

/* A held house's section without its number: `poh_rooms.1` -> `poh_rooms`.
 * A load renumbers held houses, so the number is not part of a line's
 * identity across a load. */
static void
held_section_base(
    const char* section,
    char* out,
    size_t cap)
{
    snprintf(out, cap, "%s", section);
    if( strncmp(out, "poh_rooms.", 10) == 0 )
        out[9] = '\0';
    else if( strncmp(out, "poh_decorations.", 16) == 0 )
        out[15] = '\0';
}

/* Append a copy of one line to `kept`. */
static void
kept_push(
    struct ToriRSServerSaveKept* kept,
    const char* section,
    const char* key,
    const char* value)
{
    struct ToriRSServerSaveKeptLine* line;

    if( kept->count == kept->capacity )
    {
        int capacity = kept->capacity ? kept->capacity * 2 : 8;

        kept->lines = ToriMem_Realloc(ToriMem_ServerPlayers(), kept->lines,
                                      (size_t)capacity * sizeof(*kept->lines));
        assert(kept->lines);
        kept->capacity = capacity;
    }
    line = &kept->lines[kept->count++];
    line->section = ToriMem_Alloc(ToriMem_ServerPlayers(), strlen(section) + 1);
    line->key = ToriMem_Alloc(ToriMem_ServerPlayers(), strlen(key) + 1);
    line->value = ToriMem_Alloc(ToriMem_ServerPlayers(), strlen(value) + 1);
    assert(line->section);
    assert(line->key);
    assert(line->value);
    strcpy(line->section, section);
    strcpy(line->key, key);
    strcpy(line->value, value);
}

/* `from`'s lines into `to`, each held house's section without its number. */
static void
kept_copy_based(
    struct ToriRSServerSaveKept* to,
    const struct ToriRSServerSaveKept* from)
{
    for( int i = 0; i < from->count; i++ )
    {
        char base[128];

        held_section_base(from->lines[i].section, base, sizeof(base));
        kept_push(to, base, from->lines[i].key, from->lines[i].value);
    }
}

static void
facts_read(
    struct SaveFacts* facts,
    const uint8_t* data,
    long size)
{
    struct INIReader reader;
    struct INIElement element;
    char section[128] = "";

    memset(facts, 0, sizeof(*facts));
    ini_reader_init(&reader);
    while( ini_reader_next(&reader, (uint8_t*)data, (uint32_t)size, &element) == TORI_INI_ERR_OK )
    {
        if( element.kind == INI_ELEMENT_SECTION )
        {
            ContentIni_Trim(element._section.name);
            snprintf(section, sizeof(section), "%s", element._section.name);
            continue;
        }
        if( element.kind != INI_ELEMENT_KEYVAL )
            continue;
        ContentIni_Trim(element._keyval.name);
        ContentIni_Trim(element._keyval.value);
        if( strcmp(section, "player") == 0 && strcmp(element._keyval.name, "name") == 0 )
            snprintf(facts->name, sizeof(facts->name), "%s", element._keyval.value);
        if( strncmp(section, "kept.", 5) == 0 )
        {
            char base[128];

            held_section_base(section + 5, base, sizeof(base));
            kept_push(&facts->kept, base, element._keyval.name, element._keyval.value);
        }
    }
}

/* ------------------------------------------------------------------ */
/* A player, as a login makes one and a logout leaves it               */
/* ------------------------------------------------------------------ */

/*
 * Seat a player and load `data` into it the way ToriRSServer_WorldLogin
 * does: a fresh slot (ToriRSServer_WorldPlayerInit: the bank, the varp map,
 * the adopted inv and worn), the account's name, the varp defaults, then the
 * loader. NULL when the world is full.
 */
static struct ToriRSServerPlayer*
player_load(
    struct ToriRSServer* srv,
    const char* account,
    const uint8_t* data,
    long size,
    const char* path,
    int* loaded)
{
    struct ToriRSServerPlayer* player = ToriRSServer_WorldAddPlayer(srv, NULL);

    assert(loaded);
    if( !player )
        return NULL;
    ToriRSServer_WorldPlayerInit(player);
    ToriRSServer_WorldSetDisplayName(player, account);
    ToriRSServer_WorldSetActive(srv, player);
    ToriRSServer_WorldVarpDefaults(player);
    *loaded = ToriRSServer_LoadPlayerFrom(player, data, size, path);
    /* As the login does after the load: the save may carry a display name. */
    player->name37 = (int64_t)strtobase37(player->display_name);
    ToriRSServer_WorldSetActive(srv, NULL);
    return player;
}

/*
 * Write the player as its logout would. Two of the save's sections are read
 * back out of services a login fills -- [chat] from the friend service,
 * [friendchat] from the friends-chat service -- so they are filled here as
 * the login fills them, and emptied again after.
 */
static int
player_write(
    struct ToriRSServerPlayer* player,
    const char* path)
{
    int ok;

    ToriRSServer_FriendsReset();
    ToriRSServer_FriendchatReset();
    if( ToriRSServer_FriendsLogin(player->name37, player->saved_chat_public_mode,
                                  player->saved_chat_private_mode,
                                  player->saved_chat_trade_mode, player->staff_level) )
        ToriRSServer_FriendsSetDisplayName(player->name37, player->display_name);
    ToriRSServer_FriendchatLogin(player);
    ToriRSServer_FriendchatSavedChannelHold(player);
    ok = ToriRSServer_SavePlayer(player, path);
    player->friendchat_owner37 = 0;
    /* Not FriendsLogout: that keeps the name on the roster, which holds 512,
     * and the 513th save would write no [chat]. Nothing else in this process
     * is on it. */
    ToriRSServer_FriendsReset();
    ToriRSServer_FriendchatReset();
    return ok;
}

static void
player_free(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    if( !player )
        return;
    ToriRSServer_BankShutdownPlayer(player);
    ToriRSServer_ContainerShutdownPlayer(player);
    ToriRSServer_WorldPlayerFree(srv, player->pid);
    ToriRSServer_WorldPlayerReap(srv);
}

/* ------------------------------------------------------------------ */
/* Comparing two loaded players                                        */
/* ------------------------------------------------------------------ */

struct Diff
{
    const char* rel;
    int count;
};

static void
diff_note(
    struct Diff* diff,
    const char* fmt,
    ...)
{
    va_list args;

    if( diff->count++ >= MIGRATE_DIFF_SHOWN )
        return;
    fprintf(stderr, "migrate-saves:   %s differs: ", diff->rel);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

#define DIFF_INT(field)                                                                    \
    do                                                                                     \
    {                                                                                      \
        if( (long long)a->field != (long long)b->field )                                   \
            diff_note(diff, "%s: %lld / %lld", #field, (long long)a->field,                \
                      (long long)b->field);                                                \
    } while( 0 )

static int
item_var_value(
    const struct ToriRSServerItem* item,
    int key,
    int* value)
{
    for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
        if( item->var_key[v] == key )
        {
            *value = item->var_val[v];
            return 1;
        }
    return 0;
}

/* One slot: its obj, its count, and its vars as a set (their order in the
 * slot's table is not part of the save). */
static void
compare_items(
    struct Diff* diff,
    const char* what,
    const struct ToriRSServerItem* a,
    int a_count,
    const struct ToriRSServerItem* b,
    int b_count)
{
    int count = a_count > b_count ? a_count : b_count;

    if( a_count != b_count )
        diff_note(diff, "%s: %d / %d slots", what, a_count, b_count);
    for( int slot = 0; slot < count; slot++ )
    {
        const struct ToriRSServerItem* x = slot < a_count ? &a[slot] : NULL;
        const struct ToriRSServerItem* y = slot < b_count ? &b[slot] : NULL;
        int x_obj = x ? x->obj_id : -1;
        int y_obj = y ? y->obj_id : -1;
        int x_count = x && x_obj >= 0 ? x->count : 0;
        int y_count = y && y_obj >= 0 ? y->count : 0;

        if( x_obj != y_obj || x_count != y_count )
        {
            diff_note(diff, "%s slot %d: obj %d x%d / obj %d x%d", what, slot, x_obj, x_count, y_obj,
                      y_count);
            continue;
        }
        if( x_obj < 0 )
            continue;
        for( int pass = 0; pass < 2; pass++ )
        {
            const struct ToriRSServerItem* from = pass == 0 ? x : y;
            const struct ToriRSServerItem* to = pass == 0 ? y : x;

            for( int v = 0; v < TORIRSSERVER_ITEM_VAR_MAX; v++ )
            {
                int value = 0;

                if( from->var_key[v] < 0 )
                    continue;
                if( !item_var_value(to, from->var_key[v], &value) ||
                    (pass == 0 && value != from->var_val[v]) )
                    diff_note(diff, "%s slot %d var %d: %s", what, slot, (int)from->var_key[v],
                              pass == 0 ? "changed or lost" : "appeared");
            }
        }
    }
}

static const struct ToriRSServerContainer*
container_row(
    const struct ToriRSServerPlayer* player,
    int32_t inv_id)
{
    for( int i = 0; i < TORIRSSERVER_CONTAINER_MAX; i++ )
    {
        const struct ToriRSServerContainer* row = &player->containers[i];

        if( row->used && row->owns_items && row->items && row->slots > 0 &&
            row->inv_id == inv_id )
            return row;
    }
    return NULL;
}

static int
container_empty(const struct ToriRSServerContainer* row)
{
    for( int s = 0; s < row->slots; s++ )
        if( row->items[s].obj_id >= 0 )
            return 0;
    return 1;
}

/* The held lines of `a` that `b` lacks, as a multiset. */
static int
kept_missing(
    struct Diff* diff,
    const struct ToriRSServerSaveKept* a,
    const struct ToriRSServerSaveKept* b,
    const char* how)
{
    int missing = 0;
    uint8_t* used = ToriMem_Calloc(ToriMem_ServerPlayers(), (size_t)(b->count + 1), 1);

    assert(used);
    for( int i = 0; i < a->count; i++ )
    {
        int found = 0;

        for( int j = 0; j < b->count && !found; j++ )
        {
            if( used[j] || strcmp(a->lines[i].section, b->lines[j].section) != 0 ||
                strcmp(a->lines[i].key, b->lines[j].key) != 0 ||
                strcmp(a->lines[i].value, b->lines[j].value) != 0 )
                continue;
            used[j] = 1;
            found = 1;
        }
        if( !found )
        {
            missing++;
            if( diff )
                diff_note(diff, "held line [kept.%s] %s = %s %s", a->lines[i].section,
                          a->lines[i].key, a->lines[i].value, how);
        }
    }
    ToriMem_Free(ToriMem_ServerPlayers(), used);
    return missing;
}

/*
 * Everything a save carries, section by section in the writer's order
 * (save_player_write), so a section added there and not here is easy to see.
 * `a` and `b` were loaded by the same loader; every field the writer reads,
 * and every field the loader sets from a line, is compared -- with one
 * exception, said where it is.
 */
static void
compare_players(
    struct Diff* diff,
    const struct ToriRSServerPlayer* a,
    const struct ToriRSServerPlayer* b)
{
    char name_buf[32];

    /* [player] */
    if( strcmp(a->display_name, b->display_name) != 0 )
        diff_note(diff, "display_name: '%s' / '%s'", a->display_name, b->display_name);
    DIFF_INT(x);
    DIFF_INT(z);
    DIFF_INT(level);
    DIFF_INT(run_energy);
    DIFF_INT(run_toggle);
    DIFF_INT(client_layout_mode);
    DIFF_INT(tolerance_set);
    DIFF_INT(tolerance_x[0]);
    DIFF_INT(tolerance_z[0]);
    DIFF_INT(tolerance_level[0]);
    DIFF_INT(tolerance_x[1]);
    DIFF_INT(tolerance_z[1]);
    DIFF_INT(tolerance_level[1]);
    DIFF_INT(tolerance_ticks);

    /* [chat] */
    DIFF_INT(saved_chat_public_mode);
    DIFF_INT(saved_chat_private_mode);
    DIFF_INT(saved_chat_trade_mode);

    /* [friendchat] -- the joined channel too: player_write holds it as the
     * login's rejoin would (ToriRSServer_FriendchatSavedChannelHold). */
    DIFF_INT(friendchat_saved);
    DIFF_INT(friendchat_saved_enabled);
    DIFF_INT(friendchat_saved_prefix37);
    DIFF_INT(friendchat_saved_enter);
    DIFF_INT(friendchat_saved_talk);
    DIFF_INT(friendchat_saved_kick);
    if( strcmp(a->friendchat_saved_channel, b->friendchat_saved_channel) != 0 )
        diff_note(diff, "friendchat channel: '%s' / '%s'", a->friendchat_saved_channel,
                  b->friendchat_saved_channel);

    /* [sailing]: all ints, written and read whole */
    DIFF_INT(sailing.shore_x);
    DIFF_INT(sailing.shore_z);
    DIFF_INT(sailing.shore_level);
    DIFF_INT(sailing.aboard_slot);
    DIFF_INT(sailing.deck_x);
    DIFF_INT(sailing.deck_z);
    for( int boat = 0; boat < 5; boat++ )
        if( memcmp(&a->sailing.boats[boat], &b->sailing.boats[boat], sizeof(a->sailing.boats[0])) !=
            0 )
            diff_note(diff, "sailing boat%d", boat + 1);

    /* [appearance] */
    DIFF_INT(gender);
    for( int i = 0; i < TORIRSSERVER_APPEARANCE_SLOTS; i++ )
        DIFF_INT(appearance_kit[i]);
    for( int i = 0; i < TORIRSSERVER_APPEARANCE_COLOURS; i++ )
        DIFF_INT(body_colour[i]);

    /* [stats] */
    for( int i = 0; i < TORIRSSERVER_STAT_COUNT; i++ )
    {
        DIFF_INT(stat_boosted[i]);
        DIFF_INT(stat_xp_tenths[i]);
        DIFF_INT(stat_level[i]);
    }

    /* [inv] [inv_var] [worn] [worn_var] [bank] [bank_var] */
    compare_items(diff, "inv", a->inv, TORIRSSERVER_INV_SLOTS, b->inv, TORIRSSERVER_INV_SLOTS);
    compare_items(diff, "worn", a->worn, TORIRSSERVER_WORN_SLOTS, b->worn,
                  TORIRSSERVER_WORN_SLOTS);
    compare_items(diff, "bank", a->bank.slots, a->bank.slots ? a->bank.size : 0, b->bank.slots,
                  b->bank.slots ? b->bank.size : 0);

    /* [container.<inv>] [container_var.<inv>] */
    for( int pass = 0; pass < 2; pass++ )
    {
        const struct ToriRSServerPlayer* from = pass == 0 ? a : b;
        const struct ToriRSServerPlayer* to = pass == 0 ? b : a;

        for( int i = 0; i < TORIRSSERVER_CONTAINER_MAX; i++ )
        {
            const struct ToriRSServerContainer* row = &from->containers[i];
            const struct ToriRSServerContainer* other;
            char what[64];

            if( !row->used || !row->owns_items || !row->items || row->slots <= 0 )
                continue;
            other = container_row(to, row->inv_id);
            snprintf(what, sizeof(what), "container %s",
                     ToriRSServer_SaveName(TORIRSSERVER_PACK_INV, (int)row->inv_id, name_buf,
                                           sizeof(name_buf)));
            if( !other )
            {
                if( !container_empty(row) )
                    diff_note(diff, "%s: only in the %s", what, pass == 0 ? "first" : "second");
                continue;
            }
            if( pass == 0 )
                compare_items(diff, what, row->items, row->slots, other->items, other->slots);
        }
    }

    /* [varps]: every slot, not only the saved ones -- a varp the load set and
     * the writer does not write is a value the next logout loses. */
    for( int slot = 0; slot < TORIRSSERVER_VARP_SLOTS; slot++ )
    {
        int varp = ToriRSServer_VarpAtSlot(slot);
        int32_t x;
        int32_t y;

        if( varp < 0 )
            continue;
        x = ToriRSServer_Varp(a, varp);
        y = ToriRSServer_Varp(b, varp);
        if( x != y )
            diff_note(diff, "varp %s: %d / %d",
                      ToriRSServer_SaveName(TORIRSSERVER_PACK_VARP, varp, name_buf,
                                            sizeof(name_buf)),
                      (int)x, (int)y);
    }

    /* [poh] [poh_rooms] [poh_decorations]: the scalars are the ints before
     * the room table */
    if( memcmp(&a->poh, &b->poh, offsetof(struct ToriRSServerPohState, rooms)) != 0 )
        diff_note(diff, "poh settings");
    DIFF_INT(poh.room_count);
    DIFF_INT(poh.decoration_count);
    for( int i = 0; i < a->poh.room_count && i < b->poh.room_count; i++ )
        if( memcmp(&a->poh.rooms[i], &b->poh.rooms[i], sizeof(a->poh.rooms[0])) != 0 )
            diff_note(diff, "poh room %d", i);
    for( int i = 0; i < a->poh.decoration_count && i < b->poh.decoration_count; i++ )
        if( memcmp(&a->poh.decorations[i], &b->poh.decorations[i], sizeof(a->poh.decorations[0])) !=
            0 )
            diff_note(diff, "poh decoration %d", i);

    /* [random] */
    DIFF_INT(random.engine);
    DIFF_INT(random.script);
    DIFF_INT(random.seeded);

    /* [kept.*] */
    kept_missing(diff, &a->save_kept, &b->save_kept, "is only in the first");
    kept_missing(diff, &b->save_kept, &a->save_kept, "is only in the second");
}

/* ------------------------------------------------------------------ */
/* One save                                                            */
/* ------------------------------------------------------------------ */

struct Totals
{
    int saves;
    int migrated;
    int current;
    int failed;
    int held_new;
    int held_already;
    int held_placed;
    int renames;
    int numbers;
    /* The failed saves, for the marker. */
    char failed_names[4096];
};

static void
failed_note(
    struct Totals* totals,
    const char* rel)
{
    size_t used = strlen(totals->failed_names);

    totals->failed++;
    if( used + strlen(rel) + 2 < sizeof(totals->failed_names) )
        snprintf(totals->failed_names + used, sizeof(totals->failed_names) - used, "%s%s",
                 used ? " " : "", rel);
}

/* Why a load cannot be trusted with the rewrite; NULL when it can. */
static const char*
load_refusal(
    int loaded,
    const struct ToriRSServerSaveLoadStats* stats,
    char* buf,
    size_t cap)
{
    if( !loaded )
        return "the loader read nothing (an empty file): a login starts a new character";
    if( stats->read_error )
    {
        snprintf(buf, cap,
                 "the reader stopped at byte %u (ini error %d): every line after it is not loaded",
                 stats->read_error ? stats->read_offset : 0u, stats->read_error);
        return buf;
    }
    if( stats->dropped )
    {
        snprintf(buf, cap, "%d line(s) the loader neither places nor holds", stats->dropped);
        return buf;
    }
    return NULL;
}

/* Keep `data` (the original) under MIGRATE_KEEP_DIR/<rel>, never over a
 * different copy kept already. 1 when it is kept. */
static int
keep_original(
    const char* rel,
    const uint8_t* data,
    long size)
{
    char path[1600];

    for( int n = 0; n < 100; n++ )
    {
        uint8_t* kept = NULL;
        long kept_size = 0;

        if( n == 0 )
            snprintf(path, sizeof(path), "%s/%s/%s", g_opt.dir, MIGRATE_KEEP_DIR, rel);
        else
            snprintf(path, sizeof(path), "%s/%s/%s.%d", g_opt.dir, MIGRATE_KEEP_DIR, rel, n);
        if( !is_file(path) )
            return write_durable(path, data, size);
        if( read_all(path, &kept, &kept_size) )
        {
            int same = same_bytes(kept, kept_size, data, size);

            ToriMem_Free(ToriMem_ServerPlayers(), kept);
            if( same )
                return 1;
        }
    }
    return 0;
}

static void
migrate_one(
    struct ToriRSServer* srv,
    const char* rel,
    struct Totals* totals)
{
    char path[1200];
    char first[1300];
    char second[1300];
    char reason_buf[256];
    const char* reason = NULL;
    uint8_t* data = NULL;
    uint8_t* text1 = NULL;
    uint8_t* text2 = NULL;
    long size = 0;
    long size1 = 0;
    long size2 = 0;
    struct SaveFacts facts;
    struct ToriRSServerPlayer* a = NULL;
    struct ToriRSServerPlayer* b = NULL;
    struct ToriRSServerSaveLoadStats stats;
    struct Diff diff = { rel, 0 };
    char account[64];
    int loaded = 0;
    int held_new = 0;

    totals->saves++;
    snprintf(path, sizeof(path), "%s/%s", g_opt.dir, rel);
    /* Named before the loader runs: an assert in it names the save. */
    fprintf(stderr, "migrate-saves: %s\n", rel);
    fflush(stderr);
    if( g_opt.mode == MIGRATE_RUN )
        snprintf(first, sizeof(first), "%s%s", path, MIGRATE_TEMP_SUFFIX);
    else
        snprintf(first, sizeof(first), "%s/round/%s", g_opt.scratch, rel);
    snprintf(second, sizeof(second), "%s/second/%s", g_opt.scratch, rel);

    if( !read_all(path, &data, &size) )
    {
        fprintf(stderr, "migrate-saves:   %s FAILED: cannot be read\n", rel);
        failed_note(totals, rel);
        return;
    }
    facts_read(&facts, data, size);
    /* The account the file says it is (what the login typed), else its name. */
    if( facts.name[0] )
        snprintf(account, sizeof(account), "%s", facts.name);
    else
    {
        const char* base = strrchr(rel, '/');

        snprintf(account, sizeof(account), "%.*s", (int)(strlen(base ? base + 1 : rel) - 4),
                 base ? base + 1 : rel);
    }

    /* 1. The original, as a login loads it. */
    ToriRSServer_SaveLoadStatsReset();
    a = player_load(srv, account, data, size, path, &loaded);
    assert(a);
    stats = ToriRSServer_SaveLoadStatsGet();
    reason = load_refusal(loaded, &stats, reason_buf, sizeof(reason_buf));
    if( !reason )
    {
        /* What this load held that the file did not already hold. */
        {
            struct ToriRSServerSaveKept normal = { 0 };

            kept_copy_based(&normal, &a->save_kept);
            for( int i = 0; i < normal.count; i++ )
            {
                struct ToriRSServerSaveKept one = { &normal.lines[i], 1, 1 };

                if( kept_missing(NULL, &one, &facts.kept, "") )
                {
                    held_new++;
                    fprintf(stderr, "migrate-saves:   %s held: [%s] %s = %s\n", rel,
                            normal.lines[i].section, normal.lines[i].key, normal.lines[i].value);
                }
            }
            totals->held_new += held_new;
            totals->held_already += normal.count - held_new;
            /* Lines the file held that this content placed. */
            totals->held_placed += kept_missing(NULL, &facts.kept, &normal, "");
            ToriRSServer_SaveKeptFree(&normal);
        }
        totals->renames += stats.renames;
        totals->numbers += stats.numeric;

        /* 2. Written as its logout would write it. */
        if( !player_write(a, first) || !read_all(first, &text1, &size1) )
            reason = "the writer could not write the new save";
    }

    /* 3. The new save, loaded again: it must load whole and as the original. */
    if( !reason )
    {
        ToriRSServer_SaveLoadStatsReset();
        b = player_load(srv, account, text1, size1, first, &loaded);
        assert(b);
        stats = ToriRSServer_SaveLoadStatsGet();
        if( load_refusal(loaded, &stats, reason_buf, sizeof(reason_buf)) )
            reason = "the new save does not load whole";
        else
        {
            compare_players(&diff, a, b);
            if( diff.count )
            {
                snprintf(reason_buf, sizeof(reason_buf),
                         "the new save loads as a different player (%d difference(s))", diff.count);
                reason = reason_buf;
            }
        }
    }

    /* 4. And written again: the same bytes, or the writer is not settled. */
    if( !reason )
    {
        if( !player_write(b, second) || !read_all(second, &text2, &size2) )
            reason = "the writer could not write the new save twice";
        else if( !same_bytes(text1, size1, text2, size2) )
            reason = "writing the new save again gives other bytes";
        remove_written(second);
    }

    player_free(srv, a);
    player_free(srv, b);

    if( reason )
    {
        fprintf(stderr, "migrate-saves:   %s FAILED, left as it was: %s\n", rel, reason);
        failed_note(totals, rel);
        remove_written(first);
    }
    else if( same_bytes(data, size, text1, size1) )
    {
        totals->current++;
        remove_written(first);
    }
    else if( g_opt.mode != MIGRATE_RUN )
    {
        fprintf(stderr, "migrate-saves:   %s would be rewritten (%ld -> %ld bytes)\n", rel, size,
                size1);
        totals->migrated++;
        remove_written(first);
    }
    else if( !keep_original(rel, data, size) || !new_save_ready(first, path) )
    {
        fprintf(stderr, "migrate-saves:   %s FAILED, left as it was: its original could not be kept "
                        "under %s/\n",
                rel, MIGRATE_KEEP_DIR);
        failed_note(totals, rel);
        remove_written(first);
    }
    else if( ToriRSServer_SaveReplace(first, path) != 0 )
    {
        fprintf(stderr, "migrate-saves:   %s FAILED, left as it was: cannot replace it (%s)\n", rel,
                strerror(errno));
        failed_note(totals, rel);
        remove_written(first);
    }
    else
    {
        fprintf(stderr, "migrate-saves:   %s rewritten (%ld -> %ld bytes)\n", rel, size, size1);
        totals->migrated++;
    }

    ToriRSServer_SaveKeptFree(&facts.kept);
    ToriMem_Free(ToriMem_ServerPlayers(), data);
    ToriMem_Free(ToriMem_ServerPlayers(), text1);
    ToriMem_Free(ToriMem_ServerPlayers(), text2);
}

/* --compare-saves: <dir>/<rel> and <other>/<rel>, each as a login loads it. */
static void
compare_one(
    struct ToriRSServer* srv,
    const char* rel,
    struct Totals* totals)
{
    char path_a[1200];
    char path_b[1200];
    uint8_t* data_a = NULL;
    uint8_t* data_b = NULL;
    long size_a = 0;
    long size_b = 0;
    struct SaveFacts facts;
    struct ToriRSServerPlayer* a;
    struct ToriRSServerPlayer* b;
    struct Diff diff = { rel, 0 };
    int loaded_a = 0;
    int loaded_b = 0;
    char account[64];

    totals->saves++;
    snprintf(path_a, sizeof(path_a), "%s/%s", g_opt.dir, rel);
    snprintf(path_b, sizeof(path_b), "%s/%s", g_opt.other, rel);
    fprintf(stderr, "migrate-saves: compare %s\n", rel);
    if( !read_all(path_a, &data_a, &size_a) || !read_all(path_b, &data_b, &size_b) )
    {
        fprintf(stderr, "migrate-saves:   %s FAILED: not in both directories\n", rel);
        failed_note(totals, rel);
        ToriMem_Free(ToriMem_ServerPlayers(), data_a);
        return;
    }
    facts_read(&facts, data_a, size_a);
    snprintf(account, sizeof(account), "%s", facts.name[0] ? facts.name : "player");
    ToriRSServer_SaveKeptFree(&facts.kept);
    a = player_load(srv, account, data_a, size_a, path_a, &loaded_a);
    b = player_load(srv, account, data_b, size_b, path_b, &loaded_b);
    assert(a);
    assert(b);
    if( loaded_a != loaded_b )
        diff_note(&diff, "loaded: %d / %d", loaded_a, loaded_b);
    compare_players(&diff, a, b);
    player_free(srv, a);
    player_free(srv, b);
    if( diff.count )
    {
        fprintf(stderr, "migrate-saves:   %s DIFFERS (%d)\n", rel, diff.count);
        failed_note(totals, rel);
    }
    else
        totals->current++;
    ToriMem_Free(ToriMem_ServerPlayers(), data_a);
    ToriMem_Free(ToriMem_ServerPlayers(), data_b);
}

static void
write_marker(
    const struct Totals* totals,
    const char* summary)
{
    char path[1200];
    char text[8192];
    char stamp[64];
    time_t now = time(NULL);

    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", localtime(&now));
    snprintf(path, sizeof(path), "%s/%s", g_opt.dir, MIGRATE_MARKER);
    snprintf(text, sizeof(text),
             "%s\n"
             "; Written by `torirsserver --migrate-saves` (torirs_server_savemigrate.c) on %s.\n"
             "; Every player save here was read through the loader and, when its round trip\n"
             "; held, rewritten by name; the originals are under %s/.\n"
             "; While the first line says the current format, a world's start skips the\n"
             "; migration. Delete this file, or run with --force, to run it again.\n"
             "; %s\n"
             "; left as they were (the loader still reads them): %s\n",
             MIGRATE_FORMAT, stamp, MIGRATE_KEEP_DIR, summary,
             totals->failed_names[0] ? totals->failed_names : "none");
    if( !write_durable(path, (const uint8_t*)text, (long)strlen(text)) )
        fprintf(stderr, "migrate-saves: cannot write %s; the next start migrates again\n", path);
}

int
ToriRSServer_SaveMigrateRun(
    struct ToriRSServer* srv,
    const struct ToriRSServerBootConfig* config)
{
    struct SaveList list;
    struct Totals totals;
    char summary[512];

    assert(srv);
    assert(config);
    memset(&totals, 0, sizeof(totals));
    if( !srv->scripts_ok )
        fprintf(stderr, "migrate-saves: no script pack loaded; saves load without it\n");
    ToriRSServer_WorldInit(srv, ToriRSServer_BootZone(config->home_x),
                           ToriRSServer_BootZone(config->home_z));
    list_saves(&list, g_opt.dir, g_opt.mode == MIGRATE_RUN);
    for( int i = 0; i < list.count; i++ )
    {
        if( g_opt.mode == MIGRATE_COMPARE )
            compare_one(srv, list.rel[i], &totals);
        else
            migrate_one(srv, list.rel[i], &totals);
    }
    if( g_opt.mode == MIGRATE_COMPARE )
        snprintf(summary, sizeof(summary),
                 "%d saves compared: %d load the same, %d differ; %d other entries skipped",
                 totals.saves, totals.current, totals.failed, list.skipped);
    else
        snprintf(summary, sizeof(summary),
                 "%d saves: %d %s, %d already in the name form, %d failed and left as they "
                 "were; held lines: %d new, %d already held, %d placed; %d renames applied, "
                 "%d numbers named; %d other entries skipped, %d interrupted-run temps %s",
                 totals.saves, totals.migrated,
                 g_opt.mode == MIGRATE_RUN ? "migrated" : "would be migrated", totals.current,
                 totals.failed, totals.held_new, totals.held_already, totals.held_placed,
                 totals.renames, totals.numbers, list.skipped, list.stale_temps,
                 g_opt.mode == MIGRATE_RUN ? "removed" : "seen");
    fprintf(stderr, "migrate-saves: %s%s\n", g_opt.mode == MIGRATE_DRY_RUN ? "DRY RUN: " : "",
            summary);
    if( g_opt.mode == MIGRATE_RUN )
    {
        /* A --force run over a directory already marked that rewrote nothing
         * leaves the marker too: a second run changes no byte. */
        if( totals.migrated > 0 || !marker_current(g_opt.dir) )
            write_marker(&totals, summary);
        if( totals.migrated )
            fprintf(stderr, "migrate-saves: the originals are kept in %s/%s/\n", g_opt.dir,
                    MIGRATE_KEEP_DIR);
    }
    ToriMem_Free(ToriMem_ServerPlayers(), list.rel);
    /* The scratch saves directory: whatever the boot and the writes left. */
    if( g_opt.keep_scratch )
        fprintf(stderr, "migrate-saves: scratch kept: %s\n", g_opt.scratch);
    else
        remove_tree(g_opt.scratch);
    return totals.failed ? 1 : 0;
}
