/*
 * CS1VM -- the ClientScript 1 (IF1) value-script interpreter.
 *
 * The core knows no game: every state read goes through CS1VM_HostExec_Fn, which
 * answers at once. A script is a call that ends in a number.
 */

#include "cs1vm.h"

#include <assert.h>
#include <string.h>

void
CS1VM_Init(struct CS1VM* vm)
{
    assert(vm);
    memset(vm, 0, sizeof(*vm));
    vm->last_error_opcode = -1;
    vm->last_error_pc = -1;
}

void
CS1VM_BindHost(
    struct CS1VM* vm,
    void* user,
    CS1VM_HostExec_Fn host_exec)
{
    assert(vm);
    vm->user = user;
    vm->host_exec = host_exec;
}

/** Reads the next inline operand. Returns false when the stream is truncated. */
static bool
cs1vm_read_operand(
    struct CS1VM* vm,
    struct CS1VM_Script const* script,
    int* out)
{
    assert(vm);
    assert(script);
    assert(out);

    if( vm->pc < 0 || vm->pc >= script->op_count )
        return false;

    *out = script->ops[vm->pc];
    vm->pc += 1;
    return true;
}

/** What the host answers. */
static int
cs1vm_host_read(
    struct CS1VM* vm,
    enum CS1VM_HostRequestKind kind,
    struct CS1VM_HostRequest* request)
{
    assert(vm);
    assert(request);

    request->kind = kind;
    request->out_value = 0;
    if( vm->host_exec )
        vm->host_exec(vm, request);
    return request->out_value;
}

/** Folds `value` into the accumulator using the pending arithmetic register. */
static void
cs1vm_fold(
    struct CS1VM* vm,
    int value)
{
    assert(vm);

    switch( vm->pending_arith )
    {
    case CS1VM_ARITH_SUB:
        vm->acc -= value;
        break;
    case CS1VM_ARITH_DIV:
        /* Reference skips the fold entirely rather than trapping. */
        if( value != 0 )
            vm->acc /= value;
        break;
    case CS1VM_ARITH_MUL:
        vm->acc *= value;
        break;
    default:
        vm->acc += value;
        break;
    }

    vm->pending_arith = CS1VM_ARITH_ADD;
}

/**
 * Executes one opcode. Returns CS1VM_EXECNO_OK (value produced or arithmetic
 * register set), CS1VM_EXECNO_DONE (script returned) or CS1VM_EXECNO_ERROR
 * (truncated stream).
 *
 * On OK, *out_value carries the value to fold and *out_folds says whether this
 * opcode produced one at all — ops 15/16/17 set the arithmetic register for the
 * *next* value instead of contributing one.
 */
static int
cs1vm_run_op(
    struct CS1VM* vm,
    struct CS1VM_Script const* script,
    int opcode,
    int* out_value,
    bool* out_folds)
{
    struct CS1VM_HostRequest request;
    int operand = 0;
    int operand2 = 0;

    assert(vm);
    assert(script);
    assert(out_value);
    assert(out_folds);

    memset(&request, 0, sizeof(request));
    *out_value = 0;
    *out_folds = true;

    switch( opcode )
    {
    case CS1_OP_RETURN:
        return CS1VM_EXECNO_DONE;

    case CS1_OP_STAT_LEVEL:
    case CS1_OP_STAT_BASE_LEVEL:
    case CS1_OP_STAT_XP:
    case CS1_OP_STAT_XP_REMAINING:
    {
        if( !cs1vm_read_operand(vm, script, &operand) )
            return CS1VM_EXECNO_ERROR;
        request.u.stat.skill = operand;

        enum CS1VM_HostRequestKind kind = CS1VM_HOST_REQUEST_STAT_LEVEL;
        if( opcode == CS1_OP_STAT_BASE_LEVEL )
            kind = CS1VM_HOST_REQUEST_STAT_BASE_LEVEL;
        else if( opcode == CS1_OP_STAT_XP )
            kind = CS1VM_HOST_REQUEST_STAT_XP;
        else if( opcode == CS1_OP_STAT_XP_REMAINING )
            kind = CS1VM_HOST_REQUEST_STAT_XP_REMAINING;

        *out_value = cs1vm_host_read(vm, kind, &request);
        return CS1VM_EXECNO_OK;
    }

    case CS1_OP_INV_COUNT:
    case CS1_OP_INV_CONTAINS:
    {
        if( !cs1vm_read_operand(vm, script, &operand) )
            return CS1VM_EXECNO_ERROR;
        if( !cs1vm_read_operand(vm, script, &operand2) )
            return CS1VM_EXECNO_ERROR;

        request.u.inv.component_id = operand;
        request.u.inv.obj_id = operand2;

        *out_value = cs1vm_host_read(
            vm,
            opcode == CS1_OP_INV_COUNT ? CS1VM_HOST_REQUEST_INV_COUNT
                                       : CS1VM_HOST_REQUEST_INV_CONTAINS,
            &request);
        return CS1VM_EXECNO_OK;
    }

    case CS1_OP_PUSH_VARP:
    {
        if( !cs1vm_read_operand(vm, script, &operand) )
            return CS1VM_EXECNO_ERROR;
        request.u.varp.varp_id = operand;
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_VARP, &request);
        return CS1VM_EXECNO_OK;
    }

    case CS1_OP_PUSH_VARP_SCALED:
    {
        if( !cs1vm_read_operand(vm, script, &operand) )
            return CS1VM_EXECNO_ERROR;
        request.u.varp.varp_id = operand;
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_VARP, &request) * 100 / 46875;
        return CS1VM_EXECNO_OK;
    }

    case CS1_OP_VARP_TESTBIT:
    {
        if( !cs1vm_read_operand(vm, script, &operand) )
            return CS1VM_EXECNO_ERROR;
        if( !cs1vm_read_operand(vm, script, &operand2) )
            return CS1VM_EXECNO_ERROR;
        request.u.varp.varp_id = operand;
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_VARP, &request);
        if( operand2 < 0 || operand2 >= 32 )
            *out_value = 0;
        else
            *out_value = ((unsigned)*out_value >> operand2) & 1u;
        return CS1VM_EXECNO_OK;
    }

    case CS1_OP_PUSH_VARBIT:
    {
        if( !cs1vm_read_operand(vm, script, &operand) )
            return CS1VM_EXECNO_ERROR;
        request.u.varbit.varbit_id = operand;
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_VARBIT, &request);
        return CS1VM_EXECNO_OK;
    }

    case CS1_OP_COMBAT_LEVEL:
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_COMBAT_LEVEL, &request);
        return CS1VM_EXECNO_OK;
    case CS1_OP_TOTAL_LEVEL:
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_TOTAL_LEVEL, &request);
        return CS1VM_EXECNO_OK;
    case CS1_OP_RUNENERGY:
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_RUNENERGY, &request);
        return CS1VM_EXECNO_OK;
    case CS1_OP_RUNWEIGHT:
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_RUNWEIGHT, &request);
        return CS1VM_EXECNO_OK;
    case CS1_OP_COORD_X:
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_COORD_X, &request);
        return CS1VM_EXECNO_OK;
    case CS1_OP_COORD_Z:
        *out_value = cs1vm_host_read(vm, CS1VM_HOST_REQUEST_COORD_Z, &request);
        return CS1VM_EXECNO_OK;

    case CS1_OP_ARITH_SUB:
        vm->pending_arith = CS1VM_ARITH_SUB;
        *out_folds = false;
        return CS1VM_EXECNO_OK;
    case CS1_OP_ARITH_DIV:
        vm->pending_arith = CS1VM_ARITH_DIV;
        *out_folds = false;
        return CS1VM_EXECNO_OK;
    case CS1_OP_ARITH_MUL:
        vm->pending_arith = CS1VM_ARITH_MUL;
        *out_folds = false;
        return CS1VM_EXECNO_OK;

    case CS1_OP_PUSH_CONSTANT:
        if( !cs1vm_read_operand(vm, script, out_value) )
            return CS1VM_EXECNO_ERROR;
        return CS1VM_EXECNO_OK;

    default:
        /* Reference falls through its opcode chain with value 0 rather than
         * treating an unknown opcode as fatal. */
        return CS1VM_EXECNO_OK;
    }
}

/** Runs one value script to its CS1_OP_RETURN. A stream that is cut short, or
 *  that never returns, evaluates to -1: the reference catches the exception. */
static int
cs1vm_run_script(
    struct CS1VM* vm,
    struct CS1VM_Script const* script)
{
    assert(vm);
    assert(script);

    for( int cycles = 0; cycles < CS1VM_MAX_CYCLES; cycles++ )
    {
        int opcode;
        int op_pc = vm->pc;
        int value = 0;
        int result;
        bool folds = true;

        /* A stream may end without an explicit return: that is its value. */
        if( op_pc < 0 || op_pc >= script->op_count )
            return vm->acc;
        opcode = script->ops[op_pc];
        vm->pc += 1;
        result = cs1vm_run_op(vm, script, opcode, &value, &folds);
        if( result == CS1VM_EXECNO_DONE )
            return vm->acc;
        if( result != CS1VM_EXECNO_OK )
        {
            vm->last_error_opcode = opcode;
            vm->last_error_pc = op_pc;
            return CS1VM_VALUE_ERR_EXCEPTION;
        }
        if( folds )
            cs1vm_fold(vm, value);
    }
    vm->last_error_opcode = -1;
    vm->last_error_pc = vm->pc;
    return CS1VM_VALUE_ERR_EXCEPTION;
}

int
CS1VM_EvalValue(
    struct CS1VM* vm,
    struct CS1VM_ComponentScripts const* set,
    int script_index)
{
    struct CS1VM_Script script;

    assert(vm);
    assert(set);
    if( script_index < 0 || script_index >= set->scripts_count )
        return CS1VM_VALUE_ERR_NO_SCRIPT;
    if( CS1VM_ComponentScriptGet(set, script_index, &script) != 0 )
        return CS1VM_VALUE_ERR_EXCEPTION;
    vm->acc = 0;
    vm->pending_arith = CS1VM_ARITH_ADD;
    vm->pc = 0;
    return cs1vm_run_script(vm, &script);
}

static bool
cs1vm_compare(
    int comparator,
    int value,
    int operand)
{
    switch( comparator )
    {
    case CS1VM_COMPARATOR_LESS:
        return value < operand;
    case CS1VM_COMPARATOR_GREATER:
        return value > operand;
    case CS1VM_COMPARATOR_NOT_EQUAL:
        return value != operand;
    default:
        return value == operand;
    }
}

bool
CS1VM_EvalActive(
    struct CS1VM* vm,
    struct CS1VM_ComponentScripts const* set)
{
    assert(vm);
    assert(set);
    if( !set->comparator || !set->operand || set->comparator_count <= 0 )
        return false;
    /* Iterate the comparator array, not the script array: the two are sized
     * independently in the cache, and a comparator with no matching script
     * evaluates to the CS1VM_VALUE_ERR_NO_SCRIPT sentinel and is compared like
     * any other value (so it normally fails, leaving the component inactive). */
    for( int i = 0; i < set->comparator_count; i++ )
        if( !cs1vm_compare(set->comparator[i], CS1VM_EvalValue(vm, set, i), set->operand[i]) )
            return false;
    return true;
}
