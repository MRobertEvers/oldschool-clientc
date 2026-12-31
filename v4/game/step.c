/* One frame of the game: before the picture (GameCore_Step), and after it (GameCore_EndFrame,
 * GameCore_RunUntilDeadline). */
#include "cmd/cmdbus.h"
#include "game/background_tasks.h"
#include "game/core.h"
#include "game/device_lock.h"
#include "game/frame_log.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/paint.h"
#include "game/plugin_changes.h"
#include "game/settings_changes.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "playerdata/variables.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"

#include <assert.h>
#include <string.h>

/* From so many steps in one frame on, Session's backstop would let go of a server tick that has
 * only begun to arrive (session/session.h). */
#define STEPS_NEVER 30
_Static_assert(
    TIMING_MAX_STEPS_PER_FRAME < STEPS_NEVER,
    "a frame has fewer steps than Session's backstop");

/* A frame-locked run reads no clock. */
static uint64_t
now_us(struct GameCore const* core)
{
    return core->config.frame_locked ? 0 : core->host->now_us(core->host->user);
}

/* Loads that end make room for the next, in the same time: there are only so many at once. None
 * begins while the platform is asked for something. True: it is. */
static bool
run_tasks_until(
    struct GameCore* core,
    uint64_t until_us)
{
    if( core->tasks_stopped != TASKS_NEED_IO )
        GameCore_StartSceneTasks(core);
    do
        core->tasks_stopped = Background_RunTasks(core->background, core->io, until_us);
    while( core->tasks_stopped != TASKS_NEED_IO &&
           now_us(core) < until_us + core->config.frame_locked &&
           GameCore_StartSceneTasks(core) > 0 );
    return core->tasks_stopped == TASKS_NEED_IO;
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

    Device_BeginFrame(&core->device, core->step_count * TIMING_STEP_MS);
    while( CmdBus_Pop(core->bus, &header, payload) )
        if( header.type == TORIRS_CMD_WINDOW_RESIZE )
        {
            struct ToriRS_CmdWindowResize size;

            assert(header.length >= sizeof(size));
            memcpy(&size, payload, sizeof(size));
            GameCore_SetWindowSize(core, size.width, size.height);
        }
        else if( Device_HandleCommand(&core->device, &header, payload) )
            continue;
        else if(
            header.type == TORIRS_CMD_NET_CONNECT || header.type == TORIRS_CMD_NET_RECV ||
            header.type == TORIRS_CMD_NET_STATUS )
            GameCore_HandleNetCommand(core, (int)header.type, payload, header.length);
        else if(
            !GameCore_HandlePluginWindowCommand(core, (int)header.type, payload, header.length) &&
            !GameCore_HandleLoginFieldCommand(core, (int)header.type, payload, header.length) )
            (void)GameCore_HandlePhoneCommand(core, (int)header.type, payload, header.length);
    Device_EndFrame(&core->device);
    GameCore_HandleSettingsPickersInput(core);
    GameCore_PickUnderPointer(core);
}

/* The server's part of a step. Whole ticks: what is taken here is all done before the picture. */
static void
post_packets(struct GameCore* core)
{
    struct RevPacket packet;

    Session_AdvanceToCycle(core->session, core->step_count);
    GameCore_HandleSessionEvents(core);
    GameCore_StoreServerMaps(core);
    while( Session_TakePacket(core->session, &packet) )
        Strand_PostTask(core->main_strand, CreateTask_Packet(core, &packet));
}

static void
begin_step(struct GameCore* core)
{
    /* What was written between two steps (a login, a logout, a settings window), too. */
    assert(!PlayerData_HasVarpChange(core->player_data));
    core->step_count++;
    GameCore_StepPlugins(core); /* before the packets, as in v3 */
    post_packets(core);
    core->step_phase = STEP_PACKETS;
}

/* False: it is a login's, and goes on in the next frame. */
static bool
continue_step(struct GameCore* core)
{
    uint64_t const until_us =
        core->logging_in ? FrameTiming_LongStepEndUs(now_us(core), GameCore_FrameDurationUs(core))
                         : UINT64_MAX;

    if( core->step_phase == STEP_PACKETS )
    {
        if( !Strand_RunUntil(core->main_strand, until_us) )
            return false;
        GameCore_PostScriptsStep(
            core); /* the timers, and who listens to what the packets changed */
        core->step_phase = STEP_SCRIPTS;
    }
    if( !Strand_RunUntil(core->main_strand, until_us) )
        return false;
    GameCore_StepGameframe(core);
    GameCore_StepInterface(core);
    GameCore_StepWorld(core);
    GameCore_StepTitle(core);
    GameCore_StepSound(core);
    core->camera.keys.left |= core->config.camera_turns_always;
    if( core->config.camera_distance > 0 )
        core->camera.zoom = core->config.camera_distance;
    GameCore_StepCamera(core);
    GameCore_StepInput(core);
    GameCore_StepSettings(core);
    GameCore_StepDeviceLock(core);
    /* Whatever has let v3's code write one has told whom it concerns. */
    assert(!PlayerData_HasVarpChange(core->player_data));
    core->step_phase = STEP_ENDED;
    if( core->logging_in && Interface_TopGroup(core->interface) >= 0 )
    {
        core->logging_in = false;
        GameCore_ShowTextScreen(core, "");
    }
    return true;
}

/* Those that are due by then. */
static void
run_due_steps(
    struct GameCore* core,
    uint64_t at_us)
{
    if( core->step_phase != STEP_ENDED && !continue_step(core) )
        return;
    for( int due = FrameTiming_TakeDueSteps(&core->timing, at_us); due > 0; due-- )
    {
        begin_step(core);
        if( !continue_step(core) )
            return;
    }
}

/* What came onto it between two steps. In the middle of one it is behind the packets. */
static void
run_main_strand_between_steps(struct GameCore* core)
{
    if( core->step_phase == STEP_ENDED )
        Strand_RunAll(core->main_strand);
}

uint64_t
GameCore_NextStepUs(struct GameCore const* core)
{
    assert(core);
    /* The rest of one that takes many frames is done with the next picture. */
    return core->step_phase == STEP_ENDED ? FrameTiming_NextStepUs(&core->timing) : UINT64_MAX;
}

void
GameCore_RunStepsBetweenFrames(
    struct GameCore* core,
    uint64_t at_us)
{
    uint64_t from;
    uint64_t end;

    assert(core);
    assert(!core->config.frame_locked);
    from = now_us(core);
    Background_CollectResults(core->background);
    handle_network_commands(core);
    run_main_strand_between_steps(core);
    run_due_steps(core, at_us);
    end = now_us(core);
    if( FrameTiming_CountLateStep(&core->timing, from, end) )
        GameCore_LogLateStep(core, from, end);
    FrameTiming_AddStepBetweenFrames(&core->timing, now_us(core) - from);
}

static void
update_frame_tier(struct GameCore* core)
{
    int const was_fps = FrameTiming_ChooseTier(
        &core->timing,
        GameCoreScheduler_GuaranteedTurnsUs(core->scheduler),
        GameCoreScheduler_HadWork(core->scheduler));

    if( was_fps > 0 )
        GameCore_LogTierChange(core, was_fps);
}

/* Every Task had its turn after the picture, or the next frame has come before that. */
static void
finish_last_frame(struct GameCore* core)
{
    struct FrameTimeBreakdown parts;

    if( !core->frame_is_open )
        return;
    core->frame_is_open = false;
    GameCore_CheckScanMeter(core);
    if( FrameTiming_EndFrame(&core->timing, now_us(core), core->next_frame_us, &parts) )
        GameCore_LogLateFrame(core, &parts);
    update_frame_tier(core);
}

/* Input, packets and scripts, up to the first list of the interface. */
static void
begin_frame(
    struct GameCore* core,
    uint64_t began_us,
    uint64_t next_frame_us)
{
    finish_last_frame(core);
    ToriMem_FrameEnd();
    FrameTiming_BeginFrame(&core->timing, began_us, next_frame_us, now_us(core));

    Background_CollectResults(core->background);
    GameCoreScheduler_BeginFrame(core->scheduler, core->io);
    handle_commands(core);
    GameCore_BeginPluginsFrame(core);
    /* The main strand is emptied, however long it takes: here of what Tasks have posted since the
     * last picture, such as "put the new map in". */
    run_main_strand_between_steps(core);
    run_due_steps(core, began_us);
    GameCore_UpdatePluginWindow(core);
    GameCore_HandleInput(core);
    if( core->cs2 )
        GameCore_OpenSettingsPickers(core);
    GameCore_UpdateCanvas(core);
    GameCore_ScrollAboveKeyboard(core);
    GameCore_LayoutPlugins(core);
    GameCore_BuildInterfaceList(
        core); /* so that what it shows for the first time can be filled in time */
}

/* Lists the interface once more, and paints. */
static void
make_picture(struct GameCore* core)
{
    /* What those Tasks have posted just now, so that it is in this picture and not in the next. */
    run_main_strand_between_steps(core);
    if( core->starting )
        GameCore_ShowStartupProgress(core);
    GameCore_PlaceScriptLayers(core);
    GameCore_BuildInterfaceList(core);
    GameCore_RemoveReplacedLocs(core);
    GameCore_PaintPicture(core);
}

bool
GameCore_Step(
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t began_us,
    uint64_t next_frame_us)
{
    assert(core);
    assert(io);
    core->io = io;
    if( !core->runs_short_slice )
    {
        uint64_t from;

        begin_frame(core, began_us, next_frame_us);
        from = now_us(core);
        core->short_slice_end_us =
            FrameTiming_BeginShortSlice(&core->timing, from, GameCore_FrameDurationUs(core));
        core->runs_short_slice = true;
    }
    /* Tasks, for a limited time. What the platform has now is in this picture, and what it has not
     * is in a later one. */
    if( run_tasks_until(core, core->short_slice_end_us) )
        return true;
    core->runs_short_slice = false;
    FrameTiming_EndShortSlice(&core->timing, now_us(core));
    make_picture(core);
    FrameTiming_BeginDrawing(&core->timing, now_us(core));
    return false;
}

void
GameCore_EndFrame(
    struct GameCore* core,
    uint64_t next_frame_us)
{
    assert(core);
    assert(!core->runs_short_slice);
    FrameTiming_EndDrawing(&core->timing, now_us(core));
    GameCoreScheduler_BeginGuaranteedTurns(core->scheduler);
    core->next_frame_us = next_frame_us;
    core->frame_is_open = true;
}

bool
GameCore_RunUntilDeadline(
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t deadline_us)
{
    assert(core);
    assert(io);
    core->io = io;
    if( core->tasks_stopped != TASKS_NEED_IO )
        Background_CollectResults(core->background);
    if( run_tasks_until(core, deadline_us) )
        return true;
    finish_last_frame(core);
    return false;
}

enum TasksStopReason
GameCore_GetTasksStopReason(struct GameCore const* core)
{
    assert(core);
    return core->tasks_stopped;
}
