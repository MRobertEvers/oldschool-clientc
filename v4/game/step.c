/* One frame of the game: before the picture (GameCore_Step), and after it (GameCore_EndFrame). */
#include "cmd/cmdbus.h"
#include "game/background_part.h"
#include "game/core.h"
#include "game/frame_lines.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/paint_part.h"
#include "game/plugin_part.h"
#include "game/settings_part.h"
#include "game/sound_part.h"
#include "game/world_part.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"

#include <assert.h>
#include <string.h>

/* From so many steps in one frame on, Session's backstop would let go of a server tick that has
 * only begun to arrive (session/session.h). */
#define STEPS_NEVER 30
_Static_assert(
    TIMING_STEPS_MOST < STEPS_NEVER,
    "a frame has fewer steps than Session's backstop");

/* A frame-locked run reads no clock. */
static uint64_t
now_us(struct GameCore const* core)
{
    return core->config.frame_locked ? 0 : core->host->now_us(core->host->user);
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

/* Before the picture. */
static void
run_short_slice(struct GameCore* core)
{
    uint64_t const from = now_us(core);

    run_tasks(
        core,
        FrameTiming_BeginShortSlice(&core->timing, from, GameCore_FrameDurationUs(core)),
        false);
    FrameTiming_EndShortSlice(&core->timing, now_us(core));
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
        GameCore_HandleNetCommand(core, (int)header.type, payload, header.length);
    }
}

/* First in GameCore_Step, or all that the server sends would be a frame late. */
static void
handle_commands(struct GameCore* core)
{
    struct ToriRS_CmdHeader header;
    _Alignas(8) uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    Device_Begin(&core->device, core->steps * TIMING_STEP_MS);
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
            GameCore_HandleNetCommand(core, (int)header.type, payload, header.length);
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
        core->logging_in ? FrameTiming_LongStepEndUs(now_us(core), GameCore_FrameDurationUs(core))
                         : UINT64_MAX;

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
    for( int due = FrameTiming_TakeDueSteps(&core->timing, at_us); due > 0; due-- )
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
    assert(core);
    /* The rest of one that takes many frames is done with the next picture. */
    return core->step_part == STEP_ENDED ? FrameTiming_NextStepUs(&core->timing) : UINT64_MAX;
}

void
GameCore_StepLongFrame(
    struct GameCore* core,
    uint64_t at_us)
{
    uint64_t from;
    uint64_t end;

    assert(core);
    assert(!core->config.frame_locked);
    from = now_us(core);
    GameCoreScheduler_TakeResults(core->scheduler);
    handle_network_commands(core);
    run_main_strand(core);
    run_steps(core, at_us);
    end = now_us(core);
    if( FrameTiming_CountLateStep(&core->timing, from, end) )
        GameCore_LogLateStep(core, from, end);
    FrameTiming_AddLongFrameStep(&core->timing, now_us(core) - from);
}

void
GameCore_Step(
    struct GameCore* core,
    uint64_t began_us,
    uint64_t next_frame_us)
{
    assert(core);
    ToriMem_FrameEnd();
    FrameTiming_BeginFrame(&core->timing, began_us, next_frame_us, now_us(core));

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
    FrameTiming_BeginDrawing(&core->timing, now_us(core));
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

static void
choose_frame_tier(struct GameCore* core)
{
    int const was_fps = FrameTiming_ChooseTier(
        &core->timing,
        GameCoreScheduler_FirstTurnsUs(core->scheduler),
        GameCoreScheduler_HadWork(core->scheduler));

    if( was_fps > 0 )
        GameCore_LogTierChange(core, was_fps);
}

void
GameCore_EndFrame(
    struct GameCore* core,
    uint64_t next_frame_us)
{
    uint64_t next_step_us;
    struct FrameParts parts;

    assert(core);
    FrameTiming_EndDrawing(&core->timing, now_us(core));
    next_step_us = GameCore_NextStepUs(core);
    run_tasks(core, next_step_us < next_frame_us ? next_step_us : next_frame_us, true);
    GameCore_CloseScanMeter(core);
    if( FrameTiming_EndFrame(&core->timing, now_us(core), next_frame_us, &parts) )
        GameCore_LogLateFrame(core, &parts);
    choose_frame_tier(core);
}
