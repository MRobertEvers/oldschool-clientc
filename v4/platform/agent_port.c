#include "platform/agent_port.h"

#include "agent/agent_server.h"
#include "game/game_core.h"
#include "input/torirs_input.h"
#include "mem/torirs_mem.h"
#include "platform/agent_port_verbs.h"
#include "platform/config.h"
#include "platform/frame_loop.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum
{
    QUIET_FRAMES = 3 /* for `wait until=idle`: one frame between two loads is not idle */
};

struct AgentPort
{
    struct AgentServer* server;
    struct App shared;
};

/* ---- what v3's agent server wants of the map editor, which v4 has not ---- */

void
Editor_HostLocalHoldLaunches(void)
{}

unsigned
Editor_HostMapEdActionWaits(void)
{
    return 0;
}

unsigned
Editor_HostMapEdChangesSent(void)
{
    return 0;
}

void
Editor_HostMapEdAgentVerbRunning(int running)
{}

void
ToriRSMapEd_PlayAgentFollow(char const* port_file)
{}

struct AgentVerb const g_agent_verbs_editor[] = { { 0 } };
struct AgentVerb const g_agent_verbs_import[] = { { 0 } };
struct AgentVerb const g_agent_verbs_revconfig[] = { { 0 } };

/* ---- shared ---- */

struct SnapshotQuestion
AgentVerbs_EmptyQuestion(void)
{
    return (struct SnapshotQuestion){ .component_group = -1, .varp = -1, .varbit = -1 };
}

static int
lower_case(int letter)
{
    return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
}

bool
AgentVerbs_ContainsText(
    char const* text,
    char const* needle)
{
    size_t const length = strlen(needle);

    if( length == 0 )
        return true;
    for( ; *text; text++ )
    {
        size_t i = 0;

        while( i < length && text[i] && lower_case(text[i]) == lower_case(needle[i]) )
            i++;
        if( i == length )
            return true;
    }
    return false;
}

/* ---- hello, help, quit ---- */

static enum AgentVerbResult
answer_hello(struct AgentCtx* ctx)
{
    struct SnapshotQuestion const question = AgentVerbs_EmptyQuestion();
    struct AgentJsonWriter* const out = Agent_ReplyBegin(ctx);
    struct GameSnapshot now;
    int rect[4];

    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    AgentJsonW_KInt(out, "version", AGENT_API_VERSION);
    AgentJsonW_KStr(out, "client", "v4");
    AgentJsonW_KStr(out, "mode", "game");
    AgentJsonW_KBool(out, "ready", strcmp(now.screen, "boot") != 0);
    AgentJsonW_KBool(out, "editor", 0);
    AgentJsonW_KInt(out, "frame", ctx->frame);
    AgentJsonW_KInt(out, "pid", (long long)getpid());
    AgentJsonW_Key(out, "surface");
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KInt(out, "w", now.width);
    AgentJsonW_KInt(out, "h", now.height);
    AgentJsonW_ObjEnd(out);
    /* Where that is in the window, for who uses the window's own mouse (tools/window_hand.c). */
    if( PlatformX_GetPictureRect(ctx->app->px, &rect[0], &rect[1], &rect[2], &rect[3]) )
    {
        AgentJsonW_Key(out, "in_window");
        AgentJsonW_ArrBegin(out);
        for( int i = 0; i < 4; i++ )
            AgentJsonW_Int(out, rect[i]);
        AgentJsonW_ArrEnd(out);
    }
    AgentJsonW_Key(out, "verbs");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; Agent_VerbAt(i); i++ )
        AgentJsonW_Str(out, Agent_VerbAt(i)->name);
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    GameSnapshot_Free(&now);
    return AGENT_VERB_DONE;
}

static enum AgentVerbResult
answer_help(struct AgentCtx* ctx)
{
    struct AgentJsonWriter* const out = Agent_ReplyBegin(ctx);

    AgentJsonW_Key(out, "verbs");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; Agent_VerbAt(i); i++ )
    {
        struct AgentVerb const* const verb = Agent_VerbAt(i);

        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "name", verb->name);
        AgentJsonW_KStr(out, "args", verb->args);
        AgentJsonW_KStr(out, "about", verb->about);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* As if the window was closed. `discard` is the editor's. */
static enum AgentVerbResult
answer_quit(struct AgentCtx* ctx)
{
    struct AgentJsonWriter* const out = Agent_ReplyBegin(ctx);

    ctx->app->quits = true;
    AgentJsonW_KBool(out, "quitting", 1);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/* ---- wait ---- */

enum WaitFor
{
    WAIT_FOR_FRAMES,
    WAIT_FOR_IDLE,
    WAIT_FOR_READY
};

static void
count_quiet_frames(struct App* shared)
{
    struct SnapshotQuestion const question = AgentVerbs_EmptyQuestion();
    struct GameSnapshot now;

    GameCore_TakeSnapshot(shared->core, &question, &now);
    if( strcmp(now.screen, "boot") == 0 || strcmp(now.screen, "connecting") == 0 ||
        now.map_is_loading || GameCore_GetTasksStopReason(shared->core) != TASKS_IDLE )
        shared->quiet_frames = 0;
    else
        shared->quiet_frames++;
    GameSnapshot_Free(&now);
}

static int
step_wait(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct AgentJsonWriter* out;
    bool done = ctx->frame >= op->until_frame;

    if( op->phase != WAIT_FOR_FRAMES )
    {
        count_quiet_frames(ctx->app);
        done = ctx->app->quiet_frames >= (op->phase == WAIT_FOR_READY ? 1 : QUIET_FRAMES);
        if( !done && ctx->now_ms >= op->deadline_ms )
        {
            Agent_ReplyError(ctx, "still waiting after %d ms", op->ints[0]);
            return 1;
        }
    }
    if( !done )
        return 0;
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KInt(out, "frames", ctx->frame - op->start_frame);
    AgentJsonW_KInt(out, "ms", (long long)(ctx->now_ms - op->start_ms));
    AgentJsonW_KInt(out, "frame", ctx->frame);
    Agent_ReplyEnd(ctx);
    return 1;
}

static enum AgentVerbResult
answer_wait(struct AgentCtx* ctx)
{
    struct AgentOp* op;
    char const* until = NULL;
    int frames = 0;
    int timeout_ms = 10000;

    if( Agent_ArgInt(ctx, "frames", &frames) < 0 || Agent_ArgString(ctx, "until", &until) < 0 ||
        Agent_ArgInt(ctx, "timeout_ms", &timeout_ms) < 0 )
        return AGENT_VERB_DONE;
    if( (frames > 0) == (until != NULL) )
    {
        Agent_ReplyError(ctx, "wait takes \"frames\" or \"until\"");
        return AGENT_VERB_DONE;
    }
    op = Agent_OpArm(ctx, step_wait, 0);
    op->until_frame = ctx->frame + frames;
    op->deadline_ms = ctx->now_ms + (uint64_t)timeout_ms;
    op->ints[0] = timeout_ms;
    op->phase = !until                        ? WAIT_FOR_FRAMES
                : strcmp(until, "ready") == 0 ? WAIT_FOR_READY
                                              : WAIT_FOR_IDLE;
    ctx->app->quiet_frames = 0;
    return AGENT_VERB_PENDING;
}

/* ---- the mouse ---- */

static void
answer_pointer(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct AgentJsonWriter* const out = Agent_ReplyBegin(ctx);
    int x;
    int y;

    Agent_PointerAt(ctx, &x, &y);
    AgentJsonW_KInt(out, "x", x);
    AgentJsonW_KInt(out, "y", y);
    AgentJsonW_KInt(out, "frame", ctx->frame);
    Agent_ReplyEnd(ctx);
}

static bool
read_point(
    struct AgentCtx* ctx,
    int* x,
    int* y,
    unsigned* mods)
{
    return Agent_NeedInt(ctx, "x", x) && Agent_NeedInt(ctx, "y", y) &&
           Agent_ArgMods(ctx, mods) >= 0 && Agent_NeedOnSurface(ctx, *x, *y);
}

static enum AgentVerbResult
push_mouse(struct AgentCtx* ctx)
{
    struct AgentOp* op;
    char const* action = "click";
    unsigned mods = 0;
    int button = TORIRSM_LEFT;
    int x;
    int y;

    if( !read_point(ctx, &x, &y, &mods) || Agent_ArgString(ctx, "action", &action) < 0 ||
        Agent_ArgButton(ctx, &button) < 0 )
        return AGENT_VERB_DONE;
    if( strcmp(action, "click") != 0 && strcmp(action, "double") != 0 &&
        strcmp(action, "move") != 0 && strcmp(action, "down") != 0 && strcmp(action, "up") != 0 )
    {
        Agent_ReplyError(ctx, "\"action\" is click, double, move, down or up, not \"%s\"", action);
        return AGENT_VERB_DONE;
    }
    op = Agent_ScriptArm(ctx, NULL, answer_pointer);
    Agent_ScriptModsDown(ctx, op, mods);
    if( action[0] == 'c' || strcmp(action, "double") == 0 )
        Agent_ScriptClick(op, button, x, y);
    else
        Agent_ScriptMove(op, x, y);
    if( strcmp(action, "double") == 0 )
    {
        Agent_ScriptFrames(op, 1);
        Agent_ScriptDown(op, button, x, y);
        Agent_ScriptFrames(op, 1);
        Agent_ScriptUp(op, button, x, y);
    }
    if( strcmp(action, "down") == 0 || strcmp(action, "up") == 0 )
        Agent_ScriptFrames(op, 1);
    if( strcmp(action, "down") == 0 )
        Agent_ScriptHoldDown(op, button, x, y);
    if( strcmp(action, "up") == 0 )
        Agent_ScriptUp(op, button, x, y);
    Agent_ScriptModsUp(ctx, op, mods);
    return AGENT_VERB_PENDING;
}

static enum AgentVerbResult
push_drag(struct AgentCtx* ctx)
{
    struct AgentOp* op;
    unsigned mods = 0;
    int button = TORIRSM_LEFT;
    int from[2];
    int to[2];
    int steps = 12;

    if( !Agent_NeedInts(ctx, "from", from, 2) || !Agent_NeedInts(ctx, "to", to, 2) ||
        Agent_ArgInt(ctx, "steps", &steps) < 0 || Agent_ArgButton(ctx, &button) < 0 ||
        Agent_ArgMods(ctx, &mods) < 0 || !Agent_NeedOnSurface(ctx, from[0], from[1]) )
        return AGENT_VERB_DONE;
    if( steps < 1 || steps > 600 )
    {
        Agent_ReplyError(ctx, "\"steps\" is 1..600, one a frame, not %d", steps);
        return AGENT_VERB_DONE;
    }
    op = Agent_ScriptArm(ctx, NULL, answer_pointer);
    Agent_ScriptModsDown(ctx, op, mods);
    Agent_ScriptMove(op, from[0], from[1]);
    Agent_ScriptFrames(op, 1);
    Agent_ScriptDown(op, button, from[0], from[1]);
    Agent_ScriptFrames(op, 1);
    for( int i = 1; i <= steps; i++ )
    {
        Agent_ScriptMove(
            op, from[0] + (to[0] - from[0]) * i / steps, from[1] + (to[1] - from[1]) * i / steps);
        Agent_ScriptFrames(op, 1);
    }
    /* What is dragged has caught up with the pointer when it is let go. */
    Agent_ScriptFrames(op, 1);
    Agent_ScriptUp(op, button, to[0], to[1]);
    Agent_ScriptModsUp(ctx, op, mods);
    return AGENT_VERB_PENDING;
}

static enum AgentVerbResult
push_wheel(struct AgentCtx* ctx)
{
    struct AgentOp* op;
    unsigned mods = 0;
    int notches;
    int x;
    int y;

    if( !read_point(ctx, &x, &y, &mods) || !Agent_NeedInt(ctx, "notches", &notches) )
        return AGENT_VERB_DONE;
    if( notches == 0 || abs(notches) > 200 )
    {
        Agent_ReplyError(ctx, "\"notches\" is -200..200 and not 0, not %d", notches);
        return AGENT_VERB_DONE;
    }
    op = Agent_ScriptArm(ctx, NULL, answer_pointer);
    Agent_ScriptModsDown(ctx, op, mods);
    Agent_ScriptMove(op, x, y);
    for( int i = 0; i < abs(notches); i++ )
    {
        Agent_ScriptFrames(op, 1);
        Agent_ScriptWheel(op, notches > 0 ? 1 : -1);
    }
    Agent_ScriptModsUp(ctx, op, mods);
    return AGENT_VERB_PENDING;
}

/* ---- the keys ---- */

/* "ctrl+shift+a". False: there is no such key. */
static bool
read_chord(
    char const* text,
    unsigned* mods,
    enum LibToriRS_KeyCode* key)
{
    static struct
    {
        char const* name;
        unsigned mod;
    } const k_mods[] = {
        { "ctrl+",  AGENT_MOD_CTRL  },
        { "shift+", AGENT_MOD_SHIFT },
        { "alt+",   AGENT_MOD_ALT   }
    };

    *mods = 0;
    for( size_t i = 0; i < sizeof(k_mods) / sizeof(k_mods[0]); )
    {
        size_t const length = strlen(k_mods[i].name);

        if( strncmp(text, k_mods[i].name, length) != 0 )
        {
            i++;
            continue;
        }
        *mods |= k_mods[i].mod;
        text += length;
        i = 0;
    }
    *key = LibToriRS_KeyCodeFromName(text);
    return *key != TORIRSK_UNKNOWN;
}

static enum AgentVerbResult
push_key(struct AgentCtx* ctx)
{
    struct AgentOp* op;
    char const* chord;
    char const* action = "tap";
    enum LibToriRS_KeyCode key;
    unsigned mods;
    int hold = 2;

    if( !Agent_NeedString(ctx, "chord", &chord) || Agent_ArgString(ctx, "action", &action) < 0 ||
        Agent_ArgInt(ctx, "hold", &hold) < 0 )
        return AGENT_VERB_DONE;
    if( !read_chord(chord, &mods, &key) || hold < 1 || hold > 600 )
    {
        Agent_ReplyError(ctx, "\"%s\", held for %d frames, is no key", chord, hold);
        return AGENT_VERB_DONE;
    }
    op = Agent_ScriptArm(ctx, NULL, NULL);
    if( strcmp(action, "tap") == 0 )
        Agent_ScriptModsDown(ctx, op, mods);
    if( strcmp(action, "up") != 0 )
        Agent_ScriptKeyDown(op, key, strcmp(action, "down") == 0);
    if( strcmp(action, "tap") == 0 )
        Agent_ScriptFrames(op, hold);
    if( strcmp(action, "down") != 0 )
        Agent_ScriptKeyUp(op, key, strcmp(action, "up") == 0);
    if( strcmp(action, "tap") == 0 )
        Agent_ScriptModsUp(ctx, op, mods);
    return AGENT_VERB_PENDING;
}

static void
answer_type(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct AgentJsonWriter* const out = Agent_ReplyBegin(ctx);

    AgentJsonW_KInt(out, "characters", op->ints[0]);
    Agent_ReplyEnd(ctx);
}

/* A letter a frame; a new line is the Return key, a tab the Tab key. */
static void
add_typed_text(
    struct AgentOp* op,
    char const* text)
{
    for( unsigned char const* at = (unsigned char const*)text; *at; at++ )
    {
        int const key = *at == '\n' ? TORIRSK_RETURN : *at == '\t' ? TORIRSK_TAB : TORIRSK_UNKNOWN;

        op->ints[0]++;
        if( key == TORIRSK_UNKNOWN )
            Agent_ScriptChar(op, *at);
        else
        {
            Agent_ScriptKeyDown(op, key, 0);
            Agent_ScriptFrames(op, 1);
            Agent_ScriptKeyUp(op, key, 0);
        }
        Agent_ScriptFrames(op, 1);
    }
}

static enum AgentVerbResult
push_text(struct AgentCtx* ctx)
{
    char const* text;

    if( !Agent_NeedString(ctx, "text", &text) )
        return AGENT_VERB_DONE;
    for( char const* at = text; *at; at++ )
        if( (unsigned char)*at > 126 || ((unsigned char)*at < 32 && *at != '\n' && *at != '\t') )
        {
            Agent_ReplyError(ctx, "\"text\" has a character that no key of this port has");
            return AGENT_VERB_DONE;
        }
    add_typed_text(Agent_ScriptArm(ctx, NULL, answer_type), text);
    return AGENT_VERB_PENDING;
}

/* ---- a picture ---- */

/* The next one: what the last verb did is in it. */
static int
step_screenshot(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct AgentJsonWriter* out;
    int width;
    int height;

    if( ctx->frame < op->until_frame )
        return 0;
    if( !PlatformX_SaveScreenshot(ctx->app->px, op->path, &width, &height) )
    {
        Agent_ReplyError(ctx, "there is no picture yet, or %s cannot be written", op->path);
        return 1;
    }
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "path", op->path);
    AgentJsonW_KInt(out, "w", width);
    AgentJsonW_KInt(out, "h", height);
    Agent_ReplyEnd(ctx);
    return 1;
}

static enum AgentVerbResult
answer_shot(struct AgentCtx* ctx)
{
    struct AgentOp* op;
    char const* path;

    if( !Agent_NeedString(ctx, "path", &path) )
        return AGENT_VERB_DONE;
    if( strlen(path) >= AGENT_OP_TEXT || !strstr(path, ".png") )
    {
        Agent_ReplyError(ctx, "\"path\" is that of a .png");
        return AGENT_VERB_DONE;
    }
    op = Agent_OpArm(ctx, step_screenshot, 0);
    op->until_frame = ctx->frame + 2;
    strcpy(op->path, path);
    return AGENT_VERB_PENDING;
}

/* ---- the window ---- */

static int
step_resize(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct SnapshotQuestion const question = AgentVerbs_EmptyQuestion();
    struct GameSnapshot now;
    struct AgentJsonWriter* out;

    if( ctx->frame < op->until_frame )
        return 0;
    GameCore_TakeSnapshot(ctx->app->core, &question, &now);
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KInt(out, "w", now.width);
    AgentJsonW_KInt(out, "h", now.height);
    Agent_ReplyEnd(ctx);
    GameSnapshot_Free(&now);
    return 1;
}

/* As if the user had dragged its corner. The answer is the canvas that came of it. */
static enum AgentVerbResult
answer_resize(struct AgentCtx* ctx)
{
    int width;
    int height;

    if( !Agent_NeedInt(ctx, "w", &width) || !Agent_NeedInt(ctx, "h", &height) )
        return AGENT_VERB_DONE;
    if( width <= 0 || height <= 0 )
    {
        Agent_ReplyError(ctx, "\"w\" and \"h\" are the size of the game's part of the window");
        return AGENT_VERB_DONE;
    }
    PlatformWindow_SetWindowSize(PlatformX_GetWindow(ctx->app->px), width, height);
    Agent_OpArm(ctx, step_resize, 0)->until_frame = ctx->frame + 4;
    return AGENT_VERB_PENDING;
}

struct AgentVerb const g_agent_verbs_core[] = {
    { "hello", "", 0, answer_hello, "Which client this is, and how large its canvas." },
    { "help", "", 0, answer_help, "Every verb with the arguments it takes." },
    { "wait",
     "frames until timeout_ms", 0,
     answer_wait, "So many frames, or until \"ready\" (it has started) or \"idle\" (nothing is loading)." },
    { "mouse",
     "x y action button mods", AGENT_VERB_INPUT,
     push_mouse, "A click, or a part of one." },
    { "drag", "from to steps button mods", AGENT_VERB_INPUT, push_drag, "Press, move, let go." },
    { "wheel",
     "x y notches mods", AGENT_VERB_INPUT,
     push_wheel, "Positive is away from the user." },
    { "key", "chord action hold", AGENT_VERB_INPUT, push_key, "\"ctrl+a\": tap, down or up." },
    { "type", "text", AGENT_VERB_INPUT, push_text, "To whoever has the keys." },
    { "shot", "path", 0, answer_shot, "The next picture as a PNG." },
    { "resize",
     "w h", AGENT_VERB_INPUT,
     answer_resize, "The window, as if its corner was dragged." },
    { "quit", "discard", 0, answer_quit, "As if the window was closed." },
    { 0 },
};

/* ---- the port ---- */

struct AgentPort*
AgentPort_Open(struct PlatformConfig const* config)
{
    struct AgentPort* port;
    struct AgentServer* server;

    assert(config);
    if( !config->agent_port || !AgentServer_PortTextOk(config->agent_port) )
        return NULL;
    server = AgentServer_Start(config->agent_port, config->agent_port_file);
    if( !server )
        return NULL;
    port = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*port));
    assert(port);
    port->server = server;
    return port;
}

void
AgentPort_Close(
    struct AgentPort* port,
    struct FrameLoop* loop)
{
    if( !port )
        return;
    assert(loop);
    AgentServer_Stop(port->server, GameCore_CommandBus(loop->core));
    ToriMem_Free(ToriMem_Process(), port);
}

bool
AgentPort_HandleRequests(
    struct AgentPort* port,
    struct FrameLoop* loop)
{
    if( !port )
        return true;
    assert(loop);
    port->shared.core = loop->core;
    port->shared.px = loop->px;
    AgentServer_Frame(
        port->server,
        &port->shared,
        GameCore_CommandBus(loop->core),
        PlatformX_GetWindow(loop->px));
    return !port->shared.quits;
}
