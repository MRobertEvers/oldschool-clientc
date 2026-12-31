/* One script: its arguments, and its run. */
#include "scripts/scripts.h"

#include "cs2vm2/cs2_opcode_meta.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_runtime.h"
#include "cs2vm2/cs2vm2_script.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Some numbers in a hook's arguments stand for what ran it. */
static int
resolve_int_argument(
    struct ScriptsEvent const* event,
    int value)
{
    switch( value )
    {
    case CS2VM_SCRIPT_ARG_WIDGET_ID:
        return event->component;
    case CS2VM_SCRIPT_ARG_WIDGET_CHILD_INDEX:
        return event->child;
    case CS2VM_SCRIPT_ARG_OP_INDEX:
        return event->op;
    case CS2VM_SCRIPT_ARG_OP_SUBINDEX:
        return event->sub_op;
    case CS2VM_SCRIPT_ARG_MOUSE_X:
        return event->mouse_x;
    case CS2VM_SCRIPT_ARG_MOUSE_Y:
        return event->mouse_y;
    case CS2VM_SCRIPT_ARG_DRAG_TARGET_ID:
        return event->drop_component;
    case CS2VM_SCRIPT_ARG_DRAG_TARGET_CHILD_INDEX:
        return event->drop_child;
    /* v3 has the two named the other way round. */
    case CS2VM_SCRIPT_ARG_KEY_TYPED:
        return event->key_code;
    case CS2VM_SCRIPT_ARG_KEY_PRESSED:
        return event->key_char;
    default:
        return value;
    }
}

static char const*
resolve_string_argument(
    struct ScriptsEvent const* event,
    char const* text)
{
    if( !text )
        return "";
    if( text[0] != 'e' || strcmp(text, "event_opbase") != 0 )
        return text;
    return event->option ? event->option : text;
}

static void
fill_locals(
    struct CS2VM2_Thread* thread,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event)
{
    int ints = 0;
    int strs = 0;
    int longs = 0;

    assert(call->count <= RS_CS2_CALL_ARGS_MAX);
    assert(call->count == 0 || call->ints);
    for( int i = 0; i < call->count; i++ )
    {
        uint64_t const bit = (uint64_t)1 << i;

        if( call->long_mask & bit )
            (void)CS2VM2_SetLongCurrentFrameLocal(thread, longs++, call->longs[i]);
        else if( call->str_mask & bit )
        {
            char const* const text =
                strs < call->str_count ? resolve_string_argument(event, call->strs[strs]) : "";

            (void)CS2VM2_SetStringCurrentFrameLocal(thread, strs++, text);
        }
        else
            CS2VM2_SetIntCurrentFrameLocal(
                thread, ints++, resolve_int_argument(event, call->ints[i]));
    }
}

/* ---- the run ---- */

/* v3's VM stops one after CS2VM_MAX_CYCLES instructions, and has no operation to name then. The
 * next one would hang the client as long again, so it ends here, in every build. */
static void
abort_on_endless_script(
    struct CS2VM2_Thread const* thread,
    struct RS_CS2Call const* call)
{
    if( thread->last_error_opcode != -1 )
        return;
    TORIRS_ERR(
        "fatal: script %d does not end: %d instructions, now at pc %d of script %d (for component "
        "0x%x)\n",
        call->script_id,
        CS2VM_MAX_CYCLES,
        thread->last_error_pc,
        thread->last_error_script_id,
        (unsigned)call->component_id);
    fflush(stderr);
    abort();
}

static void
log_script_error(
    struct CS2VM2_Thread const* thread,
    struct RS_CS2Call const* call)
{
    TORIRS_ERR(
        "script %d failed at %s, pc %d (run as script %d for component 0x%x)\n",
        thread->last_error_script_id,
        CS2_OpCode_String(thread->last_error_opcode),
        thread->last_error_pc,
        call->script_id,
        (unsigned)call->component_id);
    for( int f = thread->frame_sp - 1; f >= 0; f-- )
        TORIRS_LOG(
            "  in script %d, pc %d\n",
            thread->frames[f]->script ? thread->frames[f]->script->script_id : -1,
            thread->frames[f]->pc);
}

struct CS2VM2*
Scripts_BeginRun(
    struct Scripts* s,
    struct CS2VM2_Script* script,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event,
    struct ScriptsWindow const* window)
{
    struct CS2VM2* const vm = CS2VM2_Acquire(s->vms);
    struct CS2VM2_Thread* const thread = CS2VM2_ThreadMain(vm);

    assert(script);
    assert(call);
    assert(event);
    CS2VM2_BindHost(vm, s->user, s->exec);
    CS2VM2_ThreadSetCanvas(thread, window->width, window->height);
    CS2VM2_ThreadSetWindowMode(thread, window->mode, window->default_mode);
    CS2VM2_ThreadStart(thread, script);
    fill_locals(thread, call, event);
    CS2VM2_SetActiveAndDotComponentId(thread, call->component_id);
    thread->dot_component_id =
        call->dot_component_id >= 0 ? call->dot_component_id : call->component_id;
    return vm;
}

void
Scripts_RunPrepared(
    struct Scripts* s,
    struct CS2VM2* vm,
    struct RS_CS2Call const* call)
{
    struct CS2VM2_Thread* const thread = CS2VM2_ThreadMain(vm);
    struct CS2VM2_ThreadError error;

    if( CS2VM2_ThreadRun(thread, &error) == CS2VM2_THREAD_ERROR )
    {
        abort_on_endless_script(thread, call);
        log_script_error(thread, call);
    }
    CS2VM2_Release(vm);
    s->run_count++;
}

int
Scripts_CallWithInt(
    struct Scripts const* s,
    struct CS2VM2_Script* script,
    int value)
{
    struct CS2VM2* const vm = CS2VM2_Acquire(s->vms);
    struct CS2VM2_Thread* const thread = CS2VM2_ThreadMain(vm);
    struct CS2VM2_ThreadError error;
    int answer = 0;

    assert(script);
    CS2VM2_BindHost(vm, s->user, s->exec);
    CS2VM2_ThreadStart(thread, script);
    CS2VM2_SetIntCurrentFrameLocal(thread, 0, value);
    if( CS2VM2_ThreadRun(thread, &error) != CS2VM2_THREAD_DONE ||
        CS2VM2_PopInt(thread, &answer) != CS2VM_EXECNO_OK )
    {
        abort_on_endless_script(thread, &(struct RS_CS2Call){ .script_id = script->script_id });
        TORIRS_ERR("script %d, which computes, failed for %d\n", script->script_id, value);
    }
    CS2VM2_Release(vm);
    return answer;
}
