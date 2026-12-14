/*
 * The game server's control link and the live reload (torirs_server_control.h).
 *
 * COMPILED INTO torirs_server_ws.c (an #include at its end), not as its own
 * unit: the server's source lists live in src/makefile, which this change may
 * not edit, and the connection layer is the file whose first-byte select hands
 * a control connection over. It also shares that file's socket portability
 * (winsock names, sock_would_block). integrate-4 may move it to
 * TORIRSSERVER_CORE_SRCS and drop the #include; nothing here depends on being
 * in that unit beyond the helpers named above.
 *
 * One table of connections for the process, file-static: a connection is
 * adopted by the connection layer before any world is in hand, and the first
 * world to tick claims it. A process runs one world that accepts sockets.
 */

#include "torirs_server.h"
#include "torirs_server_auth.h"
#include "torirs_server_boot.h"
#include "torirs_server_content.h"
#include "torirs_server_control.h"
#include "torirs_server_debug.h"
#include "torirs_server_save.h"
#include "torirs_server_savefile.h"
#include "torirs_server_servpack.h"
#include "torirs_server_servcache.h"
#include "torirs_server_session.h"
#include "torirs_server_varps.h"
#include "torirs_server_wire.h"
#include "net/rev/pktnames.h"
#include "net/torirs_control.h"

#include <assert.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

/* Server-side reload of config kinds, by the kinds whose tables can be swapped
 * live: their records are looked up by id at every use, never copied into or
 * pointed at by world state. Declared in torirs_server.h with their loaders. */
#include <datatypes/dat2_configs.h>

enum
{
    CTL_CONN_MAX = 8,
    CTL_SUBSCRIBE_MAX = 256,
    CTL_REPACK_PENDING_MAX = 8,
};

struct CtlConn
{
    int fd;
    int gated;
    int hello_ok;
    /** The control version its accepted HELLO asked for: how its frames
     *  read (TORIRSSERVER_CTL_VERSION). */
    uint32_t version;
    int closing;
    uint8_t* in;
    int in_len;
    int in_cap;
    uint8_t* out;
    int out_len;
    int out_cap;
    /* CTL_SUBSCRIBE: one player's varps, and the values last sent. */
    char sub_player[64];
    int sub_count;
    int sub_ids[CTL_SUBSCRIBE_MAX];
    int32_t sub_values[CTL_SUBSCRIBE_MAX];
    int sub_primed;
    /* Version 3: the debug state last sent (its signature), and the repacks
     * asked on this link that are not answered yet: a link that closes
     * answers them LOST, so no debugger waits on an editor that went. */
    uint32_t debug_sig;
    int debug_sent;
    uint32_t repack_ids[CTL_REPACK_PENDING_MAX];
    int repack_count;
};

static struct CtlConn* g_ctl[CTL_CONN_MAX];
static int g_ctl_count;
static uint32_t g_ctl_repack_next;

/* ------------------------------------------------------------------ */
/* Bytes                                                               */
/* ------------------------------------------------------------------ */

static void
ctl_out_reserve(
    struct CtlConn* c,
    int more)
{
    if( c->out_len + more <= c->out_cap )
        return;
    while( c->out_cap < c->out_len + more )
        c->out_cap = c->out_cap ? c->out_cap * 2 : 4096;
    c->out = ToriMem_Realloc(ToriMem_ServerNet(), c->out, (size_t)c->out_cap);
    assert(c->out);
}

static void
ctl_put_u32(
    uint8_t* at,
    uint32_t value)
{
    at[0] = (uint8_t)(value & 0xff);
    at[1] = (uint8_t)((value >> 8) & 0xff);
    at[2] = (uint8_t)((value >> 16) & 0xff);
    at[3] = (uint8_t)((value >> 24) & 0xff);
}

static uint32_t
ctl_get_u32(const uint8_t* at)
{
    return (uint32_t)at[0] | ((uint32_t)at[1] << 8) | ((uint32_t)at[2] << 16) |
           ((uint32_t)at[3] << 24);
}

/* A frame being built: the header is back-patched by ctl_frame_end. */
struct CtlFrame
{
    struct CtlConn* conn;
    int start;
};

static struct CtlFrame
ctl_frame_begin(
    struct CtlConn* c,
    uint32_t type)
{
    struct CtlFrame frame;

    ctl_out_reserve(c, 8);
    frame.conn = c;
    frame.start = c->out_len;
    ctl_put_u32(c->out + c->out_len, type);
    ctl_put_u32(c->out + c->out_len + 4, 0);
    c->out_len += 8;
    return frame;
}

static void
ctl_frame_u32(
    struct CtlFrame* frame,
    uint32_t value)
{
    ctl_out_reserve(frame->conn, 4);
    ctl_put_u32(frame->conn->out + frame->conn->out_len, value);
    frame->conn->out_len += 4;
}

static void
ctl_frame_str(
    struct CtlFrame* frame,
    const char* text)
{
    size_t length = text ? strlen(text) : 0;

    ctl_frame_u32(frame, (uint32_t)length);
    ctl_out_reserve(frame->conn, (int)length);
    if( length )
        memcpy(frame->conn->out + frame->conn->out_len, text, length);
    frame->conn->out_len += (int)length;
}

static void
ctl_frame_end(struct CtlFrame* frame)
{
    ctl_put_u32(frame->conn->out + frame->start + 4,
                (uint32_t)(frame->conn->out_len - frame->start - 8));
}

/* A request's payload, read front to back. Any read past the end marks it bad
 * and reads zeros: a malformed frame closes the link (ctl_dispatch). */
struct CtlReader
{
    const uint8_t* data;
    uint32_t length;
    uint32_t at;
    int bad;
};

static uint32_t
ctl_read_u32(struct CtlReader* r)
{
    uint32_t value;

    if( r->bad || r->length - r->at < 4 )
    {
        r->bad = 1;
        return 0;
    }
    value = ctl_get_u32(r->data + r->at);
    r->at += 4;
    return value;
}

/* A string into `out` (cut to `cap`). */
static void
ctl_read_str(
    struct CtlReader* r,
    char* out,
    size_t cap)
{
    uint32_t length = ctl_read_u32(r);
    size_t kept;

    out[0] = '\0';
    if( r->bad || r->length - r->at < length )
    {
        r->bad = 1;
        return;
    }
    kept = length < cap - 1 ? length : cap - 1;
    memcpy(out, r->data + r->at, kept);
    out[kept] = '\0';
    r->at += length;
}

/* ------------------------------------------------------------------ */
/* Reload results                                                      */
/* ------------------------------------------------------------------ */

void
ToriRSServer_ReloadLine(
    struct ToriRSServerReloadResult* result,
    const char* fmt,
    ...)
{
    char line[TORIRSSERVER_RELOAD_LINE_MAX];
    va_list args;

    assert(result);
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    fprintf(stderr, "torirsserver: reload: %s\n", line);
    if( result->line_count < TORIRSSERVER_RELOAD_LINES_MAX )
        snprintf(result->lines[result->line_count++], TORIRSSERVER_RELOAD_LINE_MAX, "%s", line);
}

void
ToriRSServer_ReloadRestart(
    struct ToriRSServerReloadResult* result,
    const char* fmt,
    ...)
{
    char line[TORIRSSERVER_RELOAD_LINE_MAX];
    va_list args;

    assert(result);
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    fprintf(stderr, "torirsserver: reload: restart needed: %s\n", line);
    for( int i = 0; i < result->restart_count; i++ )
        if( strcmp(result->restart[i], line) == 0 )
            return;
    if( result->restart_count < TORIRSSERVER_RELOAD_RESTART_MAX )
        snprintf(result->restart[result->restart_count++], TORIRSSERVER_RELOAD_LINE_MAX, "%s",
                 line);
}

/* ------------------------------------------------------------------ */
/* CACHE_INVALIDATE, the control frame                                 */
/* ------------------------------------------------------------------ */

int
ToriRSServer_SendCacheInvalidate(
    struct ToriRSServerPlayer* player,
    int index,
    const int* archives,
    int count)
{
    static uint8_t payload[TORIRS_CONTROL_INVALIDATE_BYTES_MAX];
    int sent = 0;

    assert(player);
    assert(index >= 0);
    assert(index < 255);
    if( count <= 0 )
        return 1;
    assert(archives);
    while( sent < count )
    {
        int n = count - sent < TORIRS_CONTROL_INVALIDATE_PER_FRAME
                    ? count - sent
                    : TORIRS_CONTROL_INVALIDATE_PER_FRAME;
        int len = torirs_control_invalidate_encode(index, archives + sent, n, payload);

        if( !ToriRSServer_SendControl(player, TORIRS_CONTROL_CACHE_INVALIDATE, payload, len) )
            return 0;
        sent += n;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* The reload                                                          */
/* ------------------------------------------------------------------ */

/* The config kinds a reload replaces live (ToriRSServer_ServPackReloadGroups'
 * callback), docs/serverpack.md "The hot-reload contract" section 5.
 *
 * seq, healthbar, struct: looked up by id at every use; the loader frees the
 * old table first.
 * loc, npc, obj: torirs_server_content.c checks the whole kind against the
 * open pack before touching anything, then replaces records and bands the way
 * the boot loads them (ToriRSServer_ContentReload*). Entities hold type ids;
 * the one pointer the world keeps into these tables is `npc->def`, re-pointed
 * below before the old def array is freed.
 * enum, param: ToriRSServer_ContentReload{Enums,Params} load into new tables
 * and swap (a NEW enum or param name is still a restart: the reload's
 * classification refuses it, since names are read at boot); scripts compiled
 * against the new values swap in the same commit, after the configs.
 * underlay, overlay (floors), mapelement: the server holds no table of them;
 * the client's records are invalidated by the same reload, and a floor change
 * owes every player a REBUILD (the terrain and the minimap bake the floors).
 *
 * Everything else answers 0 (restart), with why:
 *   varp, inv, idk: ToriRSServer_ContentLoad reads them at boot
 *     into tables the symbol loader and the varp/inv layouts are built from;
 *   varbit: the bank's container sizes and varbit ranges are derived from it
 *     at boot (ToriRSServer_BankLoad), and player varp storage is laid out by
 *     it;
 *   dbrow, dbtable: the db is one table set loaded with the content symbols;
 *   any other kind: the server keeps no table of it, or nothing reloads it. */
int
ToriRSServer_ReloadConfigKind(
    void* context,
    struct RSCache_ServerPack* pack,
    int config_kind,
    char* why,
    size_t why_size)
{
    struct ToriRSServer* srv = (struct ToriRSServer*)context;

    assert(srv);
    assert(pack);
    assert(why);
    why[0] = '\0';
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_SEQUENCE )
        return ToriRSServer_SeqInfoLoad(pack) < 0 ? -1 : 1;
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_HEALTHBAR )
        return ToriRSServer_HealthbarInfoLoad(pack) < 0 ? -1 : 1;
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_STRUCT )
        return ToriRSServer_StructInfoLoad(pack) < 0 ? -1 : 1;
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
    {
        int owed;
        size_t used;

        if( !ToriRSServer_ContentReloadLocs(pack, why, why_size) )
            return -1;
        /* A client's placed scenery carries its loc's ops and name from the
         * record at placement: re-place it (the square reload's barrier). */
        owed = ToriRSServer_WorldReloadOweRebuild(srv);
        used = strlen(why);
        snprintf(why + used, why_size - used, "%s%d player(s) owed a REBUILD", used ? "; " : "",
                 owed);
        return 1;
    }
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_OBJECT )
        return ToriRSServer_ContentReloadObjs(pack, why, why_size) ? 1 : -1;
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_ENUM )
        return ToriRSServer_ContentReloadEnums(pack, why, why_size) ? 1 : -1;
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_PARAMS )
        return ToriRSServer_ContentReloadParams(pack, why, why_size) ? 1 : -1;
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_UNDERLAY ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_OVERLAY )
    {
        /* No table here: the server reads no floor record. A client bakes
         * the floor colours, textures and blending into its terrain and its
         * minimap when it builds the scene, so every player is owed a
         * REBUILD, sent after the CACHE_INVALIDATE that drops its floors. */
        int owed = ToriRSServer_WorldReloadOweRebuild(srv);

        snprintf(why, why_size, "the server keeps no floor table; %d player(s) owed a REBUILD", owed);
        return 1;
    }
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_AREA )
    {
        /* No table here either. A client resolves a map element's sprite,
         * text and category when it draws the icon (minimap and world map),
         * so the CACHE_INVALIDATE alone refreshes it: no REBUILD. */
        snprintf(why, why_size, "the server keeps no map element table; clients re-read them on "
                                "the invalidation");
        return 1;
    }
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
    {
        int repointed = 0;

        if( !ToriRSServer_ContentReloadNpcs(pack, why, why_size) )
            return -1;
        /* Every npc slot whose `def` points into the retired array, in the
         * same tick and before it is freed. Bounded by TORIRSSERVER_NPC_MAX
         * (4096 slots) and run once per reload, never per tick: this is not a
         * frame-loop walk. One world per process (main, embed, scriptrun,
         * botrun and host each run one ToriRSServer), so `srv` holds every
         * npc that can point into the content tables. */
        for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
        {
            struct ToriRSServerNpc* npc = &srv->npcs[i];
            const struct ToriRSServerNpcDef* def;

            if( !npc->def )
                continue;
            def = ToriRSServer_ContentNpc(npc->type);
            npc->def = def ? def : ToriRSServer_ContentNpcDefault();
            repointed++;
        }
        ToriRSServer_ContentNpcRetiredFree();
        fprintf(stderr, "torirsserver: reload: %d npc(s) re-pointed at the new defs\n", repointed);
        return 1;
    }
    ToriRSServer_ReloadConfigKindLive(config_kind, why, why_size);
    return 0;
}

int
ToriRSServer_ReloadConfigKindLive(
    int config_kind,
    char* why,
    size_t why_size)
{
    assert(why);
    why[0] = '\0';
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_SEQUENCE ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_HEALTHBAR ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_STRUCT ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_LOCS ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_OBJECT ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_NPC ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_UNDERLAY ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_OVERLAY ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_AREA ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_ENUM ||
        config_kind == RSCACHE_DAT2_CONFIG_KIND_PARAMS )
        return 1;
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_VARBIT )
        snprintf(why, why_size, "the bank's ranges and the varp layout are derived from it at boot");
    else if( config_kind == RSCACHE_DAT2_CONFIG_KIND_VARPLAYER )
        snprintf(why, why_size, "read at boot with the content symbols; players' varps are laid out "
                                "by it and their saves hold the values");
    else if( config_kind == RSCACHE_DAT2_CONFIG_KIND_INV )
        snprintf(why, why_size, "read at boot with the content symbols; live containers keep the "
                                "size and scope they were made with");
    else if( config_kind == RSCACHE_DAT2_CONFIG_KIND_IDENTKIT )
        snprintf(why, why_size, "read at boot with the content symbols (ToriRSServer_ContentLoad)");
    else if( config_kind == RSCACHE_DAT2_CONFIG_KIND_DBROW ||
             config_kind == RSCACHE_DAT2_CONFIG_KIND_DBTABLE )
        snprintf(why, why_size, "the db is loaded once with the content symbols");
    else
        snprintf(why, why_size, "no live reload for this kind");
    return 0;
}

/* The script pack directory a RELOAD names: the directory of a manifest
 * file, or the path itself when it is a directory (or does not exist, which
 * the load then reports). */
static void
ctl_pack_dir(
    const char* path,
    char* out,
    size_t cap)
{
    struct stat st;
    const char* slash;

    snprintf(out, cap, "%s", path);
    if( stat(path, &st) != 0 || !S_ISREG(st.st_mode) )
        return;
    slash = strrchr(path, '/');
    if( !slash )
    {
        snprintf(out, cap, "%s", ".");
        return;
    }
    snprintf(out, cap, "%.*s", (int)(slash - path), path);
}

void
ToriRSServer_Reload(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request,
    struct ToriRSServerReloadResult* result)
{
    int failed = 0;
    int client_rows = 0;

    assert(srv);
    assert(request);
    assert(result);
    memset(result, 0, sizeof(*result));

    /* Booted from a server cache: the whole rebuilt pair is the unit of a
     * reload (torirs_server_servcache_reload.c); nothing below, which reads
     * today's server pack, script packs and `.spawn` text, runs. */
    if( ToriRSServer_ServCacheEnv() )
    {
        ToriRSServer_ServCacheReload(srv, request, result);
        return;
    }
    /* A pair's folders mean nothing to a world on a server pack and script
     * packs: reloading those instead would apply some other build. */
    if( request->server_cache_dir[0] || request->client_cache_dir[0] )
    {
        ToriRSServer_ReloadLine(result,
                                "this server did not boot from a server cache (%s): it cannot switch "
                                "to the pair %s / %s; nothing applied",
                                TORIRSSERVER_SERVCACHE_ENV, request->server_cache_dir,
                                request->client_cache_dir);
        result->status = TORIRSSERVER_RELOAD_FAILED;
        return;
    }

    /* 1. Scripts: shadow, check, swap; the old table lives while anything is
     *    parked on it. */
    if( request->script_dir[0] )
    {
        char why[TORIRSSERVER_RELOAD_LINE_MAX];
        char dir[TORIRSSERVER_RELOAD_PATH_MAX];
        int changed = 0;

        /* The wire names the pack's MANIFEST (section 4: script_manifest_path,
         * `<pack>/pack.manifest`); its directory is the pack. A directory is
         * taken as the pack itself. */
        ctl_pack_dir(request->script_dir, dir, sizeof(dir));
        if( ToriRSServer_ScriptsReload(srv, dir, &changed, why, sizeof(why)) )
        {
            result->scripts_swapped = changed;
            ToriRSServer_ReloadLine(result, "scripts: %d changed, swapped in from %s", changed, dir);
        }
        else
        {
            failed = 1;
            ToriRSServer_ReloadLine(result, "scripts: not swapped: %s", why);
        }
    }

    /* 2. Server-pack config groups. */
    {
        int* groups = NULL;
        int group_count = 0;

        for( int i = 0; i < request->group_count; i++ )
        {
            if( request->groups[i].index != TORIRSSERVER_RELOAD_SERVPACK_INDEX )
            {
                client_rows++;
                continue;
            }
            if( !groups )
            {
                groups = ToriMem_Alloc(ToriMem_ServerNet(),
                                       (size_t)request->group_count * 2 * sizeof(int));
                assert(groups);
            }
            groups[2 * group_count] = request->groups[i].archive;
            groups[2 * group_count + 1] = 0;
            group_count++;
        }
        if( group_count > 0 )
        {
            char pack_dir[1024];
            int replaced;
            int refused = 0;

            ToriRSServer_ServPackDir(ToriRSServer_BootContentDir(), ToriRSServer_WorldCacheDir(),
                                     pack_dir, sizeof(pack_dir));
            replaced = ToriRSServer_ServPackReloadGroups(pack_dir, groups, group_count,
                                                         ToriRSServer_ReloadConfigKind, srv,
                                                         result, &refused);
            if( replaced < 0 )
            {
                failed = 1;
                ToriRSServer_ReloadLine(result, "config: the server pack at %s does not open",
                                        pack_dir);
            }
            else
            {
                result->groups_replaced = replaced;
                failed |= refused > 0;
                ToriRSServer_ReloadLine(result, "config: %d of %d server-pack group(s) replaced",
                                        replaced, group_count);
            }
        }
        ToriMem_Free(ToriMem_ServerNet(), groups);
    }

    /* 3. Map squares: the store re-reads them, covering players are owed a
     *    REBUILD (sent this tick, after the invalidation below). */
    if( request->square_count > 0 )
    {
        int xs[TORIRSSERVER_RELOAD_SQUARES_MAX];
        int zs[TORIRSSERVER_RELOAD_SQUARES_MAX];

        for( int i = 0; i < request->square_count; i++ )
        {
            xs[i] = request->squares[i].map_x;
            zs[i] = request->squares[i].map_z;
        }
        result->squares_reloaded =
            ToriRSServer_WorldReloadSquares(srv, xs, zs, request->square_count);
        ToriRSServer_ReloadLine(result, "squares: %d of %d current", result->squares_reloaded,
                                request->square_count);
    }

    /* 4. The edited lane's spawns. */
    if( request->spawn_count > 0 )
    {
        const char* files[TORIRSSERVER_RELOAD_SPAWNS_MAX];
        char scripts_dir[1100];

        for( int i = 0; i < request->spawn_count; i++ )
            files[i] = request->spawn_files[i];
        snprintf(scripts_dir, sizeof(scripts_dir), "%s/server/scripts",
                 ToriRSServer_BootContentDir());
        result->spawns_changed = ToriRSServer_WorldReloadSpawns(srv, scripts_dir, files,
                                                                request->spawn_count, result);
        ToriRSServer_ReloadLine(result, "spawns: %d added or removed", result->spawns_changed);
    }

    /* 5. The client cache: every logged-in client forgets the rewritten
     *    archives, index by index. Before the REBUILD phase_clients_out sends,
     *    so a client drops its copy of a square before it is told to load it. */
    if( client_rows > 0 )
    {
        int* archives = ToriMem_Alloc(ToriMem_ServerNet(), (size_t)client_rows * sizeof(int));
        uint8_t seen[255];

        assert(archives);
        memset(seen, 0, sizeof(seen));
        for( int i = 0; i < request->group_count; i++ )
        {
            int index = request->groups[i].index;
            int n = 0;
            struct ToriRSServerPlayer* player;

            if( index == TORIRSSERVER_RELOAD_SERVPACK_INDEX || index < 0 || index >= 255 ||
                seen[index] )
                continue;
            seen[index] = 1;
            for( int j = i; j < request->group_count; j++ )
                if( request->groups[j].index == index )
                    archives[n++] = request->groups[j].archive;
            for( int p = 0; p < srv->player_count; p++ )
            {
                player = &srv->players[p];
                if( !player->active )
                    continue;
                if( ToriRSServer_SendCacheInvalidate(player, index, archives, n) )
                    result->clients_invalidated++;
            }
        }
        ToriMem_Free(ToriMem_ServerNet(), archives);
        ToriRSServer_ReloadLine(result, "client cache: %d archive(s) invalidated, %d send(s)",
                                client_rows, result->clients_invalidated);
    }

    if( failed )
        result->status = TORIRSSERVER_RELOAD_FAILED;
    else if( result->restart_count > 0 )
        result->status = TORIRSSERVER_RELOAD_RESTART_NEEDED;
    else
        result->status = TORIRSSERVER_RELOAD_OK;
}

/* ------------------------------------------------------------------ */
/* Connections                                                         */
/* ------------------------------------------------------------------ */

/* The reloads of a server-cache world, prepared off the tick
 * (torirs_server_servcache_reload.c): the one in flight and the requests
 * queued behind it, in arrival order from every link. A request is carried
 * out even when its link closes meanwhile (as a reload applied on arrival
 * always was); only its answer is dropped. */
struct CtlReloadWaiting
{
    struct ToriRSServerReloadRequest* request;
    struct CtlConn* conn;
    struct CtlReloadWaiting* next;
};

static struct ToriRSServerReloadJob* g_ctl_reload_job;
static struct CtlConn* g_ctl_reload_conn;
static struct CtlReloadWaiting* g_ctl_reload_head;
static struct CtlReloadWaiting* g_ctl_reload_tail;

static void
ctl_reload_forget(const struct CtlConn* c)
{
    if( g_ctl_reload_conn == c )
        g_ctl_reload_conn = NULL;
    for( struct CtlReloadWaiting* w = g_ctl_reload_head; w; w = w->next )
        if( w->conn == c )
            w->conn = NULL;
}

static void
ctl_conn_free(struct CtlConn* c)
{
    ctl_reload_forget(c);
    if( c->fd >= 0 )
        close(c->fd);
    ToriMem_Free(ToriMem_ServerNet(), c->in);
    ToriMem_Free(ToriMem_ServerNet(), c->out);
    ToriMem_Free(ToriMem_ServerNet(), c);
}

#if defined(__EMSCRIPTEN__)
int
ToriRSServer_ControlAdopt(
    int fd,
    int gated)
{
    /* A browser server accepts no TCP: not a link on this lane. */
    (void)fd;
    (void)gated;
    fprintf(stderr, "torirsserver: control link refused: not supported on this platform\n");
    return 0;
}
#else
/** A second descriptor for the connection `fd`, so the connection layer's
 *  close of its own ends nothing: dup() on POSIX; on Windows, where a socket
 *  cannot be dup()ed, WSADuplicateSocket into this same process, which winsock
 *  reference-counts the same way. -1 when it cannot be made. */
static int
ctl_dup_socket(int fd)
{
#if defined(_WIN32)
    WSAPROTOCOL_INFOA info;
    SOCKET copy;

    if( WSADuplicateSocketA((SOCKET)fd, GetCurrentProcessId(), &info) != 0 )
        return -1;
    copy = WSASocketA(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, 0, 0);
    return copy == INVALID_SOCKET ? -1 : (int)copy;
#else
    return dup(fd);
#endif
}

static int
ctl_peer_is_loopback(int fd)
{
    struct sockaddr_storage peer;
    socklen_t length = sizeof(peer);

    if( getpeername(fd, (struct sockaddr*)&peer, &length) != 0 )
        return 0;
    if( peer.ss_family == AF_INET )
    {
        const struct sockaddr_in* in4 = (const struct sockaddr_in*)&peer;

        return (ntohl(in4->sin_addr.s_addr) >> 24) == 127;
    }
    if( peer.ss_family == AF_INET6 )
    {
        const struct sockaddr_in6* in6 = (const struct sockaddr_in6*)&peer;
        static const uint8_t loop6[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
        const uint8_t* a = in6->sin6_addr.s6_addr;

        if( memcmp(a, loop6, 16) == 0 )
            return 1;
        /* ::ffff:127.x.y.z */
        return a[10] == 0xff && a[11] == 0xff && a[12] == 127 &&
               memcmp(a, loop6, 10) == 0;
    }
    return 0;
}

int
ToriRSServer_ControlAdopt(
    int fd,
    int gated)
{
    struct CtlConn* c;
    int slot = -1;
    int mine;

    if( !gated && !ctl_peer_is_loopback(fd) )
    {
        fprintf(stderr, "torirsserver: control link refused: not loopback, and no sign-in gate "
                        "to ask for a ticket\n");
        return 0;
    }
    for( int i = 0; i < CTL_CONN_MAX && slot < 0; i++ )
        if( !g_ctl[i] )
            slot = i;
    if( slot < 0 )
    {
        fprintf(stderr, "torirsserver: control link refused: %d already open\n", CTL_CONN_MAX);
        return 0;
    }
    mine = ctl_dup_socket(fd);
    if( mine < 0 )
    {
        fprintf(stderr, "torirsserver: control link: cannot keep the connection's socket\n");
        return 0;
    }
    sock_set_nonblocking(mine);
    c = ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*c));
    assert(c);
    c->fd = mine;
    c->gated = gated;
    g_ctl[slot] = c;
    g_ctl_count++;
    fprintf(stderr, "torirsserver: control link opened (slot %d%s)\n", slot,
            gated ? ", ticket required" : ", loopback");
    return 1;
}
#endif

/* ------------------------------------------------------------------ */
/* A listener that takes only the control link                         */
/* ------------------------------------------------------------------ */

enum
{
    /** Connections accepted whose first byte has not arrived yet. */
    CTL_LISTEN_PENDING = 8,
    /** A peer that sends nothing for this long is closed. */
    CTL_LISTEN_FIRST_BYTE_MS = 5000,
};

static int g_ctl_pending[CTL_LISTEN_PENDING] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static int64_t g_ctl_pending_since[CTL_LISTEN_PENDING];

static int64_t
ctl_listen_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#if defined(__EMSCRIPTEN__)
int
ToriRSServer_ControlListenOpen(int port)
{
    (void)port;
    fprintf(stderr, "torirsserver: a control listener is not supported on this platform\n");
    return -1;
}

void
ToriRSServer_ControlListenPump(int listen_fd)
{
    (void)listen_fd;
}

void
ToriRSServer_ControlListenClose(int listen_fd)
{
    (void)listen_fd;
}
#else
int
ToriRSServer_ControlListenOpen(int port)
{
    struct sockaddr_in addr;
    int reuse = 1;
    int fd;

    assert(port > 0);
    assert(port < 65536);
    fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if( fd < 0 )
    {
        perror("torirsserver: control listener: socket");
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (char*)&reuse, sizeof(reuse));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if( bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(fd, 4) < 0 )
    {
        fprintf(stderr, "torirsserver: control listener on 127.0.0.1:%d: %s\n", port,
                strerror(errno));
        close(fd);
        return -1;
    }
    sock_set_nonblocking(fd);
    fprintf(stderr, "torirsserver: control listener on 127.0.0.1:%d\n", port);
    return fd;
}

void
ToriRSServer_ControlListenPump(int listen_fd)
{
    assert(listen_fd >= 0);
    for( ;; )
    {
        int fd = (int)accept(listen_fd, NULL, NULL);
        int slot = -1;

        if( fd < 0 )
            break;
        for( int i = 0; i < CTL_LISTEN_PENDING && slot < 0; i++ )
            if( g_ctl_pending[i] < 0 )
                slot = i;
        if( slot < 0 )
        {
            close(fd);
            continue;
        }
        sock_set_nonblocking(fd);
        g_ctl_pending[slot] = fd;
        g_ctl_pending_since[slot] = ctl_listen_now_ms();
    }
    for( int i = 0; i < CTL_LISTEN_PENDING; i++ )
    {
        uint8_t first = 0;
        ssize_t got;
        int fd = g_ctl_pending[i];

        if( fd < 0 )
            continue;
        got = recv(fd, (char*)&first, 1, 0);
        if( got < 0 && (sock_would_block() || sock_interrupted()) )
        {
            if( ctl_listen_now_ms() - g_ctl_pending_since[i] > CTL_LISTEN_FIRST_BYTE_MS )
            {
                close(fd);
                g_ctl_pending[i] = -1;
            }
            continue;
        }
        /* The same first-byte select as the game port's: 0xED is the control
         * link, and here nothing else is taken. */
        if( got == 1 && first == TORIRSSERVER_CTL_FIRST_BYTE )
            (void)ToriRSServer_ControlAdopt(fd, 0);
        else if( got == 1 )
            fprintf(stderr, "torirsserver: the control listener takes only the control link "
                            "(first byte 0x%02x)\n", first);
        close(fd);
        g_ctl_pending[i] = -1;
    }
}

void
ToriRSServer_ControlListenClose(int listen_fd)
{
    for( int i = 0; i < CTL_LISTEN_PENDING; i++ )
    {
        if( g_ctl_pending[i] >= 0 )
            close(g_ctl_pending[i]);
        g_ctl_pending[i] = -1;
    }
    if( listen_fd >= 0 )
        close(listen_fd);
}
#endif

void
ToriRSServer_ControlCloseAll(void)
{
    for( int i = 0; i < CTL_CONN_MAX; i++ )
    {
        if( !g_ctl[i] )
            continue;
        ctl_conn_free(g_ctl[i]);
        g_ctl[i] = NULL;
    }
    g_ctl_count = 0;
}

int
ToriRSServer_ControlCount(void)
{
    return g_ctl_count;
}

static int
ctl_name_equal(
    const char* a,
    const char* b)
{
    while( *a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b) )
    {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static struct ToriRSServerPlayer*
ctl_find_player(
    struct ToriRSServer* srv,
    const char* name)
{
    for( int i = 0; i < srv->player_count; i++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[i];

        if( !player->active )
            continue;
        /* Either name, without case: the editor shows the display name, a
         * test knows the account. */
        if( (player->account_name[0] && ctl_name_equal(player->account_name, name)) ||
            (player->display_name[0] && ctl_name_equal(player->display_name, name)) )
            return player;
    }
    return NULL;
}

static int
ctl_active_players(const struct ToriRSServer* srv)
{
    int count = 0;

    for( int i = 0; i < srv->player_count; i++ )
        count += srv->players[i].active != 0;
    return count;
}

static void
ctl_send_line(
    struct CtlConn* c,
    const char* text)
{
    struct CtlFrame frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_LINE);

    ctl_frame_str(&frame, text);
    ctl_frame_end(&frame);
}

static void
ctl_send_status(
    struct ToriRSServer* srv,
    struct CtlConn* c)
{
    struct CtlFrame frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_STATUS);
    char scripts[128];
    char servpack[64];
    char pack_dir[1024];

    ToriRSServer_ScriptsStampText(srv, scripts, sizeof(scripts));
    if( ToriRSServer_ServCacheEnv() )
    {
        /* The server cache's stamp, `<layout hash>:<master crc>`. */
        ToriRSServer_ServCacheRunningStampText(servpack, sizeof(servpack));
    }
    else
    {
        ToriRSServer_ServPackDir(ToriRSServer_BootContentDir(), ToriRSServer_WorldCacheDir(),
                                 pack_dir, sizeof(pack_dir));
        ToriRSServer_ServPackStampText(pack_dir, servpack, sizeof(servpack));
    }
    ctl_frame_u32(&frame, (uint32_t)ctl_active_players(srv));
    ctl_frame_u32(&frame, (uint32_t)srv->tick);
    ctl_frame_str(&frame, scripts);
    ctl_frame_str(&frame, servpack);
    /* The per-unit stale list is printed by ToriRSServer_PackCheck at boot and
     * not kept; the count is 0 here until it is (open issue). */
    ctl_frame_u32(&frame, 0);
    ctl_frame_end(&frame);
}

/* CTL_FACT_PLAYERS (torirs_server_control.h). A bounded pass over the pool's
 * high-water mark, asked for at the editor's status cadence. */
static void
ctl_send_players(
    struct ToriRSServer* srv,
    struct CtlConn* c)
{
    struct CtlFrame frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_PLAYERS);
    uint32_t logins = 0;
    int rows = 0;
    int const active = ctl_active_players(srv);

    for( int i = 0; i < srv->player_count; i++ )
        logins += srv->players[i].login_generation;
    ctl_frame_u32(&frame, logins);
    ctl_frame_u32(&frame, (uint32_t)active);
    rows = active < TORIRSSERVER_CTL_PLAYER_ROWS ? active : TORIRSSERVER_CTL_PLAYER_ROWS;
    ctl_frame_u32(&frame, (uint32_t)rows);
    for( int i = 0; i < srv->player_count && rows > 0; i++ )
    {
        struct ToriRSServerPlayer const* player = &srv->players[i];

        if( !player->active )
            continue;
        ctl_frame_str(&frame, player->account_name);
        ctl_frame_str(&frame, player->display_name);
        ctl_frame_u32(&frame, (uint32_t)i);
        ctl_frame_u32(&frame, player->login_generation);
        ctl_frame_u32(&frame, (uint32_t)player->x);
        ctl_frame_u32(&frame, (uint32_t)player->z);
        ctl_frame_u32(&frame, (uint32_t)player->level);
        rows--;
    }
    ctl_frame_end(&frame);
}

static void
ctl_handle_hello(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    char ticket[512];
    char who[64] = "";
    uint32_t version = ctl_read_u32(r);
    struct CtlFrame frame;
    char const* name = getenv("TORIRSSERVER_NAME");

    ctl_read_str(r, ticket, sizeof(ticket));
    if( r->bad )
        return;
    c->hello_ok = version >= TORIRSSERVER_CTL_VERSION_MIN && version <= TORIRSSERVER_CTL_VERSION;
    c->version = version;
    if( c->hello_ok && c->gated )
        c->hello_ok = ToriRSServer_GateTicketCheck(ticket, strlen(ticket), (long long)time(NULL),
                                                   who, sizeof(who));
    /* Behind the gate a ticket alone is any signed-in player, and this link
     * runs cheats on anyone and reloads the world: staff only, as the account
     * site decides staff (a linked player account with admin = 1), asked of
     * the account server (`login_is_staff`, set with the gate). That
     * is a wait on the loop -- a direct call when this world hosts the
     * server, a loopback request when it does not -- paid once per control
     * link a gated tool opens, never per tick. */
    if( c->hello_ok && c->gated )
    {
        assert(srv->login_is_staff);
        if( !srv->login_is_staff(who) )
        {
            fprintf(stderr, "torirsserver: control link hello: '%s' is not staff\n", who);
            c->hello_ok = 0;
        }
    }
    frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_HELLO);
    /* The editor's own version when this server speaks it (an editor checks
     * the answer against its own), else the newest this one speaks: a
     * refusal that says which. */
    ctl_frame_u32(&frame, c->hello_ok ? version : TORIRSSERVER_CTL_VERSION);
    ctl_frame_u32(&frame, (uint32_t)c->hello_ok);
    ctl_frame_str(&frame, name && name[0] ? name : "torirsserver");
    ctl_frame_u32(&frame, (uint32_t)ctl_active_players(srv));
    ctl_frame_end(&frame);
    fprintf(stderr, "torirsserver: control link hello: version %u, %s%s%s\n", version,
            c->hello_ok ? "accepted" : "refused", who[0] ? " for " : "", who);
    if( !c->hello_ok )
        c->closing = 1;
    else
        ctl_send_players(srv, c); /* also says CTL_PLAYERS is understood here */
}

/* A reload's answer: its lines, then CTL_FACT_RELOAD_DONE. */
static void
ctl_reload_answer(
    struct CtlConn* c,
    const struct ToriRSServerReloadResult* result)
{
    struct CtlFrame frame;

    for( int i = 0; i < result->line_count; i++ )
        ctl_send_line(c, result->lines[i]);
    frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_RELOAD_DONE);
    ctl_frame_u32(&frame, (uint32_t)result->status);
    ctl_frame_u32(&frame, (uint32_t)result->scripts_swapped);
    ctl_frame_u32(&frame, (uint32_t)result->groups_replaced);
    ctl_frame_u32(&frame, (uint32_t)result->squares_reloaded);
    ctl_frame_u32(&frame, (uint32_t)result->spawns_changed);
    ctl_frame_u32(&frame, (uint32_t)result->restart_count);
    for( int i = 0; i < result->restart_count; i++ )
        ctl_frame_str(&frame, result->restart[i]);
    ctl_frame_end(&frame);
}

/* At a tick boundary: apply and answer the reload in flight once it is
 * prepared (never waiting for it), then start the next queued one. */
static void
ctl_reload_step(struct ToriRSServer* srv)
{
    for( ;; )
    {
        struct CtlReloadWaiting* next;

        if( g_ctl_reload_job )
        {
            struct ToriRSServerReloadResult* result;

            if( !ToriRSServer_ServCacheReloadReady(g_ctl_reload_job) )
                return;
            result = ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*result));
            assert(result);
            ToriRSServer_ServCacheReloadFinish(srv, g_ctl_reload_job, result);
            if( g_ctl_reload_conn )
                ctl_reload_answer(g_ctl_reload_conn, result);
            else
                fprintf(stderr, "torirsserver: reload: status %d; its control link closed before "
                                "the answer\n",
                        (int)result->status);
            ToriMem_Free(ToriMem_ServerNet(), result);
            g_ctl_reload_job = NULL;
            g_ctl_reload_conn = NULL;
        }
        next = g_ctl_reload_head;
        if( !next )
            return;
        g_ctl_reload_head = next->next;
        if( !g_ctl_reload_head )
            g_ctl_reload_tail = NULL;
        g_ctl_reload_job = ToriRSServer_ServCacheReloadBegin(srv, next->request);
        g_ctl_reload_conn = next->conn;
        ToriMem_Free(ToriMem_ServerNet(), next->request);
        ToriMem_Free(ToriMem_ServerNet(), next);
    }
}

void
ToriRSServer_ReloadDrain(void)
{
    int dropped = 0;

    if( g_ctl_reload_job )
    {
        ToriRSServer_ServCacheReloadAbandon(g_ctl_reload_job);
        g_ctl_reload_job = NULL;
        g_ctl_reload_conn = NULL;
        dropped++;
    }
    while( g_ctl_reload_head )
    {
        struct CtlReloadWaiting* w = g_ctl_reload_head;

        g_ctl_reload_head = w->next;
        ToriMem_Free(ToriMem_ServerNet(), w->request);
        ToriMem_Free(ToriMem_ServerNet(), w);
        dropped++;
    }
    g_ctl_reload_tail = NULL;
    if( dropped > 0 )
        fprintf(stderr, "torirsserver: reload: %d reload(s) in flight or queued at shutdown: "
                        "none applied\n",
                dropped);
}

static void
ctl_handle_reload(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    struct ToriRSServerReloadRequest* request =
        ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*request));
    struct ToriRSServerReloadResult* result =
        ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*result));
    uint32_t n;

    assert(request);
    assert(result);
    ctl_read_str(r, request->script_dir, sizeof(request->script_dir));
    n = ctl_read_u32(r);
    for( uint32_t i = 0; i < n && !r->bad; i++ )
    {
        int index = (int)ctl_read_u32(r);
        int archive = (int)ctl_read_u32(r);

        if( request->group_count < TORIRSSERVER_RELOAD_GROUPS_MAX )
        {
            request->groups[request->group_count].index = index;
            request->groups[request->group_count].archive = archive;
            request->group_count++;
        }
        else
            r->bad = 1;
    }
    n = ctl_read_u32(r);
    for( uint32_t i = 0; i < n && !r->bad; i++ )
    {
        int x = (int)ctl_read_u32(r);
        int z = (int)ctl_read_u32(r);

        if( request->square_count < TORIRSSERVER_RELOAD_SQUARES_MAX )
        {
            request->squares[request->square_count].map_x = x;
            request->squares[request->square_count].map_z = z;
            request->square_count++;
        }
        else
            r->bad = 1;
    }
    n = ctl_read_u32(r);
    for( uint32_t i = 0; i < n && !r->bad; i++ )
    {
        if( request->spawn_count >= TORIRSSERVER_RELOAD_SPAWNS_MAX )
        {
            r->bad = 1;
            break;
        }
        ctl_read_str(r, request->spawn_files[request->spawn_count],
                     sizeof(request->spawn_files[0]));
        request->spawn_count++;
    }
    /* Version 2 names the pair to switch to; a version-1 frame has no such
     * fields, and its reload re-reads the running pair's folders. */
    if( c->version >= 2 )
    {
        ctl_read_str(r, request->server_cache_dir, sizeof(request->server_cache_dir));
        ctl_read_str(r, request->client_cache_dir, sizeof(request->client_cache_dir));
    }
    if( !r->bad && ToriRSServer_ServCacheEnv() )
    {
        /* A server-cache world prepares the reload off the tick and applies
         * it at a later tick boundary: queued behind any in flight, answered
         * with the same CTL_FACT_RELOAD_DONE once applied (ctl_reload_step). */
        struct CtlReloadWaiting* waiting =
            ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*waiting));

        assert(waiting);
        waiting->request = request;
        waiting->conn = c;
        if( g_ctl_reload_tail )
            g_ctl_reload_tail->next = waiting;
        else
            g_ctl_reload_head = waiting;
        g_ctl_reload_tail = waiting;
        request = NULL;
        ctl_reload_step(srv);
    }
    else if( !r->bad )
    {
        /* A world on script packs and a server pack: applied now, on the
         * tick (ToriRSServer_Reload's own path stays synchronous). */
        ToriRSServer_Reload(srv, request, result);
        ctl_reload_answer(c, result);
    }
    ToriMem_Free(ToriMem_ServerNet(), request);
    ToriMem_Free(ToriMem_ServerNet(), result);
}

/* The messages the cheat sent its player, read back from a capture of this
 * one call, when no test capture is already running. */
static void
ctl_handle_cheat(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    char name[64];
    char line[512];
    const char* text;
    struct ToriRSServerPlayer* player;
    struct ToriRSServerPlayer* caller_active = srv->active_player;
    struct ToriRSServerCapture* capture = NULL;
    enum ToriRSServerTriggerResult verdict;

    ctl_read_str(r, name, sizeof(name));
    ctl_read_str(r, line, sizeof(line));
    if( r->bad )
        return;
    player = ctl_find_player(srv, name);
    if( !player )
    {
        char reply[160];

        snprintf(reply, sizeof(reply), "no player named %s is logged in", name);
        ctl_send_line(c, reply);
        ctl_send_status(srv, c);
        return;
    }
    text = line;
    while( *text == ':' )
        text++;
    if( !srv->capture )
    {
        capture = ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*capture));
        assert(capture);
        ToriRSServer_CaptureBegin(srv, capture);
    }
    ToriRSServer_WorldSetActive(srv, player);
    verdict = ToriRSServer_RunCheatForTest(srv, text);
    ToriRSServer_WorldSetActive(srv, caller_active);
    if( capture )
    {
        ToriRSServer_CaptureEnd(srv);
        for( int i = ToriRSServer_CaptureFindNamed(capture, PKT_NAME_MESSAGE_GAME, 0); i >= 0;
             i = ToriRSServer_CaptureFindNamed(capture, PKT_NAME_MESSAGE_GAME, i + 1) )
        {
            char message[TORIRSSERVER_CAPTURE_BYTES];

            if( capture->packets[i].recipient_pid != player->pid )
                continue;
            if( ToriRSServer_WireReadMessageGame(srv->wire ? srv->wire : ToriRSServer_WireDefault(),
                                                 capture->packets[i].data, capture->packets[i].len,
                                                 message, (int)sizeof(message)) )
                ctl_send_line(c, message);
        }
        ToriMem_Free(ToriMem_ServerNet(), capture);
    }
    ctl_send_line(c, verdict == TORIRSSERVER_TRIGGER_RAN      ? "cheat: ran"
                     : verdict == TORIRSSERVER_TRIGGER_FAILED ? "cheat: refused"
                                                              : "cheat: unknown command");
    ctl_send_status(srv, c);
}

/* Who CTL_LOGOUT asked to leave, and when: the second ask, once the client
 * has had its chance, ends the session outright. */
#define CTL_LOGOUT_ASKED_MAX 16
#define CTL_LOGOUT_GRACE_TICKS 10

static struct
{
    int pid;
    uint32_t login_generation;
    int tick;
} g_ctl_logout_asked[CTL_LOGOUT_ASKED_MAX];

/*
 * CTL_LOGOUT: send the player the server's LOGOUT, which the client answers
 * as its own Logout button -- closed, back to the title, no reconnect -- and
 * the host's teardown saves them. Only killing the session is not a logout:
 * the client takes a dropped link for a lost one and reconnects into the same
 * player. Asked again for the same login after CTL_LOGOUT_GRACE_TICKS (a
 * client that ignored it), the session is ended.
 */
static void
ctl_handle_logout(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    char name[64];
    char reply[160];
    struct ToriRSServerPlayer* player;
    int slot = -1;

    ctl_read_str(r, name, sizeof(name));
    if( r->bad )
        return;
    player = ctl_find_player(srv, name);
    if( !player || !player->session )
        snprintf(reply, sizeof(reply), "no player named %s is logged in", name);
    else
    {
        for( int i = 0; i < CTL_LOGOUT_ASKED_MAX && slot < 0; i++ )
            if( g_ctl_logout_asked[i].pid == player->pid + 1 &&
                g_ctl_logout_asked[i].login_generation == player->login_generation )
                slot = i;
        /* Either way it is a logout, so the socket's close removes the player
         * rather than leaving it in the world detached. */
        player->logout_requested = 1;
        if( slot >= 0 && srv->tick - g_ctl_logout_asked[slot].tick >= CTL_LOGOUT_GRACE_TICKS )
        {
            ToriRSServer_SessionKill(player->session);
            g_ctl_logout_asked[slot].pid = 0;
            snprintf(reply, sizeof(reply), "logout: %s (session ended)", name);
            fprintf(stderr, "torirsserver: control link ended the session of '%s'\n", name);
        }
        else
        {
            if( slot < 0 )
            {
                slot = 0;
                for( int i = 1; i < CTL_LOGOUT_ASKED_MAX; i++ )
                    if( g_ctl_logout_asked[i].tick < g_ctl_logout_asked[slot].tick )
                        slot = i;
                g_ctl_logout_asked[slot].pid = player->pid + 1;
                g_ctl_logout_asked[slot].login_generation = player->login_generation;
                g_ctl_logout_asked[slot].tick = srv->tick;
            }
            ToriRSServer_Send(player, PKT_NAME_LOGOUT, NULL, 0, 0);
            snprintf(reply, sizeof(reply), "logout: %s", name);
            fprintf(stderr, "torirsserver: control link logged out '%s'\n", name);
        }
    }
    ctl_send_line(c, reply);
    ctl_send_status(srv, c);
}

/* CTL_RESTART: say it to every player, then stop as a SIGTERM stops the
 * server (ToriRSServer_HostRequestShutdown): the host's next pass logs every
 * connection out, which is the one path that saves a player, and the process
 * exits. Not a reload and not a kill: the players' saves are what brings them
 * back at the same tile when the editor boots the next server. */
/* How this process stops itself: the host's shutdown request, set by
 * torirs_server_main.c (a test that links the control link alone has none,
 * and CTL_RESTART then only says so). */
static void (*g_ctl_stop)(void);

void
ToriRSServer_ControlSetStop(void (*stop)(void))
{
    g_ctl_stop = stop;
}

static void
ctl_handle_restart(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    char message[256];
    char reply[160];
    int told = 0;

    ctl_read_str(r, message, sizeof(message));
    if( r->bad )
        return;
    for( int p = 0; p < srv->player_count; p++ )
    {
        struct ToriRSServerPlayer* player = &srv->players[p];
        if( !player->active )
            continue;
        if( message[0] )
            ToriRSServer_SendMessage(player, message);
        told++;
    }
    if( !g_ctl_stop )
    {
        ctl_send_line(c, "restart: this process cannot stop itself (no host); nothing was done");
        return;
    }
    snprintf(reply, sizeof(reply), "restart: told %d player(s); saving them and stopping", told);
    fprintf(stderr, "torirsserver: control link asked for a restart (%d player(s) online)\n", told);
    ctl_send_line(c, reply);
    g_ctl_stop();
}

/* CTL_SNAPSHOT: the logged-in player as a save, written now to
 * `<saves>/snapshots/<account>.ini` -- the checkpoint serialiser, so every
 * non-zero varp is in it -- for a reader that wants the live state (the
 * account site's player editor) rather than the last logout's. */
static void
ctl_handle_snapshot(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    char name[64];
    char key[64];
    char path[1200];
    char reply[1300];
    struct ToriRSServerPlayer* player;

    ctl_read_str(r, name, sizeof(name));
    if( r->bad )
        return;
    player = ctl_find_player(srv, name);
    if( !player )
        snprintf(reply, sizeof(reply), "no player named %s is logged in", name);
    else
    {
        ToriRSServer_SaveFileName(player->account_name, key, sizeof(key));
        snprintf(path, sizeof(path), "%s/snapshots/%s.ini", ToriRSServer_SaveDir(), key);
        ToriRSServer_SaveMkdirParent(path);
        if( key[0] && ToriRSServer_SavePlayerCheckpoint(player, path) )
            snprintf(reply, sizeof(reply), "snapshot: %s", path);
        else
            snprintf(reply, sizeof(reply), "snapshot of %s could not be written", name);
    }
    ctl_send_line(c, reply);
    ctl_send_status(srv, c);
}

static void
ctl_handle_subscribe(
    struct CtlConn* c,
    struct CtlReader* r)
{
    uint32_t n;

    ctl_read_str(r, c->sub_player, sizeof(c->sub_player));
    n = ctl_read_u32(r);
    c->sub_count = 0;
    c->sub_primed = 0;
    for( uint32_t i = 0; i < n && !r->bad; i++ )
    {
        uint32_t id = ctl_read_u32(r);

        /* Any 32-bit varp id (a server-only one is `0x01000000 + n`); the store
         * is keyed on the id itself. */
        if( c->sub_count < CTL_SUBSCRIBE_MAX && id <= (uint32_t)INT32_MAX )
            c->sub_ids[c->sub_count++] = (int)id;
    }
    if( n == 0 )
        c->sub_player[0] = '\0';
}

/* CTL_FACT_VARS for every subscribed varp whose value moved (all of them,
 * the first time). */
static void
ctl_subscription_tick(
    struct ToriRSServer* srv,
    struct CtlConn* c)
{
    struct ToriRSServerPlayer* player;
    int changed[CTL_SUBSCRIBE_MAX];
    int changed_count = 0;
    struct CtlFrame frame;

    if( !c->sub_player[0] || c->sub_count <= 0 )
        return;
    player = ctl_find_player(srv, c->sub_player);
    if( !player )
        return;
    for( int i = 0; i < c->sub_count; i++ )
    {
        int32_t value = ToriRSServer_VarpsGet(&player->varps, c->sub_ids[i]);

        if( c->sub_primed && value == c->sub_values[i] )
            continue;
        c->sub_values[i] = value;
        changed[changed_count++] = i;
    }
    c->sub_primed = 1;
    if( changed_count == 0 )
        return;
    frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_VARS);
    ctl_frame_str(&frame, c->sub_player);
    ctl_frame_u32(&frame, (uint32_t)changed_count);
    for( int i = 0; i < changed_count; i++ )
    {
        ctl_frame_u32(&frame, (uint32_t)c->sub_ids[changed[i]]);
        ctl_frame_u32(&frame, (uint32_t)c->sub_values[changed[i]]);
    }
    ctl_frame_end(&frame);
}

/* ------------------------------------------------------------------ */
/* Version 3: the debugger's frames (docs/SCRIPT_DEBUGGER.md §10)      */
/* ------------------------------------------------------------------ */

/* Write what the socket takes now (a repack request should not wait for the
 * next tick's pump). What it does not take goes out with the next pump. */
static void
ctl_flush_some(struct CtlConn* c)
{
    while( c->out_len > 0 )
    {
        int put = (int)send(c->fd, (const char*)c->out, (size_t)c->out_len, 0);

        if( put <= 0 )
            return;
        memmove(c->out, c->out + put, (size_t)(c->out_len - put));
        c->out_len -= put;
    }
}

uint32_t
ToriRSServer_ControlRepackAsk(
    int everything,
    const char* why)
{
    for( int i = 0; i < CTL_CONN_MAX; i++ )
    {
        struct CtlConn* c = g_ctl[i];
        struct CtlFrame frame;
        uint32_t id;

        if( !c || !c->hello_ok || c->closing || c->version < 3 || c->repack_count == CTL_REPACK_PENDING_MAX )
            continue;
        id = ++g_ctl_repack_next;
        c->repack_ids[c->repack_count++] = id;
        frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_REPACK_REQ);
        ctl_frame_u32(&frame, id);
        ctl_frame_u32(&frame, everything ? 0u : 1u);
        ctl_frame_str(&frame, why ? why : "");
        ctl_frame_end(&frame);
        ctl_flush_some(c);
        fprintf(stderr, "torirsserver: control link: the debugger asks the editor for a %s Submit (request %u)\n",
                everything ? "full" : "scripts-only", id);
        return id;
    }
    return 0;
}

int
ToriRSServer_ControlRepackPending(uint32_t request)
{
    for( int i = 0; i < CTL_CONN_MAX; i++ )
    {
        if( !g_ctl[i] )
            continue;
        for( int k = 0; k < g_ctl[i]->repack_count; k++ )
            if( g_ctl[i]->repack_ids[k] == request )
                return 1;
    }
    return 0;
}

/* Take `request` off the link's pending list; 1 when it was there. */
static int
ctl_repack_take(
    struct CtlConn* c,
    uint32_t request)
{
    for( int k = 0; k < c->repack_count; k++ )
    {
        if( c->repack_ids[k] != request )
            continue;
        memmove(&c->repack_ids[k], &c->repack_ids[k + 1], (size_t)(c->repack_count - k - 1) * sizeof(uint32_t));
        c->repack_count--;
        return 1;
    }
    return 0;
}

static void
ctl_handle_repack_done(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    enum
    {
        ROWS_MAX = 16
    };
    uint32_t request = ctl_read_u32(r);
    uint32_t outcome = ctl_read_u32(r);
    uint32_t generation = ctl_read_u32(r);
    char message[512];
    char rows[ROWS_MAX][256];
    const char* row_ptrs[ROWS_MAX];
    uint32_t n;
    int kept = 0;

    ctl_read_str(r, message, sizeof(message));
    n = ctl_read_u32(r);
    for( uint32_t i = 0; i < n && !r->bad; i++ )
    {
        char row[256];

        ctl_read_str(r, row, sizeof(row));
        if( kept < ROWS_MAX )
        {
            snprintf(rows[kept], sizeof(rows[0]), "%s", row);
            row_ptrs[kept] = rows[kept];
            kept++;
        }
    }
    if( r->bad )
        return;
    if( !ctl_repack_take(c, request) )
    {
        fprintf(stderr, "torirsserver: control link: an answer to repack %u, which was not asked here\n", request);
        return;
    }
    ToriRSServer_DebugRepackDone(srv, request, outcome, generation, message, row_ptrs, kept);
}

/* A link that goes answers the repacks it owed: the debugger is told the
 * editor went, and runs on the scripts as built. */
static void
ctl_repack_lost(
    struct ToriRSServer* srv,
    struct CtlConn* c)
{
    while( c->repack_count > 0 )
    {
        uint32_t id = c->repack_ids[0];

        ctl_repack_take(c, id);
        ToriRSServer_DebugRepackDone(srv, id, TORIRSSERVER_REPACK_LOST, 0,
                                     "the editor's link closed before the repack finished", NULL, 0);
    }
}

/* CTL_FACT_DEBUG_STATE, when it changed since the last one sent (or never
 * went). A link older than version 3, or a server with no debugger, has none. */
static void
ctl_debug_state_tick(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    const struct ToriRSServerDebugSummary* summary,
    uint32_t signature)
{
    struct CtlFrame frame;
    int waiting = ToriRSServer_WorldWaitingCount();
    int rows;

    if( c->debug_sent && c->debug_sig == signature )
        return;
    c->debug_sig = signature;
    c->debug_sent = 1;
    frame = ctl_frame_begin(c, TORIRSSERVER_CTL_FACT_DEBUG_STATE);
    ctl_frame_u32(&frame, (uint32_t)summary->clients);
    ctl_frame_u32(&frame, summary->generation);
    ctl_frame_u32(&frame, (uint32_t)summary->retired);
    ctl_frame_u32(&frame, (uint32_t)summary->thread_count);
    rows = summary->thread_count < TORIRSSERVER_CTL_DEBUG_ROWS ? summary->thread_count : TORIRSSERVER_CTL_DEBUG_ROWS;
    for( int i = 0; i < rows; i++ )
    {
        const struct ToriRSServerDebugThreadRow* t = &summary->threads[i];

        ctl_frame_u32(&frame, t->id);
        ctl_frame_u32(&frame, t->flags);
        ctl_frame_u32(&frame, t->generation);
        ctl_frame_str(&frame, t->name);
        ctl_frame_str(&frame, t->file);
        ctl_frame_u32(&frame, (uint32_t)t->line);
        ctl_frame_u32(&frame, (uint32_t)t->x);
        ctl_frame_u32(&frame, (uint32_t)t->z);
        ctl_frame_u32(&frame, (uint32_t)t->level);
    }
    ctl_frame_u32(&frame, (uint32_t)summary->zone_count);
    rows = summary->zone_count < TORIRSSERVER_CTL_DEBUG_ROWS ? summary->zone_count : TORIRSSERVER_CTL_DEBUG_ROWS;
    for( int i = 0; i < rows; i++ )
    {
        ctl_frame_u32(&frame, (uint32_t)summary->zones[i][0]);
        ctl_frame_u32(&frame, (uint32_t)summary->zones[i][1]);
        ctl_frame_u32(&frame, (uint32_t)summary->zones[i][2]);
    }
    ctl_frame_u32(&frame, (uint32_t)waiting);
    rows = waiting < TORIRSSERVER_CTL_DEBUG_ROWS ? waiting : TORIRSSERVER_CTL_DEBUG_ROWS;
    for( int i = 0; i < rows; i++ )
    {
        char what[96] = "";
        int x = 0;
        int z = 0;
        int level = 0;
        int age = 0;

        ToriRSServer_WorldWaitingRow(srv, i, what, sizeof(what), &x, &z, &level, &age);
        ctl_frame_str(&frame, what);
        ctl_frame_u32(&frame, (uint32_t)x);
        ctl_frame_u32(&frame, (uint32_t)z);
        ctl_frame_u32(&frame, (uint32_t)level);
        ctl_frame_u32(&frame, (uint32_t)age);
    }
    ctl_frame_end(&frame);
}

static void
ctl_handle_debug_req(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    int action = (int)ctl_read_u32(r);
    int a = (int)ctl_read_u32(r);
    int b = (int)ctl_read_u32(r);
    int cc = (int)ctl_read_u32(r);
    char scope[160] = "";
    char reply[256];

    if( action == TORIRSSERVER_CTL_DEBUG_BREAK_SCOPE )
        ctl_read_str(r, scope, sizeof(scope));
    if( r->bad )
        return;
    if( !srv->debug )
        snprintf(reply, sizeof(reply), "debug: this server runs no debugger (start it with --debug-port)");
    else
        ToriRSServer_DebugEditorRequest(srv, action, a, b, cc, scope, reply, sizeof(reply));
    fprintf(stderr, "torirsserver: control link: %s\n", reply);
    ctl_send_line(c, reply);
    c->debug_sent = 0; /* the state goes again, changed or not: it answers */
}

static void
ctl_handle_apply_pending(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    struct CtlReader* r)
{
    int scope = (int)ctl_read_u32(r);
    int a = (int)ctl_read_u32(r);
    int b = (int)ctl_read_u32(r);
    int cc = (int)ctl_read_u32(r);
    int before = ToriRSServer_WorldWaitingCount();
    int applied;
    char reply[160];

    if( r->bad )
        return;
    applied = ToriRSServer_WorldWaitingApply(srv, scope, a, b, cc, 1);
    snprintf(reply, sizeof(reply), "apply now: %d waiting change(s) applied under the halt; %d still wait",
             before - ToriRSServer_WorldWaitingCount(), ToriRSServer_WorldWaitingCount());
    (void)applied;
    fprintf(stderr, "torirsserver: control link: %s\n", reply);
    ctl_send_line(c, reply);
    c->debug_sent = 0;
}

/* One request. Returns 0 to close the link. */
static int
ctl_dispatch(
    struct ToriRSServer* srv,
    struct CtlConn* c,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length)
{
    struct CtlReader r = { payload, length, 0, 0 };

    if( type == TORIRSSERVER_CTL_HELLO )
        ctl_handle_hello(srv, c, &r);
    else if( !c->hello_ok )
    {
        fprintf(stderr, "torirsserver: control link: frame %u before an accepted hello\n", type);
        return 0;
    }
    else if( type == TORIRSSERVER_CTL_STATUS )
        ctl_send_status(srv, c);
    else if( type == TORIRSSERVER_CTL_RELOAD )
        ctl_handle_reload(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_CHEAT )
        ctl_handle_cheat(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_SUBSCRIBE )
        ctl_handle_subscribe(c, &r);
    else if( type == TORIRSSERVER_CTL_PLAYERS )
        ctl_send_players(srv, c);
    else if( type == TORIRSSERVER_CTL_LOGOUT )
        ctl_handle_logout(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_SNAPSHOT )
        ctl_handle_snapshot(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_RESTART )
        ctl_handle_restart(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_DEBUG_REQ )
        ctl_handle_debug_req(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_APPLY_PENDING )
        ctl_handle_apply_pending(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_REPACK_DONE )
        ctl_handle_repack_done(srv, c, &r);
    else if( type == TORIRSSERVER_CTL_BYE )
        c->closing = 1;
    else
    {
        fprintf(stderr, "torirsserver: control link: unknown frame %u\n", type);
        return 0;
    }
    if( r.bad )
    {
        fprintf(stderr, "torirsserver: control link: malformed frame %u (%u bytes)\n", type,
                length);
        return 0;
    }
    return 1;
}

/* Read what is there, answer every whole frame, write what the socket takes.
 * Returns 0 when the connection is done. */
static int
ctl_pump(
    struct ToriRSServer* srv,
    struct CtlConn* c)
{
    int consumed = 0;

    for( ;; )
    {
        int got;

        if( c->in_cap - c->in_len < 4096 )
        {
            c->in_cap = c->in_cap ? c->in_cap * 2 : 8192;
            c->in = ToriMem_Realloc(ToriMem_ServerNet(), c->in, (size_t)c->in_cap);
            assert(c->in);
        }
        got = (int)recv(c->fd, (char*)c->in + c->in_len, (size_t)(c->in_cap - c->in_len), 0);
        if( got > 0 )
        {
            c->in_len += got;
            continue;
        }
        if( got == 0 )
        {
            c->closing = 1;
            break;
        }
        if( sock_interrupted() )
            continue;
        if( sock_would_block() )
            break;
        return 0;
    }
    while( c->in_len - consumed >= 8 )
    {
        uint32_t type = ctl_get_u32(c->in + consumed);
        uint32_t length = ctl_get_u32(c->in + consumed + 4);

        if( length > TORIRSSERVER_CTL_FRAME_MAX )
        {
            fprintf(stderr, "torirsserver: control link: frame of %u bytes refused\n", length);
            return 0;
        }
        if( (uint32_t)(c->in_len - consumed - 8) < length )
            break;
        if( !ctl_dispatch(srv, c, type, c->in + consumed + 8, length) )
            return 0;
        consumed += 8 + (int)length;
        if( c->closing )
            break;
    }
    if( consumed > 0 )
    {
        memmove(c->in, c->in + consumed, (size_t)(c->in_len - consumed));
        c->in_len -= consumed;
    }
    if( c->hello_ok )
        ctl_subscription_tick(srv, c);
    /* Write what the socket takes now; the rest goes out next tick. */
    while( c->out_len > 0 )
    {
        int put = (int)send(c->fd, (const char*)c->out, (size_t)c->out_len, 0);

        if( put > 0 )
        {
            memmove(c->out, c->out + put, (size_t)(c->out_len - put));
            c->out_len -= put;
            continue;
        }
        if( put < 0 && sock_interrupted() )
            continue;
        if( put < 0 && sock_would_block() )
            break;
        return 0;
    }
    return !(c->closing && c->out_len == 0);
}

void
ToriRSServer_ControlBetweenTicks(struct ToriRSServer* srv)
{
    assert(srv);
    if( g_ctl_reload_job || g_ctl_reload_head )
        ctl_reload_step(srv);
    for( int i = 0; i < CTL_CONN_MAX && g_ctl_count > 0; i++ )
    {
        if( !g_ctl[i] )
            continue;
        if( ctl_pump(srv, g_ctl[i]) )
            continue;
        fprintf(stderr, "torirsserver: control link closed (slot %d)\n", i);
        ctl_repack_lost(srv, g_ctl[i]);
        ctl_conn_free(g_ctl[i]);
        g_ctl[i] = NULL;
        g_ctl_count--;
    }
    /* A reload a request just began may already be done (a refusal). */
    if( g_ctl_reload_job || g_ctl_reload_head )
        ctl_reload_step(srv);
}

int
ToriRSServer_ControlWaitMs(void)
{
    if( g_ctl_reload_job || g_ctl_reload_head )
        return 5;
    return g_ctl_count > 0 ? 20 : -1;
}

void
ToriRSServer_ControlTick(struct ToriRSServer* srv)
{
    assert(srv);
    /* A reload prepared since the last tick applies first, before this
     * tick's requests are read. */
    if( g_ctl_reload_job || g_ctl_reload_head )
        ctl_reload_step(srv);
    if( g_ctl_count > 0 )
    {
        for( int i = 0; i < CTL_CONN_MAX; i++ )
        {
            if( !g_ctl[i] )
                continue;
            if( ctl_pump(srv, g_ctl[i]) )
                continue;
            fprintf(stderr, "torirsserver: control link closed (slot %d)\n", i);
            ctl_repack_lost(srv, g_ctl[i]);
            ctl_conn_free(g_ctl[i]);
            g_ctl[i] = NULL;
            g_ctl_count--;
        }
    }
    /* Frozen zones: the waiting changes of zones nobody holds any more
     * apply here, after the control link's own requests (a reload commit,
     * an Apply now) and before any phase of this tick. */
    if( ToriRSServer_WorldWaitingCount() > 0 )
        ToriRSServer_WorldWaitingApply(srv, TORIRSSERVER_APPLY_ALL, 0, 0, 0, 0);
    /* The debug state to every version-3 editor, when it changed; it is
     * written out with the link's next pump. */
    if( g_ctl_count > 0 && srv->debug )
    {
        struct ToriRSServerDebugSummary* summary = ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*summary));
        uint32_t signature = 0;

        assert(summary);
        ToriRSServer_DebugSummarize(srv, summary, &signature);
        for( int i = 0; i < CTL_CONN_MAX; i++ )
            if( g_ctl[i] && g_ctl[i]->hello_ok && g_ctl[i]->version >= 3 && !g_ctl[i]->closing )
            {
                ctl_debug_state_tick(srv, g_ctl[i], summary, signature);
                ctl_flush_some(g_ctl[i]);
            }
        ToriMem_Free(ToriMem_ServerNet(), summary);
    }
    /* Whatever a reload retired and nothing runs on any more. */
    if( ToriRSServer_ScriptsRetiredCount(srv) > 0 )
        ToriRSServer_ScriptsRetireSweep(srv);
}
