/*
 * The web build's disk.
 *
 * A browser tab cannot open a 170MB cache directory, and would not want to: the
 * client reads a few thousand archives out of it over a session and never most
 * of them. So this process keeps the cache open and answers reads one at a
 * time, running the *same* PlatformX_IO_LoadItem the native client runs. That
 * is what makes the two builds agree: there is no second implementation of
 * "what does this archive request mean", only one, on this side of the socket.
 *
 * It also serves build-web/ as static files, so `io_server` on its own is the
 * whole thing you need to run to open the client in a browser.
 *
 *   POST /io          an IOWire request batch -> an IOWire response batch
 *   GET  /boot/<path>  a manifest or RevConfig INI, under --boot-root
 *   GET  /cache/dat1/<table>/<archive>[?flags=N][&manifest=<path>]
 *                     one raw dat1 container, proxied off a LostCity server
 *   GET  /cache/dat1/web/<path>[?manifest=<path>]
 *                     a sound file (.sf2, .mid) of that server's web port
 *   POST /cache/dat1/batch[?manifest=<path>]
 *                     several of those in one request, pipelined on the socket
 *   POST /telemetry   one report from the page's black box
 *                     (src/web/torirs_telemetry.js), appended as a line to
 *                     <--telemetry-dir>/<UTC date>.jsonl
 *   GET  /status      what this process is serving, as a page
 *   GET  /stats       the same counters, one line, for scripts
 *   GET  /...          a file under --root (default build-web/), "/" -> index.html
 *
 * ## The client names its world, not the command line
 *
 * Nothing about which world this serves is settled at startup. A batch names
 * the cache it is about, and a container fetch names the manifest it is booting
 * -- the same manifest path the client fetched through GET /boot/<path> moments
 * earlier, so there is one spelling of "which world" and no way for the two
 * ends to disagree about it. Caches, on-demand connections and parsed manifests
 * are all opened on first use and kept.
 *
 * So one process serves every world at once, and `--manifest` is only a
 * preopen: it moves "that server is not running" from a browser tab to the
 * command line that asked for it. It used to be the only way to reach an
 * on-demand world at all, which meant a second world meant a second process on
 * a second port.
 *
 * ## Why the dat1 proxy is here and not in the page
 *
 * A dat1 cache lives on the LostCity server, and a browser cannot read it.
 * Half of it is the 2004 on-demand protocol on the game port -- raw TCP,
 * which a page has no way to speak -- and the other half is eight jag
 * archives served over HTTP with no Access-Control-Allow-Origin, so a page
 * on this server's origin gets an opaque response it cannot read a byte of.
 * Neither is a gap in the page; both are what that server is.
 *
 * So this process holds the on-demand client and the page asks it. What
 * crosses is the container exactly as the server serves it, undecoded: the
 * browser stores raw containers for dat2 already, and one shape for both is
 * what keeps a single decode step at the far end.
 *
 * A library (io_server.h): io_server_main.c runs it alone, and the website
 * server can host it in its own process (`website_server --host io`).
 */

#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "service/http_server.h"
#include "io_server.h"
#include "js5/server/js5_server.h"
#include "torirsserver/torirs_server_savefile.h"

#include "bootmanifest/bootmanifest.h"
#include "task/asyncio.h"
#include "platform/io_wire.h"
#include "platform/platform_x_http.h"
#include "platform/platform_x_io.h"
#include "platform/platform_x_io_ondemand.h"

#include <assert.h>
#include <rscache.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <pthread.h>
#endif
#include <time.h>

#define IO_SERVER_DEFAULT_ROOT "build-web"

/*
 * One open cache.
 *
 * Each carries its own PlatformX_IO: what one cache holds must never answer a
 * read against another.
 */
/* Long enough for a full-length cache directory plus the profile tail, so a
 * slot's log line never comes out cut in half. */
#define IO_SERVER_DESCRIBE_MAX (IOWIRE_CACHE_DIR_MAX + 128)

struct CacheSlot
{
    char dir[IOWIRE_CACHE_DIR_MAX];
    struct RSCache profile;
    struct PlatformX_IO* px;
    struct RSCache_Dat1Disk* dat1_disk;
    struct RSCache_Dat2Disk* dat2_disk;
    char describe[IO_SERVER_DESCRIBE_MAX];
    int failed_open; /* remember a refusal so it is reported once, not per read */
};

#define IO_SERVER_MAX_CACHES 8

/*
 * One LostCity server this process proxies.
 *
 * Keyed on the resolved endpoint rather than on the manifest that named it:
 * two manifests pointing at the same server are the same wire, and opening a
 * second connection for the second manifest would spend a slot — and a socket
 * the server moves into file-pipe state — on a server already held.
 */
struct OnDemandSource
{
    char host[128];
    int port;
    int ws_port;
    struct PlatformX_IO* px;
    char describe[IO_SERVER_DESCRIBE_MAX];
    int failed_open; /* remember a refusal so it is reported once, not per read */
};

#define IO_SERVER_MAX_ONDEMAND 4

/* A manifest path as the client spelled it, and the endpoint it resolved to.
 * `source` is an index into IoServer::ondemand, or -1 for a manifest that
 * parsed but names no on-demand cache — a negative answer worth caching, since
 * otherwise every read against a disk world re-parses the INI to be told so. */
struct ManifestBinding
{
    char path[HTTP_MAX_PATH];
    int source;
};

#define IO_SERVER_MAX_MANIFESTS 8

struct IoServer
{
    /*
     * Caches are opened on demand, because which one a client wants is the
     * client's business: the page's command line is its query string, so the
     * manifest can change without restarting anything. Every batch names its
     * cache (see IOWireCache), and the first request for one opens it.
     */
    struct CacheSlot caches[IO_SERVER_MAX_CACHES];
    int cache_count;

    /*
     * The LostCity proxies.
     *
     * There used to be one, settled at startup from --manifest, on the reading
     * that an on-demand cache IS the server named in [net:boot] and so there
     * could only be one per process. The first half is true; the second did not
     * follow from it. A disk cache is keyed on its directory and opened when a
     * batch names it, and the same is available here — the key is the endpoint,
     * and what names it is the client's manifest.
     *
     * So this is a table on the same terms as `caches`, and --manifest is now
     * only a preopen. What that buys is the thing the file header claims for
     * the disk side: the manifest can change without restarting anything, which
     * for an ondemand world it previously could not.
     */
    struct OnDemandSource ondemand[IO_SERVER_MAX_ONDEMAND];
    int ondemand_count;

    /*
     * Resolved manifest path -> endpoint, so a manifest is parsed once rather
     * than on every container fetch. A dat1 read is already a blocking round
     * trip; adding an INI parse in front of each one would be the larger half.
     */
    struct ManifestBinding manifests[IO_SERVER_MAX_MANIFESTS];
    int manifest_count;

    char root[512];
    /* --page-query: what a bare GET / is sent to ("" = serve index.html
     * as is). A profile names its page's command line once, here, so the
     * URL a person types stays http://host:port/. */
    char page_query[640];
    /* --maped-port: the map-editor daemon /maped/ proxies to (0 = off;
     * io_maped_proxy.c). */
    int maped_port;
    /* Where GET /boot/<path> reads from: the tree the manifests live in, and
     * the root the caches themselves are resolved against. */
    char boot_root[512];
    char config_dir[256];
    char script_dir[256];
    int verbose;

    /* Only GET /status reads these. The banner already printed the port, but a
     * page reached through a hostname cannot see stdout. */
    int port;
    time_t started;

    long served;
    long failed;
    long bytes_out;

    /* `--telemetry-dir`: where POST /telemetry appends (handle_telemetry). */
    char telemetry_dir[512];
    long telemetry_reports;
    long telemetry_refused;
};

/* Resolve a client-named cache directory under the server's root. The name
 * arrives from another process, so it is input: no absolute paths, and nothing
 * that escapes the tree the server was pointed at.
 *
 * A `..` SEGMENT is not itself the danger, and refusing every one of them
 * refuses a legitimate cache: manifests live in manifests/ and name their
 * cache relative to themselves, so the honest spelling of the ordinary rev-239
 * cache is `manifests/../cache.osrs239`. What must be refused is a path that
 * LEAVES the root — a property of the resolved path, not of any segment in it.
 * So resolve first and judge after: a `..` with nothing left to pop is exactly
 * that escape, and is the one this rejects.
 *
 * Writes the resolved directory to `out`. Returns 0 (and leaves `out` empty)
 * for anything refused. */
static int
cache_dir_normalize(char const* dir, char* out, size_t cap)
{
    char const* cursor = dir;
    size_t used = 0;

    assert(dir);
    assert(out);
    assert(cap > 0);

    out[0] = '\0';
    if( !dir[0] )
        return 0;
    if( dir[0] == '/' )
        return 0;

    while( *cursor )
    {
        char const* end = strchr(cursor, '/');
        size_t len = end ? (size_t)(end - cursor) : strlen(cursor);

        if( len == 0 || (len == 1 && cursor[0] == '.') )
        {
            /* "" and "." resolve to the directory already held. */
        }
        else if( len == 2 && cursor[0] == '.' && cursor[1] == '.' )
        {
            char* last;
            if( used == 0 )
                return 0; /* nothing left to pop: this leaves the root */
            last = strrchr(out, '/');
            if( last )
                *last = '\0';
            else
                out[0] = '\0';
            used = strlen(out);
        }
        else
        {
            if( used + len + 2 > cap )
                return 0;
            if( used )
                out[used++] = '/';
            memcpy(out + used, cursor, len);
            used += len;
            out[used] = '\0';
        }

        if( !end )
            break;
        cursor = end + 1;
    }

    return out[0] != '\0';
}

static struct CacheSlot*
io_server_cache_for(
    struct IoServer* server,
    struct IOWireCache const* want)
{
    struct CacheSlot* slot = NULL;
    char path[1024];
    char quirks[32];
    char dir[IOWIRE_CACHE_DIR_MAX];

    assert(server);
    assert(want);

    if( !cache_dir_normalize(want->dir, dir, sizeof(dir)) )
    {
        fprintf(stderr, "io_server: refusing cache directory '%s'\n", want->dir);
        return NULL;
    }

    /* Keyed on the RESOLVED directory, not the spelling that arrived. The page
     * names its cache relative to its own manifest and the --manifest preopen
     * names it relative to the boot root, so one cache reaches here spelled two
     * ways; matching on the raw string would open it twice and spend the
     * second slot on a cache already held. */
    for( int i = 0; i < server->cache_count; i++ )
    {
        if( strcmp(server->caches[i].dir, dir) == 0 )
            return server->caches[i].failed_open ? NULL : &server->caches[i];
    }

    if( server->cache_count >= IO_SERVER_MAX_CACHES )
    {
        fprintf(stderr, "io_server: no room for another cache (%d open)\n", server->cache_count);
        return NULL;
    }

    slot = &server->caches[server->cache_count++];
    memset(slot, 0, sizeof(*slot));
    snprintf(slot->dir, sizeof(slot->dir), "%s", dir);
    slot->profile = RSCache_ProfileForIdentity(
        (enum RSCache_Game)want->game,
        (enum RSCache_Epoch)want->epoch,
        want->revision,
        want->quirks);

    RSCache_QuirksName(slot->profile.quirks, quirks, (int)sizeof(quirks));
    snprintf(
        slot->describe,
        sizeof(slot->describe),
        "%s (%s %s rev %d quirks %s)",
        dir,
        RSCache_EpochName(slot->profile.epoch),
        RSCache_GameName(slot->profile.game),
        slot->profile.revision,
        quirks);

    snprintf(path, sizeof(path), "%s/%s", server->boot_root, slot->dir);

    slot->px = PlatformX_IO_New();
    if( !slot->px )
    {
        slot->failed_open = 1;
        return NULL;
    }

    if( slot->profile.epoch == RSCACHE_EPOCH_DAT1 )
    {
        slot->dat1_disk = RSCache_Dat1DiskNewFromDirectory(path);
        if( !slot->dat1_disk )
        {
            fprintf(stderr, "io_server: no dat1 cache at %s\n", path);
            slot->failed_open = 1;
            return NULL;
        }
        PlatformX_IO_InitDat1Disk(slot->px, slot->dat1_disk);
    }
    else
    {
        slot->dat2_disk = RSCache_Dat2DiskNewFromDirectory(path);
        if( !slot->dat2_disk )
        {
            fprintf(stderr, "io_server: no dat2 cache at %s\n", path);
            slot->failed_open = 1;
            return NULL;
        }
        /* Table ids and the map XTEA gate are properties of the identity, not
         * of the container; without this every logical table is ABSENT. */
        RSCache_Dat2DiskSetProfile(slot->dat2_disk, &slot->profile);
        if( RSCache_MapLocsEncrypted(&slot->profile) )
        {
            char xtea_path[1152];
            snprintf(xtea_path, sizeof(xtea_path), "%s/xteas.json", path);
            /* rscache keeps XTEA keys in one global table, so two open caches
             * that both need keys share it. Fine for the caches we ship (only
             * one era is keyed at a time); worth knowing before adding a
             * second keyed cache to a single session. */
            if( RSCache_XteaConfigLoadKeys(xtea_path) <= 0 )
                fprintf(stderr, "io_server: no xtea keys at %s (world maps may fail)\n",
                        xtea_path);
        }
        PlatformX_IO_InitDat2Disk(slot->px, slot->dat2_disk);
    }

    PlatformX_IO_InitConfigPath(slot->px, server->config_dir);
    PlatformX_IO_InitScriptPath(slot->px, server->script_dir);
    printf("io_server: opened %s\n", slot->describe);
    fflush(stdout);
    return slot;
}

/* -------------------------------------------------------------- on demand */

/* Defined with the static-file routes, which is where the rule it enforces
 * belongs; a manifest path is subject to the same one. */
static int
sanitize_path(char const* path, char* out, int out_size);

/*
 * One named query parameter, or 0 when absent.
 *
 * Matched at a parameter boundary rather than with strstr, which is what the
 * flags= read above does and would find `oldflags=` just as happily. Not
 * percent-decoded, for the same reason sanitize_path does not decode a path:
 * nothing this server is asked for needs it, and a decoder is a second place
 * for "what does this name mean" to be answered differently.
 */
static int
query_param(
    char const* tail,
    char const* name,
    char* out,
    int cap)
{
    char const* cursor = strchr(tail, '?');
    int name_len = (int)strlen(name);

    assert(tail);
    assert(name);
    assert(out);
    assert(cap > 0);

    out[0] = '\0';
    if( !cursor )
        return 0;
    cursor++;

    while( *cursor )
    {
        char const* value_end = strchr(cursor, '&');
        if( !value_end )
            value_end = cursor + strlen(cursor);

        if( (int)(value_end - cursor) > name_len + 1 &&
            strncmp(cursor, name, (size_t)name_len) == 0 &&
            cursor[name_len] == '=' )
        {
            int len = (int)(value_end - cursor) - name_len - 1;
            if( len >= cap )
                return 0;
            memcpy(out, cursor + name_len + 1, (size_t)len);
            out[len] = '\0';
            return 1;
        }
        cursor = *value_end ? value_end + 1 : value_end;
    }
    return 0;
}

/*
 * Get, or open, the wire to one LostCity server.
 *
 * Opening is where a dead server is discovered, and `failed_open` is what keeps
 * that from being rediscovered per read: the slot is kept, marked, and refused
 * from then on. Not retried, because the retry that matters is the operator
 * starting the server, and that is a restart of nothing — the next process to
 * ask gets a fresh slot.
 */
static struct OnDemandSource*
io_server_ondemand_for(
    struct IoServer* server,
    char const* host,
    int port,
    int ws_port)
{
    struct OnDemandSource* source;
    int enabled;

    assert(server);
    assert(host);

    for( int i = 0; i < server->ondemand_count; i++ )
    {
        if( strcmp(server->ondemand[i].host, host) == 0 &&
            server->ondemand[i].port == port &&
            server->ondemand[i].ws_port == ws_port )
            return server->ondemand[i].failed_open ? NULL : &server->ondemand[i];
    }

    if( server->ondemand_count >= IO_SERVER_MAX_ONDEMAND )
    {
        fprintf(stderr, "io_server: no room for another on-demand source (%d open)\n",
                server->ondemand_count);
        return NULL;
    }

    source = &server->ondemand[server->ondemand_count++];
    memset(source, 0, sizeof(*source));
    snprintf(source->host, sizeof(source->host), "%s", host);
    source->port = port;
    source->ws_port = ws_port;
    snprintf(source->describe, sizeof(source->describe),
        "%s:%d (dat1 on demand, web port %d)", host, port, ws_port);

    source->px = PlatformX_IO_New();
    assert(source->px);
    /* No hydration directory here on purpose: io_server PROXIES this cache to
     * a browser, which keeps its own copy in IndexedDB. A second one on the
     * server's disk would be a copy nobody reads. */
    enabled = PlatformXIO_Dat1OnDemandEnable(source->px, host, port, ws_port, NULL);
    if( enabled != 0 )
    {
        fprintf(stderr,
            "io_server: %s is not serving a cache (game port %d, web port %d)\n",
            host, port, ws_port);
        source->failed_open = 1;
        return NULL;
    }
    printf("io_server: proxying %s\n", source->describe);
    fflush(stdout);
    return source;
}

/*
 * The client's manifest, resolved to the server it names.
 *
 * The path is read the same way GET /boot/<path> reads one — under --boot-root,
 * sanitized — because it IS the same file, fetched by the same client moments
 * earlier. Anything else would mean two spellings of "which manifest" and a way
 * for them to disagree.
 */
static struct OnDemandSource*
io_server_ondemand_for_manifest(
    struct IoServer* server,
    char const* manifest_path)
{
    static struct BootManifest manifest; /* ~KBs; not worth a stack frame */
    struct ManifestBinding* binding = NULL;
    struct OnDemandSource* source;
    char rel[HTTP_MAX_PATH];
    char full[HTTP_MAX_PATH + 512];
    char with_slash[HTTP_MAX_PATH];

    assert(server);
    assert(manifest_path);

    for( int i = 0; i < server->manifest_count; i++ )
    {
        if( strcmp(server->manifests[i].path, manifest_path) == 0 )
        {
            if( server->manifests[i].source < 0 )
                return NULL;
            return &server->ondemand[server->manifests[i].source];
        }
    }

    /* sanitize_path wants a rooted path, and it is what decides whether this
     * one may be opened at all — so the leading slash is added rather than the
     * check being skipped for a spelling that arrived without one. */
    snprintf(with_slash, sizeof(with_slash), "%s%s",
             manifest_path[0] == '/' ? "" : "/", manifest_path);
    if( sanitize_path(with_slash, rel, (int)sizeof(rel)) != 0 || rel[0] != '/' )
    {
        fprintf(stderr, "io_server: refusing manifest path '%s'\n", manifest_path);
        return NULL;
    }
    snprintf(full, sizeof(full), "%s%s", server->boot_root, rel);

    if( BootManifest_LoadFile(&manifest, full) != 0 )
    {
        fprintf(stderr, "io_server: cannot read manifest %s\n", full);
        return NULL;
    }

    if( server->manifest_count < IO_SERVER_MAX_MANIFESTS )
    {
        binding = &server->manifests[server->manifest_count++];
        snprintf(binding->path, sizeof(binding->path), "%s", manifest_path);
        binding->source = -1;
    }

    if( !manifest.cache_on_demand )
    {
        /* A disk world. Its reads come through POST /io, which names the cache
         * directly; there is nothing to proxy. Remembered as -1 so the next
         * read does not re-parse the file to reach the same answer. */
        return NULL;
    }

    source = io_server_ondemand_for(
        server,
        manifest.host[0] ? manifest.host : "localhost",
        manifest.port > 0 ? manifest.port : 43594,
        manifest.ws_port > 0 ? manifest.ws_port : 80);
    if( source && binding )
        binding->source = (int)(source - server->ondemand);
    return source;
}

/* ------------------------------------------------------------------ cache */

/*
 * The reference table is the one kind the client does NOT want in the form
 * PlatformX_IO_LoadItem produces. Locally that call decodes the table into a
 * pointer graph, which does not cross a socket; the client links the same
 * decoder, so what travels is the archive it decodes from. Everything else
 * goes through LoadItem untouched.
 */
static void
load_reference_table_raw(
    struct CacheSlot* slot,
    struct ToriRS_IOItem* item)
{
    int logical = item->u.reference_table.table_id;
    int table_id;
    struct RSCache_Dat2DiskArchive* archive;

    if( logical < 0 || logical >= RSCACHE_DAT2_TABLE_COUNT )
    {
        item->error_code = -1;
        return;
    }
    table_id = RSCache_Dat2DiskTableId(slot->dat2_disk, (enum RSCache_Dat2Table)logical);
    if( table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT )
    {
        item->error_code = -1;
        return;
    }

    archive = RSCache_Dat2DiskArchiveNewReferenceTableLoad(slot->dat2_disk, table_id);
    if( !archive )
    {
        item->error_code = -1;
        return;
    }

    /* Hand the payload over and let the (now data-less) archive go. */
    item->data = archive->data;
    item->data_size = archive->data_size;
    item->error_code = 0;
    archive->data = NULL;
    RSCache_Dat2DiskArchiveFree(archive);
}

/*
 * Does this slot hold the kind of cache the request needs?
 *
 * What a request asks for is input — it arrived from another process — not an
 * invariant. PlatformX_IO_LoadItem is entitled to assert that the disk it needs
 * is open, because in the native client App_Init opened it two calls earlier;
 * here the client is a browser tab, and an assert would take the whole server
 * down mid-session. It did once: a dat1 cache asked for a dat2 archive aborted
 * the server, and every later request in that tab failed at the transport with
 * nothing saying why. Now that a batch names its cache the right one gets
 * opened, and this is the backstop for a request that still does not fit the
 * cache it named.
 */
static int
slot_can_serve(
    struct CacheSlot* slot,
    struct ToriRS_IOItem const* item)
{
    int wants_dat1;

    if( item->kind == TORIRS_IOK_REFERENCE_TABLE )
        return slot->dat2_disk != NULL;
    if( item->kind != TORIRS_IOK_CACHE )
        return 1;

    wants_dat1 = item->u.cache.flags == TORIRS_IO_CACHE_DAT1 ||
                 item->u.cache.flags == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN ||
                 item->u.cache.flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY;

    return wants_dat1 ? (slot->dat1_disk != NULL) : (slot->dat2_disk != NULL);
}

static void
io_server_load(
    struct CacheSlot* slot,
    struct ToriRS_IOItem* item)
{
    item->data = NULL;
    item->data_size = 0;
    item->error_code = 0;

    /* null-sentinel: no slot serves this item */
    if( !slot || !slot_can_serve(slot, item) )
    {
        item->error_code = -1;
        return;
    }

    /*
     * Client-owned files are refused outright.
     *
     * They are a browser's own device settings, served by that client against
     * its own filesystem and never encoded onto the wire — so one arriving here
     * is a request this server has no business honouring. Refusing by kind
     * rather than trusting that nothing sends one keeps a remote "write this
     * path" from ever becoming reachable: this process would run it with its
     * own privileges, against a path a client chose.
     */
    /* A derived record (asyncio.h TORIRS_IOK_DERIVED_*) is the CLIENT's,
     * computed from its own cache and kept beside it, for the same reason:
     * a remote write would land beside this server's cache. The wire does not
     * carry these kinds (IOWire_RequestToItem makes them NONE); refused by
     * kind as well so that stays true if it ever does. */
    if( item->kind == TORIRS_IOK_FILE_READ || item->kind == TORIRS_IOK_FILE_WRITE ||
        item->kind == TORIRS_IOK_DERIVED_READ || item->kind == TORIRS_IOK_DERIVED_WRITE )
    {
        fprintf(stderr, "io: refusing a client-file request; those stay on the client\n");
        item->error_code = -1;
        return;
    }
    /* An account-server request (game/task_accounts_io.h) arriving over /io
     * would have this process post someone's password on to wherever its own
     * environment points. The gate answers those itself, at /oauth/. */
    if( item->kind == TORIRS_IOK_SCRIPT && strncmp(item->u.script.path, "auth/", 5) == 0 )
    {
        fprintf(stderr, "io: refusing an account-server request over /io\n");
        item->error_code = -1;
        return;
    }

    if( item->kind == TORIRS_IOK_REFERENCE_TABLE )
        load_reference_table_raw(slot, item);
    else
        PlatformX_IO_LoadItem(slot->px, item);
}

static void
handle_io_batch(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    struct IOWireReader reader;
    struct IOWireBuf out;
    struct IOWireCache wanted;
    struct CacheSlot* slot;
    int count;

    IOWireReader_Init(&reader, req->body, req->body_len);
    count = IOWire_BatchRead(&reader, &wanted);
    if( count < 0 )
    {
        res->status = 400;
        snprintf(res->content_type, sizeof(res->content_type), "text/plain; charset=utf-8");
        res->body = (void*)"malformed io batch\n";
        res->body_len = 19;
        res->owns_body = 0;
        return;
    }

    /* Every record in a batch is about the cache the batch named, so it is
     * resolved once — and a client naming one this server cannot open gets
     * failed items rather than a dropped connection. */
    slot = io_server_cache_for(server, &wanted);

    IOWireBuf_Init(&out);
    IOWire_BatchBegin(&out, NULL);

    for( int i = 0; i < count; i++ )
    {
        struct IOWireRequest wire_req;
        struct ToriRS_IOItem item;

        if( IOWire_ReadRequest(&reader, &wire_req) != 0 )
        {
            fprintf(stderr, "io: truncated request %d/%d\n", i, count);
            break;
        }

        IOWire_RequestToItem(&wire_req, &item);
        io_server_load(slot, &item);

        if( server->verbose || item.error_code != 0 )
        {
            char what[128];
            IOWire_DescribeItem(&item, what, (int)sizeof(what));
            fprintf(
                stderr,
                "io: %-26s %-30s %s (%d bytes)\n",
                slot ? slot->dir : wanted.dir,
                what,
                item.error_code == 0 ? "ok" : "FAILED",
                item.data_size);
        }
        if( item.error_code == 0 )
            server->served++;
        else
            server->failed++;

        IOWire_WriteResponse(&out, wire_req.req_id, &item);
        IOWire_FreeLoadedItem(&item);
    }

    if( out.error )
    {
        IOWireBuf_Free(&out);
        res->status = 500;
        snprintf(res->content_type, sizeof(res->content_type), "text/plain; charset=utf-8");
        res->body = (void*)"out of memory\n";
        res->body_len = 14;
        res->owns_body = 0;
        return;
    }

    server->bytes_out += out.len;
    res->status = 200;
    snprintf(res->content_type, sizeof(res->content_type), "application/octet-stream");
    res->body = out.data; /* handed to the server, freed after the write */
    res->body_len = out.len;
    res->owns_body = 1;
}

/* ------------------------------------------------------------ static files */

/* Reject anything that could escape the root. Query strings and fragments are
 * dropped; "%20" and friends are not decoded because no file we serve has one. */
static int
sanitize_path(
    char const* path,
    char* out,
    int out_size)
{
    int len = 0;

    if( path[0] != '/' )
        return -1;
    if( strstr(path, "..") )
        return -1;

    for( int i = 0; path[i] && path[i] != '?' && path[i] != '#'; i++ )
    {
        if( len >= out_size - 1 )
            return -1;
        out[len++] = path[i];
    }
    out[len] = '\0';
    if( len == 0 || out[len - 1] == '/' )
    {
        if( len + 10 >= out_size )
            return -1;
        snprintf(out + len, (size_t)(out_size - len), "index.html");
    }
    return 0;
}

static void
serve_file(
    struct IoServer* server,
    char const* full,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    FILE* file;
    long size;
    void* data;
    struct stat info;

    /*
     * A validator first, so a client that already has this file can be told so
     * instead of being sent it again.
     *
     * mtime and size together, which is what every static server uses and is
     * exactly as strong as the question being asked: "is the copy I fetched
     * still the file that is there?". It is not a content hash and does not
     * claim to be — a file rewritten within the same second at the same length
     * would be missed, which for a manifest someone is editing by hand is a
     * rounding error against re-reading it on every boot.
     */
    if( stat(full, &info) == 0 )
    {
        snprintf(
            res->etag,
            sizeof(res->etag),
            "\"%lld-%lld\"",
            (long long)info.st_mtime,
            (long long)info.st_size);
        if( HttpRequest_MatchesETag(req, res->etag) )
        {
            res->status = 304;
            res->body = NULL;
            res->body_len = 0;
            if( server->verbose )
                fprintf(stderr, "http: 304 %s (unchanged)\n", full);
            return;
        }
    }

    file = fopen(full, "rb");
    if( !file )
    {
        fprintf(stderr, "http: 404 %s\n", full);
        res->status = 404;
        res->etag[0] = '\0';
        return;
    }
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(file);
        res->status = 500;
        return;
    }
    data = ToriMem_Alloc(ToriMem_Net(), (size_t)size ? (size_t)size : 1);
    if( size > 0 && fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        ToriMem_Free(ToriMem_Net(), data);
        fclose(file);
        res->status = 500;
        return;
    }
    fclose(file);

    res->status = 200;
    snprintf(res->content_type, sizeof(res->content_type), "%s",
             HttpServer_ContentTypeForPath(full));
    res->body = data;
    res->body_len = (int)size;
    res->owns_body = 1;
    if( server->verbose )
        fprintf(stderr, "http: 200 %s (%ld bytes)\n", full, size);
}

static void
handle_static(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    char rel[HTTP_MAX_PATH];
    char full[HTTP_MAX_PATH + 512];

    if( sanitize_path(req->path, rel, (int)sizeof(rel)) != 0 )
    {
        res->status = 400;
        return;
    }
    /* A bare page request with a --page-query: the page with that query. A
     * relative Location keeps the path, so a page mounted under a prefix
     * behind a proxy redirects to itself. */
    if( server->page_query[0] && strcmp(rel, "/index.html") == 0 && !strchr(req->path, '?') )
    {
        res->status = 302;
        snprintf(res->location, sizeof(res->location), "?%s", server->page_query);
        return;
    }
    snprintf(full, sizeof(full), "%s%s", server->root, rel);
    serve_file(server, full, req, res);

    /*
     * A bare 404 at the root is the least useful answer this server can give:
     * it is what someone sees when they point a browser at the host to check
     * that the server is up, and build-web/ has not been built. Send them to
     * the status page, which reports the missing client as its first line —
     * so the redirect informs rather than hides.
     *
     * Only the root. A 404 for some other path is a real 404 and must stay
     * one; redirecting every miss would turn a mistyped asset into a page
     * that loads, which is how a broken build looks like a working one.
     */
    if( res->status == 404 && strcmp(rel, "/index.html") == 0 )
    {
        res->status = 302;
        snprintf(res->location, sizeof(res->location), "/status");
    }
}

/*
 * GET /boot/<path> — a file the client reads with fopen rather than through the
 * IO queue: a boot manifest, a RevConfig INI.
 *
 * These used to be baked into the module with --preload-file, which made the
 * page's command line a lie: the manifest is chosen by the query string, so a
 * manifest that was not linked in could be named but not opened. Serving them
 * means any manifest works against any build, and a new one needs no relink.
 *
 * Rooted at --boot-root (default the working directory, i.e. the repo root)
 * rather than at --root: these are source files, not build output.
 */
static void
handle_boot_file(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    char rel[HTTP_MAX_PATH];
    char full[HTTP_MAX_PATH + 512];

    if( sanitize_path(req->path + 5, rel, (int)sizeof(rel)) != 0 || rel[0] != '/' )
    {
        res->status = 400;
        return;
    }
    snprintf(full, sizeof(full), "%s%s", server->boot_root, rel);
    serve_file(server, full, req, res);
}

/*
 * GET /cache/dat1/<table>/<archive>[?flags=N] -- one raw dat1 container.
 *
 * The page's dat1 producer, on the other side of this route, is a fetch and
 * nothing more: every decision about what a read MEANS is made here, by the
 * same code the native client runs. `flags` is the item's cache flags, and
 * it is on the wire because a map read names a SQUARE -- resolving it to an
 * archive needs the server's versionlist, which is on this side.
 *
 * 404 is an answer, not a failure: a built world has holes at its edges, and
 * the client already treats an absent archive as one. 503 is the outage --
 * no on-demand source configured at all -- and says so separately so a page
 * cannot read "this world has no such map" out of "you did not point me at
 * a server".
 */
static void
handle_ondemand_container(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    char const* cursor = req->path + 12;
    char* end = NULL;
    long table_id;
    long archive_id;
    long flags = TORIRS_IO_CACHE_DAT1;
    char const* query;
    char manifest_path[HTTP_MAX_PATH];
    struct OnDemandSource* source;
    uint8_t* bytes;
    int format = 0;
    int size = 0;

    assert(server);
    assert(req);
    assert(res);

    table_id = strtol(cursor, &end, 10);
    if( end == cursor || *end != '/' )
    {
        res->status = 400;
        return;
    }
    cursor = end + 1;
    archive_id = strtol(cursor, &end, 10);
    if( end == cursor )
    {
        res->status = 400;
        return;
    }
    if( table_id < 0 || archive_id < 0 )
    {
        res->status = 400;
        return;
    }

    query = strstr(end, "flags=");
    if( query )
        flags = strtol(query + 6, NULL, 10);

    /*
     * Which server to ask, named by the client's own manifest.
     *
     * The fallback is what keeps a client that names none working: with a
     * single source open — which is what --manifest leaves behind — there is
     * no ambiguity to resolve. With several, there is, and guessing among them
     * would serve one world's containers to another; that is the 503.
     */
    if( query_param(end, "manifest", manifest_path, (int)sizeof(manifest_path)) )
    {
        source = io_server_ondemand_for_manifest(server, manifest_path);
    }
    else if( server->ondemand_count == 1 )
    {
        source = server->ondemand[0].failed_open ? NULL : &server->ondemand[0];
    }
    else
    {
        source = NULL;
    }

    if( !source )
    {
        res->status = 503;
        return;
    }

    bytes = PlatformXIO_Dat1OnDemandContainerFetch(
        source->px, (int)table_id, (int)archive_id, (int)flags, &format, &size);
    if( !bytes || size <= 0 )
    {
        ToriMem_Free(ToriMem_Net(), bytes);
        server->failed++;
        res->status = 404;
        return;
    }

    /* The format is NOT sent. It is a function of the table -- the jag
     * archives are DAT_MULTIFILE and everything else is DAT -- so the far
     * side derives it from the read it already made, and there is no header
     * for the two ends to disagree about. Read here only to keep the
     * out-parameter honest. */
    (void)format;

    server->served++;
    server->bytes_out += size;
    res->status = 200;
    res->body = bytes;
    res->body_len = size;
    res->owns_body = 1;
}

/* A path of letters, digits and `/ _ - .` with no step up in it, to a SoundFont or a MIDI
 * file. Anything else of the game server's web port is not this server's to hand out. */
static int
is_sound_path(char const* path)
{
    size_t const n = strlen(path);

    for( size_t i = 0; i < n; i++ )
    {
        char const c = path[i];

        if( !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '/' || c == '_' || c == '-' || c == '.') ||
            (c == '.' && path[i + 1] == '.') )
            return 0;
    }
    return n > 5 && path[0] == '/' &&
           (strcmp(path + n - 4, ".sf2") == 0 || strcmp(path + n - 4, ".mid") == 0);
}

/*
 * GET /cache/dat1/web/<path> -- a sound file of the LostCity server's web port.
 *
 * What its songs are played on is no part of its cache, and a page may no more
 * read it there than the cache.
 */
static void
handle_ondemand_web_file(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    char const* const from = req->path + 15; /* the slash before <path> */
    size_t const length = strcspn(from, "?");
    char path[HTTP_MAX_PATH];
    char manifest_path[HTTP_MAX_PATH];
    struct OnDemandSource* source = NULL;
    int size = 0;

    snprintf(path, sizeof(path), "%.*s", (int)length, from);
    if( !is_sound_path(path) )
    {
        res->status = 404;
        return;
    }
    if( query_param(from, "manifest", manifest_path, (int)sizeof(manifest_path)) )
        source = io_server_ondemand_for_manifest(server, manifest_path);
    else if( server->ondemand_count == 1 && !server->ondemand[0].failed_open )
        source = &server->ondemand[0];
    if( !source )
    {
        res->status = 503;
        return;
    }
    res->body = (uint8_t*)PlatformX_HttpGet(
        source->host, source->ws_port > 0 ? source->ws_port : 80, path, &size);
    if( !res->body )
    {
        server->failed++;
        res->status = 404;
        return;
    }
    server->served++;
    server->bytes_out += size;
    res->status = 200;
    res->body_len = size;
    res->owns_body = 1;
}

/*
 * POST /cache/dat1/batch -- several raw dat1 containers in one round trip.
 *
 * The single route above answers one file per HTTP request, and a browser's
 * fan-out then meets two lines: its own six-connections-per-host limit, and
 * this server's one-request-at-a-time loop, each request a blocking read of
 * the LostCity socket. A region rebuild is hundreds of files, so the page
 * gathers what its executor queued in one pass (torirs_ondemand.js) and
 * sends it here, and every file goes onto the socket before any is waited
 * for (PlatformXIO_Dat1OnDemandContainerFetchMany).
 *
 * Wire, both ways little-endian:
 *   request   u32 count, then count x (u32 table, u32 archive, u32 flags)
 *   response  u32 count, then count x (u32 size, size bytes)
 * A size of 0 is the answer "the server does not have it", which is what a
 * 404 says on the single route. The whole batch is 503 when no on-demand
 * source is configured, exactly as one file would be.
 */
#define IO_SERVER_DAT1_BATCH_MAX 4096

static uint32_t
read_u32le(uint8_t const* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void
write_u32le(
    uint8_t* p,
    uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void
handle_ondemand_batch(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    uint8_t const* body = (uint8_t const*)req->body;
    uint32_t count;
    int* table_ids;
    int* archive_ids;
    int* flags;
    uint8_t** out_data;
    int* out_sizes;
    int* out_formats;
    struct OnDemandSource* source;
    char manifest_path[HTTP_MAX_PATH];
    char const* query;
    size_t total;
    uint8_t* out;
    size_t at;

    assert(server);
    assert(req);
    assert(res);

    if( req->body_len < 4 )
    {
        res->status = 400;
        return;
    }
    count = read_u32le(body);
    if( count > IO_SERVER_DAT1_BATCH_MAX || (size_t)req->body_len < 4 + (size_t)count * 12 )
    {
        res->status = 400;
        return;
    }

    /* Which server to ask -- the same rule as the single route. */
    query = strchr(req->path, '?');
    if( query && query_param(query, "manifest", manifest_path, (int)sizeof(manifest_path)) )
        source = io_server_ondemand_for_manifest(server, manifest_path);
    else if( server->ondemand_count == 1 )
        source = server->ondemand[0].failed_open ? NULL : &server->ondemand[0];
    else
        source = NULL;
    if( !source )
    {
        res->status = 503;
        return;
    }

    table_ids = ToriMem_Calloc(ToriMem_Net(), count ? count : 1, sizeof(int));
    archive_ids = ToriMem_Calloc(ToriMem_Net(), count ? count : 1, sizeof(int));
    flags = ToriMem_Calloc(ToriMem_Net(), count ? count : 1, sizeof(int));
    out_data = ToriMem_Calloc(ToriMem_Net(), count ? count : 1, sizeof(uint8_t*));
    out_sizes = ToriMem_Calloc(ToriMem_Net(), count ? count : 1, sizeof(int));
    out_formats = ToriMem_Calloc(ToriMem_Net(), count ? count : 1, sizeof(int));

    for( uint32_t i = 0; i < count; i++ )
    {
        uint8_t const* rec = body + 4 + (size_t)i * 12;
        table_ids[i] = (int)read_u32le(rec);
        archive_ids[i] = (int)read_u32le(rec + 4);
        flags[i] = (int)read_u32le(rec + 8);
    }

    PlatformXIO_Dat1OnDemandContainerFetchMany(
        source->px, (int)count, table_ids, archive_ids, flags, out_data, out_sizes, out_formats);

    total = 4;
    for( uint32_t i = 0; i < count; i++ )
        total += 4 + (size_t)(out_data[i] ? out_sizes[i] : 0);
    out = ToriMem_Alloc(ToriMem_Net(), total);
    write_u32le(out, count);
    at = 4;
    for( uint32_t i = 0; i < count; i++ )
    {
        int const size = out_data[i] ? out_sizes[i] : 0;
        write_u32le(out + at, (uint32_t)size);
        at += 4;
        if( size > 0 )
            memcpy(out + at, out_data[i], (size_t)size);
        at += (size_t)size;
        if( out_data[i] )
            server->served++;
        else
            server->failed++;
        ToriMem_Free(ToriMem_Net(), out_data[i]);
    }
    server->bytes_out += (long)total;

    ToriMem_Free(ToriMem_Net(), table_ids);
    ToriMem_Free(ToriMem_Net(), archive_ids);
    ToriMem_Free(ToriMem_Net(), flags);
    ToriMem_Free(ToriMem_Net(), out_data);
    ToriMem_Free(ToriMem_Net(), out_sizes);
    ToriMem_Free(ToriMem_Net(), out_formats);

    res->status = 200;
    snprintf(res->content_type, sizeof(res->content_type), "application/octet-stream");
    res->body = out;
    res->body_len = (int)total;
    res->owns_body = 1;
}

/* --------------------------------------------------------------- /status */

/*
 * Cache directories reach this process from a client — a batch names the cache
 * it is about — so every one of them is text someone else chose, and it is
 * printed back into a page. Escaped on the way out rather than validated on the
 * way in: cache_dir_normalize's job is to keep a read inside the tree, not to
 * decide which bytes are safe in HTML, and the two questions have different
 * right answers.
 */
static void
html_escape(
    char const* text,
    char* out,
    int cap)
{
    int len = 0;

    assert(text);
    assert(out);
    assert(cap > 0);

    for( int i = 0; text[i]; i++ )
    {
        char const* entity = NULL;

        switch( text[i] )
        {
        case '&': entity = "&amp;"; break;
        case '<': entity = "&lt;"; break;
        case '>': entity = "&gt;"; break;
        case '"': entity = "&quot;"; break;
        default: break;
        }

        if( entity )
        {
            int entity_len = (int)strlen(entity);
            if( len + entity_len >= cap )
                break;
            memcpy(out + len, entity, (size_t)entity_len);
            len += entity_len;
            continue;
        }
        if( len + 1 >= cap )
            break;
        out[len++] = text[i];
    }
    out[len] = '\0';
}

/* Escaping can grow a string sixfold ("&quot;"), and every string that reaches
 * the page goes through it, so a scratch buffer is sized against the longest
 * one the server holds rather than against any one call site. */
#define IO_SERVER_ESCAPED_MAX ((IO_SERVER_DESCRIBE_MAX * 6) + 1)

/*
 * GET /status — what this process is, in a browser.
 *
 * /stats answers the same question in one line for a script; this is the one
 * for a person who typed the host into a URL bar and needs to know whether they
 * reached the server at all, which cache it holds, and whether the LostCity
 * proxy came up. Self-contained markup on purpose: it has to render when
 * build-web/ is missing, which is exactly the case that sends someone here.
 */
static void
handle_status(
    struct IoServer* server,
    struct HttpResponse* res)
{
    /*
     * Every table on this page is bounded by its own MAX, and every cell is
     * bounded by the escape buffer, so the worst page has a size and one
     * allocation covers it — the writer never has to grow. A row is charged
     * one escaped string plus its markup and any unescaped describe.
     */
    int const row = IO_SERVER_ESCAPED_MAX + IO_SERVER_DESCRIBE_MAX + 512;
    int const cap = 16384 +
                    (IO_SERVER_MAX_CACHES * row) +
                    (IO_SERVER_MAX_ONDEMAND * row) +
                    (IO_SERVER_MAX_MANIFESTS * row);
    char* page = ToriMem_Alloc(ToriMem_Net(), (size_t)cap);
    char escaped[IO_SERVER_ESCAPED_MAX];
    long uptime;
    int len = 0;

    assert(server);
    assert(page);

    uptime = (long)(time(NULL) - server->started);

    len += snprintf(
        page + len, (size_t)(cap - len),
        "<!doctype html>\n"
        "<html lang=\"en\"><head><meta charset=\"utf-8\">\n"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
        /* A status page nobody has to reload by hand. Five seconds is short
         * enough to watch a cache open and long enough to be free. */
        "<meta http-equiv=\"refresh\" content=\"5\">\n"
        "<title>io_server status</title>\n"
        "<style>\n"
        "body{font:14px/1.5 ui-monospace,Consolas,monospace;margin:0;padding:2rem;\n"
        "     background:#14161a;color:#d8dee9}\n"
        "h1{font-size:1.25rem;margin:0 0 .25rem}\n"
        "h2{font-size:.95rem;margin:2rem 0 .5rem;color:#88c0d0;\n"
        "   text-transform:uppercase;letter-spacing:.08em}\n"
        "table{border-collapse:collapse;width:100%%;max-width:70rem}\n"
        "td,th{text-align:left;padding:.35rem .75rem .35rem 0;\n"
        "      border-bottom:1px solid #2b303b;vertical-align:top}\n"
        "th{color:#7b8394;font-weight:normal;white-space:nowrap}\n"
        ".up{color:#a3be8c}.down{color:#bf616a}.muted{color:#7b8394}\n"
        "code{color:#ebcb8b}\n"
        "</style></head><body>\n"
        "<h1>io_server <span class=\"up\">up</span></h1>\n"
        "<p class=\"muted\">port %d &middot; %ld s uptime &middot; refreshes every 5 s</p>\n",
        server->port,
        uptime);

    /*
     * The reason someone lands here by redirect rather than by typing /status,
     * so it goes first. stat rather than a flag set at startup: --root can be
     * built while the server runs, and a page that still says "no client" once
     * there is one would send someone looking for a fault that is fixed.
     */
    {
        char index_path[HTTP_MAX_PATH + 512];
        struct stat info;

        snprintf(index_path, sizeof(index_path), "%s/index.html", server->root);
        if( stat(index_path, &info) != 0 )
        {
            html_escape(server->root, escaped, (int)sizeof(escaped));
            len += snprintf(
                page + len, (size_t)(cap - len),
                "<p class=\"down\">No <code>index.html</code> under "
                "<code>%s</code> — the web client is not built, so "
                "<code>GET /</code> lands here. Build it, or point "
                "<code>--root</code> at a tree that has one.</p>\n",
                escaped);
        }
    }

    len += snprintf(
        page + len, (size_t)(cap - len),
        "<h2>Requests</h2><table>\n"
        "<tr><th>served</th><td>%ld</td></tr>\n"
        "<tr><th>failed</th><td>%ld</td></tr>\n"
        "<tr><th>bytes out</th><td>%ld (%.1f MiB)</td></tr>\n"
        "</table>\n",
        server->served,
        server->failed,
        server->bytes_out,
        (double)server->bytes_out / (1024.0 * 1024.0));

    html_escape(server->root, escaped, (int)sizeof(escaped));
    len += snprintf(
        page + len, (size_t)(cap - len),
        "<h2>Paths</h2><table>\n"
        "<tr><th>static root</th><td><code>%s</code></td></tr>\n",
        escaped);
    html_escape(server->boot_root, escaped, (int)sizeof(escaped));
    len += snprintf(
        page + len, (size_t)(cap - len),
        "<tr><th>boot root</th><td><code>%s</code></td></tr>\n",
        escaped);
    html_escape(server->config_dir, escaped, (int)sizeof(escaped));
    len += snprintf(
        page + len, (size_t)(cap - len),
        "<tr><th>config</th><td><code>%s</code></td></tr>\n",
        escaped);
    html_escape(server->script_dir, escaped, (int)sizeof(escaped));
    len += snprintf(
        page + len, (size_t)(cap - len),
        "<tr><th>script</th><td><code>%s</code></td></tr>\n"
        "</table>\n",
        escaped);

    len += snprintf(
        page + len, (size_t)(cap - len),
        "<h2>Caches (%d of %d open)</h2>\n",
        server->cache_count,
        IO_SERVER_MAX_CACHES);
    if( server->cache_count == 0 )
    {
        /* Not an error: caches open on the first batch that names one, so an
         * empty table is the normal state of a server nobody has asked yet. */
        len += snprintf(
            page + len, (size_t)(cap - len),
            "<p class=\"muted\">None yet — a cache opens on the first request "
            "that names it.</p>\n");
    }
    else
    {
        len += snprintf(
            page + len, (size_t)(cap - len),
            "<table><tr><th>state</th><th>identity</th></tr>\n");
        for( int i = 0; i < server->cache_count; i++ )
        {
            html_escape(server->caches[i].describe, escaped, (int)sizeof(escaped));
            len += snprintf(
                page + len, (size_t)(cap - len),
                "<tr><td class=\"%s\">%s</td><td><code>%s</code></td></tr>\n",
                server->caches[i].failed_open ? "down" : "up",
                server->caches[i].failed_open ? "failed" : "open",
                escaped);
        }
        len += snprintf(page + len, (size_t)(cap - len), "</table>\n");
    }

    len += snprintf(
        page + len, (size_t)(cap - len),
        "<h2>LostCity proxies (%d of %d)</h2>\n",
        server->ondemand_count,
        IO_SERVER_MAX_ONDEMAND);
    if( server->ondemand_count == 0 )
    {
        len += snprintf(
            page + len, (size_t)(cap - len),
            "<p class=\"muted\">None yet — one opens when a client asks for "
            "<code>/cache/dat1/…?manifest=&lt;path&gt;</code> with a manifest "
            "whose boot cache is <code>source=ondemand</code>.</p>\n");
    }
    else
    {
        len += snprintf(
            page + len, (size_t)(cap - len),
            "<table><tr><th>state</th><th>server</th></tr>\n");
        for( int i = 0; i < server->ondemand_count; i++ )
        {
            html_escape(server->ondemand[i].describe, escaped, (int)sizeof(escaped));
            len += snprintf(
                page + len, (size_t)(cap - len),
                "<tr><td class=\"%s\">%s</td><td><code>%s</code></td></tr>\n",
                server->ondemand[i].failed_open ? "down" : "up",
                server->ondemand[i].failed_open ? "unreachable" : "connected",
                escaped);
        }
        len += snprintf(page + len, (size_t)(cap - len), "</table>\n");
    }

    len += snprintf(
        page + len, (size_t)(cap - len),
        "<h2>Manifests resolved (%d of %d)</h2>\n",
        server->manifest_count,
        IO_SERVER_MAX_MANIFESTS);
    if( server->manifest_count == 0 )
    {
        len += snprintf(
            page + len, (size_t)(cap - len),
            "<p class=\"muted\">None — no client has named one yet.</p>\n");
    }
    else
    {
        len += snprintf(
            page + len, (size_t)(cap - len),
            "<table><tr><th>manifest</th><th>reads from</th></tr>\n");
        for( int i = 0; i < server->manifest_count; i++ )
        {
            int bound = server->manifests[i].source;
            html_escape(server->manifests[i].path, escaped, (int)sizeof(escaped));
            len += snprintf(
                page + len, (size_t)(cap - len),
                "<tr><td><code>%s</code></td><td>%s</td></tr>\n",
                escaped,
                bound >= 0 ? server->ondemand[bound].describe
                           : "its own cache directory (disk world)");
        }
        len += snprintf(page + len, (size_t)(cap - len), "</table>\n");
    }

    len += snprintf(
        page + len,
        (size_t)(cap - len),
        "<h2>Endpoints</h2><table>\n"
        "<tr><th>GET /</th><td>the client, from the static root</td></tr>\n"
        "<tr><th>GET /status</th><td>this page</td></tr>\n"
        "<tr><th>GET /stats</th><td>the same counters, one line, for scripts</td></tr>\n"
        "<tr><th>GET /boot/&lt;path&gt;</th><td>a manifest or RevConfig INI</td></tr>\n"
        "<tr><th>GET /cache/dat1/&lt;table&gt;/&lt;archive&gt;</th>"
        "<td>one raw container off the LostCity server</td></tr>\n"
        "<tr><th>GET /cache/dat1/web/&lt;path&gt;</th>"
        "<td>a sound file of the LostCity server's web port</td></tr>\n"
        "<tr><th>POST /cache/dat1/batch</th>"
        "<td>several raw containers, pipelined on the LostCity socket</td></tr>\n"
        "<tr><th>POST /io</th><td>an IOWire request batch</td></tr>\n"
        "</table>\n"
        "</body></html>\n");

    res->status = 200;
    snprintf(res->content_type, sizeof(res->content_type), "text/html; charset=utf-8");
    res->body = page;
    res->body_len = len < cap ? len : cap - 1;
    res->owns_body = 1;
}

/*
 * Is this request a person looking at a page, or a program reading bytes?
 *
 * The two want opposite things from a failure. A browser wants a page saying
 * what went wrong; the client's fetch wants the status code and nothing it has
 * to parse around. Accept is exactly that question asked by the request itself,
 * so there is no need to sniff User-Agent or guess from the path: a browser
 * lists `text/html` on a navigation and asks for anything on a fetch.
 */
static int
wants_html(struct HttpRequest const* req)
{
    int len = 0;
    char const* accept;

    assert(req);

    accept = HttpRequest_Header(req, "Accept", &len);
    if( !accept )
        return 0;
    for( int i = 0; i + 9 <= len; i++ )
    {
        if( memcmp(accept + i, "text/html", 9) == 0 )
            return 1;
    }
    return 0;
}

/*
 * The body for a failure a browser is about to render.
 *
 * Every route here reports failure by setting a status and returning, which is
 * right — a handler should not each carry its own idea of what an error looks
 * like. So the page is put on at the end, in one place, for whatever status
 * came back. A program still gets the terse body it got before; only a
 * navigation gets markup.
 */
static void
render_error_page(
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    static struct
    {
        int status;
        char const* what;
    } const reasons[] = {
        { 400, "The server could not parse that request." },
        { 404, "No such path on this server." },
        { 405, "That method is not allowed on this path. This server answers "
               "GET, HEAD and OPTIONS everywhere, and POST at /io, "
               "/cache/dat1/batch and /telemetry." },
        { 500, "The server failed while answering that." },
        { 503, "This server has no LostCity connection, so cache reads that "
               "need one cannot be answered." },
    };
    char const* what = "The server could not answer that.";
    char escaped_path[(HTTP_MAX_PATH * 6) + 1];
    char* body;
    int const cap = (int)sizeof(escaped_path) + 1024;

    assert(req);
    assert(res);

    for( size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); i++ )
    {
        if( reasons[i].status == res->status )
        {
            what = reasons[i].what;
            break;
        }
    }

    /* The path is echoed back into the page, and it is the most attacker-
     * controlled string this process handles — it arrived in the request line. */
    html_escape(req->path, escaped_path, (int)sizeof(escaped_path));

    body = ToriMem_Alloc(ToriMem_Net(), (size_t)cap);
    res->body_len = snprintf(
        body, (size_t)cap,
        "<!doctype html>\n"
        "<html lang=\"en\"><head><meta charset=\"utf-8\">\n"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
        "<title>%d — io_server</title>\n"
        "<style>body{font:14px/1.6 ui-monospace,Consolas,monospace;margin:0;\n"
        "padding:3rem 2rem;background:#14161a;color:#d8dee9}\n"
        "h1{font-size:2.5rem;margin:0;color:#bf616a}\n"
        "p{max-width:40rem}code{color:#ebcb8b}a{color:#88c0d0}\n"
        "</style></head><body>\n"
        "<h1>%d</h1>\n"
        "<p>%s</p>\n"
        "<p class=\"muted\"><code>%s %s</code></p>\n"
        "<p><a href=\"/status\">/status</a> — what this server is serving.</p>\n"
        "</body></html>\n",
        res->status,
        res->status,
        what,
        req->method,
        escaped_path);
    snprintf(res->content_type, sizeof(res->content_type), "text/html; charset=utf-8");
    res->body = body;
    res->owns_body = 1;
}

static void
io_server_route(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res);

static void
io_server_handler(
    void* user,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    struct IoServer* server = (struct IoServer*)user;

    /* Behind the website, the gate came first there: a request reaches here
     * only from a visitor who signed in (websiteserver/website_gate.h). */
    io_server_route(server, req, res);

    /*
     * A HEAD is a GET whose body is dropped: routing it as one is what makes
     * every path answer it, rather than the dispatcher's fallthrough turning a
     * link check of a file that exists into a 404. The Content-Length then
     * goes out as 0 rather than the entity's length — permitted, and the
     * alternative is every handler learning to size a body it will not send.
     */
    if( strcmp(req->method, "HEAD") == 0 )
    {
        if( res->owns_body )
            ToriMem_Free(ToriMem_Net(), res->body);
        res->body = NULL;
        res->body_len = 0;
        res->owns_body = 0;
        return;
    }

    if( res->status >= 400 && !res->body && wants_html(req) )
        render_error_page(req, res);
}

#include "io_maped_proxy.c"

/* -------------------------------------------------------------- telemetry */

/* A report is a ring of a few hundred small events; anything near this is
 * not one. */
#define IO_TELEMETRY_MAX_BODY (512 * 1024)
/* One day's file stops growing here: a page stuck in a loop of reports must
 * not fill the disk the saves live on. */
#define IO_TELEMETRY_MAX_FILE (256L * 1024L * 1024L)

/* Make `path` and every directory above it; an existing one is fine. */
static int
telemetry_mkdirs(char const* path)
{
    char partial[512];
    size_t len;

    assert(path);
    len = strlen(path);
    if( len == 0 || len >= sizeof(partial) )
        return -1;
    memcpy(partial, path, len + 1);
    for( size_t i = 1; i <= len; i++ )
    {
        if( partial[i] != '/' && partial[i] != '\0' )
            continue;
        char const saved = partial[i];
        partial[i] = '\0';
#ifdef _WIN32
        (void)_mkdir(partial);
#else
        (void)mkdir(partial, 0755);
#endif
        partial[i] = saved;
    }
    {
        struct stat info;
        return stat(path, &info) == 0 && S_ISDIR(info.st_mode) ? 0 : -1;
    }
}

/*
 * POST /telemetry -- one report from the page's black box.
 *
 * The page cannot keep a log anyone reads: on a tablet there is no console,
 * and a tab the OS kills takes its memory with it. So it posts what it holds
 * (src/web/torirs_telemetry.js says when and what), and this appends each
 * report as one line of <telemetry_dir>/<UTC date>.jsonl, wrapped with the
 * time it arrived:
 *
 *   {"recv_ms":1763300000000,"report":{...the page's JSON...}}
 *
 * The body is not parsed -- only checked to be one JSON object on one line:
 * it starts with '{', ends with '}', and holds no control byte, which
 * JSON.stringify never emits raw. That is what keeps the file one report
 * per line for tools/web/telemetry_report.py. Behind --gate only a signed-in
 * visitor reaches this at all.
 */
static void
handle_telemetry(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    char path[640];
    struct tm utc;
    time_t now;
    FILE* f;
    long size;

    assert(server);
    assert(req);
    assert(res);

    if( req->body_len > IO_TELEMETRY_MAX_BODY )
    {
        server->telemetry_refused++;
        res->status = 413;
        return;
    }
    if( req->body_len < 2 || req->body[0] != '{' || req->body[req->body_len - 1] != '}' )
    {
        server->telemetry_refused++;
        res->status = 400;
        return;
    }
    for( int i = 0; i < req->body_len; i++ )
    {
        if( req->body[i] < 0x20 )
        {
            server->telemetry_refused++;
            res->status = 400;
            return;
        }
    }

    if( telemetry_mkdirs(server->telemetry_dir) != 0 )
    {
        fprintf(stderr, "io_server: telemetry: cannot make %s\n", server->telemetry_dir);
        res->status = 500;
        return;
    }
    now = time(NULL);
    gmtime_r(&now, &utc);
    snprintf(
        path, sizeof(path), "%s/%04d-%02d-%02d.jsonl", server->telemetry_dir, utc.tm_year + 1900,
        utc.tm_mon + 1, utc.tm_mday);
    f = fopen(path, "ab");
    if( !f )
    {
        fprintf(stderr, "io_server: telemetry: cannot open %s\n", path);
        res->status = 500;
        return;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    if( size >= 0 && size + req->body_len > IO_TELEMETRY_MAX_FILE )
    {
        fclose(f);
        server->telemetry_refused++;
        /* Not the page's fault, and nothing it can do about it: no retry. */
        res->status = 204;
        return;
    }
    fprintf(f, "{\"recv_ms\":%lld,\"report\":", (long long)now * 1000LL);
    fwrite(req->body, 1, (size_t)req->body_len, f);
    fputs("}\n", f);
    fclose(f);
    server->telemetry_reports++;
    res->status = 204;
}

static void
io_server_route(
    struct IoServer* server,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    if( strcmp(req->method, "OPTIONS") == 0 )
    {
        res->status = 204;
        res->body = NULL;
        res->body_len = 0;
        return;
    }
    if( strncmp(req->path, "/maped/", 7) == 0 )
    {
        handle_maped_proxy(server->maped_port, req, res);
        return;
    }
    if( strcmp(req->method, "POST") == 0 && strncmp(req->path, "/io", 3) == 0 )
    {
        handle_io_batch(server, req, res);
        return;
    }
    if( strcmp(req->method, "POST") == 0 && strncmp(req->path, "/cache/dat1/batch", 17) == 0 )
    {
        handle_ondemand_batch(server, req, res);
        return;
    }
    if( strcmp(req->method, "POST") == 0 && strcmp(req->path, "/telemetry") == 0 )
    {
        handle_telemetry(server, req, res);
        return;
    }
    if( strcmp(req->method, "GET") == 0 || strcmp(req->method, "HEAD") == 0 )
    {
        /*
         * Every browser asks for this on every navigation, and nothing here
         * has one to give. Answering 204 rather than 404 keeps a request the
         * user did not make out of the failure count and out of the log, where
         * it reads as a fault in whatever they were actually loading. If the
         * static root does have a favicon, the normal path below serves it.
         */
        if( strcmp(req->path, "/favicon.ico") == 0 )
        {
            char full[HTTP_MAX_PATH + 512];
            struct stat info;

            snprintf(full, sizeof(full), "%s/favicon.ico", server->root);
            if( stat(full, &info) != 0 )
            {
                res->status = 204;
                res->body = NULL;
                res->body_len = 0;
                return;
            }
        }
        if( strncmp(req->path, "/boot/", 6) == 0 )
        {
            handle_boot_file(server, req, res);
            return;
        }
        if( strncmp(req->path, "/cache/dat1/web/", 16) == 0 )
        {
            handle_ondemand_web_file(server, req, res);
            return;
        }
        if( strncmp(req->path, "/cache/dat1/", 12) == 0 )
        {
            handle_ondemand_container(server, req, res);
            return;
        }
        if( strcmp(req->path, "/status") == 0 )
        {
            handle_status(server, res);
            return;
        }
        if( strcmp(req->path, "/stats") == 0 )
        {
            char* text = ToriMem_Alloc(ToriMem_Net(), 320);
            int len;
            /* Which caches are open, so a page can say what it is talking to.
             * The first is the one --manifest preopened, if any. */
            len = snprintf(
                text, 320,
                "serving=%s served=%ld failed=%ld bytes_out=%ld\n",
                server->cache_count ? server->caches[0].describe : "(none yet)",
                server->served, server->failed, server->bytes_out);
            res->status = 200;
            snprintf(res->content_type, sizeof(res->content_type), "text/plain; charset=utf-8");
            res->body = text;
            res->body_len = len;
            res->owns_body = 1;
            return;
        }
        handle_static(server, req, res);
        return;
    }
    /*
     * The method, not the path, is what this server cannot answer — a PUT to a
     * path that exists is still refused. 405 says which of the two is wrong;
     * the 404 this used to send sent someone looking for a missing route.
     */
    res->status = 405;
}


/* ---------------------------------------------------------- the library */

/* One IO server per process: its state, and what its flags asked for. */
static struct IoServer g_io;
static struct BootManifest g_manifest;
static struct IOWireCache g_preopen;
static char const* g_rev_name;
static int g_have_preopen;
static int g_want_ondemand;
static int g_configured;

/* JS5 on its own port, from a thread of this process (--js5-port). */
static struct Js5ServerConfig g_js5;
static int g_js5_on;
static volatile int g_js5_status;
#ifdef _WIN32
static HANDLE g_js5_thread;
#else
static pthread_t g_js5_thread;
#endif

static void
io_configure_defaults(void)
{
    if( g_configured )
        return;
    memset(&g_io, 0, sizeof(g_io));
    memset(&g_preopen, 0, sizeof(g_preopen));
    snprintf(g_io.root, sizeof(g_io.root), "%s", IO_SERVER_DEFAULT_ROOT);
    snprintf(g_io.boot_root, sizeof(g_io.boot_root), ".");
    snprintf(g_io.config_dir, sizeof(g_io.config_dir), "config");
    snprintf(g_io.script_dir, sizeof(g_io.script_dir), "script");
    snprintf(g_io.telemetry_dir, sizeof(g_io.telemetry_dir), "logs/telemetry");
    Js5ServerConfigInit(&g_js5);
    g_configured = 1;
}

void
IoServer_Usage(FILE* out)
{
    assert(out);
    fprintf(
        out,
        "IO server: [--manifest <boot.ini> | --rev <name> <cache_dir>]\n"
        "          [--root DIR] [--boot-root DIR] [--config DIR] [--script DIR]\n"
        "          [--maped-port N] [--page-query Q] [--telemetry-dir DIR] [-v]\n"
        "          [--js5-port N --js5-cache DIR [--js5-revision R]]\n"
        "\n"
        "  --manifest   PREOPEN one world's cache (and its LostCity wire) at\n"
        "               startup, so an unreachable server is named here rather\n"
        "               than in a browser tab. Optional: a client names its own\n"
        "               manifest per request, so this serves every world without\n"
        "               it\n"
        "  --rev        named cache profile, with the cache dir as a positional\n"
        "  --root       directory served over GET (default %s): the client page\n"
        "               and the assets it loads\n"
        "  --boot-root  directory served over GET /boot/<path> -- the manifests and\n"
        "               RevConfig INIs the client opens by name (default .)\n"
        "  --maped-port proxy /maped/ to the map-editor daemon on 127.0.0.1:N, the\n"
        "               web editor's link to it (off by default)\n"
        "  --page-query send a bare GET / to /?<QUERY> -- the page's command\n"
        "               line, so a profile's URL stays http://host:port/ (the map\n"
        "               editor's: 'args=--manifest,manifests/manifest_osrs243_mapeditor.ini')\n"
        "  --telemetry-dir  where POST /telemetry (the page's black box) appends\n"
        "               one <UTC date>.jsonl per day (default logs/telemetry)\n"
        "  --js5-port   also serve the cache over JS5 (raw TCP or WebSocket) on\n"
        "               this port, from --js5-cache at --js5-revision\n",
        IO_SERVER_DEFAULT_ROOT);
}

int
IoServer_ParseArg(
    int argc,
    char** argv,
    int* index)
{
    char const* flag;
    int i;

    assert(argv);
    assert(index);
    io_configure_defaults();
    i = *index;
    flag = argv[i];
    if( strcmp(flag, "--manifest") == 0 && i + 1 < argc )
    {
        if( BootManifest_LoadFile(&g_manifest, argv[i + 1]) != 0 )
            return -1;
        g_preopen.epoch = g_manifest.cache_epoch;
        g_preopen.game = g_manifest.cache_game;
        g_preopen.revision = g_manifest.cache_revision;
        g_preopen.quirks = g_manifest.cache_quirks;
        if( snprintf(g_preopen.dir, sizeof(g_preopen.dir), "%s", g_manifest.cache_dir) >=
            (int)sizeof(g_preopen.dir) )
        {
            fprintf(stderr, "io_server: cache directory too long: %s\n", g_manifest.cache_dir);
            return -1;
        }
        /* source=ondemand names no directory, and opening one would be
         * opening a cache this boot said it does not have. The wire to the
         * server replaces it. */
        g_want_ondemand = g_manifest.cache_on_demand;
        g_have_preopen = !g_want_ondemand && g_preopen.dir[0] != 0;
        *index = i + 1;
        return 1;
    }
    if( strcmp(flag, "--rev") == 0 && i + 1 < argc )
        g_rev_name = argv[i + 1];
    else if( strcmp(flag, "--root") == 0 && i + 1 < argc )
        snprintf(g_io.root, sizeof(g_io.root), "%s", argv[i + 1]);
    else if( strcmp(flag, "--boot-root") == 0 && i + 1 < argc )
        snprintf(g_io.boot_root, sizeof(g_io.boot_root), "%s", argv[i + 1]);
    else if( strcmp(flag, "--maped-port") == 0 && i + 1 < argc )
        g_io.maped_port = atoi(argv[i + 1]);
    else if( strcmp(flag, "--page-query") == 0 && i + 1 < argc )
        snprintf(g_io.page_query, sizeof(g_io.page_query), "%s", argv[i + 1]);
    else if( strcmp(flag, "--config") == 0 && i + 1 < argc )
        snprintf(g_io.config_dir, sizeof(g_io.config_dir), "%s", argv[i + 1]);
    else if( strcmp(flag, "--script") == 0 && i + 1 < argc )
        snprintf(g_io.script_dir, sizeof(g_io.script_dir), "%s", argv[i + 1]);
    else if( strcmp(flag, "--telemetry-dir") == 0 && i + 1 < argc )
        snprintf(g_io.telemetry_dir, sizeof(g_io.telemetry_dir), "%s", argv[i + 1]);
    else if( strcmp(flag, "--js5-port") == 0 && i + 1 < argc )
    {
        int port = atoi(argv[i + 1]);

        if( port <= 0 || port > 65535 )
        {
            fprintf(stderr, "io_server: --js5-port %s is not a port\n", argv[i + 1]);
            return -1;
        }
        g_js5.port = (uint16_t)port;
        g_js5_on = 1;
    }
    else if( strcmp(flag, "--js5-cache") == 0 && i + 1 < argc )
        g_js5.cache_dir = argv[i + 1];
    else if( strcmp(flag, "--js5-revision") == 0 && i + 1 < argc )
        g_js5.revision = (uint32_t)strtoul(argv[i + 1], NULL, 10);
    else if( strcmp(flag, "-v") == 0 || strcmp(flag, "--verbose") == 0 )
    {
        g_io.verbose = 1;
        return 1;
    }
    else if( flag[0] != '-' && !g_preopen.dir[0] )
    {
        snprintf(g_preopen.dir, sizeof(g_preopen.dir), "%s", flag);
        return 1;
    }
    else
        return 0;
    *index = i + 1;
    return 1;
}

#ifdef _WIN32
static DWORD WINAPI
js5_thread_main(LPVOID arg)
#else
static void*
js5_thread_main(void* arg)
#endif
{
    (void)arg;
    g_js5_status = Js5ServerRun(&g_js5);
    if( g_js5_status != 0 )
        fprintf(stderr, "io_server: JS5 on port %u stopped (%d)\n", (unsigned)g_js5.port,
                g_js5_status);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int
IoServer_Start(int port)
{
    io_configure_defaults();
    if( g_rev_name )
    {
        struct RSCache named;

        if( !RSCache_ProfileByName(g_rev_name, &named) )
        {
            fprintf(stderr, "io_server: unknown rev '%s'\n", g_rev_name);
            return 0;
        }
        g_preopen.epoch = named.epoch;
        g_preopen.game = named.game;
        g_preopen.revision = named.revision;
        g_preopen.quirks = named.quirks;
        g_have_preopen = g_preopen.dir[0] != 0;
    }

    /*
     * Opening a cache up front is optional: every batch names the cache it is
     * about, so the server can answer a client it knew nothing about when it
     * started. Passing --manifest is still worth it -- a missing cache then
     * fails here, at startup, instead of in a browser tab later.
     */
    if( g_have_preopen && !io_server_cache_for(&g_io, &g_preopen) )
    {
        fprintf(stderr, "io_server: could not open %s\n", g_preopen.dir);
        return 0;
    }

    /* --manifest named an on-demand world: its wire now rather than at the
     * first read. Not fatal: one unreachable source out of however many a
     * client may name. */
    if( g_want_ondemand )
    {
        if( !io_server_ondemand_for(
                &g_io,
                g_manifest.host[0] ? g_manifest.host : "localhost",
                g_manifest.port > 0 ? g_manifest.port : 43594,
                g_manifest.ws_port > 0 ? g_manifest.ws_port : 80) )
            fprintf(stderr,
                    "io_server: --manifest names source=ondemand but that server is not "
                    "serving a cache; continuing, since a client can name another manifest\n");
    }

    if( g_js5_on )
    {
        if( !g_js5.cache_dir || !g_js5.revision )
        {
            fprintf(stderr, "io_server: --js5-port needs --js5-cache and --js5-revision\n");
            return 0;
        }
#ifdef _WIN32
        g_js5_thread = CreateThread(NULL, 0, js5_thread_main, NULL, 0, NULL);
        assert(g_js5_thread);
#else
        {
            int const created = pthread_create(&g_js5_thread, NULL, js5_thread_main, NULL);

            assert(created == 0);
            (void)created;
        }
#endif
        fprintf(stderr, "io_server: JS5 on port %u from %s (revision %u)\n",
                (unsigned)g_js5.port, g_js5.cache_dir, (unsigned)g_js5.revision);
    }

    g_io.port = port;
    g_io.started = time(NULL);
    return 1;
}

void
IoServer_Handle(
    void* user,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    (void)user;
    assert(g_configured);
    io_server_handler(&g_io, req, res);
}

void
IoServer_Stop(void)
{
    if( !g_configured )
        return;
    if( g_js5_on )
    {
        Js5ServerRequestStop();
#ifdef _WIN32
        WaitForSingleObject(g_js5_thread, INFINITE);
        CloseHandle(g_js5_thread);
#else
        pthread_join(g_js5_thread, NULL);
#endif
        g_js5_on = 0;
    }
    printf("io_server: served=%ld failed=%ld bytes=%ld\n", g_io.served, g_io.failed,
           g_io.bytes_out);
    for( int i = 0; i < g_io.cache_count; i++ )
    {
        PlatformX_IO_Free(g_io.caches[i].px);
        RSCache_Dat1DiskFree(g_io.caches[i].dat1_disk);
        RSCache_Dat2DiskFree(g_io.caches[i].dat2_disk);
    }
    for( int i = 0; i < g_io.ondemand_count; i++ )
        PlatformX_IO_Free(g_io.ondemand[i].px);
    g_configured = 0;
}
