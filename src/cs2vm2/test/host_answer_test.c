/*
 * What an instruction hands its host and what it does with the answer.
 *
 * The VM pops a request's arguments and asks once (CS2VM2_Ask). The host answers
 * by pushing what the instruction leaves, or with an error, which ends the
 * script where it stands.
 *
 *   1. INV_GETOBJ (inv, slot): both arrive, and the answer stands where they did.
 *   2. DB_GETFIELD (row, dbcolumn, index): the same with three.
 *   3. DB_FIND with a string value: the type tag names the stack it is popped
 *      from.
 *   4. A host that answers with an error: the script ends there, and the thread
 *      says which instruction it was.
 */

#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_host.h"
#include "cs2vm2/cs2vm2_script.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;

#define CHECK_INT(got, want, label)                                                                \
    do                                                                                             \
    {                                                                                              \
        int gv = (got), wv = (want);                                                               \
        if( gv == wv )                                                                             \
            printf("  ok: %s == %d\n", label, gv);                                                 \
        else                                                                                       \
        {                                                                                          \
            printf("  FAIL: %s got %d want %d\n", label, gv, wv);                                  \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

struct Host
{
    int refuses;
    int calls;
    int seen[3];
    char seen_str[16];
};

static int
host_exec(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request)
{
    struct Host* host = (struct Host*)CS2VM_USER(thread);

    host->calls++;
    if( host->refuses )
        return CS2VM_EXECNO_ERROR;
    if( request->kind == CS2VM_HOST_REQUEST_INV_GETOBJ )
    {
        host->seen[0] = request->u.INV_GETOBJ.inv_id;
        host->seen[1] = request->u.INV_GETOBJ.slot;
        return CS2VM2_PushInt(thread, 4151);
    }
    if( request->kind == CS2VM_HOST_REQUEST_DB_GETFIELD )
    {
        host->seen[0] = request->u.DB_GETFIELD.row_id;
        host->seen[1] = request->u.DB_GETFIELD.column;
        host->seen[2] = request->u.DB_GETFIELD.index;
        return CS2VM2_PushInt(thread, 55);
    }
    if( request->kind == CS2VM_HOST_REQUEST_DB_FIND )
    {
        host->seen[0] = request->u.DB_FIND.column;
        host->seen[1] = request->u.DB_FIND.type_tag;
        snprintf(
            host->seen_str,
            sizeof(host->seen_str),
            "%s",
            request->u.DB_FIND.value_str ? CS2VM2_StrText(request->u.DB_FIND.value_str) : "(null)");
        return CS2VM2_PushInt(thread, 1);
    }
    return CS2VM_EXECNO_ERROR;
}

/* [push sentinel, push a.., OP, RETURN] */
static void
build(
    struct CS2VM2_Script* script,
    uint16_t* opcodes,
    int* operands,
    int opcode,
    int const* args,
    int arg_count)
{
    int n = 0;

    CS2VM2_ScriptInit(script);
    script->script_id = 777000 + opcode;
    operands[n] = -99; /* the sentinel under the arguments */
    opcodes[n++] = CS2_OP_PUSH_CONSTANT_INT;
    for( int i = 0; i < arg_count; i++ )
    {
        operands[n] = args[i];
        opcodes[n++] = CS2_OP_PUSH_CONSTANT_INT;
    }
    operands[n] = 0;
    opcodes[n++] = (uint16_t)opcode;
    operands[n] = 0;
    opcodes[n++] = CS2_OP_RETURN;
    script->op_count = n;
    script->opcodes = opcodes;
    script->int_operands = operands;
    CS2VM2_ScriptPrepare(script); /* what a loader does */
}

static void
test_ints(
    int opcode,
    int const* args,
    int arg_count,
    int answer,
    char const* label)
{
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    struct CS2VM2_ThreadError error;
    struct Host host;
    uint16_t opcodes[8];
    int operands[8];

    printf("TEST: %s\n", label);
    memset(&host, 0, sizeof(host));
    memset(&error, 0, sizeof(error));
    build(&script, opcodes, operands, opcode, args, arg_count);
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &host, host_exec);
    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(&vm);
    CHECK_INT(CS2VM2_ThreadStart(thread, &script), CS2VM_EXECNO_OK, "start");

    CHECK_INT((int)CS2VM2_ThreadRun(thread, &error), (int)CS2VM2_THREAD_DONE, "the script ends");
    CHECK_INT(host.calls, 1, "the host was asked once");
    for( int i = 0; i < arg_count; i++ )
        CHECK_INT(host.seen[i], args[i], "an argument arrived");
    CHECK_INT(thread->ints_stack_top, 2, "the arguments are gone and the answer is pushed");
    CHECK_INT(thread->ints_stack[1], answer, "the answer");
    CHECK_INT(thread->ints_stack[0], -99, "the sentinel is still under it");

    CS2VM2_Free(&vm);
    /* The opcode and operand arrays are this function's; the script owns
     * only what CS2VM2_ScriptPrepare made. */
    script.opcodes = NULL;
    script.int_operands = NULL;
    CS2VM2_ScriptFree(&script);
}

/* [push -99, push dbcolumn, push "abc", push 2, DB_FIND, RETURN]: the value is
 * on the string stack because the tag says 2. */
static void
test_db_find_string_value(void)
{
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    struct CS2VM2_ThreadError error;
    struct Host host;
    uint16_t opcodes[8];
    int operands[8];
    char* strings[8] = { 0 };
    char abc[] = "abc";
    int n = 0;

    printf("TEST: DB_FIND pops its value from the stack the tag names\n");
    memset(&host, 0, sizeof(host));
    memset(&error, 0, sizeof(error));
    CS2VM2_ScriptInit(&script);
    script.script_id = 777999;
    operands[n] = -99;
    opcodes[n++] = CS2_OP_PUSH_CONSTANT_INT;
    operands[n] = 0x00A6200;
    opcodes[n++] = CS2_OP_PUSH_CONSTANT_INT;
    strings[n] = abc;
    operands[n] = 0;
    opcodes[n++] = CS2_OP_PUSH_CONSTANT_STRING;
    operands[n] = 2;
    opcodes[n++] = CS2_OP_PUSH_CONSTANT_INT;
    operands[n] = 0;
    opcodes[n++] = CS2_OP_DB_FIND;
    operands[n] = 0;
    opcodes[n++] = CS2_OP_RETURN;
    script.op_count = n;
    script.opcodes = opcodes;
    script.int_operands = operands;
    script.string_operands = strings;
    CS2VM2_ScriptPrepare(&script);
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &host, host_exec);
    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(&vm);
    CHECK_INT(CS2VM2_ThreadStart(thread, &script), CS2VM_EXECNO_OK, "start");

    CHECK_INT((int)CS2VM2_ThreadRun(thread, &error), (int)CS2VM2_THREAD_DONE, "the script ends");
    CHECK_INT(host.calls, 1, "the host was asked once");
    CHECK_INT(host.seen[0], 0x00A6200, "the column arrived");
    CHECK_INT(host.seen[1], 2, "and the tag");
    CHECK_INT(strcmp(host.seen_str, "abc"), 0, "and the string value");
    CHECK_INT(thread->ints_stack_top, 2, "the sentinel and the answer");
    CHECK_INT(thread->strs_stack_top, 0, "the string is gone");

    CS2VM2_Free(&vm);
    script.opcodes = NULL;
    script.int_operands = NULL;
    script.string_operands = NULL;
    CS2VM2_ScriptFree(&script);
}

static void
test_an_error_ends_the_script(void)
{
    int const args[3] = { 11, 22, 33 };
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    struct CS2VM2_ThreadError error;
    struct Host host;
    uint16_t opcodes[8];
    int operands[8];

    printf("TEST: a host that answers with an error ends the script there\n");
    memset(&host, 0, sizeof(host));
    memset(&error, 0, sizeof(error));
    host.refuses = 1;
    build(&script, opcodes, operands, CS2_OP_DB_GETFIELD, args, 3);
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &host, host_exec);
    CS2VM2_ThreadStart(CS2VM2_ThreadMain(&vm), &script);
    CHECK_INT((int)CS2VM2_ThreadRun(CS2VM2_ThreadMain(&vm), &error), (int)CS2VM2_THREAD_ERROR, "the script fails");
    CHECK_INT(host.calls, 1, "the host was asked once");
    CHECK_INT(error.opcode, CS2_OP_DB_GETFIELD, "the instruction is named");
    CHECK_INT(error.pc, 4, "and where it stands");
    CHECK_INT(error.script_id, script.script_id, "and its script");
    CS2VM2_Free(&vm);
    script.opcodes = NULL;
    script.int_operands = NULL;
    CS2VM2_ScriptFree(&script);
}

int
main(void)
{
    int const inv_args[2] = { 95, 3 };
    int const db_args[3] = { 4001, 7, 0 };

    test_ints(CS2_OP_INV_GETOBJ, inv_args, 2, 4151, "INV_GETOBJ hands over two ints and leaves one");
    test_ints(CS2_OP_DB_GETFIELD, db_args, 3, 55, "DB_GETFIELD hands over three and leaves one");
    test_db_find_string_value();
    test_an_error_ends_the_script();

    if( g_fail )
    {
        printf("host answer test: %d FAILED\n", g_fail);
        return 1;
    }
    printf("host answer test: all passed\n");
    return 0;
}
