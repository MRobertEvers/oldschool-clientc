/*
 * The live reload, against the real server, the real content and two real
 * script packs (torirs_server_control.h, docs/MAPED_DESIGN.html #run).
 *
 *   1. A player parked in p_pausebutton across a script reload finishes the
 *      OLD dialogue, and the next click runs the NEW one; the old table is
 *      kept while the player is parked on it and freed when they are not.
 *   2. A square reload sends exactly one REBUILD to the player whose window
 *      covers it, and none for a square nobody's window covers.
 *   3. Spawn files: a file added, then emptied, stands an npc up and takes it
 *      away; a file of the generated world folder reloads the same way.
 *   4. The control link: 0xED on a real loopback socket through the
 *      connection layer's first-byte select, HELLO, STATUS, RELOAD (lines and
 *      RELOAD_DONE), CHEAT, SUBSCRIBE, BYE; and behind the gate a HELLO
 *      without a good ticket for a staff login is refused.
 *
 * The packs: the script tree is staged under the work directory by the
 * builders' runner (editor/builder/builder_ssc.c, which copies what sscompile
 * reads and nothing else), a probe debugproc is written over the stage, and
 * the real sscompile builds pack A; the probe is rewritten and the same out
 * directory rebuilt incrementally into pack B -- ids stable, as the contract
 * needs. Nothing is written under the content tree.
 *
 *   live_reload_test <content_dir> <cache_dir> <sscompile> <work_dir>
 */
#include "torirsserver/torirs_server.h"
#include "torirsserver/torirs_server_boot.h"
#include "torirsserver/torirs_server_content.h"
#include "torirsserver/torirs_server_control.h"
#include "torirsserver/torirs_server_scene.h"
#include "torirsserver/torirs_server_servpack.h"
#include "torirsserver/torirs_server_shop.h"
#include "torirsserver/torirs_server_varps.h"
#include "torirsserver/torirs_server_wire.h"
#include "torirsserver/torirs_server_ws.h"
#include "torirsserver/torirs_server_auth.h"
#include "editor/builder/builder_ssc.h"
#include "platform/launch_sessions.h"
#include "mem/torirs_mem.h"
#include "net/rev/pktnames.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/rev_list.h"
#include "net/rev/revpacket.h"
#include "net/torirs_control.h"
#include "torirsserver/torirs_pack_lock.h"

#include <datatypes/dat2_configs.h>
#include "rscache_treehome.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The test's end of the control link: Winsock on Windows (started here; the
 * server's own code expects its host to have), POSIX elsewhere. Descriptors
 * are ints on both, as the server's are (platform/test/test_posix.h, shared
 * with the editor's harness tests). */
#include "platform/test/test_posix.h"

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    g_checks++;
    printf("live-reload: %-66s %s\n", what, condition ? "ok" : "FAILED");
    if( !condition )
        g_failures++;
}

/* ------------------------------------------------------------------ */
/* Packs                                                               */
/* ------------------------------------------------------------------ */

/* The probe's path from the content root, as a new file of the tree's revision
 * is placed (rscache_treehome.h): the stage takes a script under scripts/ only. */
static const char*
probe_rel(void)
{
    static char rel[256];

    if( !rel[0] )
        RSCache_TreeHome("livereload_test", "osrs243", "livereload_probe.rs2", rel, sizeof(rel));
    return rel;
}

static void
probe_text(
    char* out,
    size_t cap,
    const char* which)
{
    snprintf(out, cap,
             "// Written by src/torirsserver/test/live_reload_test.c into its staged copy\n"
             "// of the tree, never into OSRS-Content.\n"
             "[debugproc,livereload_probe]\n"
             "mes(\"livereload: %s page\");\n"
             "~mesbox(\"Livereload %s page.\");\n"
             "mes(\"livereload: %s done\");\n",
             which, which, which);
}

/* Regular files of `from` into `to` (created), recursively. */
static int
copy_tree(
    const char* from,
    const char* to)
{
    DIR* dir = opendir(from);
    struct dirent* entry;
    int ok = 1;

    if( !dir )
        return 0;
    mkdir(to, 0755);
    while( ok && (entry = readdir(dir)) )
    {
        char src[2048];
        char dst[2048];
        struct stat st;

        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        snprintf(src, sizeof(src), "%s/%s", from, entry->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", to, entry->d_name);
        if( stat(src, &st) != 0 )
            continue;
        if( S_ISDIR(st.st_mode) )
        {
            ok = copy_tree(src, dst);
            continue;
        }
        {
            FILE* in = fopen(src, "rb");
            FILE* out = in ? fopen(dst, "wb") : NULL;
            char buffer[65536];
            size_t n;

            if( !in || !out )
                ok = 0;
            while( ok && (n = fread(buffer, 1, sizeof(buffer), in)) > 0 )
                ok = fwrite(buffer, 1, n, out) == n;
            if( in )
                fclose(in);
            if( out )
                fclose(out);
        }
    }
    closedir(dir);
    return ok;
}

static int
build_packs(
    const char* content_dir,
    const char* sscompile,
    const char* work_dir,
    char* pack_a,
    char* pack_b,
    size_t cap)
{
    static struct Builder_Ssc ssc;
    static struct Builder_SscResult result;
    char text[1024];
    char marker[1200];
    char restage_dat[1300];
    struct stat st;

    if( !Builder_SscInit(&ssc, sscompile, content_dir, work_dir) )
        return 0;
    /*
     * The packs of an earlier run that built both, unless asked again
     * (LIVE_RELOAD_RESTAGE=1). The stage copies the LIVE content tree, which
     * other sessions edit: a unit somebody is half-way through fails the whole
     * compile, and that says nothing about the reload under test.
     */
    snprintf(marker, sizeof(marker), "%s/packs.ok", work_dir);
    snprintf(pack_a, cap, "%s/pack_a", work_dir);
    snprintf(pack_b, cap, "%s", ssc.out);
    snprintf(restage_dat, sizeof(restage_dat), "%s/script.dat", pack_a);
    if( !getenv("LIVE_RELOAD_RESTAGE") && stat(marker, &st) == 0 && stat(restage_dat, &st) == 0 )
    {
        printf("live-reload: reusing packs A and B from %s (LIVE_RELOAD_RESTAGE=1 rebuilds)\n",
               work_dir);
        return 1;
    }
    remove(marker);
    if( !Builder_SscStage(&ssc) )
        return 0;
    probe_text(text, sizeof(text), "old");
    if( !Builder_SscPut(&ssc, probe_rel(), text, strlen(text)) )
        return 0;
    if( Builder_SscRun(&ssc, BUILDER_SSC_COMPILE, &result) != BUILDER_SSC_OK )
    {
        printf("live-reload: pack A: %s (see %s)\n", result.summary, result.log_path);
        return 0;
    }
    printf("live-reload: pack A: %s\n", result.summary);
    snprintf(pack_a, cap, "%s/pack_a", work_dir);
    if( !copy_tree(ssc.out, pack_a) )
        return 0;
    probe_text(text, sizeof(text), "new");
    if( !Builder_SscPut(&ssc, probe_rel(), text, strlen(text)) )
        return 0;
    if( Builder_SscRun(&ssc, BUILDER_SSC_COMPILE, &result) != BUILDER_SSC_OK )
    {
        printf("live-reload: pack B: %s (see %s)\n", result.summary, result.log_path);
        return 0;
    }
    printf("live-reload: pack B: %s\n", result.summary);
    snprintf(pack_b, cap, "%s", ssc.out);
    {
        FILE* done = fopen(marker, "wb");

        if( done )
            fclose(done);
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* The world                                                           */
/* ------------------------------------------------------------------ */

static struct ToriRSServerCapture g_capture;

/* One tick, with the scene barrier acknowledged as a client would. */
static void
tick(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    if( player->login_scene_pending || player->rebuild_scene_pending )
        ToriRSServer_WorldInput(player, PKTOUT_NAME_MAP_BUILD_COMPLETE, NULL, 0);
    ToriRSServer_WorldTick(srv);
}

/* Does the capture hold a MESSAGE_GAME to `player` containing `needle`? */
static int
said(
    struct ToriRSServer* srv,
    const char* needle)
{
    for( int i = ToriRSServer_CaptureFindNamed(&g_capture, PKT_NAME_MESSAGE_GAME, 0); i >= 0;
         i = ToriRSServer_CaptureFindNamed(&g_capture, PKT_NAME_MESSAGE_GAME, i + 1) )
    {
        char text[TORIRSSERVER_CAPTURE_BYTES];

        if( ToriRSServer_WireReadMessageGame(srv->wire, g_capture.packets[i].data,
                                             g_capture.packets[i].len, text, (int)sizeof(text)) &&
            strstr(text, needle) )
            return 1;
    }
    return 0;
}

static int
count_named(int pkt_name)
{
    int count = 0;

    for( int i = ToriRSServer_CaptureFindNamed(&g_capture, pkt_name, 0); i >= 0;
         i = ToriRSServer_CaptureFindNamed(&g_capture, pkt_name, i + 1) )
        count++;
    return count;
}

static void
test_pausebutton_across_reload(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* pack_a,
    const char* pack_b)
{
    struct ToriRSServerReloadRequest* request = calloc(1, sizeof(*request));
    struct ToriRSServerReloadResult* result = calloc(1, sizeof(*result));
    int uid;

    check(request && result, "request and result allocated");
    ToriRSServer_WorldSetActive(srv, player);

    ToriRSServer_CaptureReset(&g_capture);
    ToriRSServer_CaptureBegin(srv, &g_capture);
    ToriRSServer_ScriptsRunDebugproc(srv, "livereload_probe");
    ToriRSServer_CaptureEnd(srv);
    check(said(srv, "livereload: old page"), "pack A: the probe's first line is the old one");
    check(player->active_script != NULL, "the player is parked in the probe's dialogue");
    check(player->resume_button_count > 0, "the dialogue registered its continue button");
    uid = player->resume_button_count > 0 ? player->resume_buttons[0] : -1;

    /* As the wire names it: the pack's manifest file. */
    snprintf(request->script_dir, sizeof(request->script_dir), "%s/pack.manifest", pack_b);
    ToriRSServer_Reload(srv, request, result);
    check(result->status == TORIRSSERVER_RELOAD_OK, "RELOAD naming pack B's pack.manifest answers OK");
    check(result->scripts_swapped >= 1, "the reload names the probe as changed");
    check(ToriRSServer_ScriptsRetiredCount(srv) == 1,
          "the old table is kept while the player is parked on it");
    ToriRSServer_ScriptsRetireSweep(srv);
    check(ToriRSServer_ScriptsRetiredCount(srv) == 1,
          "a sweep keeps it: the parked state still runs on it");

    ToriRSServer_CaptureReset(&g_capture);
    ToriRSServer_CaptureBegin(srv, &g_capture);
    ToriRSServer_WorldSetActive(srv, player);
    check(uid >= 0 && ToriRSServer_ScriptsResumeButton(srv, uid) != 0,
          "the continue click resumes the parked dialogue");
    ToriRSServer_CaptureEnd(srv);
    check(said(srv, "livereload: old done"), "the parked dialogue finishes as it was written (old)");
    check(!said(srv, "livereload: new"), "and says nothing of the new text");
    check(player->active_script == NULL, "the player is no longer parked");
    ToriRSServer_ScriptsRetireSweep(srv);
    check(ToriRSServer_ScriptsRetiredCount(srv) == 0,
          "the old table is freed once nothing runs on it");

    ToriRSServer_CaptureReset(&g_capture);
    ToriRSServer_CaptureBegin(srv, &g_capture);
    ToriRSServer_WorldSetActive(srv, player);
    ToriRSServer_ScriptsRunDebugproc(srv, "livereload_probe");
    uid = player->resume_button_count > 0 ? player->resume_buttons[0] : -1;
    if( uid >= 0 )
        ToriRSServer_ScriptsResumeButton(srv, uid);
    ToriRSServer_CaptureEnd(srv);
    check(said(srv, "livereload: new page"), "the next click runs the new dialogue");
    check(said(srv, "livereload: new done"), "and the new dialogue finishes");
    check(!said(srv, "livereload: old"), "with nothing of the old one");

    /* The same pack again is a no-op; a pack that does not load leaves the
     * running table alone. */
    check(ToriRSServer_ScriptsLoad(srv, pack_b) > 0, "a login's ScriptsLoad of the same pack is a no-op");
    check(ToriRSServer_ScriptsRetiredCount(srv) == 0, "and retires nothing");
    snprintf(request->script_dir, sizeof(request->script_dir), "%s/does_not_exist", pack_a);
    ToriRSServer_Reload(srv, request, result);
    check(result->status == TORIRSSERVER_RELOAD_FAILED, "a pack that does not load answers FAILED");
    check(result->line_count > 0 && strstr(result->lines[0], "not swapped"),
          "and says why in a line");
    ToriRSServer_CaptureReset(&g_capture);
    ToriRSServer_CaptureBegin(srv, &g_capture);
    ToriRSServer_WorldSetActive(srv, player);
    ToriRSServer_ScriptsRunDebugproc(srv, "livereload_probe");
    ToriRSServer_CaptureEnd(srv);
    check(said(srv, "livereload: new page"), "the running table is still pack B");
    ToriRSServer_WorldSetActive(srv, player);
    ToriRSServer_ScriptsCloseDialogue(srv);
    free(request);
    free(result);
}

static void
test_square_reload(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    int sx = player->x >> 6;
    int sz = player->z >> 6;
    int far_x = 20;
    int far_z = 20;
    int reloaded;

    for( int i = 0; i < 4; i++ )
        tick(srv, player);
    check(!player->login_scene_pending && !player->rebuild_scene_pending,
          "the player is past the login scene barrier");

    /* A square nobody's window covers: nothing owed. */
    ToriRSServer_CaptureReset(&g_capture);
    ToriRSServer_CaptureBegin(srv, &g_capture);
    reloaded = ToriRSServer_WorldReloadSquares(srv, &far_x, &far_z, 1);
    for( int i = 0; i < 3; i++ )
        tick(srv, player);
    ToriRSServer_CaptureEnd(srv);
    check(reloaded == 1, "a square nobody holds is current at once");
    check(count_named(PKT_NAME_REBUILD_NORMAL) + count_named(PKT_NAME_REBUILD_REGION) == 0,
          "no REBUILD for a square outside every window");

    ToriRSServer_CaptureReset(&g_capture);
    ToriRSServer_CaptureBegin(srv, &g_capture);
    reloaded = ToriRSServer_WorldReloadSquares(srv, &sx, &sz, 1);
    check(player->rebuild_pending == 1, "the covering player is owed a REBUILD");
    for( int i = 0; i < 4; i++ )
        tick(srv, player);
    ToriRSServer_CaptureEnd(srv);
    check(reloaded == 1, "the player's own square reloaded");
    check(count_named(PKT_NAME_REBUILD_NORMAL) + count_named(PKT_NAME_REBUILD_REGION) == 1,
          "exactly one REBUILD to the covering player");
    /* torirs_server_encode.c spends the mark on every rebuild it writes
     * (REBUILD_NORMAL has no reload field), so it is gone after the one sent. */
    check(ToriRSServer_WorldTakeRebuildReload(player) == 0,
          "the REBUILD sent spent the reload mark");

    /* The mark itself, read before any tick writes the rebuild: set once. */
    (void)ToriRSServer_WorldReloadSquares(srv, &sx, &sz, 1);
    check(ToriRSServer_WorldTakeRebuildReload(player) == 1,
          "the encoder is told the next REBUILD_REGION carries reload=1");
    check(ToriRSServer_WorldTakeRebuildReload(player) == 0, "once");
    for( int i = 0; i < 4; i++ )
        tick(srv, player);

    /* CACHE_INVALIDATE is a control frame (net/torirs_control.h), not a
     * packet: no opcode and no packet name. The reload sends it at the tick
     * boundary, before the REBUILD it owes goes out in the same tick, and on
     * the same connection that order is the order the client applies them. */
    {
        int archives[2] = { 16, 17 };
        int frame_at = -1;
        int rebuild_at = -1;

        ToriRSServer_CaptureReset(&g_capture);
        ToriRSServer_CaptureBegin(srv, &g_capture);
        (void)ToriRSServer_WorldReloadSquares(srv, &sx, &sz, 1);
        (void)ToriRSServer_SendCacheInvalidate(player, 5, archives, 2);
        for( int i = 0; i < 4; i++ )
            tick(srv, player);
        ToriRSServer_CaptureEnd(srv);
        for( int i = 0; i < g_capture.count; i++ )
        {
            const struct ToriRSServerCapturedPacket* p = &g_capture.packets[i];

            if( p->control_type == TORIRS_CONTROL_CACHE_INVALIDATE && frame_at < 0 )
            {
                struct TorirsControlFrame frame = { p->control_type, p->len, (uint8_t*)p->data };
                int index = -1;
                int count = -1;

                frame_at = i;
                check(p->name == PKT_NAME_NONE, "a control frame has no packet name");
                check(p->opcode == TORIRS_CONTROL_ESCAPE, "it goes out under the escape");
                check(torirs_control_invalidate_decode(&frame, &index, &count) && index == 5 &&
                          count == 2 && torirs_control_invalidate_archive(&frame, 0) == 16 &&
                          torirs_control_invalidate_archive(&frame, 1) == 17,
                      "its payload is index 5 and the two archives");
            }
            if( (p->name == PKT_NAME_REBUILD_NORMAL || p->name == PKT_NAME_REBUILD_REGION) &&
                rebuild_at < 0 )
                rebuild_at = i;
        }
        check(frame_at >= 0, "one CACHE_INVALIDATE control frame reaches the player");
        check(rebuild_at >= 0, "the reloaded square still owes its REBUILD");
        check(frame_at >= 0 && rebuild_at > frame_at, "the control frame goes out ahead of the REBUILD");
    }
}

static int
npc_at(
    struct ToriRSServer* srv,
    int type,
    int x,
    int z)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        const struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( npc->active && !npc->pending_free && npc->type == type && npc->spawn_x == x &&
            npc->spawn_z == z )
            return 1;
    }
    return 0;
}

static int
write_text(
    const char* path,
    const char* text)
{
    FILE* file = fopen(path, "wb");

    if( !file )
        return 0;
    fputs(text, file);
    fclose(file);
    return 1;
}

/* mkdir -p of `path`'s folders under `root` (the path itself is a file). */
static void
mkdir_parents(
    const char* root,
    const char* rel)
{
    char path[1400];
    size_t root_length = strlen(root);

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    mkdir(root, 0755);
    for( char* p = path + root_length + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
        mkdir(path, 0755);
        *p = '/';
    }
}

/* A spawn file at `rel` (content-root relative, as a world's
 * spawn.packsources spells it) with `man` at x, z stands up on a reload, and
 * goes when the file is emptied. */
static void
spawn_reload_round(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* lane,
    const char* rel,
    int man,
    int x,
    int z,
    const char* what)
{
    char path[1400];
    char row[256];
    char line[300];
    int changed;

    mkdir_parents(lane, rel);
    snprintf(path, sizeof(path), "%s/%s", lane, rel);
    snprintf(row, sizeof(row), "==== NPC ====\nman %d %d %d\n", x, z, player->level);
    snprintf(line, sizeof(line), "%s: the file is written under the work dir", what);
    check(write_text(path, row), line);

    snprintf(line, sizeof(line), "%s: no man stands there before the reload", what);
    check(!npc_at(srv, man, x, z), line);
    changed = ToriRSServer_WorldReloadSpawns(srv, lane, &rel, 1);
    for( int i = 0; i < 2; i++ )
        tick(srv, player);
    snprintf(line, sizeof(line), "%s: one spawn added", what);
    check(changed == 1, line);
    snprintf(line, sizeof(line), "%s: the added spawn stands up beside the player", what);
    check(npc_at(srv, man, x, z), line);

    snprintf(line, sizeof(line), "%s: the file is emptied", what);
    check(write_text(path, "==== NPC ====\n"), line);
    changed = ToriRSServer_WorldReloadSpawns(srv, lane, &rel, 1);
    for( int i = 0; i < 2; i++ )
        tick(srv, player);
    snprintf(line, sizeof(line), "%s: one spawn removed", what);
    check(changed == 1, line);
    snprintf(line, sizeof(line), "%s: the removed spawn is taken out of the world", what);
    check(!npc_at(srv, man, x, z), line);
}

static void
test_spawn_reload(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* work_dir)
{
    char lane[1200];
    char edited[512];
    char generated[512];
    int man = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, "man");

    check(man >= 0, "the npc symbol `man` resolves");
    /* Both named the way a world's spawn.packsources names them, from the
     * content root; the generated world file reloads like any other. */
    RSCache_TreeHome("areas/edited", "osrs243", "livereload_test.spawn", edited, sizeof(edited));
    RSCache_TreeHome("areas/world", "osrs243", "livereload_world_test.spawn", generated,
                     sizeof(generated));
    snprintf(lane, sizeof(lane), "%s/spawn_tree", work_dir);
    spawn_reload_round(srv, player, lane, edited, man, player->x + 2, player->z + 2, "an edited file");
    spawn_reload_round(srv, player, lane, generated, man, player->x + 3, player->z + 2,
                       "a generated world file");
}

/* ------------------------------------------------------------------ */
/* The control link                                                    */
/* ------------------------------------------------------------------ */

static void
put_u32(
    uint8_t* at,
    uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
}

static uint32_t
get_u32(const uint8_t* at)
{
    return (uint32_t)at[0] | ((uint32_t)at[1] << 8) | ((uint32_t)at[2] << 16) |
           ((uint32_t)at[3] << 24);
}

struct Frame
{
    uint8_t data[8192];
    int len;
};

static void
frame_u32(
    struct Frame* f,
    uint32_t value)
{
    put_u32(f->data + f->len, value);
    f->len += 4;
}

static void
frame_str(
    struct Frame* f,
    const char* text)
{
    size_t n = strlen(text);

    frame_u32(f, (uint32_t)n);
    memcpy(f->data + f->len, text, n);
    f->len += (int)n;
}

static int
send_frame(
    int fd,
    uint32_t type,
    const struct Frame* f)
{
    uint8_t header[8];

    put_u32(header, type);
    put_u32(header + 4, (uint32_t)(f ? f->len : 0));
    if( send(fd, (const char*)header, 8, 0) != 8 )
        return 0;
    return !f || f->len == 0 || send(fd, (const char*)f->data, (size_t)f->len, 0) == f->len;
}

/* Read whatever the server wrote within the time allowed. */
static int
drain(
    int fd,
    uint8_t* buffer,
    int cap,
    int have)
{
    while( have < cap && sock_readable(fd, 200) )
    {
        int n = (int)recv(fd, (char*)buffer + have, (size_t)(cap - have), 0);

        if( n <= 0 )
            break;
        have += (int)n;
    }
    return have;
}

static int
find_frame(
    const uint8_t* buffer,
    int len,
    uint32_t type,
    int nth,
    const uint8_t** payload);

static void
tick(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);

/*
 * Tick until a frame of `type` has come back (at most ten ticks), keeping
 * everything read. The link answers at the tick boundary that first SEES the
 * request, and loopback delivery is not synchronous with send(), so a request
 * written just before a tick may be read at the one after it -- which is the
 * contract, not a fault.
 */
static int
await_frame(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int fd,
    uint32_t type,
    uint8_t* buffer,
    int cap)
{
    int have = 0;
    const uint8_t* payload;

    for( int i = 0; i < 10; i++ )
    {
        tick(srv, player);
        have = drain(fd, buffer, cap, have);
        if( find_frame(buffer, have, type, 0, &payload) >= 0 )
            break;
    }
    return have;
}

/* The `nth` frame of `type` in `buffer`, its payload and length; -1 if none. */
static int
find_frame(
    const uint8_t* buffer,
    int len,
    uint32_t type,
    int nth,
    const uint8_t** payload)
{
    int at = 0;

    while( len - at >= 8 )
    {
        uint32_t t = get_u32(buffer + at);
        uint32_t n = get_u32(buffer + at + 4);

        if( (uint32_t)(len - at - 8) < n )
            break;
        if( t == type && nth-- == 0 )
        {
            *payload = buffer + at + 8;
            return (int)n;
        }
        at += 8 + (int)n;
    }
    return -1;
}

static int
lines_contain(
    const uint8_t* buffer,
    int len,
    const char* needle)
{
    const uint8_t* payload;
    int n;

    for( int i = 0; (n = find_frame(buffer, len, TORIRSSERVER_CTL_FACT_LINE, i, &payload)) >= 0; i++ )
    {
        char text[512];
        uint32_t length = get_u32(payload);

        if( length > sizeof(text) - 1 || (int)length + 4 > n )
            continue;
        memcpy(text, payload + 4, length);
        text[length] = '\0';
        if( strstr(text, needle) )
            return 1;
    }
    return 0;
}

/* A loopback pair: `client` and `server` ends of one TCP connection. */
static int
loopback_pair(
    int* client,
    int* server)
{
    struct sockaddr_in addr;
    socklen_t length = sizeof(addr);
    int listener = socket(AF_INET, SOCK_STREAM, 0);

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if( listener < 0 || bind(listener, (struct sockaddr*)&addr, sizeof(addr)) != 0 ||
        listen(listener, 1) != 0 || getsockname(listener, (struct sockaddr*)&addr, &length) != 0 )
        return 0;
    *client = socket(AF_INET, SOCK_STREAM, 0);
    if( *client < 0 || connect(*client, (struct sockaddr*)&addr, sizeof(addr)) != 0 )
        return 0;
    *server = accept(listener, NULL, NULL);
    sock_close(listener);
    return *server >= 0;
}

/* The connection layer's first-byte select, as the host runs it, on the
 * server end; then the host lets its copy go. */
static int
open_through_select(
    int server,
    int gated)
{
    static struct ToriRSServerConn conn;
    enum ToriRSServerConnOpen open;

    ToriRSServer_ConnBegin(&conn, server);
    conn.require_ticket = gated;
    for( int i = 0; i < 50; i++ )
    {
        open = ToriRSServer_ConnOpenStep(&conn);
        if( open != TORIRSSERVER_CONN_OPENING )
            break;
        usleep(10000);
    }
    sock_close(server);
    return open == TORIRSSERVER_CONN_OPEN_FAILED;
}

static void
test_control_link(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    static uint8_t in[1 << 20];
    int client = -1;
    int server = -1;
    int have = 0;
    uint8_t selector = TORIRSSERVER_CTL_FIRST_BYTE;
    struct Frame f;
    const uint8_t* payload;
    int n;

    check(loopback_pair(&client, &server), "a loopback connection to the game port's layer");
    check(send(client, (const char*)&selector, 1, 0) == 1, "the editor says 0xED");
    memset(&f, 0, sizeof(f));
    frame_u32(&f, TORIRSSERVER_CTL_VERSION);
    frame_str(&f, "");
    check(send_frame(client, TORIRSSERVER_CTL_HELLO, &f), "and CTL_HELLO behind it");
    check(open_through_select(server, 0) && ToriRSServer_ControlCount() == 1,
          "the first-byte select hands it to the control link");

    have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_HELLO, in, (int)sizeof(in));
    n = find_frame(in, have, TORIRSSERVER_CTL_FACT_HELLO, 0, &payload);
    check(n >= 8 && get_u32(payload) == TORIRSSERVER_CTL_VERSION && get_u32(payload + 4) == 1,
          "CTL_FACT_HELLO: the editor's version (2), accepted (loopback, no gate)");

    have = 0;
    check(send_frame(client, TORIRSSERVER_CTL_STATUS, NULL), "CTL_STATUS sent");
    have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_STATUS, in, (int)sizeof(in));
    n = find_frame(in, have, TORIRSSERVER_CTL_FACT_STATUS, 0, &payload);
    check(n >= 8 && get_u32(payload) == 1, "CTL_FACT_STATUS: one player online");
    check(n >= 8 && get_u32(payload + 4) <= (uint32_t)srv->tick && get_u32(payload + 4) + 10 > (uint32_t)srv->tick,
          "and the world's tick");
    if( n >= 12 )
    {
        uint32_t stamp = get_u32(payload + 8);

        check(stamp > 0, "and the running script pack's stamp");
    }

    /* RELOAD: the player's square, nothing else. */
    memset(&f, 0, sizeof(f));
    frame_str(&f, "");
    frame_u32(&f, 0);
    frame_u32(&f, 1);
    frame_u32(&f, (uint32_t)(player->x >> 6));
    frame_u32(&f, (uint32_t)(player->z >> 6));
    frame_u32(&f, 0);
    /* Version 2's pair folders: none named, the world's own. */
    frame_str(&f, "");
    frame_str(&f, "");
    check(send_frame(client, TORIRSSERVER_CTL_RELOAD, &f), "CTL_RELOAD of the player's square sent");
    ToriRSServer_CaptureReset(&g_capture);
    ToriRSServer_CaptureBegin(srv, &g_capture);
    have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_RELOAD_DONE, in, (int)sizeof(in));
    /* And the REBUILD the reload owed, through its barrier. */
    for( int i = 0; i < 3; i++ )
        tick(srv, player);
    ToriRSServer_CaptureEnd(srv);
    check(lines_contain(in, have, "squares: 1 of 1 current"), "CTL_FACT_LINE says the square is current");
    n = find_frame(in, have, TORIRSSERVER_CTL_FACT_RELOAD_DONE, 0, &payload);
    check(n >= 24 && get_u32(payload) == TORIRSSERVER_RELOAD_OK, "CTL_FACT_RELOAD_DONE: status OK");
    check(n >= 24 && get_u32(payload + 12) == 1, "squares_reloaded = 1");
    check(count_named(PKT_NAME_REBUILD_NORMAL) + count_named(PKT_NAME_REBUILD_REGION) == 1,
          "and the player got exactly one REBUILD");
    ToriRSServer_WorldTakeRebuildReload(player);

    /* A server-cache world's RELOAD goes through the reload queue and the
     * worker (torirs_server_servcache_reload.c), answered when applied. This
     * world did not boot from a server cache, so each one is refused when it
     * starts: two in one write are both answered, in order, with the same
     * CTL_FACT_RELOAD_DONE, and the world is as it was. */
    {
        long waits_before = ToriRSServer_ReloadTickLockWaits();
        const void* scripts_before = srv->scripts;
        int answered = 0;

        setenv("TORIRSSERVER_SERVER_CACHE", "/nonexistent/live_reload_servcache", 1);
        for( int k = 0; k < 2; k++ )
        {
            memset(&f, 0, sizeof(f));
            frame_str(&f, "");
            frame_u32(&f, 0);
            frame_u32(&f, 0);
            frame_u32(&f, 0);
            frame_str(&f, k == 0 ? "/nonexistent/devstore/gen/1/server" : "/nonexistent/devstore/gen/2/server");
            frame_str(&f, k == 0 ? "/nonexistent/devstore/gen/1/client" : "/nonexistent/devstore/gen/2/client");
            check(send_frame(client, TORIRSSERVER_CTL_RELOAD, &f),
                  k == 0 ? "a server-cache world: CTL_RELOAD sent" : "and a second one behind it");
        }
        have = 0;
        for( int i = 0; i < 20 && answered < 2; i++ )
        {
            tick(srv, player);
            have = drain(client, in, (int)sizeof(in), have);
            answered = 0;
            while( find_frame(in, have, TORIRSSERVER_CTL_FACT_RELOAD_DONE, answered, &payload) >= 0 )
                answered++;
        }
        unsetenv("TORIRSSERVER_SERVER_CACHE");
        check(answered == 2, "a server-cache world: both RELOADs answered with CTL_FACT_RELOAD_DONE");
        n = find_frame(in, have, TORIRSSERVER_CTL_FACT_RELOAD_DONE, 0, &payload);
        check(n >= 24 && get_u32(payload) == TORIRSSERVER_RELOAD_FAILED, "the first: FAILED");
        n = find_frame(in, have, TORIRSSERVER_CTL_FACT_RELOAD_DONE, 1, &payload);
        check(n >= 24 && get_u32(payload) == TORIRSSERVER_RELOAD_FAILED, "the second: FAILED");
        check(lines_contain(in, have, "did not boot from a server cache"), "each says why");
        check(lines_contain(in, have, "nothing applied"), "and that nothing was applied");
        check(srv->scripts == scripts_before, "the running script table is the one before");
        check(ToriRSServer_ReloadTickLockWaits() == waits_before,
              "no tick waited on a reload's lock or preparation");
    }

    /* CHEAT: an engine cheat through content-then-ladder, its message back. */
    memset(&f, 0, sizeof(f));
    frame_str(&f, player->account_name);
    frame_str(&f, "::livereload_probe");
    check(send_frame(client, TORIRSSERVER_CTL_CHEAT, &f), "CTL_CHEAT ::livereload_probe sent");
    have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_STATUS, in, (int)sizeof(in));
    check(lines_contain(in, have, "livereload: new page"), "its message comes back as a line");
    check(lines_contain(in, have, "cheat: ran"), "with the verdict");
    check(find_frame(in, have, TORIRSSERVER_CTL_FACT_STATUS, 0, &payload) >= 0,
          "then CTL_FACT_STATUS");
    ToriRSServer_WorldSetActive(srv, player);
    ToriRSServer_ScriptsCloseDialogue(srv);

    /* SUBSCRIBE: the current value at once, then each change. */
    memset(&f, 0, sizeof(f));
    frame_str(&f, player->account_name);
    frame_u32(&f, 1);
    frame_u32(&f, 1700);
    check(send_frame(client, TORIRSSERVER_CTL_SUBSCRIBE, &f), "CTL_SUBSCRIBE to varp 1700 sent");
    have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_VARS, in, (int)sizeof(in));
    n = find_frame(in, have, TORIRSSERVER_CTL_FACT_VARS, 0, &payload);
    check(n > 0, "CTL_FACT_VARS with the current value");
    ToriRSServer_VarpsPut(&player->varps, 1700, 4242);
    have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_VARS, in, (int)sizeof(in));
    n = find_frame(in, have, TORIRSSERVER_CTL_FACT_VARS, 0, &payload);
    if( n > 0 )
    {
        uint32_t name_len = get_u32(payload);
        const uint8_t* rows = payload + 4 + name_len;

        check(get_u32(rows) == 1 && get_u32(rows + 4) == 1700 && (int32_t)get_u32(rows + 8) == 4242,
              "a change is sent: varp 1700 = 4242");
    }
    else
        check(0, "a change is sent: varp 1700 = 4242");
    tick(srv, player);
    have = drain(client, in, (int)sizeof(in), 0);
    check(find_frame(in, have, TORIRSSERVER_CTL_FACT_VARS, 0, &payload) < 0,
          "and nothing while it stays put");

    check(send_frame(client, TORIRSSERVER_CTL_BYE, NULL), "CTL_BYE sent");
    for( int i = 0; i < 10 && ToriRSServer_ControlCount() > 0; i++ )
        tick(srv, player);
    check(ToriRSServer_ControlCount() == 0, "the link closes on BYE");
    sock_close(client);

    /* The control versions: an editor of version 1 is answered as one (its
     * RELOAD has no pair folders), a version-2 RELOAD that names a pair is
     * refused by a world on script packs (it would reload some other build),
     * and a version this server does not speak is refused at HELLO. */
    for( uint32_t version = 1; version <= TORIRSSERVER_CTL_VERSION + 1; version++ )
    {
        client = server = -1;
        check(loopback_pair(&client, &server), "versions: a connection");
        send(client, (const char*)&selector, 1, 0);
        memset(&f, 0, sizeof(f));
        frame_u32(&f, version);
        frame_str(&f, "");
        send_frame(client, TORIRSSERVER_CTL_HELLO, &f);
        check(open_through_select(server, 0), "versions: adopted by the select");
        have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_HELLO, in, (int)sizeof(in));
        n = find_frame(in, have, TORIRSSERVER_CTL_FACT_HELLO, 0, &payload);
        if( version == TORIRSSERVER_CTL_VERSION + 1 )
        {
            check(n >= 8 && get_u32(payload + 4) == 0 && get_u32(payload) == TORIRSSERVER_CTL_VERSION,
                  "versions: a HELLO newer than the server is refused, the answer naming its own (3)");
        }
        else
        {
            check(n >= 8 && get_u32(payload + 4) == 1 && get_u32(payload) == version,
                  version == 1   ? "versions: a version-1 HELLO is accepted and answered as version 1"
                : version == 2 ? "versions: a version-2 HELLO is accepted and answered as version 2"
                               : "versions: a version-3 HELLO is accepted and answered as version 3");
            memset(&f, 0, sizeof(f));
            frame_str(&f, "");
            frame_u32(&f, 0);
            frame_u32(&f, 0);
            frame_u32(&f, 0);
            if( version >= 2 )
            {
                frame_str(&f, "/nowhere/devstore/gen/7/server");
                frame_str(&f, "/nowhere/devstore/gen/7/client");
            }
            send_frame(client, TORIRSSERVER_CTL_RELOAD, &f);
            have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_RELOAD_DONE, in, (int)sizeof(in));
            n = find_frame(in, have, TORIRSSERVER_CTL_FACT_RELOAD_DONE, 0, &payload);
            if( version == 1 )
                check(n >= 24 && get_u32(payload) == TORIRSSERVER_RELOAD_OK,
                      "versions: a version-1 RELOAD (no pair folders) is read whole and applied");
            else
                check(n >= 24 && get_u32(payload) == TORIRSSERVER_RELOAD_FAILED &&
                          lines_contain(in, have, "did not boot from a server cache"),
                      "versions: a named pair on a script-pack world is FAILED, saying why");
            send_frame(client, TORIRSSERVER_CTL_BYE, NULL);
        }
        for( int i = 0; i < 10 && ToriRSServer_ControlCount() > 0; i++ )
            tick(srv, player);
        check(ToriRSServer_ControlCount() == 0, "versions: the link closed");
        sock_close(client);
    }

    /* Behind the gate: a bad ticket is refused, so is a good one for a login
     * that is not staff, and a staff login's is accepted. Staff is the
     * account site's rule (ToriRSServer_AuthLoginIsStaff): a player account
     * linked to the login with admin = 1, made here the way the site does.
     * The gate asks it through the world's hook, which torirsserver's main
     * points at the account server; this process hosts the accounts itself. */
    srv->login_is_staff = ToriRSServer_AuthLoginIsStaff;
    {
        char const* problem = NULL;
        char token[TORIRSSERVER_LINK_TOKEN_HEX + 1];

        check(ToriRSServer_AuthCreate("editorstaff", "Editor1234", 1, &problem) ==
                  TORIRSSERVER_CREATE_OK,
              "gated: an admin player account");
        check(ToriRSServer_AuthAssign("editorstaff", "editor", token) == TORIRSSERVER_LINK_OK,
              "gated: linked to the login 'editor'");
        check(ToriRSServer_AuthLoginIsStaff("editor") && !ToriRSServer_AuthLoginIsStaff("visitor"),
              "gated: 'editor' is staff, 'visitor' is not");
    }
    for( int good = 0; good < 3; good++ )
    {
        char ticket[TORIRSSERVER_GATE_TICKET_MAX];

        client = server = -1;
        check(loopback_pair(&client, &server), good ? "gated: a second connection" : "gated: a connection");
        if( good == 2 )
            ToriRSServer_GateTicketMint("editor", (long long)time(NULL) + 3600, ticket);
        else if( good == 1 )
            ToriRSServer_GateTicketMint("visitor", (long long)time(NULL) + 3600, ticket);
        else
            snprintf(ticket, sizeof(ticket), "%s", "not-a-ticket");
        send(client, (const char*)&selector, 1, 0);
        memset(&f, 0, sizeof(f));
        frame_u32(&f, TORIRSSERVER_CTL_VERSION);
        frame_str(&f, ticket);
        send_frame(client, TORIRSSERVER_CTL_HELLO, &f);
        check(open_through_select(server, 1), "gated: adopted by the select");
        have = await_frame(srv, player, client, TORIRSSERVER_CTL_FACT_HELLO, in, (int)sizeof(in));
        n = find_frame(in, have, TORIRSSERVER_CTL_FACT_HELLO, 0, &payload);
        check(n >= 8 && get_u32(payload + 4) == (uint32_t)(good == 2),
              good == 2   ? "gated: a staff login's ticket is accepted"
              : good == 1 ? "gated: a good ticket for a login that is not staff is refused"
                          : "gated: a bad ticket is refused");
        if( good == 2 )
            send_frame(client, TORIRSSERVER_CTL_BYE, NULL);
        for( int i = 0; i < 10 && ToriRSServer_ControlCount() > 0; i++ )
            tick(srv, player);
        check(ToriRSServer_ControlCount() == 0, good == 2 ? "gated: closed on BYE" : "gated: refused link closed");
        sock_close(client);
    }
}

/* `to`, emptied, holds the cache files of `from` (main_file_cache.*) except the
 * one ending in `skip`: links to them where the system has them, copies on
 * Windows, where a link needs a privilege a developer seldom has. */
static int
stage_pack_without(
    const char* from,
    const char* to,
    const char* skip)
{
    DIR* dir;
    struct dirent* entry;
    int ok = 1;

    ToriRSServer_PackRemoveTree(to);
    if( mkdir(to, 0755) != 0 )
        return 0;
    dir = opendir(from);
    if( !dir )
        return 0;
    while( ok && (entry = readdir(dir)) )
    {
        size_t length = strlen(entry->d_name);
        char src[2048];
        char dst[2048];

        if( strncmp(entry->d_name, "main_file_cache.", 16) != 0 )
            continue;
        if( length >= strlen(skip) && strcmp(entry->d_name + length - strlen(skip), skip) == 0 )
            continue;
        snprintf(src, sizeof(src), "%s/%s", from, entry->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", to, entry->d_name);
#if defined(_WIN32)
        ok = CopyFileA(src, dst, TRUE) != 0;
#else
        ok = symlink(src, dst) == 0;
#endif
    }
    closedir(dir);
    return ok;
}

/* Does any line of the reload's answer contain `text`? */
static int
reload_said(
    const struct ToriRSServerReloadResult* result,
    const char* text)
{
    for( int i = 0; i < result->line_count; i++ )
        if( strstr(result->lines[i], text) )
            return 1;
    return 0;
}

/* Every npc slot with a def points at the def the content table holds NOW
 * for its type (or the engine default): the re-point pass ran. */
static int
npc_defs_current(const struct ToriRSServer* srv, int* out_with_def)
{
    *out_with_def = 0;
    for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
    {
        const struct ToriRSServerNpc* npc = &srv->npcs[i];
        const struct ToriRSServerNpcDef* want;

        if( !npc->def )
            continue;
        (*out_with_def)++;
        want = ToriRSServer_ContentNpc(npc->type);
        if( npc->def != (want ? want : ToriRSServer_ContentNpcDefault()) )
            return 0;
    }
    return 1;
}

/*
 * The server-pack config reload (docs/serverpack.md "The hot-reload contract"
 * section 5): loc, npc and obj records replaced at the tick boundary from the
 * pack the server booted on (the same bytes, so every answer must be what it
 * was), every npc's def re-pointed into the new table, a name-table group
 * answered restart-needed; then a pack whose loc records are missing is
 * refused and the running tables are kept.
 */
static void
test_config_reload(
    struct ToriRSServer* srv,
    const char* content_dir,
    const char* work_dir)
{
    struct ToriRSServerReloadRequest* request = calloc(1, sizeof(*request));
    struct ToriRSServerReloadResult* result = calloc(1, sizeof(*result));
    char pack_dir[1200];
    char broken[1200];
    char op_before[64];
    char name_before[64];
    const char* op;
    int locs_before;
    int npcs_before;
    int with_def = 0;
    int stairs;
    int replaced;
    int refused = -1;

    check(request && result, "config reload: request and result allocated");
    stairs = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_LOC, "spiralstairsbottom_3");
    check(stairs >= 0, "config reload: the loc `spiralstairsbottom_3` resolves");
    op = stairs >= 0 ? ToriRSServer_SceneLocOp(stairs, 1) : NULL;
    snprintf(op_before, sizeof(op_before), "%s", op ? op : "");
    check(op_before[0] != '\0', "config reload: the stairs offer op1 before the reload");
    snprintf(name_before, sizeof(name_before), "%s",
             ToriRSServer_ObjInfo(995)->name ? ToriRSServer_ObjInfo(995)->name : "");
    locs_before = ToriRSServer_LocInfoCount();
    npcs_before = ToriRSServer_NpcInfoCount();
    check(npc_defs_current(srv, &with_def) && with_def > 0,
          "config reload: npcs are standing, each on its current def");

    request->group_count = 4;
    request->groups[0].index = TORIRSSERVER_RELOAD_SERVPACK_INDEX;
    request->groups[0].archive = 64 + RSCACHE_DAT2_CONFIG_KIND_LOCS;
    request->groups[1].index = TORIRSSERVER_RELOAD_SERVPACK_INDEX;
    request->groups[1].archive = 64 + RSCACHE_DAT2_CONFIG_KIND_NPC;
    request->groups[2].index = TORIRSSERVER_RELOAD_SERVPACK_INDEX;
    request->groups[2].archive = RSCACHE_DAT2_CONFIG_KIND_OBJECT;
    request->groups[3].index = TORIRSSERVER_RELOAD_SERVPACK_INDEX;
    request->groups[3].archive = 128;
    ToriRSServer_Reload(srv, request, result);
    check(result->status == TORIRSSERVER_RELOAD_RESTART_NEEDED,
          "config reload: answers RESTART_NEEDED (the name table)");
    check(result->groups_replaced == 3, "config reload: the loc, npc and obj groups are replaced");
    check(reload_said(result, "config: loc 1 of 1 group(s) replaced"), "config reload: says loc replaced");
    check(reload_said(result, "player(s) owed a REBUILD") && srv->players[0].rebuild_pending,
          "config reload: the player is owed a REBUILD (its scenery re-reads the loc records)");
    check(reload_said(result, "config: npc 1 of 1 group(s) replaced"), "config reload: says npc replaced");
    check(reload_said(result, "config: obj 1 of 1 group(s) replaced"), "config reload: says obj replaced");
    check(result->restart_count == 1 && strstr(result->restart[0], "name table"),
          "config reload: the name table is the one restart row");
    check(ToriRSServer_LocInfoCount() == locs_before, "config reload: the same loc record count");
    check(ToriRSServer_NpcInfoCount() == npcs_before, "config reload: the same npc record count");
    op = stairs >= 0 ? ToriRSServer_SceneLocOp(stairs, 1) : NULL;
    check(op && strcmp(op, op_before) == 0, "config reload: the stairs' op1 reads the same off the new table");
    check(ToriRSServer_ObjInfo(995)->name && strcmp(ToriRSServer_ObjInfo(995)->name, name_before) == 0,
          "config reload: obj 995's name reads the same off the new table");
    check(npc_defs_current(srv, &with_def) && with_def > 0,
          "config reload: every npc's def was re-pointed into the new table");

    /* A pack that opens but holds no loc records: refused whole, nothing
     * swapped. Symlinks to the booted pack's files, all but idx70. */
    ToriRSServer_ServPackDir(content_dir, ToriRSServer_WorldCacheDir(), pack_dir, sizeof(pack_dir));
    snprintf(broken, sizeof(broken), "%s/broken_servpack", work_dir);
    check(stage_pack_without(pack_dir, broken, ".idx70"),
          "config reload: a pack without loc records is staged");
    memset(result, 0, sizeof(*result));
    {
        int groups[2] = { 64 + RSCACHE_DAT2_CONFIG_KIND_LOCS, 0 };

        replaced = ToriRSServer_ServPackReloadGroups(broken, groups, 1, ToriRSServer_ReloadConfigKind,
                                                     srv, result, &refused);
    }
    check(replaced == 0 && refused == 1, "config reload: a pack without loc records is refused");
    check(reload_said(result, "the running table is kept"), "config reload: and says the table is kept");
    check(ToriRSServer_LocInfoCount() == locs_before, "config reload: the loc table was not touched");
    op = stairs >= 0 ? ToriRSServer_SceneLocOp(stairs, 1) : NULL;
    check(op && strcmp(op, op_before) == 0, "config reload: the stairs still offer op1");
    free(request);
    free(result);
}

/*
 * The kinds that reload live and those that need a restart, by kind: the
 * floors (underlay 1, overlay 4) and the map elements (35) are taken with no
 * server table (the server reads none); a floor change owes every player a
 * REBUILD, because the client bakes floors into its terrain and minimap; a map
 * element owes none. The boot-only kinds still answer 0 with their reason.
 */
static void
test_kind_classification(struct ToriRSServer* srv)
{
    struct RSCache_ServerPack unread;
    char why[TORIRSSERVER_RELOAD_LINE_MAX];
    static const int live[] = { RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, RSCACHE_DAT2_CONFIG_KIND_HEALTHBAR,
                                RSCACHE_DAT2_CONFIG_KIND_STRUCT,   RSCACHE_DAT2_CONFIG_KIND_LOCS,
                                RSCACHE_DAT2_CONFIG_KIND_OBJECT,   RSCACHE_DAT2_CONFIG_KIND_NPC,
                                RSCACHE_DAT2_CONFIG_KIND_UNDERLAY, RSCACHE_DAT2_CONFIG_KIND_OVERLAY,
                                RSCACHE_DAT2_CONFIG_KIND_AREA,     RSCACHE_DAT2_CONFIG_KIND_ENUM,
                                RSCACHE_DAT2_CONFIG_KIND_PARAMS };
    int all_live = 1;

    for( size_t i = 0; i < sizeof(live) / sizeof(live[0]); i++ )
        all_live &= ToriRSServer_ReloadConfigKindLive(live[i], why, sizeof(why)) == 1 && why[0] == '\0';
    check(all_live, "kinds: seq, healthbar, struct, loc, obj, npc, underlay, overlay, mapelement, enum, "
                    "param are live");
    check(ToriRSServer_ReloadConfigKindLive(RSCACHE_DAT2_CONFIG_KIND_INV, why, sizeof(why)) == 0 &&
              strstr(why, "size and scope"),
          "kinds: inv is a restart, with its reason");
    check(ToriRSServer_ReloadConfigKindLive(RSCACHE_DAT2_CONFIG_KIND_VARBIT, why, sizeof(why)) == 0 &&
              strstr(why, "varp layout"),
          "kinds: varbit is a restart, with its reason");
    check(ToriRSServer_ReloadConfigKindLive(RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, why, sizeof(why)) == 0 &&
              why[0] != '\0',
          "kinds: varp is a restart, with its reason");

    /* The floor and element kinds read nothing of the pack they are handed. */
    memset(&unread, 0, sizeof(unread));
    for( int p = 0; p < srv->player_count; p++ )
        srv->players[p].rebuild_pending = 0;
    check(ToriRSServer_ReloadConfigKind(srv, &unread, RSCACHE_DAT2_CONFIG_KIND_UNDERLAY, why,
                                        sizeof(why)) == 1 &&
              strstr(why, "no floor table") && strstr(why, "owed a REBUILD"),
          "kinds: an underlay change is taken, and says the players owed a REBUILD");
    check(srv->players[0].rebuild_pending == 1, "kinds: the player is owed a REBUILD (its terrain bakes floors)");
    srv->players[0].rebuild_pending = 0;
    check(ToriRSServer_ReloadConfigKind(srv, &unread, RSCACHE_DAT2_CONFIG_KIND_OVERLAY, why,
                                        sizeof(why)) == 1 &&
              srv->players[0].rebuild_pending == 1,
          "kinds: an overlay change is taken and owes the REBUILD too");
    srv->players[0].rebuild_pending = 0;
    check(ToriRSServer_ReloadConfigKind(srv, &unread, RSCACHE_DAT2_CONFIG_KIND_AREA, why,
                                        sizeof(why)) == 1 &&
              strstr(why, "no map element table") && srv->players[0].rebuild_pending == 0,
          "kinds: a map element change is taken with no REBUILD (icons resolve when drawn)");
}

int
main(
    int argc,
    char** argv)
{
    struct ToriRSServerBootConfig config;
    static char pack_a[1200];
    static char pack_b[1200];
    char saves[1200];
    struct ToriRSServer* srv;
    struct ToriRSServerPlayer* player;

    if( argc != 5 )
    {
        fprintf(stderr, "usage: %s <content_dir> <cache_dir> <sscompile> <work_dir>\n", argv[0]);
        return 2;
    }
    sock_startup();
    mkdir(argv[4], 0755);
    snprintf(saves, sizeof(saves), "%s/saves", argv[4]);
    /* Fresh: the accounts live here, and a second run would find the staff
     * account the first one made ("gated: an admin player account"). */
    ToriRSServer_PackRemoveTree(saves);
    mkdir(saves, 0755);
    setenv("TORIRSSERVER_SAVES", saves, 1);

    /* sscompile runs through the host's spawner (builder_ssc.c, since the
     * workbench's BUILD jobs); without one Builder_SscRun answers NOT_RUN. */
    Builder_SscSetSpawner(LaunchSessions_SystemSpawner());
    if( !build_packs(argv[1], argv[3], argv[4], pack_a, pack_b, sizeof(pack_a)) )
    {
        check(0, "packs A and B compile from the staged tree");
        printf("live-reload: %d checks, %d failed\n", g_checks, g_failures);
        return 1;
    }
    check(1, "packs A and B compile from the staged tree");

    ToriRSServer_BootDefaults(&config);
    config.content_dir = argv[1];
    config.cache_dir = argv[2];
    config.script_dir = pack_a;
    check(ToriRSServer_BootLoad(&config) == 0, "the server boots on the content and cache");
    ToriRSServer_GateKeyLoad();

    srv = ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*srv));
    check(ToriRSServer_CacheOpen(srv, config.cache_dir) == 1, "the server opens its cache");
    srv->wire = ToriRSServer_WireByName("osrs239");
    check(srv->wire != NULL, "the osrs239 wire (the selftest's, whose MESSAGE_GAME the wire reader decodes)");
    ToriRSServer_ShopSeed(srv);
    player = ToriRSServer_WorldAddPlayer(srv, NULL);
    ToriRSServer_WorldInit(srv, ToriRSServer_BootZone(config.home_x),
                           ToriRSServer_BootZone(config.home_z));
    ToriRSServer_WorldPlayerInit(player);
    ToriRSServer_WorldSetDisplayName(player, "livereload");
    check(ToriRSServer_ScriptsLoad(srv, pack_a) > 0, "pack A loads");

    test_pausebutton_across_reload(srv, player, pack_a, pack_b);
    test_square_reload(srv, player);
    test_spawn_reload(srv, player, argv[4]);
    test_config_reload(srv, argv[1], argv[4]);
    test_kind_classification(srv);
    test_control_link(srv, player);

    ToriRSServer_ControlCloseAll();
    printf("live-reload: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
