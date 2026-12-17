/*
 * Revconfig management through the editor server (torirs_maped_revconfig.h),
 * end to end through the embed pipes and the client's ticket path: the name
 * rule against the one shared table (tools/revconfig_name_cases.txt, the
 * taken rows over a fixture tree), STATES, a dry run of New and of New from
 * run by the server (tools/revconfig_new.py as a child process; nothing is
 * written), CHANGES over a fixture tree that is a git checkout (a modified
 * square, a new spawn file, another revconfig's edit left out, the client
 * revconfig in the repository) and DISCARD (a modified file back to HEAD, a
 * new file removed, another revconfig's file refused). Plus the codec's
 * git-status reading and path rules alone.
 *
 *   revconfig_test <scratch> <repository root>
 *
 * The repository root is where tools/revconfig_new.py and its generator are
 * read from; they are copied into the fixture repository, so nothing outside
 * <scratch> is written. Needs python3 and git on PATH.
 */

#include "editor/editor_alloc.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "devstore/devstore.h"
#include "platform/launch_sessions.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_build.h"
#include "torirsmaped/torirs_maped_revconfig.h"
#include "torirsmaped/torirs_maped_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

/* A short pause while a child process runs (the test polls its job). */
static void
pause_ms(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    usleep((useconds_t)ms * 1000);
#endif
}

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s\n", what);
        g_failures++;
    }
}

static void
mkdir_p(const char* path)
{
    char buf[1400];
    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
#ifdef _WIN32
        (void)mkdir(buf);
#else
        (void)mkdir(buf, 0755);
#endif
        *p = '/';
    }
#ifdef _WIN32
    (void)mkdir(buf);
#else
    (void)mkdir(buf, 0755);
#endif
}

static void
put(
    const char* root,
    const char* relative,
    const char* text)
{
    char path[1400];
    char dir[1400];
    char* slash;
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    snprintf(dir, sizeof(dir), "%s", path);
    slash = strrchr(dir, '/');
    if( slash )
    {
        *slash = '\0';
        mkdir_p(dir);
    }
    f = fopen(path, "wb");
    if( !f || fwrite(text, 1, strlen(text), f) != strlen(text) )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fclose(f);
}

static char*
slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* data;

    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc((size_t)size + 1);
    if( !data || fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[size] = '\0';
    return data;
}

static int
exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* ---- the ticket path ------------------------------------------------------- */

static int
ask(
    struct EditorHost* host,
    uint32_t type,
    const struct ToriRSMapEdBuf* payload,
    uint8_t** out_body,
    uint32_t* out_length)
{
    uint32_t ticket;
    enum EditorHost_RequestState state = EDITOR_HOST_REQUEST_PENDING;
    const uint8_t* body = NULL;
    uint32_t length = 0;

    ticket = Editor_HostMapEdRequestBegin(host, type, payload ? ToriRSMapEd_BufPeek(payload) : NULL,
        payload ? (uint32_t)ToriRSMapEd_BufAvailable(payload) : 0, 0);
    for( int i = 0; i < 2000000 && state == EDITOR_HOST_REQUEST_PENDING; i++ )
    {
        (void)Editor_HostMapEdPump(host);
        state = Editor_HostMapEdRequestPoll(host, ticket, &body, &length);
    }
    *out_body = NULL;
    *out_length = 0;
    if( state == EDITOR_HOST_REQUEST_DONE )
    {
        *out_body = malloc(length + 1);
        if( !*out_body )
            exit(2);
        memcpy(*out_body, body, length);
        *out_length = length;
    }
    Editor_HostMapEdRequestRelease(host, ticket);
    return state == EDITOR_HOST_REQUEST_DONE;
}

static int
ask_name(
    struct EditorHost* host,
    const char* name,
    struct ToriRSMapEdRcName* out)
{
    struct ToriRSMapEdBuf payload;
    uint8_t* body;
    uint32_t length;
    int ok;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutString(&payload, name);
    ok = ask(host, TORIRSMAPED_REQ_REVCONFIG_NAME, &payload, &body, &length)
         && ToriRSMapEdRc_GetName(body, length, out);
    ToriRSMapEd_BufFree(&payload);
    free(body);
    return ok;
}

static int
ask_job(
    struct EditorHost* host,
    uint32_t op,
    const char* name,
    const char* base,
    struct ToriRSMapEdRcJob* out)
{
    struct ToriRSMapEdRcJobRequest request;
    struct ToriRSMapEdBuf payload;
    uint8_t* body;
    uint32_t length;
    int ok;

    memset(&request, 0, sizeof(request));
    request.op = op;
    snprintf(request.name, sizeof(request.name), "%s", name);
    snprintf(request.base, sizeof(request.base), "%s", base);
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEdRc_PutJobRequest(&payload, &request);
    ok = ask(host, TORIRSMAPED_REQ_REVCONFIG_JOB, &payload, &body, &length)
         && ToriRSMapEdRc_GetJob(body, length, out);
    ToriRSMapEd_BufFree(&payload);
    free(body);
    return ok;
}

/** Start job `op` and poll it to its end (up to a minute). */
static int
run_job(
    struct EditorHost* host,
    uint32_t op,
    const char* name,
    const char* base,
    struct ToriRSMapEdRcJob* out)
{
    if( !ask_job(host, op, name, base, out) )
        return 0;
    for( int i = 0; i < 6000 && out->state == TORIRSMAPED_RC_JOB_RUNNING; i++ )
    {
        pause_ms(10);
        if( !ask_job(host, TORIRSMAPED_RC_JOB_POLL, "", "", out) )
            return 0;
    }
    return 1;
}

static int
ask_changes(
    struct EditorHost* host,
    struct ToriRSMapEdRcChanges* out)
{
    struct ToriRSMapEdBuf payload;
    uint8_t* body;
    uint32_t length;
    int ok = 0;

    for( int round = 0; round < 3000; round++ )
    {
        memset(&payload, 0, sizeof(payload));
        ToriRSMapEd_PutU32(&payload, round == 0 ? 1u : 0u);
        ok = ask(host, TORIRSMAPED_REQ_REVCONFIG_CHANGES, &payload, &body, &length)
             && ToriRSMapEdRc_GetChanges(body, length, out);
        ToriRSMapEd_BufFree(&payload);
        free(body);
        if( !ok || out->state != TORIRSMAPED_RC_CHANGES_COMPUTING )
            break;
        pause_ms(10);
    }
    return ok;
}

static int
ask_discard(
    struct EditorHost* host,
    uint32_t repo,
    const char* path,
    struct ToriRSMapEdRcDiscard* out)
{
    struct ToriRSMapEdBuf payload;
    uint8_t* body;
    uint32_t length;
    int ok;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, repo);
    ToriRSMapEd_PutString(&payload, path);
    ok = ask(host, TORIRSMAPED_REQ_REVCONFIG_DISCARD, &payload, &body, &length)
         && ToriRSMapEdRc_GetDiscard(body, length, out);
    ToriRSMapEd_BufFree(&payload);
    free(body);
    return ok;
}

static const struct ToriRSMapEdRcChange*
change_of(
    const struct ToriRSMapEdRcChanges* changes,
    const char* path)
{
    for( uint32_t i = 0; i < changes->count; i++ )
        if( strcmp(changes->rows[i].path, path) == 0 )
            return &changes->rows[i];
    return NULL;
}

/* ---- the codec alone ---------------------------------------------------------- */

static void
test_codec(void)
{
    static const char status[] = " M maps/torirs/m50_50.jm2\0?? scripts/areas/edited/torirs/m50_50.spawn\0"
                                 " M maps/torirs_extras/m50_50.jm2\0M  scripts/areas/area_thistle/torirs/thing.npc\0"
                                 "?? scripts/quests/quest_thistlewick/torirs/t.rs2\0 D pack/torirs/5_maps.pack\0"
                                 "R  worldmap/areas/torirs/new.txt\0worldmap/areas/torirs/old.txt\0"
                                 "?? scripts/areas/osrs243/x.rs2\0 M configs/torirs/config_2.bin\0";
    static const char* const names[] = { "osrs1", "osrs243", "torirs", "torirs_extras" };
    struct Editor_WorldFileWorlds worlds;
    struct ToriRSMapEdRcChanges* changes = calloc(1, sizeof(*changes));
    struct ToriRSMapEdRcChanges* back = calloc(1, sizeof(*back));
    struct ToriRSMapEdBuf buf;
    const struct ToriRSMapEdRcChange* row;

    if( !changes || !back )
        exit(2);
    Editor_WorldFileWorldsSet(&worlds, names, 4);
    check(ToriRSMapEdRc_PathIsWorlds("maps/torirs/m50_50.jm2", "torirs", &worlds), "maps/torirs/ is torirs's");
    check(!ToriRSMapEdRc_PathIsWorlds("maps/torirs_extras/m50_50.jm2", "torirs", &worlds),
        "maps/torirs_extras/ is not torirs's");
    check(ToriRSMapEdRc_PathIsWorlds("scripts/quests/quest_a/torirs/b.rs2", "torirs", &worlds),
        "a feature's torirs folder is torirs's");
    check(!ToriRSMapEdRc_PathIsWorlds("scripts/areas/area_a/osrs243/a.rs2", "torirs", &worlds),
        "an official script is not torirs's");
    check(!ToriRSMapEdRc_PathIsWorlds("scripts/_unpack/torirs/all.npc", "torirs", &worlds),
        "a working dump is no world's");
    check(ToriRSMapEdRc_PathIsWorlds("worldmap/areas/torirs/x", "torirs", &worlds), "worldmap/areas/torirs/ is torirs's");
    check(!ToriRSMapEdRc_PathIsWorlds("torirs/x", "torirs", &worlds), "a top folder named torirs is not a kind's");

    ToriRSMapEdRc_ParseStatus(status, sizeof(status) - 1, TORIRSMAPED_RC_REPO_CONTENT, "torirs", &worlds, "", changes);
    check(changes->count == 7, "git status: the seven torirs rows kept, extras' and osrs243's left out");
    row = change_of(changes, "maps/torirs/m50_50.jm2");
    check(row && row->group == TORIRSMAPED_RC_GROUP_MAPS && strcmp(row->code, " M") == 0, "a modified square: maps");
    row = change_of(changes, "scripts/areas/edited/torirs/m50_50.spawn");
    check(row && row->group == TORIRSMAPED_RC_GROUP_SPAWNS && strcmp(row->code, "??") == 0, "a new spawn file: spawns");
    row = change_of(changes, "scripts/areas/area_thistle/torirs/thing.npc");
    check(row && row->group == TORIRSMAPED_RC_GROUP_CONFIGS, "a record: configs");
    row = change_of(changes, "scripts/quests/quest_thistlewick/torirs/t.rs2");
    check(row && row->group == TORIRSMAPED_RC_GROUP_SCRIPTS, "a script: scripts");
    row = change_of(changes, "configs/torirs/config_2.bin");
    check(row && row->group == TORIRSMAPED_RC_GROUP_PACK, "a world's table: pack");
    row = change_of(changes, "pack/torirs/5_maps.pack");
    check(row && row->group == TORIRSMAPED_RC_GROUP_PACK && strcmp(row->code, " D") == 0, "a deleted pack file: pack");
    check(change_of(changes, "worldmap/areas/torirs/new.txt") && !change_of(changes, "worldmap/areas/torirs/old.txt"),
        "a rename's source record is skipped, not read as a row");
    ToriRSMapEdRc_ParseStatus("?? revconfig/torirs/client_revconfig_torirs.ini", 48, TORIRSMAPED_RC_REPO_MAIN,
        "torirs", &worlds, "", changes);
    {
        /* A tree below its checkout's root: porcelain paths carry its folder. */
        static const char nested[] = " M osrs-content/maps/torirs/m51_50.jm2\0 M README.md\0";
        ToriRSMapEdRc_ParseStatus(nested, sizeof(nested) - 1, TORIRSMAPED_RC_REPO_CONTENT, "torirs", &worlds,
            "osrs-content/", changes);
        check(change_of(changes, "maps/torirs/m51_50.jm2") && !change_of(changes, "README.md"),
            "the checkout's prefix is taken off; a path outside the tree is no row");
    }
    row = change_of(changes, "revconfig/torirs/client_revconfig_torirs.ini");
    check(row && row->repo == TORIRSMAPED_RC_REPO_MAIN && row->group == TORIRSMAPED_RC_GROUP_PACK,
        "the repository's client revconfig: pack, main repo");

    snprintf(changes->world, sizeof(changes->world), "torirs");
    changes->state = TORIRSMAPED_RC_CHANGES_READY;
    changes->read_unix = 0x123456789ll;
    memset(&buf, 0, sizeof(buf));
    ToriRSMapEdRc_PutChanges(&buf, changes);
    check(ToriRSMapEdRc_GetChanges(ToriRSMapEd_BufPeek(&buf), (uint32_t)ToriRSMapEd_BufAvailable(&buf), back)
              && back->count == changes->count && back->read_unix == changes->read_unix
              && memcmp(back->rows, changes->rows, sizeof(back->rows[0]) * back->count) == 0,
        "CHANGES round-trips");
    check(!ToriRSMapEdRc_GetChanges(ToriRSMapEd_BufPeek(&buf), (uint32_t)ToriRSMapEd_BufAvailable(&buf) - 1, back),
        "a short CHANGES is malformed");
    ToriRSMapEd_BufFree(&buf);
    free(changes);
    free(back);
}

/* ---- the fixture ---------------------------------------------------------------- */

static void
copy_tool(
    const char* from_repo,
    const char* to_repo,
    const char* rel)
{
    char path[1400];
    char* text;

    snprintf(path, sizeof(path), "%s/%s", from_repo, rel);
    text = slurp(path);
    if( !text )
    {
        fprintf(stderr, "cannot read %s\n", path);
        exit(2);
    }
    put(to_repo, rel, text);
    free(text);
}

static const char k_client[] = "; Client revconfig of osrs243\n;\n[client]\nrevision = 243\n\n"
                               "[pack]\nrevconfig = pack_revconfig_osrs243.ini\n\n[logout]\nno_connection_ticks = 500\n";

static void
fixture(
    const char* repo,
    const char* content,
    const char* real_repo)
{
    char text[600];

    copy_tool(real_repo, repo, "tools/revconfig_new.py");
    copy_tool(real_repo, repo, "tools/name_ids.py");
    copy_tool(real_repo, repo, "tools/pack_revconfig_init.py");
    copy_tool(real_repo, repo, "tools/content_layout.py");
    copy_tool(real_repo, repo, "tools/world_lists.py");
    put(content, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\nrev_name = osrs243\n\n[worlds]\n"
                             "list = osrs1 osrs243 torirs torirs_extras\n");
    put(content, "pack/osrs243/pack_revconfig_osrs243.ini", "[sources]\nrev = osrs243\n\n[statements]\n");
    put(content, "pack/osrs243/script.packsources", "scripts/areas/area_a/osrs243/a.rs2\n");
    put(content, "pack/osrs243/spawn.packsources", "// osrs243\n");
    put(content, "pack/osrs1/pack_revconfig_osrs1.ini", "[sources]\nrev = osrs1\n\n[statements]\n");
    put(content, "pack/osrs243/npc.pack", "0=hans\n");
    put(content, "scripts/areas/area_a/osrs243/a.rs2", "[proc,a]\n");
    put(content, "pack/torirs/pack_revconfig_torirs.ini",
        "[sources]\nrev = osrs243\n\n[statements]\n");
    put(content, "pack/torirs/script.packsources",
        "scripts/areas/area_a/osrs243/a.rs2\nscripts/quests/quest_thistlewick/torirs/t.rs2\n");
    put(content, "pack/torirs/spawn.packsources", "// torirs\n");
    /* Every config type's list (tools/revconfig_lists.py): none names a file here. */
    {
        static const char* const types[] = { "underlay", "overlay", "idk", "inv", "loc", "enum", "npc",
                                             "obj", "param", "seq", "spotanim", "varbit", "varp", "varc",
                                             "hitsplat", "healthbar", "struct", "mapelement", "dbrow",
                                             "dbtable" };
        char rel[200];

        for( size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++ )
        {
            snprintf(rel, sizeof(rel), "pack/osrs243/%s.packsources", types[t]);
            put(content, rel, "// osrs243\n");
            snprintf(rel, sizeof(rel), "pack/torirs/%s.packsources", types[t]);
            put(content, rel, "// torirs\n");
        }
    }
    put(content, "pack/torirs/5_maps.pack", "12850=maps/torirs/m50_50\n");
    put(content, "pack/torirs/npc.pack", "0=hans\n5=ours\n");
    put(content, "scripts/quests/quest_thistlewick/torirs/t.rs2", "[proc,t]\n");
    put(content, "maps/torirs/m50_50.jm2", "square\n");
    put(content, "pack/torirs_extras/pack_revconfig_torirs_extras.ini",
        "[sources]\nrev = osrs243\n\n[statements]\n");
    put(content, "maps/torirs_extras/m50_50.jm2", "extras square\n");
    put(repo, "revconfig/osrs243/client_revconfig_osrs243.ini", k_client);
    put(repo, "revconfig/osrs243/client_revconfig_osrs243_ui.ini", "[ui]\na = 1\n");
    snprintf(text, sizeof(text), "; torirs\n;\n[client]\nrevision = 243\n\n[pack]\nrevconfig = "
                                 "pack_revconfig_torirs.ini\n\n[logout]\nno_connection_ticks = 500\n");
    put(repo, "revconfig/torirs/client_revconfig_torirs.ini", text);
    put(repo, "revconfig/torirs/client_revconfig_torirs_ui.ini", "[ui]\na = 1\n");
}

/* `git -C "<dir>" <args>`, quiet, through the platform's shell (cmd.exe on
 * Windows, which reads neither single quotes nor /dev/null). The fixtures
 * check out as written (core.autocrlf off, as the content repo's
 * .gitattributes keeps it LF): a DISCARD must put back the committed bytes. */
static int
git_in(const char* dir, const char* args)
{
    char line[3000];
#ifdef _WIN32
    const char* quiet = ">NUL 2>&1";
#else
    const char* quiet = ">/dev/null 2>&1";
#endif
    snprintf(line, sizeof(line), "git -C \"%s\" %s %s", dir, args, quiet);
    return system(line);
}

static int
git_fixture(const char* dir, const char* add)
{
    char args[200];
    if( git_in(dir, "init -q .") != 0 )
        return 1;
    if( git_in(dir, "config core.autocrlf false") != 0 )
        return 1;
    snprintf(args, sizeof(args), "add %s", add);
    if( git_in(dir, args) != 0 )
        return 1;
    return git_in(dir, "-c user.name=t -c user.email=t@t commit -qm base");
}

/* ---- the server ------------------------------------------------------------------ */

static void
test_names(
    struct EditorHost* host,
    const char* repo,
    const char* content,
    const char* real_repo)
{
    char path[1400];
    char raw[400];
    FILE* table;
    int rows = 0;

    snprintf(path, sizeof(path), "%s/tools/revconfig_name_cases.txt", real_repo);
    table = fopen(path, "rb");
    check(table != NULL, "the shared name table is there");
    if( !table )
        return;
    while( fgets(raw, sizeof(raw), table) )
    {
        char* fields[3] = { NULL, NULL, NULL };
        char name[80];
        char what[600];
        struct ToriRSMapEdRcName verdict;
        char* star;
        int n = 0;
        raw[strcspn(raw, "\r\n")] = '\0';
        if( raw[0] == '#' || (raw[0] == '\0') )
            continue;
        fields[n++] = raw;
        for( char* c = raw; *c && n < 3; c++ )
            if( *c == '\t' )
            {
                *c = '\0';
                fields[n++] = c + 1;
            }
        if( n < 2 )
            continue;
        snprintf(name, sizeof(name), "%s", fields[0]);
        star = strchr(name, '*');
        if( star )
        {
            int const count = atoi(star + 1);
            char const c = name[0];
            memset(name, c, (size_t)count);
            name[count] = '\0';
        }
        if( n > 2 && fields[2][0] )
        {
            if( strncmp(fields[2], "repo:", 5) == 0 )
            {
                snprintf(path, sizeof(path), "%s/x.ini", fields[2] + 5);
                put(repo, path, "x");
            }
            else
            {
                snprintf(path, sizeof(path), "%s/x.txt", fields[2]);
                put(content, path, "x");
            }
        }
        rows++;
        check(ask_name(host, name, &verdict) && strcmp(verdict.name, name) == 0, "the server answers NAME");
        snprintf(what, sizeof(what), "name '%s': %s (want %s)", name, verdict.ok ? "accepted" : verdict.reason,
            strcmp(fields[1], "-") == 0 ? "accepted" : fields[1]);
        if( strcmp(fields[1], "-") == 0 )
            check(verdict.ok && verdict.reason[0] == '\0', what);
        else
            check(!verdict.ok && strstr(verdict.reason, fields[1]) != NULL, what);
    }
    fclose(table);
    check(rows > 25, "the table holds every case");
}

static void
test_states(
    struct EditorHost* host,
    const char* repo,
    const char* content)
{
    uint8_t* body;
    uint32_t length;
    struct ToriRSMapEdRcStates* states = calloc(1, sizeof(*states));
    int seen = 0;

    if( !states )
        exit(2);
    check(ask(host, TORIRSMAPED_REQ_REVCONFIG_STATES, NULL, &body, &length)
              && ToriRSMapEdRc_GetStates(body, length, states),
        "the server answers STATES");
    free(body);
    check(strcmp(states->tree_revision, "osrs243") == 0, "STATES: the tree's revision is meta.ini's");
    check(states->count == 4, "STATES: osrs1, osrs243, torirs, torirs_extras");
    for( uint32_t i = 0; i < states->count; i++ )
    {
        const struct ToriRSMapEdRcState* row = &states->rows[i];
        if( strcmp(row->name, "osrs243") == 0 )
            seen += row->kind == EDITOR_ALLOC_WORLD_FROZEN && strcmp(row->revision, "osrs243") == 0
                    && row->client_revconfig && row->state == TORIRSMAPED_RC_NOT_BUILT;
        if( strcmp(row->name, "torirs") == 0 )
            seen += row->kind == EDITOR_ALLOC_WORLD_OWN && strcmp(row->revision, "osrs243") == 0 && row->client_revconfig;
        if( strcmp(row->name, "osrs1") == 0 )
            seen += row->kind == EDITOR_ALLOC_WORLD_FROZEN && !row->client_revconfig;
    }
    check(seen == 3, "STATES: kind, revision and client revconfig of each row");
    check(states->count >= 2 && strcmp(states->rows[0].name, "osrs1") == 0, "STATES: sorted by name");

    /* A session's builds are its development store's generations
     * (devstore/current names the newest, devstore/gen/<n>/ holds it): one
     * there makes the row BUILT, at that generation's time. */
    {
        char dir[1200];
        char why[256];
        char rel[64];
        int built = 0;

        check(ToriRSMapEdSession_DirFor(repo, content, "osrs1", dir, sizeof(dir), why, sizeof(why)), why);
        snprintf(rel, sizeof(rel), "%s/%s", DEVSTORE_DIR, DEVSTORE_CURRENT_FILE);
        put(dir, rel, "2\n");
        snprintf(rel, sizeof(rel), "%s/gen/2/server/pack.stamp", DEVSTORE_DIR);
        put(dir, rel, "stamp\n");
        check(ask(host, TORIRSMAPED_REQ_REVCONFIG_STATES, NULL, &body, &length)
                  && ToriRSMapEdRc_GetStates(body, length, states),
            "the server answers STATES again");
        free(body);
        for( uint32_t i = 0; i < states->count; i++ )
            if( strcmp(states->rows[i].name, "osrs1") == 0 )
                built = states->rows[i].state == TORIRSMAPED_RC_BUILT && states->rows[i].built_unix > 0;
        check(built, "STATES: a session whose store has a generation is BUILT");
    }
    free(states);
}

static void
test_jobs(
    struct EditorHost* host,
    const char* repo,
    const char* content)
{
    struct ToriRSMapEdRcJob job;
    char path[1400];

    check(run_job(host, TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM, "rn_probe", "torirs", &job), "a New from dry run runs");
    check(job.state == TORIRSMAPED_RC_JOB_DONE, job.summary);
    check(strstr(job.summary, "files written first") && strstr(job.summary, "as pack/torirs/ today"),
        "the dry run's sentence: what it writes, and the generated folder's size");
    snprintf(path, sizeof(path), "%s/pack/rn_probe", content);
    check(!exists(path), "a dry run writes no pack folder");
    snprintf(path, sizeof(path), "%s/revconfig/rn_probe", repo);
    check(!exists(path), "a dry run writes no client revconfig");

    check(run_job(host, TORIRSMAPED_RC_JOB_PREVIEW_NEW, "rn_new", "osrs243", &job) && job.state == TORIRSMAPED_RC_JOB_DONE,
        "a New dry run on the tree's revision runs");
    check(run_job(host, TORIRSMAPED_RC_JOB_PREVIEW_NEW, "rn_old", "osrs1", &job)
              && job.state == TORIRSMAPED_RC_JOB_FAILED && strstr(job.summary, "only over the tree's own"),
        "New on osrs1 is refused with the tool's reason");
    check(ask_job(host, TORIRSMAPED_RC_JOB_NEW_FROM, "torirs", "torirs", &job) && job.state == TORIRSMAPED_RC_JOB_FAILED
              && strstr(job.summary, "is taken"),
        "Create with a taken name is refused before anything starts");
    check(ask_job(host, TORIRSMAPED_RC_JOB_NEW_FROM, "rn_x", "", &job) && job.state == TORIRSMAPED_RC_JOB_FAILED
              && strstr(job.summary, "needs the revconfig to copy"),
        "New from with no source is refused");
}

static void
test_changes(
    struct EditorHost* host,
    const char* repo,
    const char* content)
{
    struct ToriRSMapEdRcChanges* changes = calloc(1, sizeof(*changes));
    struct ToriRSMapEdRcDiscard discard;
    const struct ToriRSMapEdRcChange* row;
    char path[1400];
    char* text;

    if( !changes )
        exit(2);
    /* Both are git checkouts at a commit, the content one at OSRS-Content
     * (so its porcelain paths carry osrs-content/, as the real one's do);
     * then a run edits. */
    snprintf(path, sizeof(path), "%s/..", content);
    check(git_fixture(path, "-A") == 0, "git: the content fixture");
    check(git_fixture(repo, "revconfig tools") == 0, "git: the repository fixture");
    put(content, "maps/torirs/m50_50.jm2", "square, edited\n");
    put(content, "scripts/areas/edited/torirs/m50_50.spawn", "npc=ours\n");
    put(content, "maps/torirs_extras/m50_50.jm2", "extras square, edited\n");
    put(repo, "revconfig/torirs/client_revconfig_torirs_ui.ini", "[ui]\na = 2\n");

    check(ask_changes(host, changes) && changes->state == TORIRSMAPED_RC_CHANGES_READY, changes->note);
    check(strcmp(changes->world, "torirs") == 0, "CHANGES: about the open revconfig");
    row = change_of(changes, "maps/torirs/m50_50.jm2");
    check(row && row->repo == TORIRSMAPED_RC_REPO_CONTENT && row->group == TORIRSMAPED_RC_GROUP_MAPS
              && strcmp(row->code, " M") == 0 && row->unsubmitted,
        "CHANGES: the edited square, modified, not submitted (no pair built)");
    row = change_of(changes, "scripts/areas/edited/torirs/m50_50.spawn");
    check(row && row->group == TORIRSMAPED_RC_GROUP_SPAWNS && strcmp(row->code, "??") == 0, "CHANGES: the new spawn file");
    check(!change_of(changes, "maps/torirs_extras/m50_50.jm2"), "CHANGES: another revconfig's edit is not listed");
    row = change_of(changes, "revconfig/torirs/client_revconfig_torirs_ui.ini");
    check(row && row->repo == TORIRSMAPED_RC_REPO_MAIN, "CHANGES: the repository's revconfig/torirs/ is read too");
    /* Made beside the editor, the spawn file is in no list: a row of its own
     * from the lists check, after git's. */
    {
        int unlisted = 0;

        for( uint32_t i = 0; i < changes->count; i++ )
            unlisted += strcmp(changes->rows[i].code, "!N") == 0
                        && strcmp(changes->rows[i].path, "scripts/areas/edited/torirs/m50_50.spawn") == 0
                        && changes->rows[i].group == TORIRSMAPED_RC_GROUP_SPAWNS;
        check(unlisted == 1, "CHANGES: the spawn file no list names is in no revconfig (!N)");
    }
    check(changes->count == 4, "CHANGES: exactly those four");

    check(ask_discard(host, TORIRSMAPED_RC_REPO_CONTENT, "maps/torirs/m50_50.jm2", &discard) && discard.ok,
        discard.reason);
    snprintf(path, sizeof(path), "%s/maps/torirs/m50_50.jm2", content);
    text = slurp(path);
    check(text && strcmp(text, "square\n") == 0, "DISCARD: the square is HEAD's again");
    free(text);
    check(ask_discard(host, TORIRSMAPED_RC_REPO_CONTENT, "scripts/areas/edited/torirs/m50_50.spawn", &discard)
              && discard.ok,
        "DISCARD: a new file");
    snprintf(path, sizeof(path), "%s/scripts/areas/edited/torirs/m50_50.spawn", content);
    check(!exists(path), "DISCARD: a file HEAD lacks is removed");
    check(ask_discard(host, TORIRSMAPED_RC_REPO_CONTENT, "maps/torirs_extras/m50_50.jm2", &discard) && !discard.ok
              && strstr(discard.reason, "not one of torirs's own"),
        "DISCARD: another revconfig's file is refused");
    check(ask_discard(host, TORIRSMAPED_RC_REPO_CONTENT, "maps/torirs/../../meta.ini", &discard) && !discard.ok,
        "DISCARD: a path out of the tree is refused");
    snprintf(path, sizeof(path), "%s/maps/torirs_extras/m50_50.jm2", content);
    text = slurp(path);
    check(text && strcmp(text, "extras square, edited\n") == 0, "DISCARD: nothing else was touched");
    free(text);
    check(ask_changes(host, changes) && changes->count == 1, "CHANGES after discarding: only the repository's row");

    /* A file the editor made and listed: Discard removes it and its line,
     * so the list is HEAD's again and the next build finds no line whose
     * file is gone. */
    put(content, "scripts/quests/quest_thistlewick/torirs/new.rs2", "[proc,n]\n");
    put(content, "pack/torirs/script.packsources",
        "scripts/areas/area_a/osrs243/a.rs2\nscripts/quests/quest_thistlewick/torirs/new.rs2\n"
        "scripts/quests/quest_thistlewick/torirs/t.rs2\n");
    check(ask_discard(host, TORIRSMAPED_RC_REPO_CONTENT, "scripts/quests/quest_thistlewick/torirs/new.rs2", &discard)
              && discard.ok,
        "DISCARD: a new listed script");
    snprintf(path, sizeof(path), "%s/pack/torirs/script.packsources", content);
    text = slurp(path);
    check(text && !strstr(text, "new.rs2") && strstr(text, "quest_thistlewick/torirs/t.rs2"),
        "DISCARD: its line left the world's script.packsources with it");
    free(text);
    check(ask_changes(host, changes) && changes->count == 1, "CHANGES: the list is HEAD's again");

    /* A list line whose file is gone: the row the next build would stop on. */
    put(content, "pack/torirs/npc.packsources", "// torirs\nscripts/npc/torirs/gone.npc\n");
    check(ask_changes(host, changes), changes->note);
    row = change_of(changes, "scripts/npc/torirs/gone.npc");
    check(row && strcmp(row->code, "!G") == 0 && row->repo == TORIRSMAPED_RC_REPO_CONTENT,
        "CHANGES: a listed file that is gone (!G)");
    check(ask_discard(host, TORIRSMAPED_RC_REPO_CONTENT, "pack/torirs/npc.packsources", &discard) && discard.ok,
        discard.reason);
    check(ask_changes(host, changes) && changes->count == 1, "CHANGES: the list discarded, the row gone");
    free(changes);
}

int
main(
    int argc,
    char** argv)
{
    char repo[1200];
    char content[1300];
    struct EditorHost host;

    if( argc != 3 )
    {
        fprintf(stderr, "usage: %s <scratch> <repository root>\n", argv[0]);
        return 2;
    }
    test_codec();

    snprintf(repo, sizeof(repo), "%s/repo", argv[1]);
    snprintf(content, sizeof(content), "%s/OSRS-Content/osrs-content", repo);
    fixture(repo, content, argv[2]);
    ToriRSMapEd_SetSpawner(LaunchSessions_SystemSpawner());
    /* A server over a bare tree has no session: the world it serves is its
     * pack revconfig's name. */
    Editor_AllocSetPackRevconfig("pack_revconfig_torirs.ini");
    check(Editor_HostOpenMapEdEmbed(&host, content, repo) == 1, "the embedded server opens the fixture");
    check((Editor_HostMapEdCapabilities(&host) & TORIRSMAPED_CAP_REVCONFIG_MANAGE) != 0,
        "HELLO offers revconfig management");

    test_names(&host, repo, content, argv[2]);
    test_states(&host, repo, content);
    test_jobs(&host, repo, content);
    test_changes(&host, repo, content);

    Editor_HostClose(&host);
    Editor_AllocSetPackRevconfig(NULL);
    printf("revconfig_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
