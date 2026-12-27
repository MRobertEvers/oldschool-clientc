/*
 * The CS2 visual transaction: clientscript dispatch and the settle to a fixed
 * point. What the scripts ask of the server is app_cs2_outbox.c.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "telemetry/telemetry.h"

/* Private to this unit, declared up front so definition order is free. */
static void
app_dispatch_clientscript(
    struct App* app,
    struct PktRunClientScript const* request);

/** Hand one held payload to the CS2 dispatch, as a task posted on the main
 *  queue. */
static void
app_dispatch_clientscript(
    struct App* app,
    struct PktRunClientScript const* request)
{
    char const* strp[PKT_RUNCLIENTSCRIPT_ARG_MAX];

    /*
     * The packet indexes strings by ARGUMENT, the CS2 dispatch wants them
     * COMPACTED — see `pkt_runclientscript_compact_strings` for which is which
     * and for what handing over the sparse array did.
     */
    int str_count = pkt_runclientscript_compact_strings(request, strp, PKT_RUNCLIENTSCRIPT_ARG_MAX);

    /* Counted until it ends (App_DriveRing.cs2_pending): the quest driver
     * reads a tick only once the scripts the tick sent have run, as a
     * scriptrun bot -- whose scripts run inline on the packet -- does. Under
     * plugins=none there is no driver and no ring, so nothing to count in. */
    if( app->drive_events )
        app->drive_events->cs2_pending_cycle = (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial);
    RS_CS2_RunScriptLong(
        &app->host,
        app->drive_events ? &app->drive_events->cs2_pending : NULL,
        request->script_id,
        request->intv,
        request->argc,
        request->str_mask,
        strp,
        str_count,
        request->long_mask,
        request->longv);
}

void
App_FlushPendingClientScripts(struct App* app)
{
    int count;

    assert(app);
    /*
     * A SNAPSHOT of the count, popped from the front.
     *
     * Dispatching a held script can push another -- CC_TRIGGEROP's queue drain
     * reaches this path -- so this loop is re-entrant, and a script pushed
     * inside it must wait for the next flush rather than be run by this one.
     * The snapshot is what says so; the ring is what makes it true without a
     * 900 KB copy.
     */
    count = RS_ClientScriptQueue_Count(&app->pending_clientscripts);
    for( int i = 0; i < count; i++ )
    {
        struct PktRunClientScript request;

        if( !RS_ClientScriptQueue_Pop(&app->pending_clientscripts, &request) )
            break;
        app_dispatch_clientscript(app, &request);
    }
}

void
App_RunClientScript(
    struct App* app,
    struct PktRunClientScript const* request)
{
    assert(app);
    assert(request);
    if( torirs_env_net_debug() )
        TORIRS_LOG(
            "runclientscript: script=%d argc=%d str_mask=0x%x long_mask=0x%x (held for tick "
            "fence)\n",
            request->script_id,
            request->argc,
            (unsigned)request->str_mask,
            (unsigned)request->long_mask);

    RS_ClientScriptQueue_Hold(
        &app->pending_clientscripts,
        request,
        (uint32_t)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
}

/* What the scripts that have run leave to do: what they asked of the server
 * and the window, the resizes they asked for, and the listeners of what they
 * changed. A frame is not settled until these are done too. Says whether a
 * script or a widget may have more to do. */
int
app_cs2_enqueue_followups(struct App* app)
{
    int more = app_cs2_deliver_outbox(app);

    more |= RS_CS2_RaiseResizes(&app->host) > 0;
    if( RS_CS2_TransmitsPending(&app->host) )
    {
        RS_CS2_PumpTransmits(&app->host);
        more = 1;
    }
    return more;
}

/* Run one CS2 visual transaction to a fixed point: drain the main queue
 * (App_DrainMain), pump the transmits, resolve the layout, post the
 * follow-ups, and again until a round posts nothing. Cooperative yields are
 * never frame boundaries: the drain crosses as many as needed. Anything but
 * IDLE -- the main queue's head waits on a read, or on parallel work that
 * cannot move now -- leaves the settle owed (frame_settle_pending) and the
 * main queue's latch set; App_RunOnce retains the previous emit list/frame
 * and resumes settlement on a later host turn.
 *
 * The scripts are tasks on the MAIN queue, and this is the packet side of
 * the frame contract (app.h): it withholds the frame until they settle. A
 * script posted behind a packet runs after that packet, so the settle also
 * finishes whatever was posted ahead of its scripts; it pops no packet (the
 * pump's rules for that stay in app_net.c). The parallel queue is stepped
 * only while the main queue's head is parked on it (the drain);
 * App_PumpAsync drains the rest after it. It never steps the background
 * queue (App_QueueSiteEnter).
 * `app->packet_runner.progressed` says whether any round ran anything. */
static enum TaskRunnerStat
app_settle_cs2_frame_body(
    struct App* app,
    int* moved);

enum TaskRunnerStat
app_settle_cs2_frame(struct App* app)
{
    enum TaskRunnerStat stat;
    int moved = 0;
    char const* site;

    /* While the client boots -- a root remount (IF_OPENTOP) started by the
     * packet pump inside this very frame included -- the main queue is the
     * boot's: App_PumpAsync drains it (app_pump_boot_main) at the top of the
     * next frame and the packet pump holds behind it (its latch withholds
     * this frame). The settle does not step it from here; it stays owed
     * (frame_settle_pending) and runs, follow-ups and all, once the boot is
     * over. The scripts posted meanwhile wait behind the boot like anything
     * else on the main queue. */
    if( RS_ClientPhase_Booting(&app->phase) )
    {
        app->packet_runner.progressed = 0;
        return TASK_RUNNER_IDLE;
    }
    site = App_QueueSiteEnter("the script settle");
    stat = app_settle_cs2_frame_body(app, &moved);
    App_QueueSiteLeave(site);
    app->packet_runner.progressed = moved;
    return stat;
}

/*
 * The most rounds one settle may take. A round is a drain, a layout and the
 * follow-ups it posts; a script that posts itself again through a resize or a
 * transmit never lets the loop end, and the client hangs with nothing on
 * screen to say why. APP_SETTLE_ROUNDS_WARN is far past anything seen.
 */
#define APP_SETTLE_ROUNDS_WARN 64
#define APP_SETTLE_ROUNDS_MAX 256

/* The round's number and the first scripts it raised: a loop shows as the same
 * ones over and over. */
static void
app_settle_round_report(
    struct App const* app,
    int round)
{
    TORIRS_ERR("cs2 settle: round %d has raised more scripts:", round);
    for( int i = 0; i < RS_CS2_RaisedCount(&app->host) && i < 4; i++ )
        TORIRS_ERR(" %s:%d", RS_CS2_RaisedName(&app->host, i), RS_CS2_RaisedScript(&app->host, i));
    TORIRS_ERR("\n");
}

static enum TaskRunnerStat
app_settle_cs2_frame_body(
    struct App* app,
    int* moved)
{
    for( int round = 1;; round++ )
    {
        enum TaskRunnerStat stat = App_DrainMain(app);

        *moved |= app->packet_runner.progressed;
        if( stat != TASK_RUNNER_IDLE )
            return stat;
        /* Resize listeners and transmit painters must observe the geometry
         * produced by the script which queued them, not the last committed
         * frame's bounds. */
        UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        if( !app_cs2_enqueue_followups(app) )
        {
            app->packet_runner.frame_settle_pending = 0;
            return TASK_RUNNER_IDLE;
        }
        if( round >= APP_SETTLE_ROUNDS_WARN )
            app_settle_round_report(app, round);
        if( round >= APP_SETTLE_ROUNDS_MAX )
        {
            TORIRS_ERR("cs2 settle: %d rounds and still raising: the scripts above raise each other\n", round);
            abort();
        }
    }
}
