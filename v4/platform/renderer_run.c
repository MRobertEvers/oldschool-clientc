#include "platform/renderer_run.h"

#include "game/game_host.h"
#include "game/rs_cs2_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/features.h"
#include "render/renderer_launch.h"
#include "toridraw.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum
{
    RENDERERS = 3
};

static struct Renderer const*
get_renderer(int i)
{
    return i == 0   ? Features_GetMachineDefaults().renderer
           : i == 1 ? &Renderer_Soft
                    : &Renderer_Null;
}

struct Renderer const*
Renderer_FindByName(char const* name)
{
    assert(name);
    for( int i = 0; i < RENDERERS; i++ )
        if( strcmp(name, get_renderer(i)->name) == 0 )
            return get_renderer(i);
    return NULL;
}

static struct Renderer const*
find_renderer_of_kind(int kind)
{
    for( int i = 0; i < RENDERERS; i++ )
        if( get_renderer(i)->kind == kind )
            return get_renderer(i);
    return NULL;
}

/* It needs a GPU, and may find none that is good enough. */
static bool
uses_gpu(struct Renderer const* renderer)
{
    return renderer->present != PLATFORM_PRESENT_SOFTWARE;
}

/* ---- one starts, one stops ---- */

static bool
start_renderer(
    struct RendererRun* run,
    struct Renderer const* renderer,
    int width,
    int height)
{
    assert(!run->renderer);
    if( !PlatformWindow_SetPresent(run->window, renderer->present) )
        return false;
    /* All it allocates, trspk's too, is the renderer group's, whose end tests that it is back. */
    ToriMem_RendererBegin();
    ToriMem_PointTRSPK(ToriMem_Renderer());
    run->self = renderer->start(run->window, width, height);
    if( !run->self )
    {
        ToriMem_PointTRSPK(ToriMem_LibTRSPK());
        ToriMem_RendererEnd();
        return false;
    }
    run->renderer = renderer;
    run->reset_number = 0;
    return true;
}

void
RendererRun_Close(struct RendererRun* run)
{
    assert(run);
    if( !run->renderer )
        return;
    run->renderer->stop(run->self);
    run->renderer = NULL;
    run->self = NULL;
    ToriMem_PointTRSPK(ToriMem_LibTRSPK());
    ToriMem_RendererEnd();
}

static bool
start_fallback_renderer(
    struct RendererRun* run,
    struct Renderer const* failed,
    int width,
    int height)
{
    if( failed == &Renderer_Soft )
        return false;
    TORIRS_ERR(
        "renderer: %s would not start; falling back to %s\n", failed->name, Renderer_Soft.name);
    /* The usual one is the one that can be had. */
    if( run->default_renderer == failed )
        run->default_renderer = &Renderer_Soft;
    return start_renderer(run, &Renderer_Soft, width, height);
}

/* ---- what Scene says ---- */

void
RendererRun_ReadCommands(struct RendererRun* run)
{
    struct SceneCommand const* command;

    assert(run);
    if( !run->commands )
        return;
    while( (command = SceneCommands_TakeNext(run->commands)) )
    {
        if( command->kind == SCENE_RESET )
            run->reset_number = command->u.reset.number;
        if( run->reset_number && run->renderer && run->renderer->handle_command )
            run->renderer->handle_command(run->self, command);
    }
}

bool
RendererRun_HasScene(struct RendererRun const* run)
{
    assert(run);
    assert(run->renderer);
    return run->reset_number || !run->renderer->handle_command;
}

/* False: later. */
static bool
do_upload(
    struct RendererRun* run,
    struct SceneUploadRequest const* part)
{
    struct SceneUpload* const upload = part->upload;

    if( !upload->id )
        return true;
    /* Asked for when another one ran. */
    if( !run->renderer->upload ||
        (upload->is_group && upload->vertex_maker != run->renderer->features.vertex_maker) )
        return true;
    if( !run->reset_number )
        return false;
    if( part->step == UPLOAD_PREPARE_CHUNKS || (!upload->is_group && part->chunk == 0) )
        upload->reset_number = run->reset_number;
    /* What it had went with another renderer, or with the GPU. */
    if( upload->reset_number != run->reset_number )
        return true;
    return run->renderer->upload(run->self, part);
}

void
RendererRun_DoUploads(
    struct RendererRun* run,
    struct IoQueue* io)
{
    struct ToriRS_IOItem* item = NULL;
    bool zones_wait = false;

    assert(run);
    assert(run->renderer);
    while( (item = IoQueue_NextRequest(io, item)) )
    {
        struct SceneUploadRequest const* const part = item->data;
        bool is_zone;

        if( (int)item->kind != IO_UPLOAD )
            continue;
        /* What was taken back says nothing more of itself. */
        is_zone = part->upload->id && part->upload->is_group;
        if( (is_zone && zones_wait) || !do_upload(run, part) )
        {
            item->pending = IO_IN_PROGRESS;
            zones_wait |= is_zone; /* its next parts come after this one */
        }
        else
            item->pending = IO_DONE;
    }
}

/* ---- at the start ---- */

static bool
is_allowed(
    struct RendererRun const* run,
    struct Renderer const* renderer)
{
    return renderer->kind < 0 ||
           ToriRS_RendererKindAllowed((enum ToriRS_RendererKind)renderer->kind, run->low_memory);
}

static struct Renderer const*
choose_first_renderer(
    struct RendererRun* run,
    struct PlatformConfig const* config)
{
    struct ToriRS_RendererLaunchAsk ask = {
        /* Where it has only OpenGL ES 3, it asks for that; one that has it not falls back. */
        .lane = Features_GetMachineDefaults().lane,
        .gles3_offered = true,
        .flag_kind = -1,
        .built = TORIRS_RENDERER_KIND_BIT(Features_GetMachineDefaults().renderer->kind) |
                 TORIRS_RENDERER_KIND_BIT(Renderer_Soft.kind),
        .headless = config->no_screen,
        .low_memory = run->low_memory,
    };

    if( config->renderer && is_allowed(run, config->renderer) )
        return run->default_renderer = config->renderer;
    ask.launchable = ask.built;
    if( config->game.chosen_renderer )
        ask.saved_pick = config->game.chosen_renderer;
    else if( config->game.settings )
        ask.saved_pick = PlatformConfig_ReadSavedOption(RS_CS2_DEVICEOPTION_RENDERER);
    run->default_renderer = find_renderer_of_kind(ToriRS_RendererLaunchDefault(&ask));
    return find_renderer_of_kind(ToriRS_RendererLaunchPick(&ask, NULL));
}

/* The one that runs goes on, and this choice is not tried again, or it would be in every frame.
 * There is no such mark for "Default": from now on it means the one that runs, as in v3. */
static void
reject_choice(
    struct RendererRun* run,
    int choice)
{
    if( choice <= RS_CS2_RENDERER_LAUNCH_DEFAULT )
        run->default_renderer = run->renderer;
    else
        run->rejected_choice = choice;
}

bool
RendererRun_Open(
    struct RendererRun* run,
    struct PlatformWindow* window,
    struct PlatformConfig const* config)
{
    int const width = config->game.canvas_width;
    int const height = config->game.canvas_height;
    struct Renderer const* first;

    assert(run);
    assert(window);
    *run = (struct RendererRun){ .window = window,
                                 .is_forced = config->renderer != NULL,
                                 .low_memory = config->low_memory,
                                 .commands = run->commands };
    ToriDraw_RasterSetCompat(config->has_flat_colours); /* before a renderer takes its functions */
    first = choose_first_renderer(run, config);
    if( config->renderer_failed && uses_gpu(first) && !run->is_forced )
    {
        TORIRS_REPORT("renderer: %s has failed on this machine before\n", first->name);
        if( !PlatformWindow_Init(window, width, height, "ToriRS") ||
            !start_renderer(run, &Renderer_Soft, width, height) )
            return false;
        reject_choice(run, PlatformConfig_ReadSavedOption(RS_CS2_DEVICEOPTION_RENDERER));
        return true;
    }
    if( first->present == PLATFORM_PRESENT_GL )
    {
        if( PlatformWindow_InitForOpenGL3(window, width, height, "ToriRS") )
            return start_renderer(run, first, width, height) ||
                   start_fallback_renderer(run, first, width, height);
        /* No OpenGL here at all: another sort of window. */
    }
    if( !PlatformWindow_Init(window, width, height, "ToriRS") )
        return false;
    return (first->present != PLATFORM_PRESENT_GL && start_renderer(run, first, width, height)) ||
           start_fallback_renderer(run, first, width, height);
}

/* ---- while the client runs ---- */

/* False: it stays as it is. */
static bool
is_choice_available(
    struct RendererRun* run,
    struct Renderer const* wanted,
    int choice)
{
    if( choice != RS_CS2_RENDERER_LAUNCH_DEFAULT && choice == run->rejected_choice )
        return false;
    if( !wanted )
    {
        TORIRS_REPORT("renderer: %d is not one of this client's\n", choice - 1);
        reject_choice(run, choice);
        return false;
    }
    if( !is_allowed(run, wanted) )
    {
        TORIRS_REPORT("renderer: low memory mode draws in software, not by %s\n", wanted->name);
        reject_choice(run, choice);
        return false;
    }
    /* Android's window, once drawn into by the processor, is never OpenGL's again. */
    if( uses_gpu(wanted) && !PlatformWindow_PresentAvailable(run->window, wanted->present) )
    {
        TORIRS_REPORT("renderer: %s needs a new window: from the next start on\n", wanted->name);
        reject_choice(run, choice);
        return false;
    }
    return true;
}

bool
RendererRun_ApplyChoice(
    struct RendererRun* run,
    int choice,
    int width,
    int height)
{
    struct Renderer const* const before = run->renderer;
    bool const lost = before->is_lost && before->is_lost(run->self);
    struct Renderer const* wanted = choice < 0 ? before
                                    : choice == RS_CS2_RENDERER_LAUNCH_DEFAULT
                                        ? run->default_renderer
                                        : find_renderer_of_kind(choice - 1);

    if( run->has_failed )
    {
        run->has_failed = false;
        if( before == &Renderer_Soft )
            return false;
        RendererRun_Close(run);
        if( !start_fallback_renderer(run, before, width, height) )
            abort(); /* it has said so */
        reject_choice(run, choice);
        return true;
    }
    if( choice != run->rejected_choice )
        run->rejected_choice = 0;
    if( wanted == before || !is_choice_available(run, wanted, choice) )
    {
        if( !lost )
            return false;
        TORIRS_REPORT("renderer: %s has lost its GPU and starts again\n", before->name);
        wanted = before;
    }
    RendererRun_Close(run);
    if( start_renderer(run, wanted, width, height) )
        TORIRS_REPORT("renderer: %s now\n", wanted->name);
    else
    {
        bool const again = before != wanted && start_renderer(run, before, width, height);
        bool const drawn = again || start_fallback_renderer(run, wanted, width, height);

        if( again )
            TORIRS_ERR("renderer: %s would not start; %s goes on\n", wanted->name, before->name);
        if( !drawn )
        {
            TORIRS_ERR("renderer: not even the software one starts again\n");
            fflush(stderr);
            abort();
        }
        reject_choice(run, choice);
    }
    return true;
}

void
RendererRun_MarkFailed(struct RendererRun* run)
{
    assert(run);
    run->has_failed = true;
}

void
RendererRun_GetFeatures(
    struct RendererRun const* run,
    struct RendererFeatures* out)
{
    assert(run);
    assert(run->renderer);
    *out = run->renderer->features;
    if( run->renderer->kind < 0 )
        return;
    out->kind = run->renderer->kind;
    out->default_kind = run->default_renderer->kind;
    out->available = TORIRS_RENDERER_KIND_BIT(Renderer_Soft.kind);
    if( is_allowed(run, Features_GetMachineDefaults().renderer) )
        out->available |= TORIRS_RENDERER_KIND_BIT(Features_GetMachineDefaults().renderer->kind);
    out->rejected_choice = run->rejected_choice;
    out->is_forced = run->is_forced;
}
