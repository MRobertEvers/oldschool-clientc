#include "telemetry/telemetry.h"
#include "task_gameproto_exec.h"
#include "game/rs_server_state.h"
#include "game/rs_pending.h"
#include "mem/torirs_mem.h"

#include "app.h"
#include "app/app_continuation.h"
#include "app/app_internal.h"
#include "net/net_out.h"
#include "net/proto/proto_out.h"
#include "platform/platform_x_io_ondemand.h"
#include "torirs_env.h"
#include "net/rev/revpacket.h"
#include "app/app_gameproto_exec.h"
#include "plugin/torirs_plugin_host.h"
#include "net/net.h"
#include "net/torirs_control.h"
#include "app/app_replay_control.h"
#include "task_exec_entity_info.h"
#include "replay/replay_world.h"
#include "world/world.h"
#include "log/torirs_log.h"

#include <rscache.h>

#include <assert.h>
#include <stdlib.h>
#include <string.h>

struct Task_GameProtoExec
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    struct RevPacket packet; /* owned; heap fields freed on task free */

    /* Map squares to prefetch: the 3x3 under the scene for REBUILD_NORMAL, the
     * distinct source squares the descriptors name for REBUILD_REGION (which is
     * why this is larger than the 9 pairs the normal path needs). */
    int chunks[32 * 2];
    int chunk_count;
    int zone_x;
    int zone_z;
    /* The session this packet arrived in (RS_EntitySync::epoch). */
    uint32_t epoch;
};

void
rebuild_square_rect(
    int zone_x,
    int zone_z,
    int* mx0,
    int* mz0,
    int* mx1,
    int* mz1)
{
    int sw_tile_x = (zone_x - 6) * 8;
    int sw_tile_z = (zone_z - 6) * 8;

    assert(mx0 && mz0 && mx1 && mz1);
    *mx0 = sw_tile_x >> 6;
    *mz0 = sw_tile_z >> 6;
    *mx1 = (sw_tile_x + 103) >> 6;
    *mz1 = (sw_tile_z + 103) >> 6;
}

/* REBUILD_NORMAL zone -> map-square list covering the 104x104 scene window.
 * Rect is at most 3x3 by construction; hitting the cap is a programming error. */
static void
rebuild_compute_chunks(struct Task_GameProtoExec* self)
{
    int mx0, mz0, mx1, mz1;

    rebuild_square_rect(
        self->packet._map_rebuild.zonex, self->packet._map_rebuild.zonez, &mx0, &mz0, &mx1,
        &mz1);

    self->chunk_count = 0;
    for( int mx = mx0; mx <= mx1; mx++ )
        for( int mz = mz0; mz <= mz1; mz++ )
        {
            assert(self->chunk_count < 9 && "REBUILD_NORMAL square rect exceeds 3x3");
            self->chunks[self->chunk_count * 2] = mx;
            self->chunks[self->chunk_count * 2 + 1] = mz;
            self->chunk_count++;
        }
}

/*
 * Instance descriptors -> the distinct *source* map squares to prefetch, for
 * both REBUILD_REGION and REBUILD_WORLDENTITY (which is a region rebuild into
 * a boat view's world).
 *
 * Not the squares under the scene: those are the instance's own reserved
 * coordinates, which by construction have no archives at all. The load has to
 * fetch what the descriptors point at instead, and duplicates matter — a house
 * is dozens of zones out of one or two squares, so the same square appears over
 * and over.
 *
 * Squares past the cap are dropped rather than asserted. An instance is allowed
 * to name more than a scene-sized rebuild ever would, and the failure mode of
 * dropping one is a missing zone, not a corrupt scene.
 */
static void
rebuild_instance_compute_chunks(
    struct Task_GameProtoExec* self,
    const int32_t* zones)
{
    int cap = (int)(sizeof(self->chunks) / sizeof(self->chunks[0])) / 2;

    assert(zones);

    self->chunk_count = 0;
    for( int i = 0; i < PKT_MAP_REBUILD_ZONES; i++ )
    {
        int mx;
        int mz;
        int seen = 0;

        if( zones[i] == 0 )
            continue;
        mx = ((zones[i] >> 14) & 0x3ff) >> 3;
        mz = ((zones[i] >> 3) & 0x7ff) >> 3;
        for( int c = 0; c < self->chunk_count && !seen; c++ )
            if( self->chunks[c * 2] == mx && self->chunks[c * 2 + 1] == mz )
                seen = 1;
        if( seen || self->chunk_count >= cap )
            continue;
        self->chunks[self->chunk_count * 2] = mx;
        self->chunks[self->chunk_count * 2 + 1] = mz;
        self->chunk_count++;
    }
}

/*
 * The loc keys a REBUILD carries below rev 237, one per square in the order
 * the squares were just listed: the deob's x-major walk for a normal rebuild,
 * first sight in the zone grid for a region one -- the order the server wrote
 * them in. Each goes to the platform's key store (Platform_IO_MapKeyPut,
 * platform/platform_map_keys.h), which the loc load asks
 * (task_dat2_map_load.c) and which persists it for a worker (the world
 * rebuild's half reads it from the persisted store; nothing reads rscache's
 * process-global key table on the client any more).
 *
 * A count that disagrees means the two walks disagree, and pairing anyway
 * would hand every square its neighbour's key: say so and use none.
 */
static void
rebuild_put_keys(struct Task_GameProtoExec* self)
{
    struct PktMapRebuild const* p = &self->packet._map_rebuild;

    /*
     * The client revconfig's `[features] rebuild_keys_skip_tutorial_squares`
     * (revision 1: Client.rebuildPacket, with the build centre in square
     * 48|49,48 or 48,148, leaves z 49, 149, 147, x 50 and 49,47 out of its key
     * walk, and the server pairs its keys with the squares that are left:
     * torirs_server_encode.c send_rebuild_normal_at). The scene still loads
     * every square; only the keys pair with the kept ones.
     */
    if( self->app->revconfig_profile.features.rebuild_keys_skip_tutorial_squares > 0 )
    {
        int const sx = p->zonex / 8;
        int const sz = p->zonez / 8;

        if( ((sx == 48 || sx == 49) && sz == 48) || (sx == 48 && sz == 148) )
        {
            int kept[9 * 2];
            int n = 0;

            for( int i = 0; i < self->chunk_count; i++ )
            {
                int const mx = self->chunks[i * 2];
                int const mz = self->chunks[i * 2 + 1];

                if( mz == 49 || mz == 149 || mz == 147 || mx == 50 || (mx == 49 && mz == 47) )
                    continue;
                kept[n * 2] = mx;
                kept[n * 2 + 1] = mz;
                n++;
            }
            if( p->region_count != n )
            {
                /* The server did not walk the squares this revision walks: a
                 * protocol fault, not a pairing to guess at. */
                TORIRS_ERR("rebuild: %d xtea keys for the %d squares revision 1 keeps around "
                           "Tutorial Island (of %d in the scene); keys ignored\n",
                           p->region_count, n, self->chunk_count);
                assert(!"REBUILD key count disagrees with the kept-squares walk");
                return;
            }
            for( int i = 0; i < n; i++ )
                Platform_IO_MapKeyPut(
                    self->app->frame_runner.px, kept[i * 2], kept[i * 2 + 1],
                    &p->region_keys[i * 4]);
            return;
        }
    }
    if( p->region_count != self->chunk_count )
    {
        TORIRS_ERR("rebuild: %d xtea keys for %d map squares; keys ignored\n", p->region_count,
                   self->chunk_count);
        return;
    }
    for( int i = 0; i < p->region_count; i++ )
    {
        Platform_IO_MapKeyPut(
            self->app->frame_runner.px, self->chunks[i * 2], self->chunks[i * 2 + 1],
            &p->region_keys[i * 4]);
    }
}

/*
 * LostCity 225: the squares this rebuild builds from, and their checksums, to
 * the jag-era cache source, which keeps what it already holds; then
 * REBUILD_GETMAPS for the rest (client.read() 237: sent even when empty).
 * The gather after this parks on each map file until the server's DATA_LAND /
 * DATA_LOC have delivered it (net.c hands those to the source as they arrive).
 */
static void
rebuild_expect_maps(struct Task_GameProtoExec* self)
{
    struct App* app = self->app;
    struct PktMapRebuild const* p = &self->packet._map_rebuild;
    int32_t kind[PROTO_OUT_MAP_FILES_MAX];
    int32_t map_x[PROTO_OUT_MAP_FILES_MAX];
    int32_t map_z[PROTO_OUT_MAP_FILES_MAX];
    int asks;

    assert(p->map_squares);
    assert(p->map_crcs);
#if defined(TORIRS_PLATFORM_WEB)
    /* The web client has no jag-era cache source (app.c leaves the map sink
     * unset there too): say so, as the native client does without one. */
    (void)app;
    (void)kind;
    (void)map_x;
    (void)map_z;
    (void)asks;
    TORIRS_ERR("rebuild: a REBUILD_NORMAL with map checksums, and no jag-era cache source "
               "to fetch them into (the web client has none)\n");
#else
    if( !PlatformXIO_Dat1JagActive(app->frame_runner.px) )
    {
        TORIRS_ERR("rebuild: a REBUILD_NORMAL with map checksums, and no jag-era cache source "
                   "to fetch them into ([cache:boot] source=jag)\n");
        return;
    }
    asks = PlatformXIO_Dat1JagMapExpect(
        app->frame_runner.px, p->map_square_count, p->map_squares, p->map_crcs, kind, map_x,
        map_z, PROTO_OUT_MAP_FILES_MAX);
    if( torirs_env_net_debug() )
        TORIRS_LOG("rebuild: %d squares, %d map files to fetch\n", p->map_square_count, asks);
    APP_NET_SEND(
        app,
        net_out_rebuild_getmaps(
            app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf), asks, kind, map_x,
            map_z));
#endif
}

/* A REPLAY_WORLD control frame (net/torirs_control.h): the keyframe it names,
 * taken from the replay world mailbox and applied. The frame carries the
 * keyframe's tick and mailbox serial and the mailbox holds that one delivery,
 * or the stream and the transport have parted: stop there. */
static struct ToriRS_Task*
replay_world_task(
    struct App* app,
    struct TorirsControlFrame const* frame)
{
    struct TorirsControlReplayWorld w;
    struct ReplayWorldDelivery* d;
    int decoded;

    App_ReplayControlExpected(app, frame);
    decoded = torirs_control_replay_world_decode(frame, &w);
    d = decoded ? ReplayWorld_Take(w.serial) : NULL;
    /* An assertion, written out: the shipping lane compiles assert() away,
     * and a keyframe applied in the wrong place is a world that looks right
     * and is not. */
    if( !d || d->tick != w.tick )
    {
        TORIRS_ERR("replay: a REPLAY_WORLD frame (%d bytes, tick %d, serial %u) is not the keyframe in the "
                   "mailbox (%s)\n",
                   frame->length, decoded ? w.tick : -1, decoded ? (unsigned)w.serial : 0u,
                   !decoded ? "the payload does not decode" : !d ? "another serial, or none" : "another tick");
        abort();
    }
    return CreateTask_ReplayWorldApply(app, d);
}

/*
 * REBUILD_WORLDENTITY: the map of a boat's deck, into the ACTIVE view's own world, by
 * the zone templates a REBUILD_REGION takes -- the deob loads it "exactly like a
 * main-world rebuild" (docs/archive/2026-08/SAILING.md section 5). The view is the
 * SET_ACTIVE_WORLD cursor (deob field5861; V3+ carries no view id on the wire). No
 * MAP_BUILD_COMPLETE: the server gates that ack on the ROOT map alone.
 *
 * What is wrong with one is the wire's, so it is guarded: the packet is dropped, and
 * said, at the frame it came in.
 */
static void
rebuild_deck(struct Task_GameProtoExec* self)
{
    struct App* const app = self->app;
    struct PktRebuildWev const* const p = &self->packet._rebuild_wev;
    int const view_id = WorldviewRegistry_Active(&app->worldviews);
    int32_t zones[PKT_MAP_REBUILD_ZONES];
    struct Worldview* view;

    /* The root has no deck, and a cursor whose view died between the SET_ACTIVE_WORLD
     * and now (a same-tick despawn) is a stale address. */
    if( view_id == WORLDVIEW_ROOT || !WorldviewRegistry_IsLive(&app->worldviews, view_id) )
    {
        TORIRS_ERR(
            "gameproto: REBUILD_WORLDENTITY with cursor on %s view %d -- dropped\n",
            view_id == WORLDVIEW_ROOT ? "the root" : "a dead",
            view_id);
        return;
    }
    view = WorldviewRegistry_Get(&app->worldviews, view_id);
    /* The grid can only be read with the size the view was spawned with. */
    if( !PktRebuildWev_DecodeZones(p, view->size_x_tiles / 8, view->size_z_tiles / 8, zones) )
    {
        TORIRS_ERR(
            "gameproto: REBUILD_WORLDENTITY grid does not match view %d's size -- dropped\n",
            view_id);
        return;
    }
    /* The wire base is the deck's south-west corner in absolute root tiles (deob
     * field1405/field1395). The grid addresses whole zones: another base would shear every
     * deck coordinate off by the remainder. */
    if( p->base_x % 8 != 0 || p->base_z % 8 != 0 )
    {
        TORIRS_ERR(
            "gameproto: REBUILD_WORLDENTITY base %d,%d not zone-aligned -- dropped\n",
            p->base_x,
            p->base_z);
        return;
    }
    rebuild_instance_compute_chunks(self, zones);
    App_WorldDeckStart(
        app, view_id, p->base_x, p->base_z, self->chunks, self->chunk_count, zones);
}

static enum ToriRS_TaskStep
Task_GameProtoExec_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_GameProtoExec* self = (struct Task_GameProtoExec*)base;
    struct App* app = self->app;
    (void)pass;

    PT_BEGIN(&self->pt);

    /* The driver's half-applied-tick latch (App_DriveRing.batch_open): open
     * from a tick's first packet to its fence. */
    if( app->drive_events && self->packet.packet_type != PKT_NAME_SERVER_TICK_END &&
        !app->drive_events->batch_open )
    {
        app->drive_events->batch_open = 1;
        app->drive_events->batch_open_cycle =
            (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial);
    }

    /* Entity command streams decode + apply inside their own awaited tasks,
     * which wait only for the npc configs the stream names. Bodies, sequences
     * and spot animations are not awaited: each is a continuation
     * (app/app_tasks_entities.c). Everything else applies
     * synchronously; handlers that mutate interfaces enqueue slot-mount
     * tasks BEHIND this one on the same serial queue, so ordering with later
     * packets holds. */
    if( self->packet.packet_type == PKT_NAME_REBUILD_NORMAL ||
        self->packet.packet_type == PKT_NAME_REBUILD_REGION )
    {
        /* Client-TS / deob method3310: same-zone early-out when a world is
         * already active. No ack on skip (Client.ts:2289 acks from mapBuild).
         * REBUILD_REGION forces past it — see App_WorldRebuildBegin.
         *
         * So does the first rebuild of a re-established session, and for a
         * reason the early-out cannot see: a reconnect usually lands on the
         * same zone it left, which makes this look like a redundant rebuild
         * when it is the opposite. Skipping it sends no MAP_BUILD_COMPLETE,
         * and at this revision the server holds the entire login burst behind
         * that acknowledgement — so the session re-establishes, receives one
         * REBUILD_NORMAL, and then silence. */
        self->zone_x = self->packet._map_rebuild.zonex;
        self->zone_z = self->packet._map_rebuild.zonez;
        /* Of the ROOT scene, whatever worldArea the packet carries. The deob's static
         * rebuild (Statics.method12016) reads the leading worldArea short and discards
         * it, then rebuilds client.field930 -- the top-level view's scene
         * (client.method1711 asserts isTopLevel). Jagex does send a non-zero worldArea
         * there: 10 under Taverley (RSProx index 4377, tick 258, the Witch's House
         * basement). A boat's rebuild is REBUILD_WORLDENTITY, the branch below. */
        {
            int const forced = RS_RebuildRegion_TakeForced(&app->rebuild_region);
            int force = self->packet.packet_type == PKT_NAME_REBUILD_REGION || forced;

            /* One rebuild at a time. A REBUILD that arrives while a
             * background job is still pending -- possible once the pump
             * executes the packets behind a REBUILD -- cancels it and starts
             * again: the cancelled job never swaps, so it never sends
             * MAP_BUILD_COMPLETE; only the rebuild that swaps does. One
             * naming the pending job's own zone, unforced, is the same-zone
             * early-out below (App_WorldRebuildBegin): the job goes on. What
             * the window placed is in the drawn scene's frame, which the
             * cancel does not move, and what it parked or held is kept by
             * absolute tile, so it carries into the new job as it is. */
            if( App_WorldJobPending(app) &&
                (force || !RS_RebuildRegion_IsCentre(&app->rebuild_region, self->zone_x, self->zone_z)) )
                App_WorldJobSupersede(app);
            if( !App_WorldRebuildBegin(app, self->zone_x, self->zone_z, force) )
                PT_EXIT(&self->pt);
        }

        if( self->packet._map_rebuild.zones )
            rebuild_instance_compute_chunks(self, self->packet._map_rebuild.zones);
        else
            rebuild_compute_chunks(self);
        if( self->packet._map_rebuild.region_count > 0 )
            rebuild_put_keys(self);
        if( self->packet._map_rebuild.map_square_count > 0 )
            rebuild_expect_maps(self);
        /* The packets behind this one run on, onto the old scene until the new one's
         * region is the world (app_world_job.c). */
        {
            struct WorldAsk ask = { .view = WORLDVIEW_ROOT };

            WorldAsk_Centre(
                &ask,
                self->zone_x,
                self->zone_z,
                app->revconfig_profile.memory.working_map,
                self->chunks,
                self->chunk_count,
                self->packet._map_rebuild.zones);
            App_WorldJobStart(app, &ask);
        }
        /* osrs1's rebuild places the local player itself, in the tiles of the scene that
         * comes: as a teleport does, through the scene frame. With no scene yet there is
         * nowhere to stand until there is. */
        if( !self->packet._map_rebuild.local_valid )
            PT_EXIT(&self->pt);
        while( App_WorldFirstWaits(app) )
            TASK_AWAIT_TRIGGER(
                &self->task,
                &self->pt,
                TORIRS_TASK_WAIT_TRIGGER,
                App_ViewBuiltTrigger(app, WORLDVIEW_ROOT));
        if( self->epoch == app->esync.epoch )
            RS_EntityInfo_PlaceLocal(
                app,
                self->packet._map_rebuild.local_x,
                self->packet._map_rebuild.local_z,
                self->packet._map_rebuild.local_level);
    }
    else if( self->packet.packet_type == PKT_NAME_REBUILD_WORLDENTITY )
    {
        rebuild_deck(self);
        RedrawRequest_Raise(&app->redraw_request);
    }
    else if( self->packet.packet_type == PKT_NAME_PLAYER_INFO && WorldLoadState_Active(&app->world_load) )
    {
        PT_TASK_AWAITSELF_IF(CreateTask_ExecPlayerInfo(
            app, self->packet._player_info.data, self->packet._player_info.length));
        /*
         * The plugin server tick on a lane without an end-of-tick packet.
         *
         * OldSchool sends SERVER_TICK_END and the executor raises the plugin
         * tick at that fence. The 2004 lanes send no such packet, so plugins
         * there never saw a server tick at all -- measured: the Lua probe's
         * on_server_tick logged nothing on rs289lc while OSRS239 logged its
         * cycle. On those lanes PLAYER_INFO arrives exactly once per server
         * tick and IS the boundary, so the tick is raised after its world
         * mutation has landed. Gated on the revision's packet table, not the
         * revision name, so a lane that does carry the fence never fires twice.
         */
        if( app->net && app->net->rev &&
            app->net->rev->packetin_wire(PKT_NAME_SERVER_TICK_END) < 0 )
        {
            /* DRIVE_STAMP: server_tick -- a=world cycle. THE deadline clock:
             * every await counts its deadline in these. Lanes without a tick
             * fence packet raise it here instead. Unconditional -- the ring
             * is present in every build; only the plugin-host dispatch below
             * stays gated on app->plugins, the same shape as the spawn/despawn/
             * retype stamps in app_world_spawn.c. */
            RS_ServerTick_EndUnfenced(&app->server_tick);
            if( app->drive_events )
                app->drive_events->batch_open = 0;
            APP_DRIVE_EVENT(
                app, RS_EVENT_SERVER_TICK, app->world ? app->world->cycle : 0, 0, 0, 0);
            if( app->plugins )
                PluginHost_ServerTick(app->plugins, app->world ? app->world->cycle : 0);
        }
    }
    else if( (self->packet.packet_type == PKT_NAME_NPC_INFO ||
              self->packet.packet_type == PKT_NAME_NPC_INFO_LARGE) &&
             WorldLoadState_Active(&app->world_load) )
    {
        PT_TASK_AWAITSELF_IF(CreateTask_ExecNpcInfo(
            app, self->packet._npc_info.data, self->packet._npc_info.length,
            self->packet._npc_info.large));
    }
    else if( self->packet._control && self->packet._control->type == TORIRS_CONTROL_REPLAY_WORLD )
    {
        /* A replay seek's world keyframe: the scene (a rebuild through this
         * same task's REBUILD arm, awaited), zones, the player table and the
         * entities -- awaited, so the pre-roll's packets queued behind it
         * apply to the world it leaves. replay/replay_world_apply.c. */
        PT_TASK_AWAITSELF_IF(replay_world_task(app, self->packet._control));
    }
    else
    {
        struct RS_ServerState state;

        App_ServerStateBind(app, &state);
        App_GameProto_Exec(app, &state, &self->packet);
        RedrawRequest_Raise(&app->redraw_request);
    }

    PT_END(&self->pt);
}

/*
 * THE PACKET EXECUTOR'S TASK POOL. See GameProtoExec_TaskPoolFree in the
 * header. There is one client app in a process and its packets are applied
 * on one thread, so this is the executor's own state, like its vtable.
 *
 * Under AddressSanitizer nothing is kept, so a task used after it ended is
 * still reported.
 */
#if defined(__SANITIZE_ADDRESS__)
#define GAMEPROTO_EXEC_POOL_ON 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GAMEPROTO_EXEC_POOL_ON 0
#endif
#endif
#ifndef GAMEPROTO_EXEC_POOL_ON
#define GAMEPROTO_EXEC_POOL_ON 1
#endif
#define GAMEPROTO_EXEC_POOL_KEEP 128u

static struct
{
    /* Finished tasks, linked through their first pointer-sized bytes. */
    void* head;
    uint32_t count;
    uint32_t closed;
} s_exec_task_pool;

static struct Task_GameProtoExec*
exec_task_new(void)
{
    struct Task_GameProtoExec* task = s_exec_task_pool.head;
    if( task )
    {
        memcpy(&s_exec_task_pool.head, task, sizeof(void*));
        s_exec_task_pool.count--;
        memset(task, 0, sizeof(*task));
        return task;
    }
    task = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*task));
    assert(task);
    return task;
}

static void
exec_task_release(struct Task_GameProtoExec* task)
{
    if( !GAMEPROTO_EXEC_POOL_ON || s_exec_task_pool.closed ||
        s_exec_task_pool.count >= GAMEPROTO_EXEC_POOL_KEEP )
    {
        ToriMem_Free(ToriMem_Session(), task);
        return;
    }
    memcpy(task, &s_exec_task_pool.head, sizeof(void*));
    s_exec_task_pool.head = task;
    s_exec_task_pool.count++;
}

void
GameProtoExec_TaskPoolFree(void)
{
    while( s_exec_task_pool.head )
    {
        void* const task = s_exec_task_pool.head;
        memcpy(&s_exec_task_pool.head, task, sizeof(void*));
        ToriMem_Free(ToriMem_Session(), task);
    }
    s_exec_task_pool.count = 0;
    s_exec_task_pool.closed = 1;
}

static void
Task_GameProtoExec_Free(struct ToriRS_Task* base)
{
    struct Task_GameProtoExec* self = (struct Task_GameProtoExec*)base;
    gameproto_free(&self->packet);
    exec_task_release(self);
}

static struct ToriRS_TaskVTable Task_GameProtoExec_VTable = {
    .step = Task_GameProtoExec_Step,
    .free = Task_GameProtoExec_Free,
};

struct ToriRS_Task*
CreateTask_GameProtoExec(
    struct App* app,
    struct RevPacket* packet)
{
    struct Task_GameProtoExec* task;

    assert(app && packet);
    task = exec_task_new();
    task->task.vtable = &Task_GameProtoExec_VTable;
    strncpy(task->task.name, "GameProtoExec", sizeof(task->task.name) - 1);
    task->app = app;
    task->packet = *packet; /* ownership of heap fields moves here */
    task->epoch = app->esync.epoch;
    PT_INIT(&task->pt);
    return &task->task;
}
