/*
 * Accounts: the session's player saves managed from the editor
 * (torirs_maped_accounts.h has the wire and the rules). Compiled into
 * torirs_maped.c after torirs_maped_live.c: it reads the jobs' player list
 * (who is online) and sends cheats on the control link.
 *
 * Three layers, bottom up:
 *   - pure pieces: the stat table, the save codec, the quest arms parser
 *     (exported, tested by accounts_test.c);
 *   - the registry and the per-session state: `<live>/accounts.ini`, the
 *     snapshots a `::checkpoint` writes, the login watch;
 *   - the request handlers and the service pass.
 */

#include "torirs_maped_accounts.h"
#include "torirs_maped_catalog.h"
#include "editor/editor_alloc.h"
#include "editor/editor_records.h"
#include "rscache_nameids.h"
#include "mem/torirs_mem.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define acct_mkdir(path) _mkdir(path)
#else
#define acct_mkdir(path) mkdir(path, 0755)
#endif

/* ---- the quest index ---------------------------------------------------------- */

/** The kind a var's name spells: `varp_cookquest` -> 1, `varbit_peng_quest`
 *  -> 2, anything else 0. The id is not in the name; the catalog has it. */

/* The world's id table of `ns` (pack/<world>/<ns>.pack: the active world's,
 * else the tree revision's). A tree that names no revision has none: `out` is
 * left empty, which no read opens. */
static void
acct_table_path(
    const char* content_dir,
    const char* ns,
    char* out,
    size_t out_size)
{
    out[0] = '\0';
    if( !RSCache_NameIdsTablePath(content_dir, Editor_AllocTableWorld(), ns, out, out_size) )
        out[0] = '\0';
}

static int
acct_var_kind(const char* token)
{
    if( strncmp(token, "varp_", 5) == 0 && token[5] )
        return 1;
    if( strncmp(token, "varbit_", 7) == 0 && token[7] )
        return 2;
    return 0;
}

/** Copy the identifier at `at` ([A-Za-z0-9_]) into `out`; the length. */
static size_t
acct_ident(
    const char* at,
    char* out,
    size_t out_size)
{
    size_t n = 0;
    while( at[n] && (isalnum((unsigned char)at[n]) || at[n] == '_') )
        n++;
    if( n + 1 > out_size )
        n = out_size - 1;
    memcpy(out, at, n);
    out[n] = '\0';
    return n;
}

int
ToriRSMapEd_AcctQuestArms(
    const char* text,
    size_t length,
    struct ToriRSMapEdAcctQuest* out,
    int max)
{
    size_t at = 0;
    int count = 0;
    struct ToriRSMapEdAcctQuest* current = NULL;
    int need_test = 0;

    assert(text || length == 0);
    assert(out || max == 0);
    while( at < length )
    {
        size_t end = at;
        const char* line;
        const char* arm;
        while( end < length && text[end] != '\n' )
            end++;
        line = text + at;
        {
            char buf[512];
            size_t n = end - at;
            if( n >= sizeof(buf) )
                n = sizeof(buf) - 1;
            memcpy(buf, line, n);
            buf[n] = '\0';
            arm = strstr(buf, "if ($row = ");
            if( arm )
            {
                if( count < max )
                {
                    current = &out[count++];
                    memset(current, 0, sizeof(*current));
                    acct_ident(arm + 11, current->dbrow, sizeof(current->dbrow));
                    current->complete_value = -1;
                    need_test = 1;
                }
                else
                    current = NULL;
            }
            else if( current && need_test )
            {
                const char* caret = strchr(buf, '^');
                const char* percent = strchr(buf, '%');
                if( caret && (strstr(buf, ">=") || strstr(buf, "= ^")) && strstr(buf, "if (") )
                {
                    acct_ident(caret + 1, current->constant, sizeof(current->constant));
                    if( percent )
                    {
                        acct_ident(percent + 1, current->var, sizeof(current->var));
                        current->var_kind = acct_var_kind(current->var);
                        current->var_id = -1;
                        if( !current->var_kind )
                            current->var[0] = '\0';
                    }
                    need_test = 0;
                }
            }
        }
        at = end + 1;
    }
    return count;
}

int
ToriRSMapEd_AcctQuestRows(
    const char* text,
    size_t length,
    struct ToriRSMapEdAcctQuest* out,
    int max)
{
    size_t at = 0;
    int count = 0;
    char block[64] = "";
    int in_quest = 0;
    char display[64] = "";

    assert(text || length == 0);
    assert(out || max == 0);
    while( at <= length )
    {
        size_t end = at;
        char buf[512];
        size_t n;
        while( end < length && text[end] != '\n' )
            end++;
        n = end - at;
        if( n >= sizeof(buf) )
            n = sizeof(buf) - 1;
        memcpy(buf, text + at, n);
        buf[n] = '\0';
        if( n > 0 && buf[n - 1] == '\r' )
            buf[--n] = '\0';
        if( buf[0] == '[' || end >= length )
        {
            if( in_quest && block[0] && count < max )
            {
                struct ToriRSMapEdAcctQuest* row = &out[count++];
                memset(row, 0, sizeof(*row));
                snprintf(row->dbrow, sizeof(row->dbrow), "%s", block);
                snprintf(row->display, sizeof(row->display), "%s", display[0] ? display : block);
                row->complete_value = -1;
            }
            in_quest = 0;
            display[0] = '\0';
            block[0] = '\0';
            if( buf[0] == '[' )
            {
                char* close = strchr(buf, ']');
                if( close )
                {
                    *close = '\0';
                    snprintf(block, sizeof(block), "%s", buf + 1);
                }
            }
        }
        else if( strcmp(buf, "table=quest") == 0 )
            in_quest = 1;
        else if( strncmp(buf, "data=displayname,", 17) == 0 )
            snprintf(display, sizeof(display), "%s", buf + 17);
        if( end >= length )
            break;
        at = end + 1;
    }
    return count;
}

int
ToriRSMapEd_AcctConstantFind(
    const char* text,
    size_t length,
    const char* name,
    int* out_value)
{
    size_t at = 0;
    size_t const name_len = strlen(name);

    assert(text || length == 0);
    assert(name);
    assert(out_value);
    while( at < length )
    {
        size_t end = at;
        const char* line = text + at;
        while( end < length && text[end] != '\n' )
            end++;
        if( end - at > name_len + 1 && line[0] == '^' && strncmp(line + 1, name, name_len) == 0
            && !(isalnum((unsigned char)line[1 + name_len]) || line[1 + name_len] == '_') )
        {
            const char* eq = memchr(line, '=', end - at);
            if( eq )
            {
                char* stop = NULL;
                long value = strtol(eq + 1, &stop, 10);
                if( stop && stop != eq + 1 )
                {
                    *out_value = (int)value;
                    return 1;
                }
            }
        }
        at = end + 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* The per-server state                                                */
/* ------------------------------------------------------------------ */

#define ACCT_PATH_MAX (TORIRSMAPED_SETUP_PATH_MAX + 256)
#define ACCT_SNAPSHOTS_MAX 32
#define ACCT_SEEN_MAX 32
#define ACCT_QUESTS_MAX 320
#define ACCT_NAMES_MAX 128
/** Seconds after a login before its queued cheats go: the server's login
 *  settles its scene first. */
#define ACCT_FLUSH_DELAY_S 3
/** Seconds a `::checkpoint` may take to land before the view falls back. */
#define ACCT_REFRESH_TIMEOUT_S 4
/** The first checkpoint leg this module uses (the quest harness counts from 1). */
#define ACCT_LEG_BASE 90001

/** One inv record. */
struct acct_inv
{
    int id;
    char name[64];
    /** Its `size=`, 0 when it states none. */
    int size;
};

/** One account's server checkpoint, asked for by `refresh`. */
struct acct_snapshot
{
    char file[64];
    int leg;
    /** A checkpoint is out; `sent` says since when. */
    int pending;
    time_t sent;
    /** The checkpoint file holds a snapshot the view may show. */
    int have;
};

/** One player the attached server lists, and since when this module saw it. */
struct acct_seen
{
    char account[64];
    uint32_t slot;
    uint32_t generation;
    time_t since;
    int flushed;
};

struct acct_state
{
    struct ToriRSMapEd* maped;
    int registry_loaded;
    char registry_path[ACCT_PATH_MAX];
    struct ToriRSMapEdAcctSave registry;
    struct acct_snapshot snapshots[ACCT_SNAPSHOTS_MAX];
    int snapshot_count;
    struct acct_seen seen[ACCT_SEEN_MAX];
    int seen_count;
    /** The quest index, built on the first request that needs it. */
    int quests_loaded;
    struct ToriRSMapEdAcctQuest quests[ACCT_QUESTS_MAX];
    int quest_count;
    /** The inv records (the files inv.packsources names): every inv's id,
     *  name and size, read on the first request that needs it
     *  (acct_invs_load). */
    int invs_loaded;
    struct acct_inv* invs;
    int inv_count;
    /** player/osrs243/appearance.enum's default kit per wear position. */
    int kits_loaded;
    int default_kit[TORIRSMAPED_ACCT_LOOK_SLOTS];
};

static struct acct_state* g_acct_states[4];

static struct acct_state*
acct_state_for(struct ToriRSMapEd* maped)
{
    struct acct_state* state;

    assert(maped);
    for( int i = 0; i < 4; i++ )
        if( g_acct_states[i] && g_acct_states[i]->maped == maped )
            return g_acct_states[i];
    state = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*state));
    assert(state);
    state->maped = maped;
    ToriRSMapEd_AcctSaveInit(&state->registry);
    for( int i = 0; i < 4; i++ )
        if( !g_acct_states[i] )
        {
            g_acct_states[i] = state;
            return state;
        }
    /* Four servers in one process is the embed test's ceiling. */
    assert(!"more accounts states than servers");
    return state;
}

/** The server closed: drop its state (ToriRSMapEd_Close). */
static void
acct_state_drop(struct ToriRSMapEd* maped)
{
    for( int i = 0; i < 4; i++ )
        if( g_acct_states[i] && g_acct_states[i]->maped == maped )
        {
            ToriRSMapEd_AcctSaveFree(&g_acct_states[i]->registry);
            ToriMem_Free(ToriMem_Editor(), g_acct_states[i]->invs);
            ToriMem_Free(ToriMem_Editor(), g_acct_states[i]);
            g_acct_states[i] = NULL;
        }
}

/** The session's live dir, resolved; 0 when no session is bound. */
static int
acct_live_dir(
    struct ToriRSMapEd* maped,
    char* out,
    size_t out_size)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    assert(jobs);
    if( !jobs->have_setup || !jobs->setup.live_dir[0] )
    {
        out[0] = '\0';
        return 0;
    }
    build_resolve(jobs->setup.live_dir, out, out_size);
    return 1;
}

static void
acct_mkdirs(const char* path)
{
    char buf[ACCT_PATH_MAX];
    size_t used = 0;

    for( const char* scan = path; *scan && used + 1 < sizeof(buf); scan++ )
    {
        if( *scan == '/' && used > 0 )
        {
            buf[used] = '\0';
            (void)acct_mkdir(buf);
        }
        buf[used++] = *scan;
    }
    buf[used] = '\0';
    if( used > 0 )
        (void)acct_mkdir(buf);
}

static void
acct_save_path(
    const char* live,
    const char* file,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "%s/saves/%s.ini", live, file);
}

static void
acct_record_path(
    const char* live,
    const char* file,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "%s/saves/accounts/%s.ini", live, file);
}

/* ---- the registry ------------------------------------------------------------- */

static void
acct_registry_load(
    struct acct_state* state,
    const char* live)
{
    snprintf(state->registry_path, sizeof(state->registry_path), "%s/accounts.ini", live);
    if( !ToriRSMapEd_AcctSaveLoad(&state->registry, state->registry_path) )
    {
        static const char header[] =
            "; ToriRSMapEd accounts (torirs_maped_accounts.h): the session's play account,\n"
            "; the passwords of accounts made in the editor, and the cheats queued for\n"
            "; accounts that were offline when they were asked (flushed at their login).\n";
        ToriRSMapEd_AcctSaveParse(&state->registry, header, sizeof(header) - 1);
    }
    /* Until sessions replaced lanes (2026-12-13) the play account's section
     * was [lane]: a file from then is read as [session], and the next write
     * keeps only [session]. */
    (void)ToriRSMapEd_AcctSaveRenameSection(&state->registry, "lane", "session");
    state->registry_loaded = 1;
}

static int
acct_registry_write(struct acct_state* state)
{
    char dir[ACCT_PATH_MAX];
    char* slash;

    snprintf(dir, sizeof(dir), "%s", state->registry_path);
    slash = strrchr(dir, '/');
    if( slash )
    {
        *slash = '\0';
        acct_mkdirs(dir);
    }
    if( !ToriRSMapEd_AcctSaveWrite(&state->registry, state->registry_path) )
    {
        TORIRS_LOG("torirsmaped: accounts: cannot write %s: %s\n", state->registry_path, strerror(errno));
        return 0;
    }
    return 1;
}

/** The password the editor knows for `file`: made here, or the session's
 *  default play account's. */
static int
acct_password_for(
    struct acct_state* state,
    const char* file,
    char* out,
    size_t out_size)
{
    struct ToriRSMapEdJobs* jobs = state->maped->jobs;
    struct ToriRSMapEdSessionSetup plain;
    char user[16];
    char pass[24];

    if( ToriRSMapEd_AcctSaveGet(&state->registry, "passwords", file, out, out_size) && out[0] )
        return 1;
    if( !jobs->have_setup )
        return 0;
    plain = jobs->setup;
    plain.play_user[0] = '\0';
    plain.play_pass[0] = '\0';
    ToriRSMapEd_SetupPlayAccount(&plain, user, sizeof(user), pass, sizeof(pass));
    if( live_name_equal(user, file) )
    {
        snprintf(out, out_size, "%s", pass);
        return 1;
    }
    return 0;
}

/** The queued cheat lines of `file`, in order. */
static int
acct_queue_count(
    struct acct_state* state,
    const char* file)
{
    char key[128];
    char value[512];
    int count = 0;
    size_t const file_len = strlen(file);

    for( int i = 0; ToriRSMapEd_AcctSaveNth(&state->registry, "queue", i, key, sizeof(key), value, sizeof(value)); i++ )
        if( strncmp(key, file, file_len) == 0 && key[file_len] == '.' )
            count++;
    return count;
}

static int
acct_queue_nth(
    struct acct_state* state,
    const char* file,
    int index,
    char* out_key,
    size_t key_size,
    char* out_line,
    size_t line_size)
{
    size_t const file_len = strlen(file);

    for( int i = 0; ToriRSMapEd_AcctSaveNth(&state->registry, "queue", i, out_key, key_size, out_line, line_size); i++ )
        if( strncmp(out_key, file, file_len) == 0 && out_key[file_len] == '.' && index-- == 0 )
            return 1;
    return 0;
}

static int
acct_queue_add(
    struct acct_state* state,
    const char* file,
    const char* line)
{
    char key[128];
    char value[512];
    int next = 0;
    size_t const file_len = strlen(file);

    if( acct_queue_count(state, file) >= TORIRSMAPED_ACCT_QUEUE_MAX )
        return 0;
    for( int i = 0; ToriRSMapEd_AcctSaveNth(&state->registry, "queue", i, key, sizeof(key), value, sizeof(value)); i++ )
        if( strncmp(key, file, file_len) == 0 && key[file_len] == '.' )
        {
            int n = atoi(key + file_len + 1);
            if( n >= next )
                next = n + 1;
        }
    snprintf(key, sizeof(key), "%s.%d", file, next);
    ToriRSMapEd_AcctSaveSet(&state->registry, "queue", key, line);
    return 1;
}

static void
acct_queue_clear(
    struct acct_state* state,
    const char* file)
{
    char key[128];
    char line[512];

    while( acct_queue_nth(state, file, 0, key, sizeof(key), line, sizeof(line)) )
        ToriRSMapEd_AcctSaveRemove(&state->registry, "queue", key);
}

/* ---- who is online -------------------------------------------------------------- */

static const struct ToriRSMapEdJobsPlayer*
acct_online_row(
    struct ToriRSMapEd* maped,
    const char* file)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    if( jobs->live_state != TORIRSMAPED_LIVE_ATTACHED || !jobs->players_known )
        return NULL;
    for( int i = 0; i < jobs->player_row_count; i++ )
    {
        const struct ToriRSMapEdJobsPlayer* row = &jobs->player_rows[i];
        if( live_name_equal(row->account, file) || live_name_equal(row->display, file) )
            return row;
    }
    return NULL;
}

/** The session's play account as a save file name. */
static void
acct_play_file(
    struct ToriRSMapEd* maped,
    char* out,
    size_t out_size)
{
    char user[16];
    char pass[24];

    jobs_play_account(maped->jobs, user, sizeof(user), pass, sizeof(pass));
    ToriRSMapEd_AcctFileName(user, out, out_size);
}

/* ---- snapshots ---------------------------------------------------------------- */

static struct acct_snapshot*
acct_snapshot_for(
    struct acct_state* state,
    const char* file,
    int make)
{
    for( int i = 0; i < state->snapshot_count; i++ )
        if( strcmp(state->snapshots[i].file, file) == 0 )
            return &state->snapshots[i];
    if( !make )
        return NULL;
    if( state->snapshot_count == ACCT_SNAPSHOTS_MAX )
    {
        /* The oldest slot is reused; its checkpoint file is left behind. */
        memmove(&state->snapshots[0], &state->snapshots[1], (size_t)(ACCT_SNAPSHOTS_MAX - 1) * sizeof(state->snapshots[0]));
        state->snapshot_count--;
    }
    {
        struct acct_snapshot* snap = &state->snapshots[state->snapshot_count++];
        int leg = ACCT_LEG_BASE;
        int taken;
        do
        {
            taken = 0;
            for( int i = 0; i < state->snapshot_count - 1; i++ )
                if( state->snapshots[i].leg == leg )
                    taken = 1;
            if( taken )
                leg++;
        } while( taken );
        memset(snap, 0, sizeof(*snap));
        snprintf(snap->file, sizeof(snap->file), "%s", file);
        snap->leg = leg;
        return snap;
    }
}

static void
acct_snapshot_path(
    const char* live,
    const struct acct_snapshot* snap,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "%s/saves/checkpoints/%d.ini", live, snap->leg);
}

/** Ask the attached server for `file`'s checkpoint; 1 when sent. */
static int
acct_refresh_request(
    struct acct_state* state,
    const char* live,
    const char* file,
    const struct ToriRSMapEdJobsPlayer* row)
{
    struct acct_snapshot* snap = acct_snapshot_for(state, file, 1);
    struct ToriRSMapEdBuf payload;
    char path[ACCT_PATH_MAX];
    char line[64];

    assert(row);
    acct_snapshot_path(live, snap, path, sizeof(path));
    (void)unlink(path);
    snap->have = 0;
    memset(&payload, 0, sizeof(payload));
    snprintf(line, sizeof(line), "checkpoint %d", snap->leg);
    ToriRSMapEd_PutString(&payload, row->account);
    ToriRSMapEd_PutString(&payload, line);
    if( !live_send(state->maped, TORIRSMAPED_CTL_CHEAT, &payload) )
    {
        ToriRSMapEd_BufFree(&payload);
        return 0;
    }
    ToriRSMapEd_BufFree(&payload);
    snap->pending = 1;
    snap->sent = time(NULL);
    return 1;
}

/* ---- the catalog's names ----------------------------------------------------------- */

/** The catalog's record of `kind` named or numbered `text` (exact), or -1. */
static int
acct_catalog_find(
    struct ToriRSMapEd* maped,
    uint32_t kind,
    const char* text,
    struct ToriRSMapEdCatalogEntry* out_entry)
{
    int records[8];
    int total;

    if( !maped->catalog || !ToriRSMapEdCatalog_Built(maped->catalog) )
        return -1;
    total = ToriRSMapEdCatalog_Query(maped->catalog, kind, text, TORIRSMAPED_CATALOG_EXACT, records, 8);
    for( int i = 0; i < total && i < 8; i++ )
    {
        struct ToriRSMapEdCatalogEntry entry;
        char* end = NULL;
        long numeric = strtol(text, &end, 10);
        int const by_id = end && end != text && *end == '\0';
        ToriRSMapEdCatalog_Entry(maped->catalog, records[i], &entry);
        if( entry.kind != kind )
            continue;
        if( by_id ? entry.id == (int32_t)numeric : (strcmp(entry.name, text) == 0 || strcmp(entry.display, text) == 0) )
        {
            *out_entry = entry;
            return records[i];
        }
    }
    return -1;
}

/** The pack name of var `id` of `kind` ("" when the catalog has none yet). */
static void
acct_var_name(
    struct ToriRSMapEd* maped,
    int kind,
    int id,
    char* out,
    size_t out_size)
{
    struct ToriRSMapEdCatalogEntry entry;
    char text[16];

    out[0] = '\0';
    snprintf(text, sizeof(text), "%d", id);
    if( acct_catalog_find(maped, kind == 2 ? TORIRSMAPED_CATALOG_VARBIT : TORIRSMAPED_CATALOG_VARP, text, &entry) >= 0 )
        snprintf(out, out_size, "%s", entry.name);
}

/*
 * A save names its objs, invs and varps (torirs_server_save.h, "Records are
 * saved by NAME"); a save written before that holds their ids, which the
 * server still reads. These turn a save's TOKEN into the id the panel shows
 * and an id into the token a write puts down, through the catalog (the
 * compacks and pack/<rev>/<ns>.pack both). Before the catalog is built a name
 * resolves to -1, and a write waits: it is refused with "try again when it is
 * built" (acct_edit_unnamed), never written as the number.
 *
 * A token matches only a record's name exactly as its table spells it, as the
 * server's load does (ToriRSServer_SaveId; docs/PACK_REVCONFIG.md, "Names,
 * not ids, on disk"): not its display name, and not a var's name with its
 * `varp_` kind dropped. A token spelled otherwise is a name the content
 * does not have, which the server keeps under [kept.<section>].
 */
static int
acct_token_id(
    struct ToriRSMapEd* maped,
    uint32_t kind,
    const char* token)
{
    struct ToriRSMapEdCatalogEntry entry;
    char* end = NULL;
    long numeric;

    assert(token);
    numeric = strtol(token, &end, 10);
    if( end && end != token && *end == '\0' )
        return numeric >= 0 ? (int)numeric : -1;
    if( !maped->catalog || !ToriRSMapEdCatalog_Built(maped->catalog) )
        return -1;
    {
        int records[8];
        int total = ToriRSMapEdCatalog_Query(maped->catalog, kind, token, TORIRSMAPED_CATALOG_EXACT, records, 8);
        for( int i = 0; i < total && i < 8; i++ )
        {
            ToriRSMapEdCatalog_Entry(maped->catalog, records[i], &entry);
            if( entry.kind == kind && strcmp(entry.name, token) == 0 )
                return (int)entry.id;
        }
    }
    return -1;
}

/** `id` as a save writes it: its catalog name, always (a save names its
 *  records: never the number). 0 (out "") when the catalog has no name for
 *  it, or is not built yet: the write is refused or waits (acct_names_ready). */
static int
acct_token_name(
    struct ToriRSMapEd* maped,
    uint32_t kind,
    int id,
    char* out,
    size_t out_size)
{
    struct ToriRSMapEdCatalogEntry entry;
    char text[16];

    out[0] = '\0';
    snprintf(text, sizeof(text), "%d", id);
    if( acct_catalog_find(maped, kind, text, &entry) < 0 || !entry.name[0] )
        return 0;
    snprintf(out, out_size, "%s", entry.name);
    return 1;
}

/** Whether a write can name what it writes: the catalog is built. A write
 *  asked before that waits (BUSY), never writes a number. */
static int
acct_names_ready(struct ToriRSMapEd* maped)
{
    return maped->catalog && ToriRSMapEdCatalog_Built(maped->catalog);
}

/** The key of `[section]` (a varps line, a container header's tail) whose
 *  token resolves to `id`, into `out`: the line the save already has, in
 *  whichever form it says it, else the name a new line gets. 0 (out "")
 *  when there is neither. */
static int
acct_token_key(
    struct ToriRSMapEd* maped,
    uint32_t kind,
    const struct ToriRSMapEdAcctSave* save,
    const char* section,
    int id,
    char* out,
    size_t out_size)
{
    char k[128];
    char v[512];

    for( int i = 0; ToriRSMapEd_AcctSaveNth(save, section, i, k, sizeof(k), v, sizeof(v)); i++ )
    {
        if( acct_token_id(maped, kind, k) == id )
        {
            snprintf(out, out_size, "%s", k);
            return 1;
        }
    }
    return acct_token_name(maped, kind, id, out, out_size);
}

/** An item line's value, `<obj> <count>`, as the obj's id and the count;
 *  0 when it is not one, or names an obj the catalog does not know. */
static int
acct_item_line(
    struct ToriRSMapEd* maped,
    const char* value,
    int* out_obj,
    int* out_count)
{
    char token[128];

    if( sscanf(value, "%127s %d", token, out_count) != 2 || *out_count <= 0 )
        return 0;
    *out_obj = acct_token_id(maped, TORIRSMAPED_CATALOG_OBJ, token);
    return *out_obj >= 0;
}

/** `<obj> <count>` as a save writes it, the obj by name. 0 (out "") when
 *  the obj has no name to write. */
static int
acct_item_text(
    struct ToriRSMapEd* maped,
    int obj,
    int count,
    char* out,
    size_t out_size)
{
    char name[128];

    out[0] = '\0';
    if( !acct_token_name(maped, TORIRSMAPED_CATALOG_OBJ, obj, name, sizeof(name)) )
        return 0;
    snprintf(out, out_size, "%s %d", name, count);
    return 1;
}

/** A varbit's base varp and bit range from the catalog; 0 when unknown. */
static int
acct_varbit_def(
    struct ToriRSMapEd* maped,
    int id,
    int* out_varp,
    int* out_start,
    int* out_end)
{
    struct ToriRSMapEdCatalogEntry entry;
    char text[16];
    char field[96];
    int record;

    snprintf(text, sizeof(text), "%d", id);
    record = acct_catalog_find(maped, TORIRSMAPED_CATALOG_VARBIT, text, &entry);
    if( record < 0 )
        return 0;
    if( !ToriRSMapEdCatalog_Field(maped->catalog, record, "basevar", field, sizeof(field)) )
        return 0;
    {
        struct ToriRSMapEdCatalogEntry base;
        int varp;
        if( acct_var_kind(field) == 1 && acct_catalog_find(maped, TORIRSMAPED_CATALOG_VARP, field, &base) >= 0 )
            varp = base.id;
        else
        {
            /* A bare id. */
            char* end = NULL;
            long numeric = strtol(field, &end, 10);
            if( !end || end == field )
                return 0;
            varp = (int)numeric;
        }
        *out_varp = varp;
    }
    if( !ToriRSMapEdCatalog_Field(maped->catalog, record, "startbit", field, sizeof(field)) )
        return 0;
    *out_start = atoi(field);
    if( !ToriRSMapEdCatalog_Field(maped->catalog, record, "endbit", field, sizeof(field)) )
        return 0;
    *out_end = atoi(field);
    return *out_start >= 0 && *out_end >= *out_start && *out_end < 32;
}

/** `name` as (kind 1 varp / 2 varbit, id): a decimal id with `kind_hint`,
 *  else the catalog's exact varbit, then varp. */
static int
acct_var_find(
    struct ToriRSMapEd* maped,
    int kind_hint,
    const char* name,
    int* out_kind,
    int* out_id)
{
    struct ToriRSMapEdCatalogEntry entry;
    char* end = NULL;
    long numeric = strtol(name, &end, 10);

    if( end && end != name && *end == '\0' && kind_hint )
    {
        *out_kind = kind_hint;
        *out_id = (int)numeric;
        return 1;
    }
    if( kind_hint != 1 && acct_catalog_find(maped, TORIRSMAPED_CATALOG_VARBIT, name, &entry) >= 0 )
    {
        *out_kind = 2;
        *out_id = entry.id;
        return 1;
    }
    if( kind_hint != 2 && acct_catalog_find(maped, TORIRSMAPED_CATALOG_VARP, name, &entry) >= 0 )
    {
        *out_kind = 1;
        *out_id = entry.id;
        return 1;
    }
    return 0;
}

/** The worn slot's name, as wornitems.if lays it out (-1 unknown). */
static const char*
acct_worn_slot_name(int slot)
{
    static const char* const names[TORIRSMAPED_ACCT_WORN_SLOTS] = {
        "head", "cape", "neck", "weapon", "body", "shield", "slot 6", "legs", "slot 8", "hands", "feet", "slot 11", "ring", "ammo"
    };
    if( slot < 0 || slot >= TORIRSMAPED_ACCT_WORN_SLOTS )
        return "slot";
    return names[slot];
}

/** The catalog's record of obj `id`, or -1 (none, or not built yet). */
static int
acct_obj_record(
    struct ToriRSMapEd* maped,
    int id,
    char* out_name,
    size_t name_size)
{
    struct ToriRSMapEdCatalogEntry entry;
    char text[16];
    int record;

    out_name[0] = '\0';
    snprintf(text, sizeof(text), "%d", id);
    record = acct_catalog_find(maped, TORIRSMAPED_CATALOG_OBJ, text, &entry);
    if( record >= 0 )
        snprintf(out_name, name_size, "%s", entry.name);
    return record;
}

/** The obj's primary wear position (its `wearpos` summary field), -1 when
 *  it has none ("default", absent, or no record). */
static int
acct_obj_wearpos(
    struct ToriRSMapEd* maped,
    int record)
{
    char text[32];
    char* end = NULL;
    long value;

    if( record < 0 || !maped->catalog || !ToriRSMapEdCatalog_Field(maped->catalog, record, "wearpos", text, sizeof(text)) )
        return -1;
    value = strtol(text, &end, 10);
    if( !end || end == text || *end != '\0' || value < 0 || value >= TORIRSMAPED_ACCT_WORN_SLOTS )
        return -1;
    return (int)value;
}

/** `<obj> [count]`: the obj text is everything but a trailing whole number,
 *  so a display name with spaces ("Bronze med helm", "Bronze med helm 1")
 *  reaches the resolver whole. 0 for an empty value. */
static int
acct_item_value(
    const char* value,
    char* obj_text,
    size_t obj_size,
    int* out_count)
{
    const char* end = value + strlen(value);
    const char* last;
    char* stop = NULL;
    long count;

    while( *value == ' ' )
        value++;
    while( end > value && end[-1] == ' ' )
        end--;
    if( end == value )
        return 0;
    *out_count = 1;
    last = end;
    while( last > value && last[-1] != ' ' )
        last--;
    count = strtol(last, &stop, 10);
    if( last > value && stop == end && count >= 0 )
    {
        if( count >= 1 )
            *out_count = (int)count;
        end = last;
        while( end > value && end[-1] == ' ' )
            end--;
    }
    snprintf(obj_text, obj_size, "%.*s", (int)(end - value), value);
    return 1;
}

enum acct_obj_found
{
    ACCT_OBJ_NONE = 0,
    ACCT_OBJ_OK = 1,
    /** A display name several objs share: `why` lists them. */
    ACCT_OBJ_AMBIGUOUS = 2,
};

/**
 * An obj by `#<id>` (an id and nothing else), by a bare number (an id), by
 * its exact pack name, or by a display name exactly one obj carries. The
 * catalog fills the name and the record when it knows the obj (-1 otherwise:
 * an id works before the index is built). Several objs sharing a display
 * name is ACCT_OBJ_AMBIGUOUS with the candidates in `why` -- the panel and
 * the ctl must say which, by pack name or #id.
 */
static enum acct_obj_found
acct_obj_find(
    struct ToriRSMapEd* maped,
    const char* text,
    int* out_id,
    char* out_name,
    size_t name_size,
    int* out_record,
    char* why,
    size_t why_size)
{
    int records[16];
    int total;
    int display_hits = 0;
    int display_id = -1;
    int display_record = -1;
    char display_name[96] = "";
    char* end = NULL;
    const char* digits = text[0] == '#' ? text + 1 : text;
    long numeric = strtol(digits, &end, 10);

    out_name[0] = '\0';
    *out_record = -1;
    why[0] = '\0';
    if( end && end != digits && *end == '\0' && numeric >= 0 )
    {
        *out_id = (int)numeric;
        *out_record = acct_obj_record(maped, (int)numeric, out_name, name_size);
        return ACCT_OBJ_OK;
    }
    if( text[0] == '#' )
        return ACCT_OBJ_NONE;
    if( !maped->catalog || !ToriRSMapEdCatalog_Built(maped->catalog) )
        return ACCT_OBJ_NONE;
    total = ToriRSMapEdCatalog_Query(maped->catalog, TORIRSMAPED_CATALOG_OBJ, text, TORIRSMAPED_CATALOG_EXACT, records, 16);
    for( int i = 0; i < total && i < 16; i++ )
    {
        struct ToriRSMapEdCatalogEntry entry;
        ToriRSMapEdCatalog_Entry(maped->catalog, records[i], &entry);
        if( entry.kind != TORIRSMAPED_CATALOG_OBJ || entry.id < 0 )
            continue;
        if( strcasecmp(entry.name, text) == 0 )
        {
            *out_id = entry.id;
            *out_record = records[i];
            snprintf(out_name, name_size, "%s", entry.name);
            return ACCT_OBJ_OK;
        }
        if( strcasecmp(entry.display, text) == 0 )
        {
            size_t at = strlen(why);
            if( display_hits == 0 )
            {
                display_id = entry.id;
                display_record = records[i];
                snprintf(display_name, sizeof(display_name), "%s", entry.name);
            }
            display_hits++;
            snprintf(why + at, why_size > at ? why_size - at : 0, "%s%s (%d)", at ? ", " : "", entry.name, (int)entry.id);
        }
    }
    if( display_hits == 1 )
    {
        *out_id = display_id;
        *out_record = display_record;
        snprintf(out_name, name_size, "%s", display_name);
        why[0] = '\0';
        return ACCT_OBJ_OK;
    }
    if( display_hits > 1 )
    {
        char list[512];
        snprintf(list, sizeof(list), "%s", why);
        snprintf(why, why_size, "'%s' names %d objs: %s; use the pack name or #<id>", text, display_hits, list);
        return ACCT_OBJ_AMBIGUOUS;
    }
    return ACCT_OBJ_NONE;
}

/* ---- the quest index -------------------------------------------------------------- */

/** Every file of the world's script list (pack/<label>/script.packsources,
 *  the revconfig the record lists are read for: the open pack revconfig's
 *  label, else the tree's revision, as editor_records.h reads them) whose
 *  name ends `suffix`, each handed to `visit` as a path from the filesystem
 *  root, in list order. The list names every script and constant file the
 *  world compiles; no folder is walked. */
static void
acct_script_list(
    const char* content_dir,
    const char* suffix,
    void (*visit)(void* user, const char* path),
    void* user)
{
    size_t const suffix_length = strlen(suffix);
    char world[128];
    char path[ACCT_PATH_MAX];
    size_t length = 0;
    char* text;

    if( Editor_AllocPackRevconfig()[0] )
        snprintf(world, sizeof(world), "%s", Editor_AllocPackRevconfigLabel());
    else if( !RSCache_TreeRev(content_dir, world, sizeof(world)) )
        return;
    snprintf(path, sizeof(path), "%s/pack/%s/script.packsources", content_dir, world);
    text = acct_read_file(path, &length);
    if( !text )
        return;
    for( char* line = text; line && *line; )
    {
        char* next = strchr(line, '\n');
        size_t n;

        if( next )
            *next++ = '\0';
        while( *line == ' ' || *line == '\t' )
            line++;
        n = strlen(line);
        while( n > 0 && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t') )
            line[--n] = '\0';
        if( n > suffix_length && line[0] != ';' && line[0] != '#' && !(line[0] == '/' && line[1] == '/')
            && strcmp(line + n - suffix_length, suffix) == 0 )
        {
            snprintf(path, sizeof(path), "%s/%s", content_dir, line);
            visit(user, path);
        }
        line = next;
    }
    ToriMem_Free(ToriMem_Editor(), text);
}

/** acct_script_list's visitor for the quest cheat: the first listed
 *  quest_cheat.rs2 read into the `char**` it is given. */
static void
acct_cheat_visit(
    void* user,
    const char* path)
{
    char** text = user;
    size_t length;

    if( !*text )
        *text = acct_read_file(path, &length);
}

static void
acct_constants_visit(
    void* user,
    const char* path)
{
    struct acct_state* state = user;
    size_t length;
    char* text = acct_read_file(path, &length);

    if( !text )
        return;
    for( int i = 0; i < state->quest_count; i++ )
    {
        struct ToriRSMapEdAcctQuest* quest = &state->quests[i];
        if( quest->complete_value >= 0 || !quest->constant[0] )
            continue;
        (void)ToriRSMapEd_AcctConstantFind(text, length, quest->constant, &quest->complete_value);
    }
    ToriMem_Free(ToriMem_Editor(), text);
}

static void
acct_quests_load(struct acct_state* state)
{
    struct ToriRSMapEd* maped = state->maped;
    char path[ACCT_PATH_MAX];
    size_t length;
    char* text;
    /* Read once per process: made here, not a ~64 KB static. */
    struct ToriRSMapEdAcctQuest* arms;
    int arm_count = 0;

    if( state->quests_loaded )
        return;
    arms = ToriMem_Alloc(ToriMem_Editor(), ACCT_QUESTS_MAX * sizeof(*arms));
    assert(arms);
    state->quests_loaded = 1;
    state->quest_count = 0;
    /* The quest rows: every dbrow file the open revconfig's list names. */
    {
        char** files = NULL;
        int const n = Editor_RecordsFiles(maped->content_dir, Editor_RecordsType("dbrow", 5), &files);

        for( int f = 0; f < n && state->quest_count < ACCT_QUESTS_MAX; f++ )
        {
            snprintf(path, sizeof(path), "%s/%s", maped->content_dir, files[f]);
            text = acct_read_file(path, &length);
            if( !text )
                continue;
            state->quest_count += ToriRSMapEd_AcctQuestRows(text, length, state->quests + state->quest_count,
                ACCT_QUESTS_MAX - state->quest_count);
            ToriMem_Free(ToriMem_Editor(), text);
        }
        Editor_RecordsFilesFree(files, n);
    }
    /* The ::complete arms: the quest cheat the world compiles, wherever its
     * list names it. */
    text = NULL;
    acct_script_list(maped->content_dir, "/quest_cheat.rs2", acct_cheat_visit, &text);
    if( text )
    {
        arm_count = ToriRSMapEd_AcctQuestArms(text, strlen(text), arms, ACCT_QUESTS_MAX);
        ToriMem_Free(ToriMem_Editor(), text);
    }
    for( int a = 0; a < arm_count; a++ )
    {
        struct ToriRSMapEdAcctQuest* row = NULL;
        for( int i = 0; i < state->quest_count && !row; i++ )
            if( strcmp(state->quests[i].dbrow, arms[a].dbrow) == 0 )
                row = &state->quests[i];
        if( !row )
        {
            if( state->quest_count == ACCT_QUESTS_MAX )
                continue;
            row = &state->quests[state->quest_count++];
            *row = arms[a];
            snprintf(row->display, sizeof(row->display), "%s", arms[a].dbrow);
            continue;
        }
        row->var_kind = arms[a].var_kind;
        row->var_id = arms[a].var_id;
        snprintf(row->var, sizeof(row->var), "%s", arms[a].var);
        snprintf(row->constant, sizeof(row->constant), "%s", arms[a].constant);
        row->complete_value = -1;
    }
    ToriMem_Free(ToriMem_Editor(), arms);
    acct_script_list(maped->content_dir, ".constant", acct_constants_visit, state);
    TORIRS_LOG("torirsmaped: accounts: %d quest row(s), %d with a ::complete arm\n", state->quest_count, arm_count);
}

/* ------------------------------------------------------------------ */
/* Values                                                              */
/* ------------------------------------------------------------------ */

/** One account's values as the view shows them: the save, or the server's
 *  checkpoint while the account is online and one landed. */
struct acct_values
{
    struct ToriRSMapEdAcctSave save;
    int from_snapshot;
    int have;
};

static int
acct_values_load(
    struct acct_state* state,
    const char* live,
    const char* file,
    const struct ToriRSMapEdJobsPlayer* row,
    struct acct_values* out)
{
    char path[ACCT_PATH_MAX];

    memset(out, 0, sizeof(*out));
    ToriRSMapEd_AcctSaveInit(&out->save);
    if( row )
    {
        struct acct_snapshot* snap = acct_snapshot_for(state, file, 0);
        if( snap && snap->have )
        {
            acct_snapshot_path(live, snap, path, sizeof(path));
            if( ToriRSMapEd_AcctSaveLoad(&out->save, path) )
            {
                out->from_snapshot = 1;
                out->have = 1;
                return 1;
            }
        }
    }
    acct_save_path(live, file, path, sizeof(path));
    out->have = ToriRSMapEd_AcctSaveLoad(&out->save, path);
    return out->have;
}

static int
acct_values_int(
    const struct acct_values* values,
    const char* section,
    const char* key,
    int fallback)
{
    char text[64];
    if( !ToriRSMapEd_AcctSaveGet(&values->save, section, key, text, sizeof(text)) )
        return fallback;
    return atoi(text);
}

/** The varp's value in the values (0 when absent, as the server reads it). */
static int
acct_values_varp(
    struct ToriRSMapEd* maped,
    const struct acct_values* values,
    int varp)
{
    char key[128];
    if( !acct_token_key(maped, TORIRSMAPED_CATALOG_VARP, &values->save, "varps", varp, key, sizeof(key)) )
        return 0;
    return acct_values_int(values, "varps", key, 0);
}

/** boosted and xp_tenths of `stat` (the fresh character's where absent). */
static void
acct_values_stat(
    const struct acct_values* values,
    int stat,
    int* out_boosted,
    int* out_xp_tenths)
{
    char key[16];
    char text[64];
    int a = 1;
    int b = 1;
    int c = 0;
    int n;

    *out_boosted = stat == 3 ? 10 : 1;
    *out_xp_tenths = stat == 3 ? ToriRSMapEd_AcctXpForLevel(10) * 10 : 0;
    snprintf(key, sizeof(key), "%d", stat);
    if( !ToriRSMapEd_AcctSaveGet(&values->save, "stats", key, text, sizeof(text)) )
        return;
    n = sscanf(text, "%d %d %d", &a, &b, &c);
    if( n == 3 )
    {
        *out_boosted = b;
        *out_xp_tenths = c;
    }
    else if( n == 2 )
    {
        *out_boosted = a;
        *out_xp_tenths = b;
    }
}

/** A quest's completion state from the values, through the catalog's
 *  varbit definitions. */
/** A quest arm's var id: the catalog's answer for its name (-1 until it is
 *  built, or when it has no such var). */
static int
acct_quest_var_id(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdAcctQuest* quest)
{
    struct ToriRSMapEdCatalogEntry entry;

    if( quest->var_id >= 0 || quest->var_kind == 0 )
        return quest->var_id;
    if( acct_catalog_find(maped, quest->var_kind == 2 ? TORIRSMAPED_CATALOG_VARBIT : TORIRSMAPED_CATALOG_VARP,
            quest->var, &entry) < 0 )
        return -1;
    return entry.id;
}

static uint32_t
acct_quest_state(
    struct acct_state* state,
    const struct acct_values* values,
    const struct ToriRSMapEdAcctQuest* quest,
    int32_t* out_value)
{
    int value;
    int var_id;

    *out_value = 0;
    if( quest->var_kind == 0 || quest->complete_value < 0 )
        return TORIRSMAPED_QUEST_UNKNOWN;
    var_id = acct_quest_var_id(state->maped, quest);
    if( var_id < 0 )
        return TORIRSMAPED_QUEST_UNKNOWN;
    if( quest->var_kind == 1 )
        value = acct_values_varp(state->maped, values, var_id);
    else
    {
        int varp;
        int start;
        int end;
        if( !acct_varbit_def(state->maped, var_id, &varp, &start, &end) )
            return TORIRSMAPED_QUEST_UNKNOWN;
        value = (int)(((uint32_t)acct_values_varp(state->maped, values, varp) >> start) & ((end - start >= 31) ? 0xffffffffu : ((1u << (end - start + 1)) - 1u)));
    }
    *out_value = value;
    return value >= quest->complete_value ? TORIRSMAPED_QUEST_COMPLETE : TORIRSMAPED_QUEST_NOT_COMPLETE;
}

/* ------------------------------------------------------------------ */
/* Facts                                                               */
/* ------------------------------------------------------------------ */

static void
acct_send_or_broadcast(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session,
    uint32_t type,
    const struct ToriRSMapEdBuf* payload)
{
    if( session )
        send_buf(session, type, payload);
    else
        jobs_broadcast(maped, type, payload);
}

struct acct_edit;

static void
acct_status(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    enum EditorHost_Status status,
    const char* account,
    const char* format,
    ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 6, 7)))
#endif
    ;

/** FACT_ACCOUNT_STATUS: the message, then the item an item edit resolved
 *  to (obj -1 = none: 0xFFFFFFFF on the wire), so a panel can check the view
 *  it gets next against what was asked. */
static void
acct_status_send(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    enum EditorHost_Status status,
    const char* account,
    int obj,
    int count,
    const char* message)
{
    struct ToriRSMapEdBuf payload;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, request);
    ToriRSMapEd_PutU32(&payload, (uint32_t)status);
    ToriRSMapEd_PutString(&payload, account);
    ToriRSMapEd_PutString(&payload, message);
    ToriRSMapEd_PutU32(&payload, obj < 0 ? 0xFFFFFFFFu : (uint32_t)obj);
    ToriRSMapEd_PutU32(&payload, obj < 0 ? 0u : (uint32_t)count);
    acct_send_or_broadcast(maped, session, TORIRSMAPED_FACT_ACCOUNT_STATUS, &payload);
    ToriRSMapEd_BufFree(&payload);
    TORIRS_LOG("torirsmaped: accounts: %s%s%s\n", account[0] ? account : "", account[0] ? ": " : "", message);
}

static void
acct_status(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    enum EditorHost_Status status,
    const char* account,
    const char* format,
    ...)
{
    char message[1024];
    va_list args;

    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    acct_status_send(maped, session, request, status, account, -1, 0, message);
}

/** acct_status for a SET: the edit's resolved item rides along. */
static void
acct_status_edit(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    enum EditorHost_Status status,
    const char* account,
    const struct acct_edit* edit,
    const char* format,
    ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 7, 8)))
#endif
    ;


/** The save files under `<live>/saves`, sorted, as file names. */
static int
acct_list_files(
    const char* live,
    char names[][64],
    int max)
{
    char dir[ACCT_PATH_MAX];
    DIR* d;
    struct dirent* entry;
    int count = 0;

    snprintf(dir, sizeof(dir), "%s/saves", live);
    d = opendir(dir);
    if( !d )
        return 0;
    while( (entry = readdir(d)) && count < max )
    {
        size_t const len = strlen(entry->d_name);
        if( len < 5 || strcmp(entry->d_name + len - 4, ".ini") != 0 || entry->d_name[0] == '.' )
            continue;
        if( len - 4 >= 64 )
            continue;
        memcpy(names[count], entry->d_name, len - 4);
        names[count][len - 4] = '\0';
        count++;
    }
    closedir(d);
    /* Insertion sort: a handful of accounts. */
    for( int i = 1; i < count; i++ )
        for( int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j-- )
        {
            char swap[64];
            memcpy(swap, names[j], sizeof(swap));
            memcpy(names[j], names[j - 1], sizeof(swap));
            memcpy(names[j - 1], swap, sizeof(swap));
        }
    return count;
}

static uint32_t
acct_flags(
    struct acct_state* state,
    const char* live,
    const char* file,
    const struct ToriRSMapEdJobsPlayer* row)
{
    uint32_t flags = 0;
    char play[64];
    char pass[64];
    char path[ACCT_PATH_MAX];
    struct acct_snapshot* snap;

    if( row )
        flags |= TORIRSMAPED_ACCT_ONLINE;
    acct_play_file(state->maped, play, sizeof(play));
    if( strcmp(play, file) == 0 )
        flags |= TORIRSMAPED_ACCT_PLAY;
    if( acct_password_for(state, file, pass, sizeof(pass)) )
        flags |= TORIRSMAPED_ACCT_PASSWORD;
    acct_save_path(live, file, path, sizeof(path));
    if( access(path, F_OK) == 0 )
        flags |= TORIRSMAPED_ACCT_SAVE;
    snap = acct_snapshot_for(state, file, 0);
    if( row && snap && snap->have )
        flags |= TORIRSMAPED_ACCT_SNAPSHOT;
    if( snap && snap->pending )
        flags |= TORIRSMAPED_ACCT_REFRESHING;
    return flags;
}

static void
acct_broadcast_list(
    struct acct_state* state,
    struct ToriRSMapEdSession* session)
{
    struct ToriRSMapEd* maped = state->maped;
    struct ToriRSMapEdBuf payload;
    char live[ACCT_PATH_MAX];
    static char names[ACCT_NAMES_MAX][64];
    int count;
    char play[64];

    memset(&payload, 0, sizeof(payload));
    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        ToriRSMapEd_PutU32(&payload, EDITOR_HOST_UNSUPPORTED);
        ToriRSMapEd_PutString(&payload, "");
        ToriRSMapEd_PutString(&payload, "");
        ToriRSMapEd_PutU32(&payload, 0);
        ToriRSMapEd_PutU32(&payload, 0);
        acct_send_or_broadcast(maped, session, TORIRSMAPED_FACT_ACCOUNTS, &payload);
        ToriRSMapEd_BufFree(&payload);
        return;
    }
    count = acct_list_files(live, names, ACCT_NAMES_MAX);
    acct_play_file(maped, play, sizeof(play));
    ToriRSMapEd_PutU32(&payload, EDITOR_HOST_OK);
    ToriRSMapEd_PutString(&payload, live);
    ToriRSMapEd_PutString(&payload, play);
    ToriRSMapEd_PutU32(&payload, maped->jobs->live_state == TORIRSMAPED_LIVE_ATTACHED);
    ToriRSMapEd_PutU32(&payload, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        const struct ToriRSMapEdJobsPlayer* row = acct_online_row(maped, names[i]);
        int x = -1;
        int z = -1;
        int level = -1;
        ToriRSMapEd_PutString(&payload, names[i]);
        ToriRSMapEd_PutU32(&payload, acct_flags(state, live, names[i], row));
        if( row )
        {
            x = row->x;
            z = row->z;
            level = row->level;
        }
        else
        {
            struct acct_values values;
            if( acct_values_load(state, live, names[i], NULL, &values) )
            {
                x = acct_values_int(&values, "player", "x", -1);
                z = acct_values_int(&values, "player", "z", -1);
                level = acct_values_int(&values, "player", "level", 0);
            }
            ToriRSMapEd_AcctSaveFree(&values.save);
        }
        ToriRSMapEd_PutU32(&payload, (uint32_t)x);
        ToriRSMapEd_PutU32(&payload, (uint32_t)z);
        ToriRSMapEd_PutU32(&payload, (uint32_t)level);
        ToriRSMapEd_PutU32(&payload, (uint32_t)acct_queue_count(state, names[i]));
    }
    acct_send_or_broadcast(maped, session, TORIRSMAPED_FACT_ACCOUNTS, &payload);
    ToriRSMapEd_BufFree(&payload);
}

static void
acct_put_items(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdBuf* payload,
    const struct acct_values* values,
    const char* section,
    int slot_max)
{
    char key[64];
    char value[256];
    int count = 0;
    int at = (int)ToriRSMapEd_BufAvailable(payload);

    ToriRSMapEd_PutU32(payload, 0);
    for( int i = 0; ToriRSMapEd_AcctSaveNth(&values->save, section, i, key, sizeof(key), value, sizeof(value)); i++ )
    {
        int obj = -1;
        int n = 0;
        int const slot = atoi(key);
        if( slot < 0 || slot >= slot_max || !acct_item_line(maped, value, &obj, &n) )
            continue;
        ToriRSMapEd_PutU32(payload, (uint32_t)slot);
        ToriRSMapEd_PutU32(payload, (uint32_t)obj);
        ToriRSMapEd_PutU32(payload, (uint32_t)n);
        count++;
    }
    ToriRSMapEd_WriteU32(payload->data + payload->head + at, (uint32_t)count);
}

/* ------------------------------------------------------------------ */
/* Invs, the look, the other containers                               */
/* ------------------------------------------------------------------ */

/**
 * The inv member index joined to the inv records the lists name: every inv's
 * id, name and size. Read once; a record this does not understand is skipped.
 */
static void
acct_invs_sizes(
    char* text,
    struct acct_inv* invs,
    int count);

static void
acct_invs_load(struct acct_state* state)
{
    struct ToriRSMapEd* maped = state->maped;
    char path[ACCT_PATH_MAX];
    char* text;
    size_t length = 0;
    struct acct_inv* invs = NULL;
    int count = 0;
    int capacity = 0;

    if( state->invs_loaded )
        return;
    state->invs_loaded = 1;
    acct_table_path(maped->content_dir, "inv", path, sizeof(path));
    text = acct_read_file(path, &length);
    if( !text )
        return;
    for( char* line = text; line && *line; )
    {
        char* next = strchr(line, '\n');
        char* eq;
        if( next )
            *next++ = '\0';
        eq = strchr(line, '=');
        if( eq && line[0] >= '0' && line[0] <= '9' )
        {
            if( count == capacity )
            {
                capacity = capacity ? capacity * 2 : 256;
                invs = ToriMem_Realloc(ToriMem_Editor(), invs, (size_t)capacity * sizeof(*invs));
                assert(invs);
            }
            memset(&invs[count], 0, sizeof(invs[count]));
            invs[count].id = atoi(line);
            snprintf(invs[count].name, sizeof(invs[count].name), "%s", eq + 1);
            for( size_t n = strlen(invs[count].name);
                 n > 0 && (invs[count].name[n - 1] == '\r' || invs[count].name[n - 1] == ' '); n-- )
                invs[count].name[n - 1] = '\0';
            count++;
        }
        line = next;
    }
    ToriMem_Free(ToriMem_Editor(), text);
    /* Each inv's size: the inv files the open revconfig's list names. */
    {
        char** files = NULL;
        int const n = Editor_RecordsFiles(maped->content_dir, Editor_RecordsType("inv", 3), &files);

        for( int f = 0; f < n; f++ )
        {
            snprintf(path, sizeof(path), "%s/%s", maped->content_dir, files[f]);
            text = acct_read_file(path, &length);
            if( text )
                acct_invs_sizes(text, invs, count);
            ToriMem_Free(ToriMem_Editor(), text);
        }
        Editor_RecordsFilesFree(files, n);
    }
    state->invs = invs;
    state->inv_count = count;
    TORIRS_LOG("torirsmaped: accounts: %d inv(s) from the inv files the lists name\n", count);
}

/* Every `size=` of the `[name]` blocks of one inv file onto `invs`. */
static void
acct_invs_sizes(
    char* text,
    struct acct_inv* invs,
    int count)
{
    {
        struct acct_inv* current = NULL;
        for( char* line = text; line && *line; )
        {
            char* next = strchr(line, '\n');
            char name[64];
            size_t n;
            if( next )
                *next++ = '\0';
            n = strlen(line);
            if( n > 0 && line[n - 1] == '\r' )
                line[n - 1] = '\0';
            if( acct_line_section(line, name, sizeof(name)) )
            {
                current = NULL;
                for( int i = 0; i < count; i++ )
                    if( strcmp(invs[i].name, name) == 0 )
                    {
                        current = &invs[i];
                        break;
                    }
            }
            else if( current && strncmp(line, "size=", 5) == 0 )
                current->size = atoi(line + 5);
            line = next;
        }
    }
}

/** The inv named `text` (a pack name or its decimal id); NULL when none. */
static const struct acct_inv*
acct_inv_find(
    struct acct_state* state,
    const char* text)
{
    char* end = NULL;
    long id;

    acct_invs_load(state);
    id = strtol(text, &end, 10);
    for( int i = 0; i < state->inv_count; i++ )
    {
        if( end && end != text && *end == '\0' && state->invs[i].id == id )
            return &state->invs[i];
        if( strcmp(state->invs[i].name, text) == 0 )
            return &state->invs[i];
    }
    return NULL;
}

/**
 * The enum `[default_appearance]`'s `val=<wearpos>,<idk>` rows: the kit the
 * game server draws at a wear position the save states none for
 * (torirs_server_encode.c default_kit), read from the listed file that
 * states the record (editor_records.h). -1 everywhere without it.
 */
static void
acct_kits_load(struct acct_state* state)
{
    struct Editor_RecordsPlace place;
    char path[ACCT_PATH_MAX];
    char* text;
    size_t length = 0;
    int in_record = 0;
    int line_number = 0;

    if( state->kits_loaded )
        return;
    state->kits_loaded = 1;
    for( int i = 0; i < TORIRSMAPED_ACCT_LOOK_SLOTS; i++ )
        state->default_kit[i] = -1;
    if( !Editor_RecordsBase(state->maped->content_dir, Editor_RecordsType("enum", 4), "default_appearance", &place) )
        return;
    snprintf(path, sizeof(path), "%s/%s", state->maped->content_dir, place.rel);
    text = acct_read_file(path, &length);
    if( !text )
        return;
    for( char* line = text; line && *line; )
    {
        char* next = strchr(line, '\n');
        int key;
        int value;
        if( next )
            *next++ = '\0';
        line_number++;
        /* The record's block: from its header line to the next header. */
        if( line[0] == '[' )
            in_record = line_number == place.line;
        else if( in_record && sscanf(line, "val=%d,%d", &key, &value) == 2 && key >= 0
                 && key < TORIRSMAPED_ACCT_LOOK_SLOTS )
            state->default_kit[key] = value;
        line = next;
    }
    ToriMem_Free(ToriMem_Editor(), text);
}

/** The look: gender, the kit at each wear position, the five colours. From
 *  `save`'s [appearance]; `fallback` (the save file, when `save` is a
 *  checkpoint without one) when it has none. */
static void
acct_put_look(
    struct acct_state* state,
    struct ToriRSMapEdBuf* payload,
    const struct ToriRSMapEdAcctSave* save,
    const struct ToriRSMapEdAcctSave* fallback)
{
    const struct ToriRSMapEdAcctSave* from = save;
    char text[256];
    int colours[TORIRSMAPED_ACCT_LOOK_COLOURS] = { 0 };
    int gender = 0;

    acct_kits_load(state);
    if( !ToriRSMapEd_AcctSaveGet(save, "appearance", "gender", text, sizeof(text)) && fallback )
        from = fallback;
    if( ToriRSMapEd_AcctSaveGet(from, "appearance", "gender", text, sizeof(text)) && atoi(text) == 1 )
        gender = 1;
    ToriRSMapEd_PutU32(payload, (uint32_t)gender);
    ToriRSMapEd_PutU32(payload, TORIRSMAPED_ACCT_LOOK_SLOTS);
    for( int wearpos = 0; wearpos < TORIRSMAPED_ACCT_LOOK_SLOTS; wearpos++ )
    {
        char key[16];
        int kit = state->default_kit[wearpos];
        snprintf(key, sizeof(key), "kit%d", wearpos);
        if( ToriRSMapEd_AcctSaveGet(from, "appearance", key, text, sizeof(text)) && atoi(text) >= 0 )
            kit = atoi(text);
        ToriRSMapEd_PutU32(payload, (uint32_t)kit);
    }
    if( ToriRSMapEd_AcctSaveGet(from, "appearance", "colours", text, sizeof(text)) )
    {
        const char* scan = text;
        for( int i = 0; i < TORIRSMAPED_ACCT_LOOK_COLOURS && *scan; i++ )
        {
            char* end = NULL;
            colours[i] = (int)strtol(scan, &end, 10) & 0xff;
            if( !end || end == scan )
                break;
            scan = end;
            while( *scan == ' ' )
                scan++;
        }
    }
    ToriRSMapEd_PutU32(payload, TORIRSMAPED_ACCT_LOOK_COLOURS);
    for( int i = 0; i < TORIRSMAPED_ACCT_LOOK_COLOURS; i++ )
        ToriRSMapEd_PutU32(payload, (uint32_t)colours[i]);
}

/** The inv ids of every `[container.<inv>]` the save states, in file
 *  order, each once. */
static int
acct_save_containers(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdAcctSave* save,
    int* out,
    int max)
{
    int count = 0;

    for( int i = 0; i < save->count; i++ )
    {
        char name[128];
        int id;
        int seen = 0;
        if( !acct_line_section(save->lines[i], name, sizeof(name)) || strncmp(name, "container.", 10) != 0 )
            continue;
        id = acct_token_id(maped, TORIRSMAPED_CATALOG_INV, name + 10);
        if( id < 0 )
            continue;
        for( int k = 0; k < count; k++ )
            seen |= out[k] == (int)id;
        if( !seen && count < max )
            out[count++] = (int)id;
    }
    return count;
}

/** `[container.<inv>]` and `[container_var.<inv>]` for `inv_id`: the header
 *  the save already has, in whichever form, else the inv's name. 0 (both
 *  "") when there is neither. */
static int
acct_container_sections(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdAcctSave* save,
    int inv_id,
    char* section,
    size_t section_size,
    char* var_section,
    size_t var_size)
{
    char token[128];

    section[0] = '\0';
    var_section[0] = '\0';
    (void)acct_token_name(maped, TORIRSMAPED_CATALOG_INV, inv_id, token, sizeof(token));
    for( int i = 0; i < save->count; i++ )
    {
        char name[192];
        if( acct_line_section(save->lines[i], name, sizeof(name)) && strncmp(name, "container.", 10) == 0 &&
            acct_token_id(maped, TORIRSMAPED_CATALOG_INV, name + 10) == inv_id )
        {
            snprintf(token, sizeof(token), "%s", name + 10);
            break;
        }
    }
    if( !token[0] )
        return 0;
    snprintf(section, section_size, "container.%s", token);
    snprintf(var_section, var_size, "container_var.%s", token);
    return 1;
}

/** The slots of inv `inv_id` an edit or a view accepts: its size, else
 *  TORIRSMAPED_ACCT_CONTAINER_SLOTS. */
static int
acct_container_slots(
    struct acct_state* state,
    int inv_id)
{
    char text[16];
    const struct acct_inv* inv;

    snprintf(text, sizeof(text), "%d", inv_id);
    inv = acct_inv_find(state, text);
    return inv && inv->size > 0 ? inv->size : TORIRSMAPED_ACCT_CONTAINER_SLOTS;
}

/** FACT_ACCOUNT for `file`, to `session` or everyone. */
static void
acct_broadcast_view(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    const char* file)
{
    struct ToriRSMapEd* maped = state->maped;
    struct ToriRSMapEdBuf payload;
    char live[ACCT_PATH_MAX];
    const struct ToriRSMapEdJobsPlayer* row;
    struct acct_values values;
    uint32_t flags;
    char text[256];
    char display[64];
    int count_at;
    int count;

    memset(&payload, 0, sizeof(payload));
    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        ToriRSMapEd_PutU32(&payload, EDITOR_HOST_UNSUPPORTED);
        ToriRSMapEd_PutString(&payload, file);
        acct_send_or_broadcast(maped, session, TORIRSMAPED_FACT_ACCOUNT, &payload);
        ToriRSMapEd_BufFree(&payload);
        return;
    }
    row = acct_online_row(maped, file);
    if( !acct_values_load(state, live, file, row, &values) )
    {
        ToriRSMapEd_AcctSaveFree(&values.save);
        ToriRSMapEd_PutU32(&payload, EDITOR_HOST_ABSENT);
        ToriRSMapEd_PutString(&payload, file);
        acct_send_or_broadcast(maped, session, TORIRSMAPED_FACT_ACCOUNT, &payload);
        ToriRSMapEd_BufFree(&payload);
        return;
    }
    flags = acct_flags(state, live, file, row);
    ToriRSMapEd_PutU32(&payload, EDITOR_HOST_OK);
    ToriRSMapEd_PutString(&payload, file);
    ToriRSMapEd_PutU32(&payload, flags);
    if( row )
    {
        struct acct_snapshot* snap = acct_snapshot_for(state, file, 0);
        snprintf(text, sizeof(text), "online at %d,%d level %d: edits are cheats; values %s", row->x, row->z,
            row->level,
            values.from_snapshot ? "from the server's checkpoint"
            : snap && snap->pending ? "from the last save (a checkpoint is on its way)"
                                    : "from the last save (Refresh asks the server)");
    }
    else
        snprintf(text, sizeof(text), "offline: edits write the save");
    ToriRSMapEd_PutString(&payload, text);
    if( !ToriRSMapEd_AcctSaveGet(&values.save, "player", "display_name", display, sizeof(display)) )
        if( !ToriRSMapEd_AcctSaveGet(&values.save, "player", "name", display, sizeof(display)) )
            snprintf(display, sizeof(display), "%s", file);
    ToriRSMapEd_PutString(&payload, display);
    ToriRSMapEd_PutU32(&payload, (uint32_t)(row ? row->x : acct_values_int(&values, "player", "x", -1)));
    ToriRSMapEd_PutU32(&payload, (uint32_t)(row ? row->z : acct_values_int(&values, "player", "z", -1)));
    ToriRSMapEd_PutU32(&payload, (uint32_t)(row ? row->level : acct_values_int(&values, "player", "level", 0)));
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_ACCT_STATS);
    for( int stat = 0; stat < TORIRSMAPED_ACCT_STATS; stat++ )
    {
        int boosted;
        int xp_tenths;
        acct_values_stat(&values, stat, &boosted, &xp_tenths);
        ToriRSMapEd_PutU32(&payload, (uint32_t)boosted);
        ToriRSMapEd_PutU32(&payload, (uint32_t)xp_tenths);
    }
    /* Varps. */
    count_at = ToriRSMapEd_BufAvailable(&payload);
    ToriRSMapEd_PutU32(&payload, 0);
    count = 0;
    {
        char key[128];
        char value[64];
        for( int i = 0; ToriRSMapEd_AcctSaveNth(&values.save, "varps", i, key, sizeof(key), value, sizeof(value)); i++ )
        {
            char name[96];
            int const id = acct_token_id(maped, TORIRSMAPED_CATALOG_VARP, key);
            if( id < 0 )
                continue;
            acct_var_name(maped, 1, id, name, sizeof(name));
            ToriRSMapEd_PutU32(&payload, (uint32_t)id);
            ToriRSMapEd_PutU32(&payload, (uint32_t)atoi(value));
            ToriRSMapEd_PutString(&payload, name);
            count++;
        }
    }
    ToriRSMapEd_WriteU32(payload.data + payload.head + count_at, (uint32_t)count);
    acct_put_items(maped, &payload, &values, "inv", TORIRSMAPED_ACCT_INV_SLOTS);
    acct_put_items(maped, &payload, &values, "worn", TORIRSMAPED_ACCT_WORN_SLOTS);
    acct_put_items(maped, &payload, &values, "bank", TORIRSMAPED_ACCT_BANK_SLOTS);
    /* The queue. */
    count = acct_queue_count(state, file);
    ToriRSMapEd_PutU32(&payload, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        char key[128];
        char line[512];
        if( acct_queue_nth(state, file, i, key, sizeof(key), line, sizeof(line)) )
            ToriRSMapEd_PutString(&payload, line);
        else
            ToriRSMapEd_PutString(&payload, "");
    }
    /* Quests. */
    acct_quests_load(state);
    ToriRSMapEd_PutU32(&payload, (uint32_t)state->quest_count);
    for( int i = 0; i < state->quest_count; i++ )
    {
        int32_t value;
        uint32_t quest_state = acct_quest_state(state, &values, &state->quests[i], &value);
        ToriRSMapEd_PutString(&payload, state->quests[i].dbrow);
        ToriRSMapEd_PutU32(&payload, quest_state);
        ToriRSMapEd_PutU32(&payload, (uint32_t)value);
    }
    /* The look. A checkpoint is a whole save (torirs_server_save.c), but one
     * without an [appearance] reads it from the save file. */
    {
        struct ToriRSMapEdAcctSave fallback;
        int have_fallback = 0;
        ToriRSMapEd_AcctSaveInit(&fallback);
        if( values.from_snapshot )
        {
            char path[ACCT_PATH_MAX];
            acct_save_path(live, file, path, sizeof(path));
            have_fallback = ToriRSMapEd_AcctSaveLoad(&fallback, path);
        }
        acct_put_look(state, &payload, &values.save, have_fallback ? &fallback : NULL);
        ToriRSMapEd_AcctSaveFree(&fallback);
    }
    /* The other containers. */
    {
        int ids[TORIRSMAPED_ACCT_CONTAINERS_MAX];
        int const n = acct_save_containers(maped, &values.save, ids, TORIRSMAPED_ACCT_CONTAINERS_MAX);
        ToriRSMapEd_PutU32(&payload, (uint32_t)n);
        for( int i = 0; i < n; i++ )
        {
            char section[192];
            char var_section[192];
            char id_text[16];
            const struct acct_inv* inv;
            snprintf(id_text, sizeof(id_text), "%d", ids[i]);
            inv = acct_inv_find(state, id_text);
            ToriRSMapEd_PutU32(&payload, (uint32_t)ids[i]);
            ToriRSMapEd_PutString(&payload, inv ? inv->name : "");
            ToriRSMapEd_PutU32(&payload, (uint32_t)(inv ? inv->size : 0));
            /* No name yet (the catalog indexing) and no header: no items. */
            if( acct_container_sections(maped, &values.save, ids[i], section, sizeof(section), var_section,
                    sizeof(var_section)) )
                acct_put_items(maped, &payload, &values, section, acct_container_slots(state, ids[i]));
            else
                acct_put_items(maped, &payload, &values, "container.", acct_container_slots(state, ids[i]));
        }
    }
    ToriRSMapEd_AcctSaveFree(&values.save);
    acct_send_or_broadcast(maped, session, TORIRSMAPED_FACT_ACCOUNT, &payload);
    ToriRSMapEd_BufFree(&payload);
}

static void
acct_send_quests(
    struct acct_state* state,
    struct ToriRSMapEdSession* session)
{
    struct ToriRSMapEdBuf payload;

    acct_quests_load(state);
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)state->quest_count);
    for( int i = 0; i < state->quest_count; i++ )
    {
        const struct ToriRSMapEdAcctQuest* quest = &state->quests[i];
        int const var_id = acct_quest_var_id(state->maped, quest);
        char var[32];
        if( quest->var_kind == 1 )
            snprintf(var, sizeof(var), "varp %d", var_id);
        else if( quest->var_kind == 2 )
            snprintf(var, sizeof(var), "varbit %d", var_id);
        else if( quest->constant[0] )
            snprintf(var, sizeof(var), "proc");
        else
            var[0] = '\0';
        ToriRSMapEd_PutString(&payload, quest->dbrow);
        ToriRSMapEd_PutString(&payload, quest->display);
        ToriRSMapEd_PutString(&payload, var);
        ToriRSMapEd_PutU32(&payload, (uint32_t)quest->complete_value);
    }
    send_buf(session, TORIRSMAPED_FACT_QUESTS, &payload);
    ToriRSMapEd_BufFree(&payload);
}

/* ------------------------------------------------------------------ */
/* Edits                                                               */
/* ------------------------------------------------------------------ */

/** FACT_INVS: every inv the lists' inv files state. */
static void
acct_send_invs(
    struct acct_state* state,
    struct ToriRSMapEdSession* session)
{
    struct ToriRSMapEdBuf payload;

    acct_invs_load(state);
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)state->inv_count);
    for( int i = 0; i < state->inv_count; i++ )
    {
        ToriRSMapEd_PutU32(&payload, (uint32_t)state->invs[i].id);
        ToriRSMapEd_PutString(&payload, state->invs[i].name);
        ToriRSMapEd_PutU32(&payload, (uint32_t)state->invs[i].size);
    }
    acct_send_or_broadcast(state->maped, session, TORIRSMAPED_FACT_INVS, &payload);
    ToriRSMapEd_BufFree(&payload);
}

/* ---- loadouts ------------------------------------------------------------------ */

/** The registry's `[loadout.<name>]` names, in file order, each once. */
static int
acct_loadout_names(
    struct acct_state* state,
    char names[][64],
    int max)
{
    int count = 0;

    for( int i = 0; i < state->registry.count; i++ )
    {
        char name[128];
        int seen = 0;
        if( !acct_line_section(state->registry.lines[i], name, sizeof(name)) || strncmp(name, "loadout.", 8) != 0
            || !name[8] )
            continue;
        for( int k = 0; k < count; k++ )
            seen |= strcmp(names[k], name + 8) == 0;
        if( !seen && count < max )
            snprintf(names[count++], 64, "%s", name + 8);
    }
    return count;
}

/** One loadout item: section 0 backpack, 1 worn. */
struct acct_loadout_item
{
    int section;
    int slot;
    int obj;
    int count;
};

/** The items of `[loadout.<name>]`, worn first then the backpack, each in
 *  slot order. -1 when there is no such loadout. */
static int
acct_loadout_items(
    struct acct_state* state,
    const char* name,
    struct acct_loadout_item* out,
    int max)
{
    char section[96];
    char key[64];
    char value[128];
    int start;
    int end;
    int count = 0;

    snprintf(section, sizeof(section), "loadout.%s", name);
    if( acct_save_section(&state->registry, section, &start, &end) < 0 )
        return -1;
    for( int pass = 1; pass >= 0; pass-- )
        for( int slot = 0; slot < (pass ? TORIRSMAPED_ACCT_WORN_SLOTS : TORIRSMAPED_ACCT_INV_SLOTS); slot++ )
        {
            int obj = -1;
            int n = 0;
            snprintf(key, sizeof(key), "%s.%d", pass ? "worn" : "inv", slot);
            if( !ToriRSMapEd_AcctSaveGet(&state->registry, section, key, value, sizeof(value)) )
                continue;
            if( !acct_item_line(state->maped, value, &obj, &n) || count >= max )
                continue;
            out[count].section = pass;
            out[count].slot = slot;
            out[count].obj = obj;
            out[count].count = n;
            count++;
        }
    return count;
}

/** Remove every block of `[section]` from the registry, header and keys. */
static void
acct_registry_drop_section(
    struct acct_state* state,
    const char* section)
{
    int start;
    int end;
    int header;

    while( (header = acct_save_section_from(&state->registry, section, 0, &start, &end)) >= 0 )
        for( int i = end - 1; i >= header; i-- )
            acct_save_delete(&state->registry, i);
}

/** FACT_LOADOUTS, to `session` or everyone. */
static void
acct_broadcast_loadouts(
    struct acct_state* state,
    struct ToriRSMapEdSession* session)
{
    static char names[TORIRSMAPED_ACCT_LOADOUTS_MAX][64];
    static struct acct_loadout_item items[TORIRSMAPED_ACCT_WORN_SLOTS + TORIRSMAPED_ACCT_INV_SLOTS];
    struct ToriRSMapEdBuf payload;
    char live[ACCT_PATH_MAX];
    int count;

    memset(&payload, 0, sizeof(payload));
    if( !acct_live_dir(state->maped, live, sizeof(live)) )
    {
        ToriRSMapEd_PutU32(&payload, EDITOR_HOST_UNSUPPORTED);
        ToriRSMapEd_PutU32(&payload, 0);
        acct_send_or_broadcast(state->maped, session, TORIRSMAPED_FACT_LOADOUTS, &payload);
        ToriRSMapEd_BufFree(&payload);
        return;
    }
    count = acct_loadout_names(state, names, TORIRSMAPED_ACCT_LOADOUTS_MAX);
    ToriRSMapEd_PutU32(&payload, EDITOR_HOST_OK);
    ToriRSMapEd_PutU32(&payload, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        int n = acct_loadout_items(state, names[i], items, (int)(sizeof(items) / sizeof(items[0])));
        if( n < 0 )
            n = 0;
        ToriRSMapEd_PutString(&payload, names[i]);
        ToriRSMapEd_PutU32(&payload, (uint32_t)n);
        for( int k = 0; k < n; k++ )
        {
            ToriRSMapEd_PutU32(&payload, (uint32_t)items[k].section);
            ToriRSMapEd_PutU32(&payload, (uint32_t)items[k].slot);
            ToriRSMapEd_PutU32(&payload, (uint32_t)items[k].obj);
            ToriRSMapEd_PutU32(&payload, (uint32_t)items[k].count);
        }
    }
    acct_send_or_broadcast(state->maped, session, TORIRSMAPED_FACT_LOADOUTS, &payload);
    ToriRSMapEd_BufFree(&payload);
}

/** LOADOUT_SAVE: `account`'s worn items and backpack (as its view shows
 *  them) become loadout `loadout_text`. */
static void
acct_handle_loadout_save(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    const char* loadout_text,
    const char* account)
{
    struct ToriRSMapEd* maped = state->maped;
    char live[ACCT_PATH_MAX];
    char name[64];
    char file[64];
    char section[96];
    struct acct_values values;
    int worn = 0;
    int inv = 0;
    int replaced;
    int start;
    int end;

    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_UNSUPPORTED, account, "no session is bound (torirsmaped --live-dir)");
        return;
    }
    if( !acct_names_ready(maped) )
    {
        acct_status(maped, session, request, EDITOR_HOST_BUSY, account,
            "the catalog is still indexing: a loadout names its objs, and the names are not known yet; save it again "
            "when the catalog is built");
        return;
    }
    ToriRSMapEd_AcctLoadoutName(loadout_text, name, sizeof(name));
    if( !name[0] )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, account,
            "'%s' is not a loadout name (letters, digits, '_', at most %d)", loadout_text,
            TORIRSMAPED_ACCT_LOADOUT_NAME_MAX);
        return;
    }
    ToriRSMapEd_AcctFileName(account, file, sizeof(file));
    if( !file[0] || !acct_values_load(state, live, file, acct_online_row(maped, file), &values) )
    {
        if( file[0] )
            ToriRSMapEd_AcctSaveFree(&values.save);
        acct_status(maped, session, request, EDITOR_HOST_ABSENT, file[0] ? file : account, "no save for '%s'", account);
        return;
    }
    snprintf(section, sizeof(section), "loadout.%s", name);
    replaced = acct_save_section(&state->registry, section, &start, &end) >= 0;
    if( !replaced )
    {
        static char names[TORIRSMAPED_ACCT_LOADOUTS_MAX][64];
        if( acct_loadout_names(state, names, TORIRSMAPED_ACCT_LOADOUTS_MAX) >= TORIRSMAPED_ACCT_LOADOUTS_MAX )
        {
            ToriRSMapEd_AcctSaveFree(&values.save);
            acct_status(maped, session, request, EDITOR_HOST_REFUSED, file, "the session keeps %d loadouts: delete one first",
                TORIRSMAPED_ACCT_LOADOUTS_MAX);
            return;
        }
    }
    /* Every obj is written by name: one with none refuses the whole save
     * before the registry is touched. */
    for( int pass = 1; pass >= 0; pass-- )
    {
        const char* from = pass ? "worn" : "inv";
        int const slots = pass ? TORIRSMAPED_ACCT_WORN_SLOTS : TORIRSMAPED_ACCT_INV_SLOTS;
        for( int slot = 0; slot < slots; slot++ )
        {
            char key[32];
            char value[256];
            int obj = -1;
            int n = 0;
            snprintf(key, sizeof(key), "%d", slot);
            if( !ToriRSMapEd_AcctSaveGet(&values.save, from, key, value, sizeof(value))
                || !acct_item_line(maped, value, &obj, &n) )
                continue;
            if( !acct_item_text(maped, obj, n, value, sizeof(value)) )
            {
                ToriRSMapEd_AcctSaveFree(&values.save);
                acct_status(maped, session, request, EDITOR_HOST_REFUSED, file,
                    "%s slot %d holds obj %d, which has no name to write it under (a loadout names its objs)", from,
                    slot, obj);
                return;
            }
        }
    }
    acct_registry_drop_section(state, section);
    /* The header even when both are empty: an empty loadout strips an
     * account bare, which is a loadout worth keeping. */
    {
        char line[128];
        snprintf(line, sizeof(line), "[%s]", section);
        acct_save_insert(&state->registry, state->registry.count, line);
    }
    for( int pass = 1; pass >= 0; pass-- )
    {
        const char* from = pass ? "worn" : "inv";
        int const slots = pass ? TORIRSMAPED_ACCT_WORN_SLOTS : TORIRSMAPED_ACCT_INV_SLOTS;
        for( int slot = 0; slot < slots; slot++ )
        {
            char key[32];
            char value[256];
            int obj = -1;
            int n = 0;
            snprintf(key, sizeof(key), "%d", slot);
            if( !ToriRSMapEd_AcctSaveGet(&values.save, from, key, value, sizeof(value))
                || !acct_item_line(maped, value, &obj, &n) )
                continue;
            snprintf(key, sizeof(key), "%s.%d", from, slot);
            {
                int const named = acct_item_text(maped, obj, n, value, sizeof(value));
                assert(named); /* checked above */
                (void)named;
            }
            ToriRSMapEd_AcctSaveSet(&state->registry, section, key, value);
            if( pass )
                worn++;
            else
                inv++;
        }
    }
    ToriRSMapEd_AcctSaveFree(&values.save);
    if( !acct_registry_write(state) )
    {
        acct_status(maped, session, request, EDITOR_HOST_IO_ERROR, file, "cannot write %s", state->registry_path);
        return;
    }
    acct_status(maped, session, request, EDITOR_HOST_OK, file, "loadout %s %s from %s: %d worn, %d in the backpack", name,
        replaced ? "replaced" : "saved", file, worn, inv);
    acct_broadcast_loadouts(state, NULL);
}

/** LOADOUT_DELETE. */
static void
acct_handle_loadout_delete(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    const char* loadout_text)
{
    struct ToriRSMapEd* maped = state->maped;
    char live[ACCT_PATH_MAX];
    char name[64];
    char section[96];
    int start;
    int end;

    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_UNSUPPORTED, "", "no session is bound (torirsmaped --live-dir)");
        return;
    }
    ToriRSMapEd_AcctLoadoutName(loadout_text, name, sizeof(name));
    snprintf(section, sizeof(section), "loadout.%s", name);
    if( !name[0] || acct_save_section(&state->registry, section, &start, &end) < 0 )
    {
        acct_status(maped, session, request, EDITOR_HOST_ABSENT, "", "no loadout is named '%s'", loadout_text);
        return;
    }
    acct_registry_drop_section(state, section);
    if( !acct_registry_write(state) )
    {
        acct_status(maped, session, request, EDITOR_HOST_IO_ERROR, "", "cannot write %s", state->registry_path);
        return;
    }
    acct_status(maped, session, request, EDITOR_HOST_OK, "", "loadout %s deleted", name);
    acct_broadcast_loadouts(state, NULL);
}

#define ACCT_EDIT_CHEATS_MAX 400

/** What one SET resolved to: cheat lines (online), the save edited
 *  (offline), lines to queue (no offline form). */
struct acct_edit
{
    char (*cheats)[200];
    int cheat_count;
    int queue_only;
    int save_changed;
    /** An item edit's resolution (FACT_ACCOUNT_STATUS carries it so the
     *  panel can check the view against it): obj -1 for any other edit. */
    int obj;
    int count;
    char what[256];
    char why[512];
};

static void
acct_edit_cheat(
    struct acct_edit* edit,
    const char* format,
    ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

static void
acct_edit_cheat(
    struct acct_edit* edit,
    const char* format,
    ...)
{
    va_list args;

    if( edit->cheat_count >= ACCT_EDIT_CHEATS_MAX )
        return;
    va_start(args, format);
    vsnprintf(edit->cheats[edit->cheat_count], sizeof(edit->cheats[0]), format, args);
    va_end(args);
    edit->cheat_count++;
}

static int
acct_edit_refuse(
    struct acct_edit* edit,
    const char* format,
    ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

static int
acct_edit_refuse(
    struct acct_edit* edit,
    const char* format,
    ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(edit->why, sizeof(edit->why), format, args);
    va_end(args);
    return 0;
}

/** A write that cannot name what it writes: while the catalog indexes, wait
 *  (try again when it is built); after, the record has no name. Never the
 *  number (a save names its records). */
static int
acct_edit_unnamed(
    struct ToriRSMapEd* maped,
    struct acct_edit* edit,
    const char* kind,
    int id)
{
    if( !acct_names_ready(maped) )
        return acct_edit_refuse(edit,
            "the catalog is still indexing: %s %d's name is not known yet, and a save names its %ss; try again when "
            "it is built",
            kind, id, kind);
    return acct_edit_refuse(edit, "%s %d has no name to write it under (a save names its %ss)", kind, id, kind);
}

static void
acct_status_edit(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    enum EditorHost_Status status,
    const char* account,
    const struct acct_edit* edit,
    const char* format,
    ...)
{
    char message[1024];
    va_list args;

    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    acct_status_send(maped, session, request, status, account, edit->obj, edit->count, message);
}

/** Up to three space-separated integers out of `value`; the count. */
static int
acct_ints(
    const char* value,
    int* a,
    int* b,
    int* c)
{
    char rest[8] = "";
    int n = sscanf(value, "%d %d %d %7s", a, b, c, rest);
    if( rest[0] )
        return -1;
    return n;
}

/** The position: x z level into the save or a ::tele. */
static int
acct_edit_position(
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    int x,
    int z,
    int level)
{
    if( x < 0 || x >= 16384 || z < 0 || z >= 16384 || level < 0 || level > 3 )
        return acct_edit_refuse(edit, "a position is 0 <= x,z < 16384 and level 0..3 (got %d,%d,%d)", x, z, level);
    snprintf(edit->what, sizeof(edit->what), "position %d,%d level %d", x, z, level);
    if( online )
    {
        acct_edit_cheat(edit, "tele %d_%d_%d_%d_%d", level, x >> 6, z >> 6, x & 63, z & 63);
        return 1;
    }
    {
        char text[16];
        snprintf(text, sizeof(text), "%d", x);
        edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, "player", "x", text);
        snprintf(text, sizeof(text), "%d", z);
        edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, "player", "z", text);
        snprintf(text, sizeof(text), "%d", level);
        edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, "player", "level", text);
    }
    return 1;
}

static void
acct_save_stat(
    struct acct_values* values,
    struct acct_edit* edit,
    int stat,
    int boosted,
    int xp_tenths)
{
    char key[16];
    char text[48];
    snprintf(key, sizeof(key), "%d", stat);
    snprintf(text, sizeof(text), "%d %d", boosted, xp_tenths);
    edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, "stats", key, text);
}

static int
acct_edit_stats(
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    const char* field,
    const char* value)
{
    char name[64];
    const char* dot;
    int xp_form = 0;
    int stat;
    int a = 0;
    int b = 0;
    int c = 0;

    dot = strchr(field, '.');
    if( dot )
    {
        snprintf(name, sizeof(name), "%.*s", (int)(dot - field), field);
        if( strcmp(dot + 1, "xp") != 0 )
            return acct_edit_refuse(edit, "stats.<stat>.xp is the only suffix (got '%s')", dot + 1);
        xp_form = 1;
    }
    else
        snprintf(name, sizeof(name), "%s", field);
    if( strcmp(name, "all") == 0 )
    {
        if( xp_form )
            return acct_edit_refuse(edit, "stats.all takes max or reset");
        if( strcmp(value, "max") == 0 )
        {
            snprintf(edit->what, sizeof(edit->what), "every stat 99");
            if( online )
                acct_edit_cheat(edit, "maxstats");
            else
                for( stat = 0; stat < TORIRSMAPED_ACCT_STATS; stat++ )
                    acct_save_stat(values, edit, stat, 99, ToriRSMapEd_AcctXpForLevel(99) * 10);
            return 1;
        }
        if( strcmp(value, "reset") == 0 )
        {
            snprintf(edit->what, sizeof(edit->what), "every stat back to a fresh character's");
            for( stat = 0; stat < TORIRSMAPED_ACCT_STATS; stat++ )
            {
                if( online )
                    acct_edit_cheat(edit, "setlevel %d %d", stat, stat == 3 ? 10 : 1);
                else
                {
                    char key[16];
                    snprintf(key, sizeof(key), "%d", stat);
                    edit->save_changed |= ToriRSMapEd_AcctSaveRemove(&values->save, "stats", key);
                }
            }
            return 1;
        }
        return acct_edit_refuse(edit, "stats.all takes max or reset (got '%s')", value);
    }
    stat = ToriRSMapEd_AcctStatFind(name);
    if( stat < 0 )
        return acct_edit_refuse(edit, "no stat is named '%s'", name);
    if( acct_ints(value, &a, &b, &c) != 1 )
        return acct_edit_refuse(edit, "stats.%s takes one number (got '%s')", name, value);
    if( xp_form )
    {
        int current_boosted;
        int current_xp_tenths;
        if( a < 0 || a > 200000000 )
            return acct_edit_refuse(edit, "xp is 0..200000000 (got %d)", a);
        snprintf(edit->what, sizeof(edit->what), "%s xp %d (level %d)", ToriRSMapEd_AcctStatName(stat), a,
            ToriRSMapEd_AcctLevelForXp(a));
        if( online )
        {
            acct_values_stat(values, stat, &current_boosted, &current_xp_tenths);
            if( !values->have )
                return acct_edit_refuse(edit, "online, xp only grows (::xp adds): refresh first, or set the level");
            if( a * 10 < current_xp_tenths )
                return acct_edit_refuse(edit, "online, xp only grows (::xp adds): %s has %d, set the level instead",
                    ToriRSMapEd_AcctStatName(stat), current_xp_tenths / 10);
            if( a * 10 == current_xp_tenths )
                return acct_edit_refuse(edit, "%s already has %d xp", ToriRSMapEd_AcctStatName(stat), a);
            acct_edit_cheat(edit, "xp %s %d", ToriRSMapEd_AcctStatName(stat), a - current_xp_tenths / 10);
            return 1;
        }
        acct_save_stat(values, edit, stat, ToriRSMapEd_AcctLevelForXp(a), a * 10);
        return 1;
    }
    if( a < 1 || a > 99 )
        return acct_edit_refuse(edit, "a level is 1..99 (got %d)", a);
    snprintf(edit->what, sizeof(edit->what), "%s level %d", ToriRSMapEd_AcctStatName(stat), a);
    if( online )
        acct_edit_cheat(edit, "setlevel %s %d", ToriRSMapEd_AcctStatName(stat), a);
    else
        acct_save_stat(values, edit, stat, a, ToriRSMapEd_AcctXpForLevel(a) * 10);
    return 1;
}

static int
acct_edit_var(
    struct acct_state* state,
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    int kind_hint,
    const char* name,
    const char* value)
{
    struct ToriRSMapEd* maped = state->maped;
    int kind;
    int id;
    int a = 0;
    int b = 0;
    int c = 0;
    char var_name[96];

    if( !acct_var_find(maped, kind_hint, name, &kind, &id) )
    {
        if( maped->catalog && !ToriRSMapEdCatalog_Built(maped->catalog) )
            return acct_edit_refuse(edit, "the catalog is still indexing the content: name '%s' cannot be resolved yet", name);
        return acct_edit_refuse(edit, "no %s is named '%s'", kind_hint == 1 ? "varp" : kind_hint == 2 ? "varbit" : "varp or varbit", name);
    }
    if( acct_ints(value, &a, &b, &c) != 1 )
        return acct_edit_refuse(edit, "a var takes one integer (got '%s')", value);
    acct_var_name(maped, kind, id, var_name, sizeof(var_name));
    snprintf(edit->what, sizeof(edit->what), "%s %d%s%s = %d", kind == 2 ? "varbit" : "varp", id,
        var_name[0] ? " " : "", var_name, a);
    if( online )
    {
        if( !var_name[0] )
            return acct_edit_refuse(edit, "::setvar takes a name and the catalog has none for %s %d",
                kind == 2 ? "varbit" : "varp", id);
        acct_edit_cheat(edit, "setvar %s %d", var_name, a);
        return 1;
    }
    if( kind == 1 )
    {
        char key[128];
        char text[16];
        if( !acct_token_key(maped, TORIRSMAPED_CATALOG_VARP, &values->save, "varps", id, key, sizeof(key)) )
            return acct_edit_unnamed(maped, edit, "varp", id);
        snprintf(text, sizeof(text), "%d", a);
        if( a == 0 )
            edit->save_changed |= ToriRSMapEd_AcctSaveRemove(&values->save, "varps", key);
        else
            edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, "varps", key, text);
        return 1;
    }
    {
        int varp;
        int start;
        int end;
        uint32_t mask;
        uint32_t old;
        uint32_t fresh;
        char key[128];
        char text[16];
        if( !acct_varbit_def(maped, id, &varp, &start, &end) )
            return acct_edit_refuse(edit, "varbit %d: the catalog has no basevar/startbit/endbit for it (indexing?)", id);
        mask = (end - start >= 31) ? 0xffffffffu : ((1u << (end - start + 1)) - 1u);
        if( (uint32_t)a > mask )
            return acct_edit_refuse(edit, "varbit %d holds %d bit(s): at most %u (got %d)", id, end - start + 1, mask, a);
        old = (uint32_t)acct_values_varp(maped, values, varp);
        fresh = (old & ~(mask << start)) | (((uint32_t)a & mask) << start);
        if( !acct_token_key(maped, TORIRSMAPED_CATALOG_VARP, &values->save, "varps", varp, key, sizeof(key)) )
            return acct_edit_unnamed(maped, edit, "varp", varp);
        snprintf(text, sizeof(text), "%d", (int)fresh);
        if( fresh == 0 )
            edit->save_changed |= ToriRSMapEd_AcctSaveRemove(&values->save, "varps", key);
        else
            edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, "varps", key, text);
        snprintf(edit->what + strlen(edit->what), sizeof(edit->what) - strlen(edit->what), " (varp %d bits %d..%d)",
            varp, start, end);
        return 1;
    }
}

static int
acct_edit_items(
    struct acct_state* state,
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    const char* section,
    const char* field,
    const char* value)
{
    int const slot_max = strcmp(section, "inv") == 0 ? TORIRSMAPED_ACCT_INV_SLOTS
                         : strcmp(section, "worn") == 0 ? TORIRSMAPED_ACCT_WORN_SLOTS
                                                        : TORIRSMAPED_ACCT_BANK_SLOTS;
    char* end = NULL;
    long slot;
    char key[16];

    if( strcmp(field, "clear") == 0 )
    {
        char var_section[32];
        snprintf(edit->what, sizeof(edit->what), "%s emptied",
            strcmp(section, "inv") == 0 ? "backpack" : strcmp(section, "worn") == 0 ? "equipment" : "bank");
        if( online )
        {
            if( strcmp(section, "inv") != 0 )
                return acct_edit_refuse(edit, "online only the backpack clears (::clearinv): empty %s when the account is offline",
                    strcmp(section, "worn") == 0 ? "the equipment" : "the bank");
            acct_edit_cheat(edit, "clearinv");
            return 1;
        }
        snprintf(var_section, sizeof(var_section), "%s_var", section);
        {
            char k[64];
            char v[128];
            while( ToriRSMapEd_AcctSaveNth(&values->save, section, 0, k, sizeof(k), v, sizeof(v)) )
            {
                ToriRSMapEd_AcctSaveRemove(&values->save, section, k);
                edit->save_changed = 1;
            }
            while( ToriRSMapEd_AcctSaveNth(&values->save, var_section, 0, k, sizeof(k), v, sizeof(v)) )
                ToriRSMapEd_AcctSaveRemove(&values->save, var_section, k);
        }
        return 1;
    }
    slot = strtol(field, &end, 10);
    if( !end || end == field || *end != '\0' || slot < 0 || slot >= slot_max )
        return acct_edit_refuse(edit, "%s.<slot> is 0..%d (got '%s')", section, slot_max - 1, field);
    snprintf(key, sizeof(key), "%ld", slot);
    if( strcmp(value, "-") == 0 )
    {
        snprintf(edit->what, sizeof(edit->what), "%s slot %ld emptied", section, slot);
        if( online )
            return acct_edit_refuse(edit, "no cheat empties one slot online: drop it in the client, or edit when offline");
        edit->save_changed |= ToriRSMapEd_AcctSaveRemove(&values->save, section, key);
        return 1;
    }
    {
        char obj_text[96] = "";
        int count = 1;
        int obj;
        char obj_name[96];
        if( !acct_item_value(value, obj_text, sizeof(obj_text), &count) )
            return acct_edit_refuse(edit, "%s.<slot> takes <obj id|#id|name> [count] or - (got '%s')", section, value);
        {
            int record = -1;
            char why[512];
            enum acct_obj_found found =
                acct_obj_find(state->maped, obj_text, &obj, obj_name, sizeof(obj_name), &record, why, sizeof(why));
            if( found == ACCT_OBJ_AMBIGUOUS )
                return acct_edit_refuse(edit, "%s", why);
            if( found == ACCT_OBJ_NONE )
            {
                if( obj_text[0] == '#' )
                    return acct_edit_refuse(edit, "#<id> takes a number (got '%s')", obj_text);
                if( state->maped->catalog && !ToriRSMapEdCatalog_Built(state->maped->catalog) )
                    return acct_edit_refuse(edit, "the catalog is still indexing: name '%s' cannot be resolved yet (an id works)", obj_text);
                return acct_edit_refuse(edit, "no obj is named '%s'", obj_text);
            }
            /* A worn slot takes only what the game wears there: the obj's
             * primary wear position is the slot (wearpos2 / wearpos3 are
             * positions it covers, not slots). Unknown to the catalog (an
             * id before the index is built) passes. */
            if( strcmp(section, "worn") == 0 && record >= 0 )
            {
                int const wearpos = acct_obj_wearpos(state->maped, record);
                if( wearpos < 0 )
                    return acct_edit_refuse(edit, "%s (%d) has no wear position: it cannot be worn", obj_name, obj);
                if( wearpos != (int)slot )
                    return acct_edit_refuse(edit, "%s (%d) is worn in slot %d (%s), not %ld (%s)", obj_name, obj, wearpos,
                        acct_worn_slot_name(wearpos), slot, acct_worn_slot_name((int)slot));
            }
        }
        edit->obj = obj;
        edit->count = count;
        snprintf(edit->what, sizeof(edit->what), "%s slot %ld = %s%s%d x%d", section, slot, obj_name, obj_name[0] ? " " : "",
            obj, count);
        if( online )
        {
            if( strcmp(section, "bank") == 0 )
                return acct_edit_refuse(edit, "no cheat banks an item online: edit the bank when the account is offline");
            acct_edit_cheat(edit, "item %d %d", obj, count);
            if( strcmp(section, "worn") == 0 )
                acct_edit_cheat(edit, "wield %d", obj);
            snprintf(edit->what + strlen(edit->what), sizeof(edit->what) - strlen(edit->what),
                " (online: into the first free backpack slot%s)", strcmp(section, "worn") == 0 ? ", then wielded" : "");
            return 1;
        }
        {
            char text[160];
            if( !acct_item_text(state->maped, obj, count, text, sizeof(text)) )
                return acct_edit_unnamed(state->maped, edit, "obj", obj);
            edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, section, key, text);
        }
        return 1;
    }
}

static int
acct_edit_quests(
    struct acct_state* state,
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    const char* field,
    const char* value)
{
    int mark;

    acct_quests_load(state);
    /* A batch: `quests.list complete|mark <dbrow> <dbrow> ...`, one cheat
     * each (the panel's "Complete shown"). */
    if( strcmp(field, "list") == 0 )
    {
        char verb[16] = "";
        const char* scan = value;
        int n = 0;
        int skipped = 0;
        if( sscanf(value, "%15s", verb) != 1 || (strcmp(verb, "complete") != 0 && strcmp(verb, "mark") != 0) )
            return acct_edit_refuse(edit, "quests.list takes complete|mark then dbrows (got '%s')", value);
        scan += strlen(verb);
        edit->queue_only = 1;
        for( ;; )
        {
            char dbrow[64];
            int used = 0;
            int found = 0;
            if( sscanf(scan, "%63s%n", dbrow, &used) != 1 )
                break;
            scan += used;
            for( int i = 0; i < state->quest_count; i++ )
                if( strcmp(state->quests[i].dbrow, dbrow) == 0 && state->quests[i].constant[0] )
                {
                    acct_edit_cheat(edit, "%s %s", verb[0] == 'm' ? "questmark" : "complete", dbrow);
                    found = 1;
                    n++;
                    break;
                }
            skipped += !found;
        }
        if( n == 0 )
            return acct_edit_refuse(edit, "quests.list named no quest with a ::complete arm");
        snprintf(edit->what, sizeof(edit->what), "%d quest(s) %s%s", n, verb[0] == 'm' ? "marked complete" : "completed",
            skipped ? " (some had no ::complete arm and were skipped)" : "");
        return 1;
    }
    if( strcmp(value, "reset") == 0 )
    {
        for( int i = 0; i < state->quest_count; i++ )
            if( strcmp(state->quests[i].dbrow, field) == 0 )
            {
                const struct ToriRSMapEdAcctQuest* quest = &state->quests[i];
                int const var_id = acct_quest_var_id(state->maped, quest);
                char id[16];
                if( quest->var_kind == 0 )
                    return acct_edit_refuse(edit, "%s's state goes through a proc: there is no var to reset", field);
                if( var_id < 0 )
                    return acct_edit_refuse(edit, "%s's var %s is not in the catalog", field, quest->var);
                snprintf(id, sizeof(id), "%d", var_id);
                if( !acct_edit_var(state, edit, values, online, quest->var_kind, id, "0") )
                    return 0;
                snprintf(edit->what, sizeof(edit->what), "%s reset (its %s %d to 0)", quest->display,
                    quest->var_kind == 1 ? "varp" : "varbit", var_id);
                return 1;
            }
        return acct_edit_refuse(edit, "no quest row is named '%s'", field);
    }
    if( strcmp(value, "complete") == 0 )
        mark = 0;
    else if( strcmp(value, "mark") == 0 )
        mark = 1;
    else
        return acct_edit_refuse(edit, "quests.<dbrow> takes complete, mark or reset (got '%s')", value);
    edit->queue_only = 1;
    if( strcmp(field, "all") == 0 )
    {
        int n = 0;
        if( !mark )
            return acct_edit_refuse(edit, "quests.all takes mark only (::complete pays quest points per quest)");
        for( int i = 0; i < state->quest_count; i++ )
            if( state->quests[i].constant[0] )
            {
                acct_edit_cheat(edit, "questmark %s", state->quests[i].dbrow);
                n++;
            }
        snprintf(edit->what, sizeof(edit->what), "%d quest(s) marked complete", n);
        return n > 0 ? 1 : acct_edit_refuse(edit, "the quest index has no ::complete arms (no quest_cheat.rs2?)");
    }
    for( int i = 0; i < state->quest_count; i++ )
        if( strcmp(state->quests[i].dbrow, field) == 0 )
        {
            if( !state->quests[i].constant[0] )
                return acct_edit_refuse(edit, "%s has no ::complete arm in quest_cheat.rs2", field);
            acct_edit_cheat(edit, "%s %s", mark ? "questmark" : "complete", field);
            snprintf(edit->what, sizeof(edit->what), "%s %s", state->quests[i].display,
                mark ? "marked complete" : "completed (quest points paid)");
            return 1;
        }
    return acct_edit_refuse(edit, "no quest row is named '%s'", field);
}

/** `container.<inv>.<slot>` / `container.<inv>.clear`: a save's
 *  `[container.<inv>]`, offline only (no cheat reaches one). */
static int
acct_edit_container(
    struct acct_state* state,
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    const char* field,
    const char* value)
{
    char inv_text[96];
    char section[192];
    char var_section[192];
    const char* dot = strrchr(field, '.');
    const struct acct_inv* inv;
    int inv_id;
    int slots;

    if( !dot || dot == field )
        return acct_edit_refuse(edit, "container.<inv>.<slot|clear> (got 'container.%s')", field);
    snprintf(inv_text, sizeof(inv_text), "%.*s", (int)(dot - field), field);
    inv = acct_inv_find(state, inv_text);
    if( inv )
        inv_id = inv->id;
    else
    {
        /* A number, or a name no inv record sizes (pack/<rev>/inv.pack). */
        inv_id = acct_token_id(state->maped, TORIRSMAPED_CATALOG_INV, inv_text);
        if( inv_id < 0 )
            return acct_edit_refuse(edit, "no inv is named '%s' (no inv record states it)", inv_text);
    }
    if( online )
        return acct_edit_refuse(edit, "no cheat edits a container online: edit it when the account is offline");
    slots = acct_container_slots(state, inv_id);
    if( !acct_container_sections(state->maped, &values->save, inv_id, section, sizeof(section), var_section,
            sizeof(var_section)) )
        return acct_edit_unnamed(state->maped, edit, "inv", inv_id);
    if( strcmp(dot + 1, "clear") == 0 )
    {
        char k[64];
        char v[128];
        while( ToriRSMapEd_AcctSaveNth(&values->save, section, 0, k, sizeof(k), v, sizeof(v)) )
        {
            ToriRSMapEd_AcctSaveRemove(&values->save, section, k);
            edit->save_changed = 1;
        }
        while( ToriRSMapEd_AcctSaveNth(&values->save, var_section, 0, k, sizeof(k), v, sizeof(v)) )
            ToriRSMapEd_AcctSaveRemove(&values->save, var_section, k);
        snprintf(edit->what, sizeof(edit->what), "%s emptied", inv ? inv->name : section);
        return 1;
    }
    {
        char* end = NULL;
        long slot = strtol(dot + 1, &end, 10);
        char key[16];
        if( !end || end == dot + 1 || *end != '\0' || slot < 0 || slot >= slots )
            return acct_edit_refuse(edit, "%s holds slots 0..%d (got '%s')", inv ? inv->name : section, slots - 1, dot + 1);
        snprintf(key, sizeof(key), "%ld", slot);
        if( strcmp(value, "-") == 0 )
        {
            edit->save_changed |= ToriRSMapEd_AcctSaveRemove(&values->save, section, key);
            snprintf(edit->what, sizeof(edit->what), "%s slot %ld emptied", inv ? inv->name : section, slot);
            return 1;
        }
        {
            char obj_text[96] = "";
            char obj_name[96];
            char text[160];
            int count = 1;
            int obj;
            if( !acct_item_value(value, obj_text, sizeof(obj_text), &count) )
                return acct_edit_refuse(edit, "container.<inv>.<slot> takes <obj id|#id|name> [count] or - (got '%s')", value);
            {
                int record = -1;
                char why[512];
                enum acct_obj_found found =
                    acct_obj_find(state->maped, obj_text, &obj, obj_name, sizeof(obj_name), &record, why, sizeof(why));
                if( found == ACCT_OBJ_AMBIGUOUS )
                    return acct_edit_refuse(edit, "%s", why);
                if( found == ACCT_OBJ_NONE )
                    return acct_edit_refuse(edit, "no obj is named '%s'", obj_text);
            }
            edit->obj = obj;
            edit->count = count;
            if( !acct_item_text(state->maped, obj, count, text, sizeof(text)) )
                return acct_edit_unnamed(state->maped, edit, "obj", obj);
            edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, section, key, text);
            snprintf(edit->what, sizeof(edit->what), "%s slot %ld = %s%s%d x%d", inv ? inv->name : section, slot, obj_name,
                obj_name[0] ? " " : "", obj, count);
            return 1;
        }
    }
}

/** `loadout <name>`: the loadout's worn items and backpack replace the
 *  account's (torirs_maped_accounts.h, ACCOUNT_SET). */
static int
acct_edit_loadout(
    struct acct_state* state,
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    const char* value)
{
    static struct acct_loadout_item items[TORIRSMAPED_ACCT_WORN_SLOTS + TORIRSMAPED_ACCT_INV_SLOTS];
    char name[64];
    int count;
    int worn = 0;
    int inv = 0;

    ToriRSMapEd_AcctLoadoutName(value, name, sizeof(name));
    count = name[0] ? acct_loadout_items(state, name, items, (int)(sizeof(items) / sizeof(items[0]))) : -1;
    if( count < 0 )
        return acct_edit_refuse(edit, "no loadout is named '%s'", value);
    for( int i = 0; i < count; i++ )
    {
        worn += items[i].section == 1;
        inv += items[i].section == 0;
    }
    if( online )
    {
        int kept = 0;
        acct_edit_cheat(edit, "clearinv");
        for( int i = 0; i < count; i++ )
            if( items[i].section == 1 )
            {
                acct_edit_cheat(edit, "item %d %d", items[i].obj, items[i].count);
                acct_edit_cheat(edit, "wield %d", items[i].obj);
            }
        acct_edit_cheat(edit, "clearinv");
        for( int i = 0; i < count; i++ )
            if( items[i].section == 0 )
                acct_edit_cheat(edit, "item %d %d", items[i].obj, items[i].count);
        /* No cheat empties a worn slot: one the loadout leaves empty keeps
         * whatever the account wears there. */
        for( int slot = 0; slot < TORIRSMAPED_ACCT_WORN_SLOTS; slot++ )
        {
            char key[16];
            char text[64];
            int covered = 0;
            snprintf(key, sizeof(key), "%d", slot);
            if( !ToriRSMapEd_AcctSaveGet(&values->save, "worn", key, text, sizeof(text)) )
                continue;
            for( int i = 0; i < count; i++ )
                covered |= items[i].section == 1 && items[i].slot == slot;
            kept += !covered;
        }
        snprintf(edit->what, sizeof(edit->what), "loadout %s: %d worn, %d in the backpack%s", name, worn, inv,
            kept ? "; worn slots the loadout leaves empty keep their items (no cheat empties one)" : "");
        return 1;
    }
    {
        static const char* const sections[4] = { "worn", "inv", "worn_var", "inv_var" };
        char k[64];
        char v[128];
        for( int i = 0; i < 4; i++ )
            while( ToriRSMapEd_AcctSaveNth(&values->save, sections[i], 0, k, sizeof(k), v, sizeof(v)) )
            {
                ToriRSMapEd_AcctSaveRemove(&values->save, sections[i], k);
                edit->save_changed = 1;
            }
    }
    for( int i = 0; i < count; i++ )
    {
        char key[16];
        char text[160];
        snprintf(key, sizeof(key), "%d", items[i].slot);
        if( !acct_item_text(state->maped, items[i].obj, items[i].count, text, sizeof(text)) )
            return acct_edit_unnamed(state->maped, edit, "obj", items[i].obj);
        edit->save_changed |= ToriRSMapEd_AcctSaveSet(&values->save, items[i].section ? "worn" : "inv", key, text);
    }
    snprintf(edit->what, sizeof(edit->what), "loadout %s: %d worn, %d in the backpack", name, worn, inv);
    return 1;
}

/** Resolve one SET into `edit`. 0 with edit->why on a refusal. */
static int
acct_edit_resolve(
    struct acct_state* state,
    struct acct_edit* edit,
    struct acct_values* values,
    int online,
    const char* key,
    const char* value)
{
    char section[32];
    const char* field;
    const char* dot = strchr(key, '.');

    if( dot )
    {
        snprintf(section, sizeof(section), "%.*s", (int)(dot - key), key);
        field = dot + 1;
    }
    else
    {
        snprintf(section, sizeof(section), "%s", key);
        field = "";
    }
    if( strcmp(section, "player") == 0 )
    {
        int x = acct_values_int(values, "player", "x", 0);
        int z = acct_values_int(values, "player", "z", 0);
        int level = acct_values_int(values, "player", "level", 0);
        int a = 0;
        int b = 0;
        int c = 0;
        int n = acct_ints(value, &a, &b, &c);
        if( strcmp(field, "pos") == 0 )
        {
            if( n != 3 )
                return acct_edit_refuse(edit, "player.pos takes <x> <z> <level> (got '%s')", value);
            return acct_edit_position(edit, values, online, a, b, c);
        }
        if( n != 1 )
            return acct_edit_refuse(edit, "player.%s takes one number (got '%s')", field, value);
        if( strcmp(field, "x") == 0 )
            x = a;
        else if( strcmp(field, "z") == 0 )
            z = a;
        else if( strcmp(field, "level") == 0 )
            level = a;
        else
            return acct_edit_refuse(edit, "player.<x|z|level|pos> (got '%s')", field);
        return acct_edit_position(edit, values, online, x, z, level);
    }
    if( strcmp(section, "stats") == 0 )
        return acct_edit_stats(edit, values, online, field, value);
    if( strcmp(section, "varps") == 0 )
        return acct_edit_var(state, edit, values, online, 1, field, value);
    if( strcmp(section, "varbits") == 0 )
        return acct_edit_var(state, edit, values, online, 2, field, value);
    if( strcmp(section, "vars") == 0 )
        return acct_edit_var(state, edit, values, online, 0, field, value);
    if( strcmp(section, "inv") == 0 || strcmp(section, "worn") == 0 || strcmp(section, "bank") == 0 )
        return acct_edit_items(state, edit, values, online, section, field, value);
    if( strcmp(section, "quests") == 0 )
        return acct_edit_quests(state, edit, values, online, field, value);
    if( strcmp(section, "container") == 0 )
        return acct_edit_container(state, edit, values, online, field, value);
    if( strcmp(section, "loadout") == 0 && !field[0] )
        return acct_edit_loadout(state, edit, values, online, value);
    if( strcmp(section, "cheat") == 0 )
    {
        const char* line = value;
        while( *line == ' ' )
            line++;
        if( line[0] == ':' && line[1] == ':' )
            line += 2;
        if( !line[0] )
            return acct_edit_refuse(edit, "cheat takes the line to run");
        edit->queue_only = 1;
        acct_edit_cheat(edit, "%s", line);
        snprintf(edit->what, sizeof(edit->what), "::%s", line);
        return 1;
    }
    if( strcmp(section, "refresh") == 0 )
    {
        snprintf(edit->what, sizeof(edit->what), "refresh");
        return 1;
    }
    return acct_edit_refuse(edit,
        "unknown key '%s' (player, stats, varps, varbits, vars, inv, worn, bank, container, loadout, quests, cheat, refresh)",
        key);
}

/** Send one cheat for `row` on the control link; 1 when it went. */
static int
acct_send_cheat(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdJobsPlayer* row,
    const char* line)
{
    struct ToriRSMapEdBuf payload;
    int ok;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutString(&payload, row->account);
    ToriRSMapEd_PutString(&payload, line);
    ok = live_send(maped, TORIRSMAPED_CTL_CHEAT, &payload);
    ToriRSMapEd_BufFree(&payload);
    return ok;
}

static int
acct_make_save(
    struct acct_state* state,
    const char* live,
    const char* source,
    const char* file,
    const char* display,
    const char* password,
    char* why,
    size_t why_size);

/**
 * The play account before its first login has no save. An offline edit of
 * it (Place player above all) seeds the save from the session's play fixture,
 * as the play client's first start would (play_copy_fixture), instead of
 * refusing "no save" -- the owner placed the player on a fresh session and got
 * nothing but the refusal (2026-11-06). 1 when `file` is the play account
 * and its save now exists; 0 otherwise (`why` says what failed, "" when
 * `file` is simply not the play account).
 */
static int
acct_seed_play_save(
    struct acct_state* state,
    const char* live,
    const char* file,
    char* why,
    size_t why_size)
{
    struct ToriRSMapEd* maped = state->maped;
    char play[64];
    char user[16];
    char pass[24];
    const char* fixture;

    why[0] = '\0';
    acct_play_file(maped, play, sizeof(play));
    jobs_play_account(maped->jobs, user, sizeof(user), pass, sizeof(pass));
    if( strcmp(play, file) != 0 || !user[0] )
        return 0;
    /* A fixture the session names but does not have: a new character, as the
     * play client's first start would make. */
    fixture = maped->jobs->setup.play_fixture;
    if( fixture[0] && access(fixture, F_OK) != 0 )
        fixture = "";
    return acct_make_save(state, live, fixture, file, user, pass, why, why_size);
}

/* acct_handle_set's work, its cheat lines written into `cheats`. */
static void
acct_handle_set_with(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    const char* name,
    const char* key,
    const char* value,
    char (*cheats)[200])
{
    struct ToriRSMapEd* maped = state->maped;
    char live[ACCT_PATH_MAX];
    char file[64];
    const struct ToriRSMapEdJobsPlayer* row;
    struct acct_values values;
    struct acct_edit edit;
    int online;
    int seeded = 0;

    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_UNSUPPORTED, name, "no session is bound (torirsmaped --live-dir)");
        return;
    }
    ToriRSMapEd_AcctFileName(name, file, sizeof(file));
    if( !file[0] )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, name, "'%s' is not an account name", name);
        return;
    }
    row = acct_online_row(maped, file);
    online = row != NULL;
    if( !acct_values_load(state, live, file, row, &values) && !online )
    {
        char why[512];
        ToriRSMapEd_AcctSaveFree(&values.save);
        if( !acct_seed_play_save(state, live, file, why, sizeof(why)) )
        {
            if( why[0] )
                acct_status(maped, session, request, EDITOR_HOST_IO_ERROR, file, "%s", why);
            else
                acct_status(maped, session, request, EDITOR_HOST_ABSENT, file, "no save %s/saves/%s.ini", live, file);
            return;
        }
        if( !acct_values_load(state, live, file, row, &values) )
        {
            ToriRSMapEd_AcctSaveFree(&values.save);
            acct_status(maped, session, request, EDITOR_HOST_ABSENT, file, "no save %s/saves/%s.ini", live, file);
            return;
        }
        seeded = 1;
    }
    memset(&edit, 0, sizeof(edit));
    edit.cheats = cheats;
    edit.obj = -1;
    if( !acct_edit_resolve(state, &edit, &values, online, key, value) )
    {
        ToriRSMapEd_AcctSaveFree(&values.save);
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, file, "%s", edit.why);
        return;
    }
    if( online )
    {
        int sent = 0;
        for( int i = 0; i < edit.cheat_count; i++ )
            sent += acct_send_cheat(maped, row, edit.cheats[i]);
        if( edit.cheat_count > 0 && sent < edit.cheat_count )
        {
            ToriRSMapEd_AcctSaveFree(&values.save);
            acct_status(maped, session, request, EDITOR_HOST_IO_ERROR, file, "the control link dropped: %d of %d cheat(s) sent",
                sent, edit.cheat_count);
            return;
        }
        (void)acct_refresh_request(state, live, file, row);
        if( edit.cheat_count == 0 )
            acct_status(maped, session, request, EDITOR_HOST_OK, file, "online: asked %s for a checkpoint", row->account);
        else if( edit.cheat_count == 1 )
            acct_status_edit(maped, session, request, EDITOR_HOST_OK, file, &edit, "online: ::%s for %s (%s)", edit.cheats[0],
                row->account, edit.what);
        else
            acct_status_edit(maped, session, request, EDITOR_HOST_OK, file, &edit, "online: ::%s and %d more for %s (%s)",
                edit.cheats[0], edit.cheat_count - 1, row->account, edit.what);
    }
    else if( edit.queue_only )
    {
        int queued = 0;
        for( int i = 0; i < edit.cheat_count; i++ )
            queued += acct_queue_add(state, file, edit.cheats[i]);
        if( queued > 0 )
            acct_registry_write(state);
        if( queued < edit.cheat_count )
            acct_status(maped, session, request, EDITOR_HOST_REFUSED, file,
                "the queue holds %d lines; %d of %d queued", TORIRSMAPED_ACCT_QUEUE_MAX, queued, edit.cheat_count);
        else
            acct_status(maped, session, request, EDITOR_HOST_OK, file, "queued for %s's next login: %s (%d line%s)",
                file, edit.what, queued, queued == 1 ? "" : "s");
    }
    else
    {
        char path[ACCT_PATH_MAX];
        acct_save_path(live, file, path, sizeof(path));
        if( edit.save_changed && !ToriRSMapEd_AcctSaveWrite(&values.save, path) )
        {
            ToriRSMapEd_AcctSaveFree(&values.save);
            acct_status(maped, session, request, EDITOR_HOST_IO_ERROR, file, "cannot write %s: %s", path, strerror(errno));
            return;
        }
        acct_status_edit(maped, session, request, EDITOR_HOST_OK, file, &edit, "offline: %s saves/%s.ini (%s%s)",
            edit.save_changed ? "wrote" : "no change to", file, edit.what,
            seeded ? "; the play account's first save, from the session's fixture" : "");
    }
    ToriRSMapEd_AcctSaveFree(&values.save);
    acct_broadcast_view(state, NULL, file);
    acct_broadcast_list(state, NULL);
}

/** ACCOUNT_SET / ACCOUNT_PLACE. The cheat lines (~78 KB) are made per
 *  request, not a static every process carries. */
static void
acct_handle_set(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    const char* name,
    const char* key,
    const char* value)
{
    char (*cheats)[200] = ToriMem_Calloc(ToriMem_Editor(), ACCT_EDIT_CHEATS_MAX, sizeof(*cheats));

    assert(cheats);
    acct_handle_set_with(state, session, request, name, key, value, cheats);
    ToriMem_Free(ToriMem_Editor(), cheats);
}

/* ---- create, duplicate, delete, use -------------------------------------------- */

/** Write `file`'s save from `source` with `name = <display>`; drop any
 *  stale password record so the first login claims `password`. */
static int
acct_make_save(
    struct acct_state* state,
    const char* live,
    const char* source,
    const char* file,
    const char* display,
    const char* password,
    char* why,
    size_t why_size)
{
    struct ToriRSMapEdAcctSave save;
    char path[ACCT_PATH_MAX];
    char dir[ACCT_PATH_MAX];

    ToriRSMapEd_AcctSaveInit(&save);
    if( source[0] && !ToriRSMapEd_AcctSaveLoad(&save, source) )
    {
        snprintf(why, why_size, "cannot read %s: %s", source, strerror(errno));
        return 0;
    }
    if( !source[0] )
    {
        static const char fresh[] = "; ToriRSMapEd account (a new character).\n";
        ToriRSMapEd_AcctSaveParse(&save, fresh, sizeof(fresh) - 1);
        ToriRSMapEd_AcctSaveSet(&save, "player", "version", "1");
    }
    ToriRSMapEd_AcctSaveSet(&save, "player", "name", display);
    ToriRSMapEd_AcctSaveRemove(&save, "player", "display_name");
    snprintf(dir, sizeof(dir), "%s/saves", live);
    acct_mkdirs(dir);
    acct_save_path(live, file, path, sizeof(path));
    if( !ToriRSMapEd_AcctSaveWrite(&save, path) )
    {
        ToriRSMapEd_AcctSaveFree(&save);
        snprintf(why, why_size, "cannot write %s: %s", path, strerror(errno));
        return 0;
    }
    ToriRSMapEd_AcctSaveFree(&save);
    acct_record_path(live, file, path, sizeof(path));
    (void)unlink(path);
    ToriRSMapEd_AcctSaveSet(&state->registry, "passwords", file, password);
    acct_registry_write(state);
    return 1;
}

static void
acct_handle_create(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    const char* name,
    const char* password,
    const char* source_name,
    int duplicate)
{
    struct ToriRSMapEd* maped = state->maped;
    char live[ACCT_PATH_MAX];
    char file[64];
    char path[ACCT_PATH_MAX];
    char source[ACCT_PATH_MAX];
    char why[512];
    const char* problem;

    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_UNSUPPORTED, name, "no session is bound (torirsmaped --live-dir)");
        return;
    }
    problem = ToriRSMapEd_AcctCredentialsProblem(name, password);
    if( problem )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, name, "%s", problem);
        return;
    }
    ToriRSMapEd_AcctFileName(name, file, sizeof(file));
    acct_save_path(live, file, path, sizeof(path));
    if( access(path, F_OK) == 0 )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, file, "there is an account %s already", file);
        return;
    }
    if( duplicate )
    {
        char source_file[64];
        ToriRSMapEd_AcctFileName(source_name, source_file, sizeof(source_file));
        acct_save_path(live, source_file, source, sizeof(source));
        if( !source_file[0] || access(source, F_OK) != 0 )
        {
            acct_status(maped, session, request, EDITOR_HOST_ABSENT, file, "no account %s to duplicate", source_name);
            return;
        }
    }
    else if( source_name[0] )
        snprintf(source, sizeof(source), "%s", source_name);
    else
        snprintf(source, sizeof(source), "%s", maped->jobs->setup.play_fixture);
    if( !acct_make_save(state, live, source, file, name, password, why, sizeof(why)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_IO_ERROR, file, "%s", why);
        return;
    }
    acct_status(maped, session, request, EDITOR_HOST_OK, file, "%s %s from %s (password set at its first login)",
        duplicate ? "duplicated as" : "created", file, source[0] ? source : "a new character");
    acct_broadcast_list(state, NULL);
    acct_broadcast_view(state, NULL, file);
}

static void
acct_handle_delete(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    const char* name)
{
    struct ToriRSMapEd* maped = state->maped;
    char live[ACCT_PATH_MAX];
    char file[64];
    char path[ACCT_PATH_MAX];
    char play[64];

    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_UNSUPPORTED, name, "no session is bound (torirsmaped --live-dir)");
        return;
    }
    ToriRSMapEd_AcctFileName(name, file, sizeof(file));
    if( !file[0] )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, name, "'%s' is not an account name", name);
        return;
    }
    if( acct_online_row(maped, file) )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, file, "%s is logged in: log it out first", file);
        return;
    }
    acct_save_path(live, file, path, sizeof(path));
    if( access(path, F_OK) != 0 )
    {
        acct_status(maped, session, request, EDITOR_HOST_ABSENT, file, "no account %s", file);
        return;
    }
    if( unlink(path) != 0 )
    {
        acct_status(maped, session, request, EDITOR_HOST_IO_ERROR, file, "cannot remove %s: %s", path, strerror(errno));
        return;
    }
    acct_record_path(live, file, path, sizeof(path));
    (void)unlink(path);
    ToriRSMapEd_AcctSaveRemove(&state->registry, "passwords", file);
    acct_queue_clear(state, file);
    acct_play_file(maped, play, sizeof(play));
    if( strcmp(play, file) == 0 && maped->jobs->setup.play_user[0] )
    {
        maped->jobs->setup.play_user[0] = '\0';
        maped->jobs->setup.play_pass[0] = '\0';
        ToriRSMapEd_AcctSaveRemove(&state->registry, "session", "play_user");
        ToriRSMapEd_AcctSaveRemove(&state->registry, "session", "play_pass");
        jobs_live_broadcast_play(maped);
    }
    acct_registry_write(state);
    acct_status(maped, session, request, EDITOR_HOST_OK, file, "deleted %s (its save, password record and queue)", file);
    acct_broadcast_list(state, NULL);
}

static void
acct_handle_use(
    struct acct_state* state,
    struct ToriRSMapEdSession* session,
    uint32_t request,
    const char* name)
{
    struct ToriRSMapEd* maped = state->maped;
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    char live[ACCT_PATH_MAX];
    char file[64];
    char path[ACCT_PATH_MAX];
    char pass[64];

    if( !acct_live_dir(maped, live, sizeof(live)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_UNSUPPORTED, name, "no session is bound (torirsmaped --live-dir)");
        return;
    }
    ToriRSMapEd_AcctFileName(name, file, sizeof(file));
    acct_save_path(live, file, path, sizeof(path));
    if( !file[0] || access(path, F_OK) != 0 )
    {
        acct_status(maped, session, request, EDITOR_HOST_ABSENT, file, "no account %s", name);
        return;
    }
    if( strlen(file) >= sizeof(jobs->setup.play_user) )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, file, "the play account name is at most %d characters",
            (int)sizeof(jobs->setup.play_user) - 1);
        return;
    }
    if( !acct_password_for(state, file, pass, sizeof(pass)) )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, file,
            "the editor knows no password for %s: make the account here (New account) to use it for RUN", file);
        return;
    }
    /* A password the session cannot hold whole would log in with its first 23
     * characters: refused, as the name is above. (One made here is 8 to 20;
     * a longer one is a hand-edited accounts.ini.) */
    if( strlen(pass) >= sizeof(jobs->setup.play_pass) )
    {
        acct_status(maped, session, request, EDITOR_HOST_REFUSED, file, "the play account's password is at most %d characters",
            (int)sizeof(jobs->setup.play_pass) - 1);
        return;
    }
    snprintf(jobs->setup.play_user, sizeof(jobs->setup.play_user), "%s", file);
    snprintf(jobs->setup.play_pass, sizeof(jobs->setup.play_pass), "%s", pass);
    ToriRSMapEd_AcctSaveSet(&state->registry, "session", "play_user", file);
    ToriRSMapEd_AcctSaveSet(&state->registry, "session", "play_pass", pass);
    acct_registry_write(state);
    acct_status(maped, session, request, EDITOR_HOST_OK, file, "RUN and Play log in as %s from now on (a running play client keeps its login)", file);
    jobs_live_broadcast_play(maped);
    acct_broadcast_list(state, NULL);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static void
handle_accounts(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    struct acct_state* state = acct_state_for(maped);
    struct ToriRSMapEdReader reader;
    char name[64];
    char a[512];
    char b[512];

    ToriRSMapEd_ReaderInit(&reader, body, length);
    ToriRSMapEd_AccountsService(maped);
    if( type == TORIRSMAPED_REQ_ACCOUNTS_LIST )
    {
        if( length != 0 )
        {
            session->alive = 0;
            return;
        }
        acct_broadcast_list(state, session);
        return;
    }
    if( type == TORIRSMAPED_REQ_ACCOUNTS_QUESTS || type == TORIRSMAPED_REQ_LOADOUTS_LIST
        || type == TORIRSMAPED_REQ_ACCOUNTS_INVS )
    {
        if( length != 0 )
        {
            session->alive = 0;
            return;
        }
        if( type == TORIRSMAPED_REQ_ACCOUNTS_QUESTS )
            acct_send_quests(state, session);
        else if( type == TORIRSMAPED_REQ_LOADOUTS_LIST )
            acct_broadcast_loadouts(state, session);
        else
            acct_send_invs(state, session);
        return;
    }
    ToriRSMapEd_GetString(&reader, name, sizeof(name));
    if( type == TORIRSMAPED_REQ_LOADOUT_DELETE )
    {
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        acct_handle_loadout_delete(state, session, type, name);
        return;
    }
    if( type == TORIRSMAPED_REQ_LOADOUT_SAVE )
    {
        ToriRSMapEd_GetString(&reader, a, sizeof(a));
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        acct_handle_loadout_save(state, session, type, name, a);
        return;
    }
    if( type == TORIRSMAPED_REQ_ACCOUNT_VIEW || type == TORIRSMAPED_REQ_ACCOUNT_DELETE
        || type == TORIRSMAPED_REQ_ACCOUNT_USE )
    {
        char file[64];
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        if( type == TORIRSMAPED_REQ_ACCOUNT_VIEW )
        {
            ToriRSMapEd_AcctFileName(name, file, sizeof(file));
            acct_broadcast_view(state, session, file[0] ? file : name);
        }
        else if( type == TORIRSMAPED_REQ_ACCOUNT_DELETE )
            acct_handle_delete(state, session, type, name);
        else
            acct_handle_use(state, session, type, name);
        return;
    }
    if( type == TORIRSMAPED_REQ_ACCOUNT_CREATE || type == TORIRSMAPED_REQ_ACCOUNT_DUPLICATE )
    {
        ToriRSMapEd_GetString(&reader, a, sizeof(a));
        ToriRSMapEd_GetString(&reader, b, sizeof(b));
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        if( type == TORIRSMAPED_REQ_ACCOUNT_CREATE )
            acct_handle_create(state, session, type, name, a, b, 0);
        else
            acct_handle_create(state, session, type, a, b, name, 1);
        return;
    }
    if( type == TORIRSMAPED_REQ_ACCOUNT_SET )
    {
        ToriRSMapEd_GetString(&reader, a, sizeof(a));
        ToriRSMapEd_GetString(&reader, b, sizeof(b));
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        acct_handle_set(state, session, type, name, a, b);
        return;
    }
    if( type == TORIRSMAPED_REQ_ACCOUNT_PLACE )
    {
        int32_t x = (int32_t)ToriRSMapEd_GetU32(&reader);
        int32_t z = (int32_t)ToriRSMapEd_GetU32(&reader);
        int32_t level = (int32_t)ToriRSMapEd_GetU32(&reader);
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        snprintf(a, sizeof(a), "%d %d %d", x, z, level);
        acct_handle_set(state, session, type, name, "player.pos", a);
        return;
    }
    TORIRS_ERR("torirsmaped: accounts: unknown request %u -- closing\n", type);
    session->alive = 0;
}

/* ------------------------------------------------------------------ */
/* Service                                                             */
/* ------------------------------------------------------------------ */

void
ToriRSMapEd_AccountsService(struct ToriRSMapEd* maped)
{
    struct acct_state* state;
    struct ToriRSMapEdJobs* jobs;
    char live[ACCT_PATH_MAX];
    time_t const now = time(NULL);
    int list_changed = 0;

    assert(maped);
    assert(maped->open);
    jobs = maped->jobs;
    assert(jobs);
    if( !acct_live_dir(maped, live, sizeof(live)) )
        return;
    state = acct_state_for(maped);
    if( !state->registry_loaded )
        acct_registry_load(state, live);

    /* The remembered play account, onto the session (again, if the session was
     * rebound under it). */
    {
        char user[64];
        char pass[64];
        if( ToriRSMapEd_AcctSaveGet(&state->registry, "session", "play_user", user, sizeof(user)) && user[0]
            && ToriRSMapEd_AcctSaveGet(&state->registry, "session", "play_pass", pass, sizeof(pass)) && pass[0]
            && strlen(user) < sizeof(jobs->setup.play_user) && strlen(pass) < sizeof(jobs->setup.play_pass)
            && (strcmp(jobs->setup.play_user, user) != 0 || strcmp(jobs->setup.play_pass, pass) != 0) )
        {
            snprintf(jobs->setup.play_user, sizeof(jobs->setup.play_user), "%s", user);
            snprintf(jobs->setup.play_pass, sizeof(jobs->setup.play_pass), "%s", pass);
            TORIRS_LOG("torirsmaped: accounts: the session's play account is %s (accounts.ini)\n", user);
        }
    }

    /* Logins and logouts: the server's list against what was seen. */
    {
        struct acct_seen fresh[ACCT_SEEN_MAX];
        int fresh_count = 0;
        int const attached = jobs->live_state == TORIRSMAPED_LIVE_ATTACHED && jobs->players_known;
        for( int i = 0; attached && i < jobs->player_row_count && fresh_count < ACCT_SEEN_MAX; i++ )
        {
            const struct ToriRSMapEdJobsPlayer* row = &jobs->player_rows[i];
            struct acct_seen* seen = &fresh[fresh_count++];
            int known = 0;
            memset(seen, 0, sizeof(*seen));
            snprintf(seen->account, sizeof(seen->account), "%s", row->account);
            seen->slot = row->slot;
            seen->generation = row->generation;
            seen->since = now;
            for( int j = 0; j < state->seen_count && !known; j++ )
                if( strcmp(state->seen[j].account, row->account) == 0 && state->seen[j].slot == row->slot
                    && state->seen[j].generation == row->generation )
                {
                    seen->since = state->seen[j].since;
                    seen->flushed = state->seen[j].flushed;
                    known = 1;
                }
            if( !known )
                list_changed = 1;
        }
        if( fresh_count != state->seen_count )
            list_changed = 1;
        memcpy(state->seen, fresh, sizeof(fresh));
        state->seen_count = fresh_count;
    }

    /* Queued cheats go a few seconds after the login. */
    for( int i = 0; i < state->seen_count; i++ )
    {
        struct acct_seen* seen = &state->seen[i];
        char file[64];
        char key[128];
        char line[512];
        int sent = 0;
        const struct ToriRSMapEdJobsPlayer* row;
        if( seen->flushed || now - seen->since < ACCT_FLUSH_DELAY_S )
            continue;
        seen->flushed = 1;
        ToriRSMapEd_AcctFileName(seen->account, file, sizeof(file));
        if( !file[0] || acct_queue_count(state, file) == 0 )
            continue;
        row = acct_online_row(maped, file);
        if( !row )
            continue;
        while( acct_queue_nth(state, file, 0, key, sizeof(key), line, sizeof(line)) )
        {
            if( !acct_send_cheat(maped, row, line) )
                break;
            ToriRSMapEd_AcctSaveRemove(&state->registry, "queue", key);
            sent++;
        }
        acct_registry_write(state);
        acct_status(maped, NULL, 0, EDITOR_HOST_OK, file, "%s logged in: %d queued cheat(s) sent", file, sent);
        (void)acct_refresh_request(state, live, file, row);
        list_changed = 1;
    }

    /* Checkpoints that landed, or did not. */
    for( int i = 0; i < state->snapshot_count; i++ )
    {
        struct acct_snapshot* snap = &state->snapshots[i];
        char path[ACCT_PATH_MAX];
        if( !snap->pending )
            continue;
        acct_snapshot_path(live, snap, path, sizeof(path));
        if( access(path, F_OK) == 0 )
        {
            snap->pending = 0;
            snap->have = 1;
            acct_broadcast_view(state, NULL, snap->file);
            continue;
        }
        if( now - snap->sent > ACCT_REFRESH_TIMEOUT_S )
        {
            snap->pending = 0;
            acct_status(maped, NULL, 0, EDITOR_HOST_REFUSED, snap->file,
                "%s wrote no checkpoint (in a dialogue or a fight? see the Live log): showing the last save",
                snap->file);
            acct_broadcast_view(state, NULL, snap->file);
        }
    }

    if( list_changed )
        acct_broadcast_list(state, NULL);
}
