#include "platform/renderer_run.h"

#include "game/game_host.h"
#include "game/rs_cs2_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/features.h"
#include "render/renderer_launch.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum
{
    RENDERERS = 3
};

static struct Renderer const*
renderer_at(int i)
{
    return i == 0 ? Features_OfThisMachine().renderer : i == 1 ? &Renderer_Soft : &Renderer_Null;
}

struct Renderer const*
Renderer_Find(char const* name)
{
    assert(name);
    for( int i = 0; i < RENDERERS; i++ )
        if( strcmp(name, renderer_at(i)->name) == 0 )
            return renderer_at(i);
    return NULL;
}

static struct Renderer const*
of_kind(int kind)
{
    for( int i = 0; i < RENDERERS; i++ )
        if( renderer_at(i)->kind == kind )
            return renderer_at(i);
    return NULL;
}

static enum PlatformPresent
present_of(struct Renderer const* renderer)
{
    return renderer->gl ? PLATFORM_PRESENT_GL : PLATFORM_PRESENT_SOFTWARE;
}

/* ---- one starts, one stops ---- */

static bool
bring_up(
    struct RendererRun* run,
    struct Renderer const* renderer,
    int width,
    int height)
{
    assert(!run->renderer);
    if( !PlatformWindow_SetPresent(run->window, present_of(renderer)) )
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
    run->begin = 0;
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
fall_back(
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
    if( run->usual == failed )
        run->usual = &Renderer_Soft;
    return bring_up(run, &Renderer_Soft, width, height);
}

/* ---- what Scene says ---- */

void
RendererRun_ReadCommands(struct RendererRun* run)
{
    struct SceneCommand const* command;

    assert(run);
    if( !run->commands )
        return;
    while( (command = SceneCommands_Next(run->commands)) )
    {
        if( command->kind == SCENE_BEGIN )
            run->begin = command->u.begin.number;
        if( run->begin && run->renderer && run->renderer->handle )
            run->renderer->handle(run->self, command);
    }
}

bool
RendererRun_KnowsScene(struct RendererRun const* run)
{
    assert(run);
    assert(run->renderer);
    return run->begin || !run->renderer->handle;
}

/* False: later. */
static bool
do_upload(
    struct RendererRun* run,
    struct SceneUploadPart const* part)
{
    struct SceneUpload* const upload = part->of;

    if( !upload->id )
        return true;
    /* Asked for when another one ran. */
    if( !run->renderer->upload ||
        (upload->is_group && upload->vertex_maker != run->renderer->features.vertex_maker) )
        return true;
    if( !run->begin )
        return false;
    if( part->step == UPLOAD_OPEN || (!upload->is_group && part->part == 0) )
        upload->begin = run->begin;
    /* What it had went with another renderer, or with the GPU. */
    if( upload->begin != run->begin )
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
    while( (item = IoQueue_Next(io, item)) )
    {
        struct SceneUploadPart const* const part = item->data;
        bool is_zone;

        if( (int)item->kind != IO_UPLOAD )
            continue;
        /* What was taken back says nothing more of itself. */
        is_zone = part->of->id && part->of->is_group;
        if( (is_zone && zones_wait) || !do_upload(run, part) )
        {
            item->pending = IO_NOT_YET;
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
first_one(
    struct RendererRun* run,
    struct PlatformConfig const* config)
{
    struct ToriRS_RendererLaunchAsk ask = {
        /* Where it has only OpenGL ES 3, it asks for that; one that has it not falls back. */
        .lane = Features_OfThisMachine().lane,
        .gles3_offered = true,
        .flag_kind = -1,
        .built = TORIRS_RENDERER_KIND_BIT(Features_OfThisMachine().renderer->kind) |
                 TORIRS_RENDERER_KIND_BIT(Renderer_Soft.kind),
        .headless = config->no_screen,
        .low_memory = run->low_memory,
    };

    if( config->renderer && is_allowed(run, config->renderer) )
        return run->usual = config->renderer;
    ask.launchable = ask.built;
    if( config->game.settings )
        ask.saved_pick = PlatformConfig_SavedOption(RS_CS2_DEVICEOPTION_RENDERER);
    run->usual = of_kind(ToriRS_RendererLaunchDefault(&ask));
    return of_kind(ToriRS_RendererLaunchPick(&ask, NULL));
}

/* The one that runs goes on, and this choice is not tried again, or it would be in every frame.
 * There is no such mark for "Default": from now on it means the one that runs, as in v3. */
static void
refuse(
    struct RendererRun* run,
    int choice)
{
    if( choice <= RS_CS2_RENDERER_LAUNCH_DEFAULT )
        run->usual = run->renderer;
    else
        run->refused = choice;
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
                                 .named = config->renderer != NULL,
                                 .low_memory = config->low_memory,
                                 .commands = run->commands };
    first = first_one(run, config);
    if( config->renderer_failed && first->gl && !run->named )
    {
        TORIRS_REPORT("renderer: %s has failed on this machine before\n", first->name);
        if( !PlatformWindow_Init(window, width, height, "ToriRS") ||
            !bring_up(run, &Renderer_Soft, width, height) )
            return false;
        refuse(run, PlatformConfig_SavedOption(RS_CS2_DEVICEOPTION_RENDERER));
        return true;
    }
    if( first->gl )
    {
        if( PlatformWindow_InitForOpenGL3(window, width, height, "ToriRS") )
            return bring_up(run, first, width, height) || fall_back(run, first, width, height);
        /* No OpenGL here at all: another sort of window. */
    }
    if( !PlatformWindow_Init(window, width, height, "ToriRS") )
        return false;
    return first->gl ? fall_back(run, first, width, height) : bring_up(run, first, width, height);
}

/* ---- while the client runs ---- */

/* False: it stays as it is. */
static bool
can_be_had(
    struct RendererRun* run,
    struct Renderer const* wanted,
    int choice)
{
    if( choice != RS_CS2_RENDERER_LAUNCH_DEFAULT && choice == run->refused )
        return false;
    if( !wanted )
    {
        TORIRS_REPORT("renderer: %d is not one of this client's\n", choice - 1);
        refuse(run, choice);
        return false;
    }
    if( !is_allowed(run, wanted) )
    {
        TORIRS_REPORT("renderer: low memory mode draws in software, not by %s\n", wanted->name);
        refuse(run, choice);
        return false;
    }
    /* Android's window, once drawn into by the processor, is never OpenGL's again. */
    if( wanted->gl && !PlatformWindow_PresentAvailable(run->window, PLATFORM_PRESENT_GL) )
    {
        TORIRS_REPORT("renderer: %s needs a new window: from the next start on\n", wanted->name);
        refuse(run, choice);
        return false;
    }
    return true;
}

bool
RendererRun_Switch(
    struct RendererRun* run,
    int choice,
    int width,
    int height)
{
    struct Renderer const* const before = run->renderer;
    bool const lost = before->lost && before->lost(run->self);
    struct Renderer const* wanted = choice < 0 ? before
                                    : choice == RS_CS2_RENDERER_LAUNCH_DEFAULT
                                        ? run->usual
                                        : of_kind(choice - 1);

    if( run->gives_up )
    {
        run->gives_up = false;
        if( before == &Renderer_Soft )
            return false;
        RendererRun_Close(run);
        if( !fall_back(run, before, width, height) )
            abort(); /* it has said so */
        refuse(run, choice);
        return true;
    }
    if( choice != run->refused )
        run->refused = 0;
    if( wanted == before || !can_be_had(run, wanted, choice) )
    {
        if( !lost )
            return false;
        TORIRS_REPORT("renderer: %s has lost its GPU and starts again\n", before->name);
        wanted = before;
    }
    RendererRun_Close(run);
    if( bring_up(run, wanted, width, height) )
        TORIRS_REPORT("renderer: %s now\n", wanted->name);
    else
    {
        bool const again = before != wanted && bring_up(run, before, width, height);
        bool const drawn = again || fall_back(run, wanted, width, height);

        if( again )
            TORIRS_ERR("renderer: %s would not start; %s goes on\n", wanted->name, before->name);
        if( !drawn )
        {
            TORIRS_ERR("renderer: not even the software one starts again\n");
            fflush(stderr);
            abort();
        }
        refuse(run, choice);
    }
    return true;
}

void
RendererRun_GiveUp(struct RendererRun* run)
{
    assert(run);
    run->gives_up = true;
}

void
RendererRun_FillFeatures(
    struct RendererRun const* run,
    struct RendererFeatures* out)
{
    assert(run);
    assert(run->renderer);
    *out = run->renderer->features;
    if( run->renderer->kind < 0 )
        return;
    out->kind = run->renderer->kind;
    out->usual = run->usual->kind;
    out->available = TORIRS_RENDERER_KIND_BIT(Renderer_Soft.kind);
    if( is_allowed(run, Features_OfThisMachine().renderer) )
        out->available |= TORIRS_RENDERER_KIND_BIT(Features_OfThisMachine().renderer->kind);
    out->refused = run->refused;
    out->named = run->named;
}
