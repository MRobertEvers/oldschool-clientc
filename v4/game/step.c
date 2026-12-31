/* One frame of the game: before the picture (GameCore_Step), and after it (GameCore_EndFrame). */
#include "cmd/cmdbus.h"
#include "game/background_part.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/paint_part.h"
#include "game/plugin_part.h"
#include "game/settings_part.h"
#include "game/sound_part.h"
#include "game/world_part.h"
#include "interface/interface.h"
#include "ledger/ledger_kinds.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <math.h>
#include <string.h>

#define STEP_MS 20
/* v3's. After a longer pause the rest is left out: the game does not race to catch up. */
#define STEPS_MOST 5
/* From so many steps in one frame on, Session's backstop would let go of a server tick that has
 * only begun to arrive (session/session.h). */
#define STEPS_NEVER 30
_Static_assert(
    STEPS_MOST < STEPS_NEVER,
    "a frame has fewer steps than Session's backstop");
/* v3's: of a frame, what Tasks may have before the picture. */
#define SOON_PART 8

/* A frame-locked run reads no clock. */
static uint64_t
now_us(struct GameCore const* core)
{
    return core->config.frame_locked ? 0 : core->host->now_us(core->host->user);
}

static int
steps_due(
    struct GameCore* core,
    uint64_t at_us)
{
    int const due = core->config.frame_locked && !core->config.steps_by_clock
                        ? FrameClockStep_PayLocked(&core->clock, 1, STEP_MS)
                        : FrameClockStep_Pay(&core->clock, at_us / 1000u, STEP_MS, STEPS_MOST);

    assert(due <= STEPS_MOST);
    return due;
}

/* Loads that end make room for the next, in the same slice: there are only so many at once. */
static void
run_tasks(
    struct GameCore* core,
    uint64_t until_us,
    bool last)
{
    GameCore_StartLoads(core);
    core->tally.turns += (uint32_t)GameCoreScheduler_RunSlice(core->scheduler, until_us, last);
    while( now_us(core) < until_us + core->config.frame_locked && GameCore_StartLoads(core) > 0 )
        core->tally.turns += (uint32_t)GameCoreScheduler_RunSlice(core->scheduler, until_us, false);
}

static void
run_short_slice(struct GameCore* core)
{
    uint64_t const from = now_us(core);

    run_tasks(core, from + GameCore_FrameDurationUs(core) / SOON_PART, false);
    core->slice_us = now_us(core) - from;
}

/* What the server sent, and nothing else: no hand has moved since GameCore_Step. */
static void
handle_network_commands(struct GameCore* core)
{
    struct ToriRS_CmdHeader header;
    _Alignas(8) uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    while( CmdBus_Pop(core->bus, &header, payload) )
    {
        assert(
            header.type == TORIRS_CMD_NET_CONNECT || header.type == TORIRS_CMD_NET_RECV ||
            header.type == TORIRS_CMD_NET_STATUS);
        Session_HandleNetCommand(core->session, (int)header.type, payload, header.length);
    }
}

/* First in GameCore_Step, or all that the server sends would be a frame late. */
static void
handle_commands(struct GameCore* core)
{
    struct ToriRS_CmdHeader header;
    _Alignas(8) uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    Device_Begin(&core->device, core->steps * STEP_MS);
    while( CmdBus_Pop(core->bus, &header, payload) )
        if( header.type == TORIRS_CMD_WINDOW_RESIZE )
        {
            struct ToriRS_CmdWindowResize size;

            assert(header.length >= sizeof(size));
            memcpy(&size, payload, sizeof(size));
            GameCore_SetWindow(core, size.width, size.height);
        }
        else if( Device_HandleCommand(&core->device, &header, payload) )
            continue;
        else if(
            header.type == TORIRS_CMD_NET_CONNECT || header.type == TORIRS_CMD_NET_RECV ||
            header.type == TORIRS_CMD_NET_STATUS )
            Session_HandleNetCommand(core->session, (int)header.type, payload, header.length);
        else
            (void)GameCore_HandlePhoneCommand(core, (int)header.type, payload, header.length);
    Device_End(&core->device);
    GameCore_Pick(core);
}

/* The server's part of a step. Whole ticks: what is taken here is all done before the picture. */
static void
queue_packets(struct GameCore* core)
{
    struct RevPacket packet;

    Session_StepCycles(core->session, core->steps);
    GameCore_SessionEvents(core);
    while( Session_NextPacket(core->session, &packet) )
        Strand_Post(core->main, CreateTask_Packet(core, &packet));
}

static void
begin_step(struct GameCore* core)
{
    core->steps++;
    GameCore_PluginsStep(core); /* before the packets, as in v3 */
    queue_packets(core);
    core->step_part = STEP_PACKETS;
}

/* False: it is a login's, and goes on in the next frame. */
static bool
finish_step(struct GameCore* core)
{
    uint64_t const until_us =
        core->logging_in ? now_us(core) + GameCore_FrameDurationUs(core) / 2 : UINT64_MAX;

    if( core->step_part == STEP_PACKETS )
    {
        if( !Strand_RunUntil(core->main, until_us) )
            return false;
        GameCore_StepScripts(core); /* the timers, and who listens to what the packets changed */
        core->step_part = STEP_SCRIPTS;
    }
    if( !Strand_RunUntil(core->main, until_us) )
        return false;
    GameCore_StepInterface(core);
    GameCore_StepWorld(core);
    GameCore_StepSound(core);
    core->camera.keys.left |= core->config.turns_camera;
    if( core->config.zoom > 0 )
        core->camera.zoom = core->config.zoom;
    GameCore_StepCamera(core);
    GameCore_StepInput(core);
    GameCore_StepSettings(core);
    core->step_part = STEP_ENDED;
    if( core->logging_in && Interface_TopGroup(core->interface) >= 0 )
    {
        core->logging_in = false;
        GameCore_ShowTextScreen(core, "");
    }
    return true;
}

/* Those that are due by then. */
static void
run_steps(
    struct GameCore* core,
    uint64_t at_us)
{
    if( core->step_part != STEP_ENDED && !finish_step(core) )
        return;
    for( int due = steps_due(core, at_us); due > 0; due-- )
    {
        begin_step(core);
        if( !finish_step(core) )
            return;
    }
}

/* What came onto it between two steps. In the middle of one it is behind the packets. */
static void
run_main_strand(struct GameCore* core)
{
    if( core->step_part == STEP_ENDED )
        Strand_Run(core->main);
}

uint64_t
GameCore_NextStepUs(struct GameCore const* core)
{
    double const left_ms = STEP_MS - core->clock.accum_ms;

    assert(core);
    /* A picture for each step: then it is done with that. */
    if( core->config.frame_locked || core->clock.last_ms == 0 || core->frame_us <= STEP_MS * 1000 ||
        core->step_part != STEP_ENDED )
        return UINT64_MAX;
    /* The steps count whole milliseconds. */
    return (core->clock.last_ms + (uint64_t)ceil(left_ms)) * 1000u;
}

/* A step during a long frame that ended after the next picture was due. */
static void
count_late_step(
    struct GameCore* core,
    uint64_t from_us,
    uint64_t end_us)
{
    uint64_t const due_us = core->began_us + core->frame_us;

    if( from_us > due_us || end_us <= due_us )
        return;
    core->tally.late++;
    if( end_us - core->began_us > core->tally.longest_us )
        core->tally.longest_us = end_us - core->began_us;
    if( ToriTelemetry_Level(TORI_TELEM_SRC_PACER) > 0 )
        TORI_TELEM_LINE(
            PACER,
            "late: after frame %u, %.1f ms: steps during long frames %.1f\n",
            core->tally.frames,
            (double)(end_us - core->began_us) / 1000.0,
            (double)(end_us - from_us) / 1000.0);
}

void
GameCore_StepLongFrame(
    struct GameCore* core,
    uint64_t at_us)
{
    uint64_t const from = now_us(core);

    assert(core);
    assert(!core->config.frame_locked);
    GameCoreScheduler_TakeResults(core->scheduler);
    handle_network_commands(core);
    run_main_strand(core);
    run_steps(core, at_us);
    count_late_step(core, from, now_us(core));
    core->long_frame_steps_us += now_us(core) - from;
    core->tally.long_frame_steps++;
}

void
GameCore_Step(
    struct GameCore* core,
    uint64_t began_us,
    uint64_t next_frame_us)
{
    assert(core);
    assert(next_frame_us > began_us);
    ToriMem_FrameEnd();
    core->began_us = began_us;
    core->frame_us = next_frame_us - began_us;
    core->turn_us = now_us(core);

    GameCore_CheckWorkerSetting(core);
    GameCoreScheduler_BeginFrame(core->scheduler);
    handle_commands(core);
    GameCore_PluginsFrame(core);
    /* The main strand is emptied, however long it takes: here of what Tasks have posted since the
     * last picture, such as "put the new map in". */
    run_main_strand(core);
    run_steps(core, began_us);
    GameCore_PluginWindowFrame(core);
    GameCore_Input(core);
    GameCore_FitCanvas(core);
    GameCore_KeepFieldInSight(core);
    GameCore_PluginsLayout(core);
    GameCore_ListInterface(
        core);             /* so that what it shows for the first time can be filled in time */
    run_short_slice(core); /* Tasks, for a limited time */
    /* What those Tasks have posted just now, so that it is in this picture and not in the next. */
    run_main_strand(core);
    if( core->starting )
        GameCore_ShowStartup(core);
    GameCore_PlaceScriptLayers(core);
    GameCore_ListInterface(core);
    GameCore_RemoveReplacedLocs(core);
    GameCore_Paint(core);
    core->draw_us = now_us(core);
}

static void
update_frame_tier(
    struct GameCore* core,
    uint64_t own_us)
{
    int const was = core->tier.tier;
    int const now = FrameTier_Next(
        &core->tier,
        &core->tier_settings,
        (uint32_t)own_us,
        GameCoreScheduler_FirstTurnsUs(core->scheduler),
        GameCoreScheduler_HadWork(core->scheduler));

    if( now == was )
        return;
    core->tally.tier_changes++;
    if( ToriTelemetry_Level(TORI_TELEM_SRC_PACER) > 0 )
        TORI_TELEM_LINE(
            PACER,
            "tier: frame %u, %d to %d fps\n",
            core->tally.frames,
            core->tier_settings.fps[was],
            core->tier_settings.fps[now]);
}

/* A frame that is over too late: what it was made of. */
static void
log_late_frame(
    struct GameCore const* core,
    uint64_t drawn_us,
    uint64_t end_us)
{
    struct SchedulerTurn const longest = GameCoreScheduler_LongestTurn(core->scheduler);

    TORI_TELEM_LINE(
        PACER,
        "late: frame %u, %.1f ms: before the step %.1f, step %.1f with %.1f of Tasks, draw %.1f, "
        "Tasks %.1f; "
        "the longest turn %.2f ms, %s, %s %u\n",
        core->tally.frames,
        (double)(end_us - core->began_us) / 1000.0,
        (double)(core->turn_us - core->began_us) / 1000.0,
        (double)(core->draw_us - core->turn_us) / 1000.0,
        (double)core->slice_us / 1000.0,
        (double)(drawn_us - core->draw_us) / 1000.0,
        (double)(end_us - drawn_us) / 1000.0,
        (double)longest.us / 1000.0,
        longest.name,
        LedgerKindId_Name(longest.kind),
        longest.amount);
}

bool
GameCore_RunUntilDeadline(
    struct GameCore* core,
    uint64_t deadline_us)
{
    assert(core);
    if( core->config.frame_locked )
        return false;
    GameCoreScheduler_TakeResults(core->scheduler);
    run_tasks(core, deadline_us, false);
    return GameCoreScheduler_HasOutsideWork(core->scheduler);
}

void
GameCore_EndFrame(
    struct GameCore* core,
    uint64_t next_frame_us)
{
    uint64_t drawn_us;
    uint64_t end_us;

    assert(core);
    drawn_us = now_us(core);
    core->work_us = drawn_us - core->turn_us - core->slice_us + core->long_frame_steps_us;
    core->long_frame_steps_us = 0;
    run_tasks(
        core,
        GameCore_NextStepUs(core) < next_frame_us ? GameCore_NextStepUs(core) : next_frame_us,
        true);
    core->tally.frames++;
    GameCore_CloseScanMeter(core);
    if( core->config.frame_locked )
        return;
    end_us = now_us(core);
    if( end_us > next_frame_us && ToriTelemetry_Level(TORI_TELEM_SRC_PACER) > 0 )
        log_late_frame(core, drawn_us, end_us);
    core->tally.late += end_us > next_frame_us;
    if( end_us - core->began_us > core->tally.longest_us )
        core->tally.longest_us = end_us - core->began_us;
    update_frame_tier(core, core->work_us);
}
