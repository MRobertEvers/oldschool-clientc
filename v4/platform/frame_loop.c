#include "platform/frame_loop.h"

#include "game/game_core.h"
#include "game/game_host.h"
#include "platform/config.h"
#include "platform/platform_x.h"
#include "platform/status_report.h"

#include <assert.h>

static int
is_touch_on_interface(
    void* core,
    int x,
    int y)
{
    return GameCore_IsPointOnInterface(core, x, y);
}

/* What a phone does; and any renderer that needs the world again. */
static void
handle_phone_events(
    struct PlatformX* px,
    struct GameCore* core)
{
    uint64_t const slept_ms = PlatformX_TakeSleptMs(px);
    bool shown;

    if( slept_ms > 0 )
        GameCore_AddSleepTime(core, slept_ms);
    if( PlatformX_TakeNeedsResend(px) )
        GameCore_ResendToRenderer(core);
    if( GameCore_TakeKeyboardRequest(core, &shown) )
        PlatformX_ShowKeyboard(px, shown);
}

void
FrameLoop_Open(
    struct FrameLoop* loop,
    struct PlatformX* px,
    struct PlatformConfig const* config)
{
    assert(loop);
    assert(px);
    *loop = (struct FrameLoop){ .px = px, .io = IoQueue_New() };
    loop->core = GameCore_New(&config->game, PlatformX_GetHost(px));
    PlatformX_SetTouchHitTest(px, is_touch_on_interface, loop->core);
}

void
FrameLoop_Close(struct FrameLoop* loop)
{
    assert(loop);
    PlatformX_StopRendererAndSound(loop->px);
    GameCore_Free(loop->core);
    IoQueue_Free(loop->io);
}

/* What has changed since the last frame: facts of the platform, and the player's choice of
 * renderer. */
static void
apply_platform_changes(struct FrameLoop* loop)
{
    struct PlatformX* const px = loop->px;
    struct GameCore* const core = loop->core;
    bool const renderer_is_new = PlatformX_SwitchRenderer(px, GameCore_GetRendererChoice(core));

    loop->changed_features = PlatformX_TakeChangedFeatures(px);
    if( loop->changed_features )
        GameCore_SetFeatures(core, loop->changed_features);
    if( renderer_is_new )
        GameCore_ResendToRenderer(core);
    handle_phone_events(px, core);
}

void
FrameLoop_BeginFrame(struct FrameLoop* loop)
{
    struct PlatformX* const px = loop->px;
    struct GameCore* const core = loop->core;

    loop->began_us = PlatformX_CollectInput(
        px, GameCore_CommandBus(core), GameCore_GetNetwork(core), GameCore_GetCycle(core));
    PlatformX_PumpIO(px, loop->io); /* what has come since the last frame */
    loop->next_frame_us = loop->began_us + GameCore_FrameDurationUs(core);
    apply_platform_changes(loop);
    if( loop->frame_number++ % 25 == 0 ) /* twice a second: Android has it in a file */
        GameCore_SetMemoryUsed(core, PlatformX_MeasureMemory());
}

/* The game never calls the platform for IO, and never waits: it returns, and is called again. */
void
FrameLoop_RunStep(struct FrameLoop* loop)
{
    while( GameCore_Step(loop->core, loop->io, loop->began_us, loop->next_frame_us) )
        PlatformX_PumpIO(loop->px, loop->io);
}

/* The page "Status" of the client's settings. As a rule nobody looks at it. */
static void
report_status(struct FrameLoop* loop)
{
    enum StatusRequest const wanted = GameCore_GetStatusRequest(loop->core);
    struct StatusReport* const report =
        PlatformX_RecordStatus(loop->px, wanted != STATUS_NOT_SHOWN);

    if( wanted == STATUS_DUE )
        GameCore_SetClientStatus(
            loop->core,
            StatusReport_MeasureClient(report, PlatformX_NowUs(loop->px)),
            StatusReport_GetFrames(report));
}

void
FrameLoop_DrawFrame(
    struct FrameLoop* loop,
    bool is_seen)
{
    char const* page;

    PlatformX_PresentPicture(loop->px, is_seen ? GameCore_GetPicture(loop->core) : NULL);
    PlatformX_DrawPluginWindow(loop->px, GameCore_GetPluginWindowContent(loop->core));
    GameCore_EndFrame(loop->core, loop->next_frame_us);
    if( (page = GameCore_TakePageToOpen(loop->core)) )
        PlatformX_OpenPage(loop->px, page);
    report_status(loop);
}

void
FrameLoop_RunTasks(
    struct FrameLoop* loop,
    uint64_t until_us)
{
    while( GameCore_RunUntilDeadline(loop->core, loop->io, until_us) )
        PlatformX_PumpIO(loop->px, loop->io);
}
