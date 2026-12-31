#include "game/cs2_call.h"

#include "cs2vm2/cs2_opcode_meta.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_host.h"
#include "cs2vm2/cs2vm2_script.h"
#include "engine/cache_provider.h"
#include "game/cs2_outbox.h"
#include "game/cs2_records.h"
#include "game/rs_cs2_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "perf/long_frame.h"
#include "task/task_runner.h"
#include "telemetry/telemetry.h"
#include "ui/uitree.h"
#include "ui/uitree_if_events.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* A hook a script installs keeps as many strings as a call takes: a script with
 * nine operation labels (150) installs one with nine. */
_Static_assert(RS_CS2_CALL_STRS_MAX == CS2VM_SETON_STR_ARG_MAX, "a call and a set-on request keep the same strings");
_Static_assert(RS_CS2_CALL_STRS_MAX == UITREE_HOOK_STR_ARG_MAX, "a call and a stored hook keep the same strings");

/* What the script sees of the event that ran it: what the host held when the
 * call was made or raised. Two keys typed in one frame raise two scripts, and
 * each reads its own. */
struct CS2Event
{
    int key_typed;
    int key_pressed;
    int mouse_x;
    int mouse_y;
    int op_index;
    int op_subindex;
    int drag_target_id;
    int drag_target_child_index;
};

/* A call with everything it needs settled: the widgets it was made for, not
 * their ids, which another widget may hold by the time it runs. */
struct CS2Bound
{
    struct RS_CS2Call call;
    struct CS2Event event;
    struct UITreeNodeRef component;
    struct UITreeNodeRef dot;
};

static struct CS2Event
cs2_event_of(struct RS_CS2Host const* host)
{
    return (struct CS2Event){
        .key_typed = host->event_key_typed,
        .key_pressed = host->event_key_pressed,
        .mouse_x = host->event_mouse_x,
        .mouse_y = host->event_mouse_y,
        .op_index = host->event_op_index,
        .op_subindex = host->event_op_subindex,
        .drag_target_id = host->event_drag_target_id,
        .drag_target_child_index = host->event_drag_target_child_index,
    };
}

/* A script reads its strings by position, so one past the cap does not lose a
 * label: every argument after it arrives as "". Said once a script, and only
 * when something is lost (a caller may fill unused slots with ""). */
static void
cs2_say_lost_strings(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call)
{
    int const room = (int)(sizeof(host->said_lost_strings) / sizeof(host->said_lost_strings[0]));
    int lost = 0;

    for( int i = RS_CS2_CALL_STRS_MAX; i < call->str_count; i++ )
        if( call->strs[i] && call->strs[i][0] != '\0' )
            lost = 1;
    for( int i = 0; i < host->said_lost_strings_count; i++ )
        if( host->said_lost_strings[i] == call->script_id )
            return;
    if( !lost )
        return;
    if( host->said_lost_strings_count < room )
        host->said_lost_strings[host->said_lost_strings_count++] = call->script_id;
    TORIRS_LOG(
        "cs2: clientscript %d passed %d string arguments; only the first %d are kept and the rest "
        "arrive as \"\" (RS_CS2_CALL_STRS_MAX)\n",
        call->script_id,
        call->str_count,
        RS_CS2_CALL_STRS_MAX);
}

/* The settings panel's display dropdown: its script leaves early when the mode
 * is already of the same class, and the server must still be told. */
static void
cs2_note_client_mode(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call)
{
    if( host->script_settings_client_mode <= 0 || call->script_id != host->script_settings_client_mode ||
        call->count < 1 )
        return;
    if( call->ints[0] < 0 || call->ints[0] > 2 )
        return;
    host->client_layout_mode = call->ints[0];
    host->client_layout_dirty = true;
}

static void
cs2_trace_call(struct RS_CS2Call const* call)
{
    static int on = -1;

    if( on < 0 )
        on = ToriTelemetry_DebugEnv("TORIRS_CC_DEBUG") != NULL;
    if( on )
        TORIRS_LOG(
            "CS2RUN script=%d com=%d|%d\n",
            call->script_id,
            (call->component_id >> 16) & 0xffff,
            call->component_id & 0xffff);
}

static struct CS2Bound
cs2_bind(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call)
{
    struct CS2Bound b = { .call = *call, .event = cs2_event_of(host) };

    assert(host->provider);
    assert(host->tree);
    assert(call->count >= 0);
    assert(call->count == 0 || call->ints);
    assert(call->str_count == 0 || call->strs);
    assert(call->long_mask == 0 || call->longs);
    if( b.call.count > RS_CS2_CALL_ARGS_MAX )
        b.call.count = RS_CS2_CALL_ARGS_MAX;
    if( b.call.str_count > RS_CS2_CALL_STRS_MAX )
    {
        cs2_say_lost_strings(host, call);
        b.call.str_count = RS_CS2_CALL_STRS_MAX;
    }
    if( b.call.dot_component_id < 0 )
        b.call.dot_component_id = b.call.component_id;
    b.component = UITree_RefAt(host->tree, UITree_FindByComponentId(host->tree, b.call.component_id));
    b.dot = UITree_RefAt(host->tree, UITree_FindByComponentId(host->tree, b.call.dot_component_id));
    cs2_note_client_mode(host, &b.call);
    cs2_trace_call(&b.call);
    return b;
}

/* ---- the arguments -------------------------------------------------------- */

/*
 * `event_com`: the component's ADDRESS. For a child a script made that is its
 * parent's, and `event_comsubid` the child's index under it -- the pair the
 * cache's scripts give straight back to cc_find:
 *
 *     cc_setonvartransmit("script409(event_com, event_comsubid){var661}")
 *     [clientscript,script409](component $com, int $sub)
 *         if (cc_find($com, $sub) = ^true) { ~script410; }
 */
static int
cs2_event_component(
    struct UITree const* tree,
    int component_id)
{
    int32_t const node = UITree_FindByComponentId(tree, component_id);
    int32_t parent;

    if( node < 0 || !UITree_CompDynamic(tree, node) )
        return component_id;
    parent = UITree_CompParent(tree, node);
    if( parent < 0 || (uint32_t)parent >= tree->component_count )
        return component_id;
    return UITree_CompComponentId(tree, parent);
}

static int
cs2_event_component_sub(
    struct UITree const* tree,
    int component_id)
{
    int32_t const node = UITree_FindByComponentId(tree, component_id);

    if( node < 0 || !UITree_CompDynamic(tree, node) )
        return -1;
    return UITree_CompDynamicChildIndex(tree, node);
}

/* An int argument, or what the event name it stands for is now. */
static int
cs2_int_argument(
    struct UITree const* tree,
    struct CS2Bound const* b,
    int value)
{
    switch( value )
    {
    case CS2VM_SCRIPT_ARG_WIDGET_ID:
        return cs2_event_component(tree, b->call.component_id);
    case CS2VM_SCRIPT_ARG_WIDGET_CHILD_INDEX:
        return cs2_event_component_sub(tree, b->call.component_id);
    case CS2VM_SCRIPT_ARG_OP_INDEX:
        return b->event.op_index;
    case CS2VM_SCRIPT_ARG_OP_SUBINDEX:
        return b->event.op_subindex;
    case CS2VM_SCRIPT_ARG_MOUSE_X:
        return b->event.mouse_x;
    case CS2VM_SCRIPT_ARG_MOUSE_Y:
        return b->event.mouse_y;
    case CS2VM_SCRIPT_ARG_DRAG_TARGET_ID:
        return b->event.drag_target_id;
    case CS2VM_SCRIPT_ARG_DRAG_TARGET_CHILD_INDEX:
        return b->event.drag_target_child_index;
    /* The key CODE and the typed CHARACTER, named the other way round from
     * OSRS at both ends (struct LibToriRS_KeyEvent). */
    case CS2VM_SCRIPT_ARG_KEY_TYPED:
        return b->event.key_typed;
    case CS2VM_SCRIPT_ARG_KEY_PRESSED:
        return b->event.key_pressed;
    default:
        return value;
    }
}

/* `event_opbase` is the one event name that is a string: it is passed as those
 * letters, and becomes the component's op base. The friends rows pass it to
 * the script that opens the private message prompt. */
static char const*
cs2_string_argument(
    struct UITree const* tree,
    struct CS2Bound const* b,
    char const* text)
{
    int32_t node;

    if( !text )
        return "";
    if( text[0] != 'e' || strcmp(text, "event_opbase") != 0 )
        return text;
    node = UITree_FindByComponentId(tree, b->call.component_id);
    return node >= 0 ? UITree_MenuOption(tree, node).text : text;
}

/* Ints, strings and longs each fill their own kind of local, in order. */
static void
cs2_fill_locals(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2Bound const* b)
{
    struct RS_CS2Call const* call = &b->call;
    int ints = 0;
    int strs = 0;
    int longs = 0;

    for( int i = 0; i < call->count; i++ )
    {
        uint64_t const bit = (uint64_t)1 << i;

        if( call->long_mask & bit )
            (void)CS2VM2_SetLongCurrentFrameLocal(thread, longs++, call->longs[i]);
        else if( call->str_mask & bit )
        {
            char const* text = strs < call->str_count ? cs2_string_argument(host->tree, b, call->strs[strs]) : "";
            (void)CS2VM2_SetStringCurrentFrameLocal(thread, strs++, text);
        }
        else
            CS2VM2_SetIntCurrentFrameLocal(thread, ints++, cs2_int_argument(host->tree, b, call->ints[i]));
    }
}

/* ---- the run -------------------------------------------------------------- */

/* TORIRS_CS2_DUMP_SCRIPT=<id>: that script's instructions, once, when any
 * script first starts. */
static void
cs2_dump_script_once(struct CacheProvider* provider)
{
    static int done;
    char const* want;
    struct CS2VM2_Script* script;

    if( done )
        return;
    done = 1;
    want = getenv("TORIRS_CS2_DUMP_SCRIPT");
    if( !want )
        return;
    script = CacheProvider_ClientScriptGet(provider, atoi(want));
    if( !script )
        return;
    TORIRS_LOG(
        "== DUMP script %d (ops=%d int_args=%d str_args=%d local_ints=%d) ==\n",
        script->script_id,
        script->op_count,
        script->int_argument_count,
        script->string_argument_count,
        script->local_int_count);
    for( int pc = 0; pc < script->op_count; pc++ )
        TORIRS_ERR(
            "  pc=%d wire=%d %s operand=%d str=%s\n",
            pc,
            CS2VM2_DialectWireOf(script->dialect, script->opcodes[pc]),
            CS2_OpCode_String(script->opcodes[pc]),
            script->int_operands ? script->int_operands[pc] : 0,
            script->string_operands && script->string_operands[pc] ? script->string_operands[pc] : "(null)");
}

/* The bytecode around the instruction that failed (TORIRS_CS2_DUMP_FULL: all of
 * it). An opcode that leaves the stack wrong is only noticed a few later. */
static void
cs2_report_window(
    struct CacheProvider* provider,
    struct CS2VM2_Thread const* thread)
{
    struct CS2VM2_Script const* script = CacheProvider_ClientScriptPeek(provider, thread->last_error_script_id);
    int const full = getenv("TORIRS_CS2_DUMP_FULL") != NULL;
    int from;
    int to;

    if( !script )
        return;
    from = full ? 0 : thread->last_error_pc - 24;
    to = full ? script->op_count - 1 : thread->last_error_pc + 2;
    TORIRS_LOG(
        "  script %d: int_args=%d str_args=%d int_locals=%d str_locals=%d ops=%d\n",
        script->script_id,
        script->int_argument_count,
        script->string_argument_count,
        script->local_int_count,
        script->local_string_count,
        script->op_count);
    for( int pc = from < 0 ? 0 : from; pc < script->op_count && pc <= to; pc++ )
        TORIRS_ERR(
            "  pc=%d wire=%d %s operand=%d str=%s\n",
            pc,
            CS2VM2_DialectWireOf(script->dialect, script->opcodes[pc]),
            CS2_OpCode_String(script->opcodes[pc]),
            script->int_operands ? script->int_operands[pc] : 0,
            script->string_operands && script->string_operands[pc] ? script->string_operands[pc] : "(null)");
}

/* The stack depths and the call chain matter as much as the instruction: a push
 * that fails is a FULL stack, and the script that leaked is a caller. */
static void
cs2_report_error(
    struct CacheProvider* provider,
    struct CS2VM2_Thread const* thread,
    int script_id,
    int component_id)
{
    TORIRS_ERR(
        "cs2: script %d failed at %s pc %d (invoked as script %d for component 0x%x)\n",
        thread->last_error_script_id,
        CS2_OpCode_String(thread->last_error_opcode),
        thread->last_error_pc,
        script_id,
        (unsigned)component_id);
    TORIRS_LOG(
        "  stack: ints=%d/%d strs=%d/%d frames=%d\n",
        thread->ints_stack_top,
        CS2VM_STACK_MAX,
        thread->strs_stack_top,
        CS2VM_STACK_MAX,
        thread->frame_sp);
    for( int f = thread->frame_sp - 1; f >= 0; f-- )
        TORIRS_LOG(
            "  frame[%d]: script %d pc %d\n",
            f,
            thread->frames[f]->script ? thread->frames[f]->script->script_id : -1,
            thread->frames[f]->pc);
    cs2_report_window(provider, thread);
}

static void
cs2_thread_run(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int script_id,
    int component_id)
{
    struct CS2VM2_ThreadError error;
    enum CS2VM2_ThreadStatus status;
    uint64_t const started = LongFrame_Now();

    /* Who writes a widget, for the traces that say so. */
    host->trace_script_id = script_id;
    status = CS2VM2_ThreadRun(thread, &error);
    host->trace_script_id = -1;
    LongFrame_Cs2Run(started);
    if( status == CS2VM2_THREAD_ERROR )
        cs2_report_error(host->provider, thread, script_id, component_id);
}

/* Is there a widget the call was made for that has gone? */
static int
cs2_component_gone(
    struct RS_CS2Host const* host,
    struct CS2Bound const* b)
{
    if( b->call.component_id >= 0 && UITree_ResolveRef(host->tree, b->component) < 0 )
        return 1;
    return b->call.dot_component_id >= 0 && UITree_ResolveRef(host->tree, b->dot) < 0;
}

static void
cs2_run(
    struct RS_CS2Host* host,
    struct CS2Bound const* b)
{
    int const script_id = b->call.script_id;
    int const component_id = b->call.component_id;
    int const dot_component_id = b->call.dot_component_id;
    struct CS2VM2_Script* script = b->call.script;
    struct CS2VM2_Thread* thread;
    struct CS2VM2* vm;

    assert(!host->script_running);
    if( cs2_component_gone(host, b) )
        return;
    if( b->call.subject )
    {
        assert(host->tables);
        RS_ClientOpActiveSet(
            &host->tables->clientop, (enum RS_ClientOpKind)b->call.subject->kind, b->call.subject);
    }
    if( !script && script_id > 0 )
        script = CacheProvider_ClientScriptGet(host->provider, script_id);
    if( !script )
    {
        /* As the reference's runScript on a script that is not there. */
        TORIRS_ERR("cs2: the cache has no script %d\n", script_id);
        return;
    }
    cs2_dump_script_once(host->provider);

    host->script_running = true;
    /* The reference's too: an op's script forgets the close asked for by the
     * script that picked the op. */
    host->close_at_end = false;
    vm = CS2VM2_Acquire(host->vms);
    CS2VM2_BindHost(vm, host, RS_CS2Host_Exec);
    thread = CS2VM2_ThreadMain(vm);
    CS2VM2_ThreadSetCanvas(
        thread, host->viewport_w > 0 ? host->viewport_w : 765, host->viewport_h > 0 ? host->viewport_h : 503);
    CS2VM2_ThreadSetWindowMode(thread, host->window_mode, host->default_window_mode);
    CS2VM2_ThreadStart(thread, script);
    cs2_fill_locals(host, thread, b);
    /* From here on `b` may be gone: a script that raises another can move the
     * list this call was raised on. */
    CS2VM2_SetActiveAndDotComponentId(thread, component_id);
    if( dot_component_id != component_id )
        thread->dot_component_id = dot_component_id;
    LongFrame_Count(LONG_FRAME_CS2_RUNS, 1);
    RS_CS2Host_ScriptStarted(host, thread, component_id);
    cs2_thread_run(host, thread, script->script_id, component_id);
    CS2VM2_Release(vm);
    host->script_running = false;
    RS_CS2_ScriptEnd(host);
}

struct RS_CS2Call
RS_CS2_CallMake(
    int script_id,
    int component_id)
{
    return (struct RS_CS2Call){
        .script_id = script_id,
        .component_id = component_id,
        .dot_component_id = component_id,
    };
}

void
RS_CS2_Call(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call)
{
    struct CS2Bound b;

    assert(host);
    assert(call);
    b = cs2_bind(host, call);
    cs2_run(host, &b);
}

/* Run node `node`'s hook of that kind now, if it has one. */
static void
cs2_call_hook(
    struct RS_CS2Host* host,
    int32_t node,
    enum UITreeHookKind kind)
{
    struct UITreeRuntimeScriptHook const hook = UITree_Hook(host->tree, node, kind);
    struct RS_CS2Call call = RS_CS2_CallMake(hook.script_id, UITree_CompComponentId(host->tree, node));
    char const* strs[RS_CS2_CALL_STRS_MAX];
    int ints[UITREE_HOOK_ARG_MAX];

    if( call.component_id < 0 || call.script_id <= 0 )
        return;
    UITree_HookStrArgv(&hook, strs, RS_CS2_CALL_STRS_MAX);
    call.count = UITree_HookArgsCopy(&hook, ints, UITREE_HOOK_ARG_MAX);
    call.ints = ints;
    call.str_mask = hook.str_mask;
    call.strs = strs;
    call.str_count = hook.str_argc;
    RS_CS2_Call(host, &call);
}

/* ---- the end of a script ------------------------------------------------- */

/* Each level is an op whose own script picked an op. The reference has no limit
 * and dies of it. */
#define CS2_PICKED_OPS_DEEPEST 64

struct CS2PickedOp
{
    struct UITreeNodeRef widget;
    int obj_id;
    int op_index;
};

void
RS_CS2_PickOp(
    struct RS_CS2Host* host,
    int32_t node,
    int op_index)
{
    struct CS2PickedOp* op;

    assert(host);
    assert(host->tree);
    assert(node >= 0);
    op = (struct CS2PickedOp*)RS_CS2Records_Push(&host->picked_ops, sizeof(*op));
    op->widget = UITree_RefAt(host->tree, node);
    op->obj_id = UITree_CompItemId(host->tree, node);
    op->op_index = op_index;
    if( !host->script_running )
        RS_CS2_ScriptEnd(host);
}

/* deob Statics.method3476: the widget's on-op script to its end, then the
 * packet. What the packet says of the widget is read first: the script may
 * delete it, and the reference still holds the object. */
static void
cs2_run_picked_op(
    struct RS_CS2Host* host,
    struct CS2PickedOp const* op)
{
    int32_t const node = UITree_ResolveRef(host->tree, op->widget);
    int const op_index = host->event_op_index;
    int const op_subindex = host->event_op_subindex;
    struct RS_CS2WidgetOp out;

    if( node < 0 )
        return;
    memset(&out, 0, sizeof(out));
    out.component_id = UITree_CompComponentId(host->tree, node);
    UIIfEventTable_ButtonTarget(host->tree, out.component_id, &out.target, &out.sub);
    out.obj_id = op->obj_id;
    out.click_mask = (unsigned)UITree_CompClickMask(host->tree, node);
    out.op_index = op->op_index;

    host->event_op_index = op->op_index;
    host->event_op_subindex = 0;
    cs2_call_hook(host, node, UITREE_HOOK_ON_OP);
    host->event_op_index = op_index;
    host->event_op_subindex = op_subindex;

    if( op->op_index >= 1 && op->op_index <= 10 )
        RS_CS2_OutPush(&host->outbox, RS_CS2_OUT_WIDGET_OP, &out);
}

void
RS_CS2_ScriptEnd(struct RS_CS2Host* host)
{
    assert(host);
    assert(!host->script_running);
    assert(host->picked_ops_depth < CS2_PICKED_OPS_DEEPEST);
    host->picked_ops_depth++;
    while( host->picked_ops.count > 0 )
    {
        struct CS2PickedOp const op = *(struct CS2PickedOp const*)RS_CS2Records_Head(&host->picked_ops);

        RS_CS2Records_Drop(&host->picked_ops);
        cs2_run_picked_op(host, &op);
    }
    if( host->close_at_end )
    {
        host->close_at_end = false;
        RS_CS2_OutPush(&host->outbox, RS_CS2_OUT_CLOSE_MODAL, NULL);
    }
    host->picked_ops_depth--;
}

/* ---- raised --------------------------------------------------------------- */

enum CS2RaisedKind
{
    CS2_RAISED_CALL,
    CS2_RAISED_TIMER,
    CS2_RAISED_TRANSMIT,
};

/* What a record starts with; the argument arrays follow it, longs first, then
 * the ints, the string lengths and the strings with their NULs. */
struct CS2Record
{
    uint8_t kind;
    uint8_t has_subject;
    uint8_t unhidden_only;
    uint8_t channel;
    /* The last task posted on the main queue before this was raised. */
    uint64_t after;
    int* join;
    struct CS2Bound bound; /* CALL; its pointers are set when it is read back */
    struct RS_ClientOpContext subject;
    struct UITreeNodeRef timer;
    int id_count; /* TRANSMIT: that many ints */
};

static struct CS2Record*
cs2_raised_push(
    struct RS_CS2Host* host,
    enum CS2RaisedKind kind,
    size_t extra)
{
    struct CS2Record* rec;

    assert(host->main_queue);
    rec = (struct CS2Record*)RS_CS2Records_Push(&host->raised, sizeof(*rec) + extra);
    rec->kind = (uint8_t)kind;
    rec->after = TaskRunner_Posted(host->main_queue);
    host->main_queue->frame_settle_pending = 1;
    return rec;
}

void
RS_CS2_Raise(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call,
    int* join)
{
    struct CS2Bound b;
    struct CS2Record* rec;
    size_t extra;
    uint8_t* at;

    assert(host);
    assert(call);
    b = cs2_bind(host, call);
    extra = (size_t)b.call.count * (sizeof(int) + (b.call.long_mask ? sizeof(int64_t) : 0));
    for( int i = 0; i < b.call.str_count; i++ )
        extra += (b.call.strs[i] ? strlen(b.call.strs[i]) : 0) + 1;
    rec = cs2_raised_push(host, CS2_RAISED_CALL, extra);
    rec->bound = b;
    if( call->subject )
    {
        assert(call->subject->kind >= 0);
        rec->subject = *call->subject;
        rec->has_subject = 1;
    }
    at = (uint8_t*)(rec + 1);
    if( b.call.long_mask )
    {
        memcpy(at, b.call.longs, (size_t)b.call.count * sizeof(int64_t));
        at += (size_t)b.call.count * sizeof(int64_t);
    }
    if( b.call.count > 0 )
        memcpy(at, b.call.ints, (size_t)b.call.count * sizeof(int));
    at += (size_t)b.call.count * sizeof(int);
    for( int i = 0; i < b.call.str_count; i++ )
    {
        char const* text = b.call.strs[i] ? b.call.strs[i] : "";
        size_t const len = strlen(text) + 1;
        memcpy(at, text, len);
        at += len;
    }
    rec->join = join;
    if( join )
        (*join)++;
}

void
RS_CS2_RaiseTimer(
    struct RS_CS2Host* host,
    int32_t node_index)
{
    assert(host);
    assert(host->tree);
    cs2_raised_push(host, CS2_RAISED_TIMER, 0)->timer = UITree_RefAt(host->tree, node_index);
}

void
RS_CS2_RaiseTransmit(
    struct RS_CS2Host* host,
    enum RS_CS2TransmitChannel channel,
    int unhidden_only,
    int const* ids,
    int id_count)
{
    struct CS2Record* rec;

    assert(host);
    assert(id_count == 0 || ids);
    assert(id_count <= RS_CS2_HOST_VAR_CHANGED_MAX);
    rec = cs2_raised_push(host, CS2_RAISED_TRANSMIT, (size_t)id_count * sizeof(int));
    rec->channel = (uint8_t)channel;
    rec->unhidden_only = unhidden_only != 0;
    rec->id_count = id_count;
    if( id_count > 0 )
        memcpy(rec + 1, ids, (size_t)id_count * sizeof(int));
}

/* The arguments are read out of the record before the script starts, so the
 * record may move under the script. */
static void
cs2_run_raised_call(
    struct RS_CS2Host* host,
    struct CS2Record* rec)
{
    char const* strs[RS_CS2_CALL_STRS_MAX];
    struct CS2Bound b = rec->bound;
    uint8_t const* at = (uint8_t const*)(rec + 1);

    if( b.call.long_mask )
    {
        b.call.longs = (int64_t const*)(void const*)at;
        at += (size_t)b.call.count * sizeof(int64_t);
    }
    b.call.ints = (int const*)(void const*)at;
    at += (size_t)b.call.count * sizeof(int);
    for( int i = 0; i < b.call.str_count; i++ )
    {
        strs[i] = (char const*)at;
        at += strlen(strs[i]) + 1;
    }
    b.call.strs = strs;
    b.call.subject = rec->has_subject ? &rec->subject : NULL;
    cs2_run(host, &b);
}

static void
cs2_run_raised_timer(
    struct RS_CS2Host* host,
    struct UITreeNodeRef ref)
{
    int32_t const node = UITree_ResolveRef(host->tree, ref);

    /* Cleared since the pass: the reference would not have fired it either. */
    if( node >= 0 )
        cs2_call_hook(host, node, UITREE_HOOK_ON_TIMER);
}

static void
cs2_run_raised_transmit(
    struct RS_CS2Host* host,
    struct CS2Record const* rec)
{
    int ids[RS_CS2_HOST_VAR_CHANGED_MAX];

    memcpy(ids, rec + 1, (size_t)rec->id_count * sizeof(int));
    RS_CS2_TransmitPass(
        host, (enum RS_CS2TransmitChannel)rec->channel, rec->unhidden_only, ids, rec->id_count);
}

static char const*
cs2_record_name(struct CS2Record const* rec)
{
    static char const* const k_pass[][2] = {
        [RS_CS2_TRANSMIT_INV] = { "CS2InvTransmitPass",  "CS2InvTransmitUnhidePass"  },
        [RS_CS2_TRANSMIT_VAR] = { "CS2VarTransmitPass",  "CS2VarTransmitUnhidePass"  },
        [RS_CS2_TRANSMIT_STAT] = { "CS2StatTransmitPass", "CS2StatTransmitUnhidePass" },
    };

    if( rec->kind == CS2_RAISED_TRANSMIT )
        return k_pass[rec->channel][rec->unhidden_only];
    return rec->kind == CS2_RAISED_TIMER ? "CS2Timer" : "CS2Call";
}

/* TORIRS_TASK_ORDER (task_order.h): `rec` has its turn on the main queue. */
static void
cs2_raised_order(
    struct RS_CS2Host const* host,
    struct CS2Record const* rec)
{
    struct TaskOrder const* const order = host->main_queue->prof.order;
    char name[48];

    if( !TASK_PROFILING || !order )
        return;
    if( rec->kind == CS2_RAISED_CALL )
        snprintf(name, sizeof(name), "%s:%d", cs2_record_name(rec), rec->bound.call.script_id);
    else
        snprintf(name, sizeof(name), "%s", cs2_record_name(rec));
    TaskOrder_Step(order, "main", "done", name);
}

int
RS_CS2_RunNextRaised(
    struct RS_CS2Host* host,
    uint64_t before)
{
    struct CS2Record* rec;
    int* join;

    assert(host);
    if( host->raised.count == 0 )
        return 0;
    rec = (struct CS2Record*)RS_CS2Records_Head(&host->raised);
    if( rec->after >= before )
        return 0;
    join = rec->join;
    cs2_raised_order(host, rec);
    LongFrame_TaskBegin(cs2_record_name(rec));
    if( rec->kind == CS2_RAISED_TIMER )
        cs2_run_raised_timer(host, rec->timer);
    else if( rec->kind == CS2_RAISED_TRANSMIT )
        cs2_run_raised_transmit(host, rec);
    else
        cs2_run_raised_call(host, rec);
    LongFrame_TaskEnd();
    RS_CS2Records_Drop(&host->raised);
    if( join )
        (*join)--;
    return 1;
}

int
RS_CS2_RaisedCount(struct RS_CS2Host const* host)
{
    assert(host);
    return host->raised.count;
}

static struct CS2Record const*
cs2_raised_at(
    struct RS_CS2Host const* host,
    int index)
{
    assert(host);
    return (struct CS2Record const*)RS_CS2Records_At(&host->raised, index);
}

int
RS_CS2_RaisedScript(
    struct RS_CS2Host const* host,
    int index)
{
    struct CS2Record const* rec = cs2_raised_at(host, index);

    return rec->kind == CS2_RAISED_CALL ? rec->bound.call.script_id : 0;
}

char const*
RS_CS2_RaisedName(
    struct RS_CS2Host const* host,
    int index)
{
    return cs2_record_name(cs2_raised_at(host, index));
}
