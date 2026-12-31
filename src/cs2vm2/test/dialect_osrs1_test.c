/*
 * The OldSchool launch dialect (rev 1, 16 Feb 2013): CS2VM2_DIALECT_OSRS_1.
 *
 * The launch client's ScriptRunner implements 312 commands. Most are the same
 * command later OldSchool spells at the same wire id; the rest are either an
 * older version of a family (CC_CREATE_V1, the numbered arrays, and the _V1
 * setters and getters whose arity changed later) or a different command at
 * that wire id (the OSRS1_ chat-history reads). Checked here:
 *
 *   1. The table: every new and versioned instruction, a sample of the reused
 *      ones, ids the launch client does not implement, and the selection by
 *      CS2_DialectForCache.
 *   2. The V1 setters through the real VM dispatch, against a capturing host:
 *      what each pops and what it asks.
 *   3. The V1 and OSRS1_ social and chat reads through the real VM dispatch
 *      AND the real RS_CS2Host (the client's chat store and friend list).
 *   4. The real cache (cache.osrs1, skipped when absent): every script loads
 *      (decoded here, and cross-checked against the cache library's launch
 *      container) with no undefined wire id, every script passes a static stack check
 *      driven by the VM's own stack table, and three real scripts (the friend
 *      list, the chatbox line renderer, the chat-history counter) run end to
 *      end with the real host answering the social and chat requests.
 */

#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2_opcode_meta.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_host.h"
#include "cs2vm2/cs2vm2_script.h"
#include "engine/cs2_opcode_dialect.h"
#include "engine/cs2vm2_script_from_rscache.h"
#include "engine/dat2/dat2_buildcache.h"
#include "game/rs_chat.h"
#include "game/rs_cs2_host.h"
#include "game/test/cs2_outbox_take.h"
#include "game/rs_social.h"
#include "inv/inv_manager.h"
#include "ui/uitree.h"

#include "cs2vm2/cs2vm2_opcode_stack.gen.h"

#include <assert.h>
#include <rscache.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_fail = 0;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( cond )                                                                                 \
        {                                                                                          \
            printf("  ok   ");                                                                     \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
        else                                                                                       \
        {                                                                                          \
            printf("  FAIL ");                                                                     \
            printf(__VA_ARGS__);                                                                   \
            printf("\n       (%s at %s:%d)\n", #cond, __FILE__, __LINE__);                         \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

/* ==========================================================================
 * 1. The table
 * ========================================================================== */

struct WireExpect
{
    int wire;
    int op;
};

static void
test_table(void)
{
    static struct WireExpect const expect[] = {
        /* VM core, reused. */
        { 0, CS2_OP_PUSH_CONSTANT_INT },
        { 3, CS2_OP_PUSH_CONSTANT_STRING },
        { 6, CS2_OP_BRANCH },
        { 21, CS2_OP_RETURN },
        { 37, CS2_OP_JOIN_STRING },
        { 40, CS2_OP_GOSUB_WITH_PARAMS },
        { 42, CS2_OP_PUSH_VARC_INT },
        /* Existing variants. */
        { 44, CS2_OP_DEFINE_ARRAY_V1 },
        { 45, CS2_OP_PUSH_ARRAY_INT_V1 },
        { 46, CS2_OP_POP_ARRAY_INT_V1 },
        { 47, CS2_OP_PUSH_VARC_STRING_OLD },
        { 48, CS2_OP_POP_VARC_STRING_OLD },
        { 100, CS2_OP_CC_CREATE_V1 },
        /* The launch families' V1s. */
        { 1000, CS2_OP_CC_SETPOSITION_V1 },
        { 1001, CS2_OP_CC_SETSIZE_V1 },
        { 2000, CS2_OP_IF_SETPOSITION_V1 },
        { 2001, CS2_OP_IF_SETSIZE_V1 },
        { 3201, CS2_OP_SOUND_SONG_V1 },
        { 3601, CS2_OP_FRIEND_GETNAME_V1 },
        { 3622, CS2_OP_IGNORE_GETNAME_V1 },
        { 5008, CS2_OP_CHAT_SENDPUBLIC_V1 },
        { 5017, CS2_OP_CHAT_GETHISTORYLENGTH_V1 },
        /* A different command at the wire id. */
        { 5003, CS2_OP_OSRS1_CHAT_GETHISTORYTEXT },
        { 5004, CS2_OP_OSRS1_CHAT_GETHISTORYTYPE },
        { 5010, CS2_OP_OSRS1_CHAT_GETHISTORYNAME },
        { 5011, CS2_OP_OSRS1_CHAT_GETHISTORYCHANNEL },
        /* Commands, reused. */
        { 101, CS2_OP_CC_DELETE },
        { 1003, CS2_OP_CC_SETHIDE },
        { 1112, CS2_OP_CC_SETTEXT },
        { 1300, CS2_OP_CC_SETOP },
        { 1400, CS2_OP_CC_SETONCLICK },
        { 1409, CS2_OP_CC_SETONOP },
        { 2112, CS2_OP_IF_SETTEXT },
        { 2419, CS2_OP_IF_SETONKEY },
        { 3408, CS2_OP_ENUM },
        { 3600, CS2_OP_FRIEND_COUNT },
        { 4000, CS2_OP_ADD },
        { 4106, CS2_OP_TOSTRING },
        { 5015, CS2_OP_CHAT_PLAYERNAME },
    };
    /* Ids the launch client throws on: SWITCH, longs, the newer varc
     * strings, BRANCH_IF_ONE, the later CC_CREATE forms, keyboard, ... */
    static int const undefined[] = { 4, 5, 49, 50, 51, 60, 61, 86, 103, 1002, 1004, 1122,
                                     3610, 4300, 5006, 5007, 5012, 5018, 5020, 6522 };
    struct CS2VM2_Dialect const* d = &CS2VM2_DIALECT_OSRS_1;

    printf("osrs1: the dialect table\n");

    CHECK(d->wire_count == 312, "the launch client implements 312 commands, the table has %d", d->wire_count);
    for( size_t i = 0; i < sizeof(expect) / sizeof(expect[0]); i++ )
    {
        int const got = CS2VM2_DialectTranslate(d, expect[i].wire);
        CHECK(got == expect[i].op, "wire %d -> %s, got %s", expect[i].wire,
              CS2_OpCode_String(expect[i].op), CS2_OpCode_String(got));
    }
    for( size_t i = 0; i < sizeof(undefined) / sizeof(undefined[0]); i++ )
    {
        int const got = CS2VM2_DialectTranslate(d, undefined[i]);
        CHECK(got == -1, "wire %d is undefined at rev 1, got %d", undefined[i], got);
    }

    /* Every row prints back as its own wire id. */
    {
        int bad = 0;
        for( int i = 0; i < d->wire_count; i++ )
            if( CS2VM2_DialectWireOf(d, d->wire_to_op[i].op) != d->wire_to_op[i].wire )
                bad++;
        CHECK(bad == 0, "every row's instruction prints as its wire id (%d do not)", bad);
    }

    /* The later dialects keep the later commands. */
    CHECK(CS2VM2_DialectTranslate(&CS2VM2_DIALECT_OSRS, 1000) == CS2_OP_CC_SETPOSITION_V2,
          "osrs: 1000 is the four-argument cc_setposition");
    CHECK(CS2VM2_DialectTranslate(&CS2VM2_DIALECT_OSRS_229, 5008) == CS2_OP_CHAT_SENDPUBLIC_V2,
          "osrs 229: 5008 takes the colour/effect int");
    CHECK(CS2VM2_DialectTranslate(&CS2VM2_DIALECT_OSRS_243, 3601) == CS2_OP_FRIEND_GETNAME_V2,
          "osrs 243: 3601 pushes the previous name too");
    CHECK(CS2VM2_DialectTranslate(&CS2VM2_DIALECT_RS2_634, 5017) == CS2_OP_CHAT_GETHISTORYLENGTH_V2,
          "rs2 634: 5017 counts one chat type");
    CHECK(CS2VM2_DialectTranslate(&CS2VM2_DIALECT_OSRS, 5003) != CS2_OP_OSRS1_CHAT_GETHISTORYTEXT,
          "osrs: 5003 is not the launch client's history text");

    /* The stack table rows, as the launch client's ScriptRunner pops and
     * pushes them: {int in, string in, int out, string out}. */
    {
        static struct
        {
            int op;
            unsigned char shape[4];
        } const rows[] = {
            { CS2_OP_CC_SETPOSITION_V1, { 2, 0, 0, 0 } },
            { CS2_OP_CC_SETSIZE_V1, { 2, 0, 0, 0 } },
            { CS2_OP_IF_SETPOSITION_V1, { 3, 0, 0, 0 } },
            { CS2_OP_IF_SETSIZE_V1, { 3, 0, 0, 0 } },
            { CS2_OP_SOUND_SONG_V1, { 1, 0, 0, 0 } },
            { CS2_OP_FRIEND_GETNAME_V1, { 1, 0, 0, 1 } },
            { CS2_OP_IGNORE_GETNAME_V1, { 1, 0, 0, 1 } },
            { CS2_OP_CHAT_SENDPUBLIC_V1, { 0, 1, 0, 0 } },
            { CS2_OP_CHAT_GETHISTORYLENGTH_V1, { 0, 0, 1, 0 } },
            { CS2_OP_OSRS1_CHAT_GETHISTORYTEXT, { 1, 0, 0, 1 } },
            { CS2_OP_OSRS1_CHAT_GETHISTORYTYPE, { 1, 0, 1, 0 } },
            { CS2_OP_OSRS1_CHAT_GETHISTORYNAME, { 1, 0, 0, 1 } },
            { CS2_OP_OSRS1_CHAT_GETHISTORYCHANNEL, { 1, 0, 0, 1 } },
            { CS2_OP_CC_CREATE_V1, { 3, 0, 0, 0 } },
            { CS2_OP_DEFINE_ARRAY_V1, { 1, 0, 0, 0 } },
            { CS2_OP_PUSH_ARRAY_INT_V1, { 1, 0, 1, 0 } },
            { CS2_OP_POP_ARRAY_INT_V1, { 2, 0, 0, 0 } },
        };
        for( size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++ )
        {
            struct CS2VM2OpcodeStack const* r = &g_cs2vm2_opcode_stack[rows[i].op];
            CHECK(r->int_in == rows[i].shape[0] && r->str_in == rows[i].shape[1] &&
                      r->int_out == rows[i].shape[2] && r->str_out == rows[i].shape[3] && r->known == 1,
                  "%s stack row is (%d,%d -> %d,%d), got (%d,%d -> %d,%d) known %d",
                  CS2_OpCode_String(rows[i].op), rows[i].shape[0], rows[i].shape[1], rows[i].shape[2],
                  rows[i].shape[3], r->int_in, r->str_in, r->int_out, r->str_out, r->known);
        }
    }

    /* The OSRS1_ commands are their own group; each asks its own kind, and
     * each V1 asks its family's kind. */
    CHECK(CS2_OpcodeGroupOf(CS2_OP_OSRS1_CHAT_GETHISTORYTEXT) == CS2_OPCODE_GROUP_OSRS1,
          "OSRS1_CHAT_GETHISTORYTEXT is in the osrs1 group");
    CHECK(CS2VM_HostRequestKindOf(CS2_OP_OSRS1_CHAT_GETHISTORYTYPE) == CS2VM_HOST_REQUEST_OSRS1_CHAT_GETHISTORYTYPE,
          "OSRS1_CHAT_GETHISTORYTYPE asks its own kind");
    CHECK(CS2VM_HostRequestKindOf(CS2_OP_FRIEND_GETNAME_V1) == CS2VM_HOST_REQUEST_FRIEND_GETNAME,
          "FRIEND_GETNAME_V1 asks FRIEND_GETNAME");
    CHECK(CS2VM_HostRequestKindOf(CS2_OP_CHAT_GETHISTORYLENGTH_V1) == CS2VM_HOST_REQUEST_CHAT_GETHISTORYLENGTH,
          "CHAT_GETHISTORYLENGTH_V1 asks CHAT_GETHISTORYLENGTH");

    printf("osrs1: CS2_DialectForCache\n");
    {
        struct RSCache c = RSCache_ProfileZero();
        c.game = RSCACHE_GAME_OLDSCHOOL;
        c.epoch = RSCACHE_EPOCH_DAT2;
        c.revision = 1;
        CHECK(CS2_DialectForCache(&c) == &CS2VM2_DIALECT_OSRS_1, "oldschool dat2 rev 1 -> OSRS_1");
        c.revision = 2;
        CHECK(CS2_DialectForCache(&c) == &CS2VM2_DIALECT_OSRS_229, "oldschool rev 2 -> OSRS_229 (unverified, as before)");
        c.revision = 229;
        CHECK(CS2_DialectForCache(&c) == &CS2VM2_DIALECT_OSRS_229, "oldschool rev 229 -> OSRS_229");
    }
}

/* ==========================================================================
 * 2. The V1 setters, against a capturing host
 * ========================================================================== */

struct CaptureHost
{
    int calls;
    struct CS2VM_HostRequest last;
};

static int
capture_exec(
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest* request)
{
    struct CaptureHost* host = (struct CaptureHost*)CS2VM_USER(vm);
    assert(host);
    host->calls++;
    host->last = *request;
    return CS2VM_EXECNO_OK;
}

/* A script built here in memory: its arrays are this file's (calloc), not
 * the script heap's, so CS2VM2_ScriptFree is not theirs to free. What
 * CS2VM2_ScriptPrepare added is left, as the other in-memory tests leave it. */
static void
free_mem_script(struct CS2VM2_Script* script)
{
    if( script->string_operands )
        for( int i = 0; i < script->op_count; i++ )
            free(script->string_operands[i]);
    free(script->string_operands);
    free(script->opcodes);
    free(script->int_operands);
}

/* PUSH_CONSTANT_INT args[0..n); op (operand); RETURN, run on a fresh thread
 * bound to `host`. Returns the thread's int stack depth after the run. */
static int
run_ints_then(
    struct CaptureHost* host,
    int const* args,
    int nargs,
    int op,
    int operand,
    int active_component,
    int dot_component)
{
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    int const n = nargs + 2;

    memset(host, 0, sizeof(*host));
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, host, capture_exec);

    CS2VM2_ScriptInit(&script);
    script.script_id = op;
    script.op_count = n;
    script.opcodes = calloc((size_t)n, sizeof(uint16_t));
    script.int_operands = calloc((size_t)n, sizeof(int));
    script.string_operands = calloc((size_t)n, sizeof(char*));
    assert(script.opcodes);
    assert(script.int_operands);
    assert(script.string_operands);
    for( int i = 0; i < nargs; i++ )
    {
        script.opcodes[i] = (uint16_t)CS2_OP_PUSH_CONSTANT_INT;
        script.int_operands[i] = args[i];
    }
    script.opcodes[nargs] = (uint16_t)op;
    script.int_operands[nargs] = operand;
    script.opcodes[nargs + 1] = (uint16_t)CS2_OP_RETURN;

    struct CS2VM2_Thread* t = CS2VM2_ThreadMain(&vm);
    CS2VM2_SetTargetComponentId(t, 0, active_component);
    CS2VM2_SetTargetComponentId(t, 1, dot_component);
    CS2VM2_ScriptPrepare(&script);
    CS2VM2_PushCallScript(t, &script);
    CS2VM2_RunScript(t);
    int const depth = t->ints_stack_top;

    CS2VM2_Free(&vm);
    free_mem_script(&script);
    return depth;
}

static void
test_setters(void)
{
    struct CaptureHost host;
    int depth;

    printf("osrs1: the V1 setters through the VM dispatch\n");

    {
        int const a[] = { 5, 7 };
        depth = run_ints_then(&host, a, 2, CS2_OP_CC_SETPOSITION_V1, 0, 77, 88);
        CHECK(depth == 0 && host.calls == 1 && host.last.kind == CS2VM_HOST_REQUEST_CC_SETPOSITION,
              "cc_setposition(x, y) pops two and asks CC_SETPOSITION");
        CHECK(host.last.u.CC_SETPOSITION.component_id == 77 && host.last.u.CC_SETPOSITION.x == 5 &&
                  host.last.u.CC_SETPOSITION.y == 7 && host.last.u.CC_SETPOSITION.xmode == 0 &&
                  host.last.u.CC_SETPOSITION.ymode == 0,
              "of the active component, at (5, 7), absolute (got %d at %d,%d modes %d,%d)",
              host.last.u.CC_SETPOSITION.component_id, host.last.u.CC_SETPOSITION.x,
              host.last.u.CC_SETPOSITION.y, host.last.u.CC_SETPOSITION.xmode,
              host.last.u.CC_SETPOSITION.ymode);
        depth = run_ints_then(&host, a, 2, CS2_OP_CC_SETPOSITION_V1, 1, 77, 88);
        CHECK(host.last.u.CC_SETPOSITION.component_id == 88, "the dot form addresses the dot component");
    }
    {
        int const a[] = { 100, 14 };
        depth = run_ints_then(&host, a, 2, CS2_OP_CC_SETSIZE_V1, 0, 77, 88);
        CHECK(depth == 0 && host.last.kind == CS2VM_HOST_REQUEST_CC_SETSIZE &&
                  host.last.u.CC_SETSIZE.width == 100 && host.last.u.CC_SETSIZE.height == 14 &&
                  host.last.u.CC_SETSIZE.wmode == 0 && host.last.u.CC_SETSIZE.hmode == 0 &&
                  host.last.u.CC_SETSIZE.component_id == 77,
              "cc_setsize(w, h) pops two and asks CC_SETSIZE 100x14, absolute");
    }
    {
        int const a[] = { 3, 4, 8978433 };
        depth = run_ints_then(&host, a, 3, CS2_OP_IF_SETPOSITION_V1, 0, 77, 88);
        CHECK(depth == 0 && host.last.kind == CS2VM_HOST_REQUEST_IF_SETPOSITION &&
                  host.last.u.IF_SETPOSITION.component_id == 8978433 &&
                  host.last.u.IF_SETPOSITION.x == 3 && host.last.u.IF_SETPOSITION.y == 4 &&
                  host.last.u.IF_SETPOSITION.xmode == 0 && host.last.u.IF_SETPOSITION.ymode == 0,
              "if_setposition(x, y, component) pops three, the component on top");
    }
    {
        int const a[] = { 30, 40, 8978433 };
        depth = run_ints_then(&host, a, 3, CS2_OP_IF_SETSIZE_V1, 0, 77, 88);
        CHECK(depth == 0 && host.last.kind == CS2VM_HOST_REQUEST_IF_SETSIZE &&
                  host.last.u.IF_SETSIZE.component_id == 8978433 &&
                  host.last.u.IF_SETSIZE.width == 30 && host.last.u.IF_SETSIZE.height == 40 &&
                  host.last.u.IF_SETSIZE.wmode == 0 && host.last.u.IF_SETSIZE.hmode == 0,
              "if_setsize(w, h, component) pops three, the component on top");
    }
    {
        int const a[] = { 9, 42 };
        depth = run_ints_then(&host, a, 2, CS2_OP_SOUND_SONG_V1, 0, 77, 88);
        CHECK(depth == 1 && host.last.kind == CS2VM_HOST_REQUEST_SOUND_SONG &&
                  host.last.u.SOUND_SONG.id == 42 && host.last.u.SOUND_SONG.fade_out_delay == 0 &&
                  host.last.u.SOUND_SONG.fade_in_speed == 0,
              "sound_song(id) pops one (the 9 under it stays), song 42 with no fades");
    }
    {
        /* The modern version still pops its five: the family split must not
         * have moved a later dialect's shape. */
        int const a[] = { 42, 1, 2, 3, 4 };
        depth = run_ints_then(&host, a, 5, CS2_OP_SOUND_SONG_V2, 0, 77, 88);
        CHECK(depth == 0 && host.last.u.SOUND_SONG.id == 42 && host.last.u.SOUND_SONG.fade_in_speed == 4,
              "sound_song V2 still pops id and four fades");
        int const b[] = { 1, 2, 3, 4, 8978433 };
        depth = run_ints_then(&host, b, 5, CS2_OP_IF_SETSIZE_V2, 0, 77, 88);
        CHECK(depth == 0 && host.last.u.IF_SETSIZE.width == 1 && host.last.u.IF_SETSIZE.hmode == 4,
              "if_setsize V2 still pops the two modes");
    }
}

/* ==========================================================================
 * 3. Social and chat through the real host
 * ========================================================================== */

struct RealHost
{
    struct UITree* tree;
    struct Dat2BuildCache* bc;
    struct InvManager invs;
    struct RS_CS2Host host;
    struct RS_Social social;
    struct RS_Chat chat;
    int filter_modes[3];
};

static void
real_host_init(struct RealHost* r)
{
    memset(r, 0, sizeof(*r));
    r->tree = UITree_New(256);
    r->bc = dat2_buildcache_new();
    InvManager_Init(&r->invs);
    RS_CS2Host_Init(&r->host, r->tree, dat2_buildcache_as_provider(r->bc), &r->invs, NULL, NULL, NULL);
    RS_CS2Host_MakeTables(&r->host);
    RS_Social_Init(&r->social);
    r->social.server_status = RS_SOCIAL_SERVER_CONNECTED;
    RS_Social_AddFriend(&r->social, "bob", 7);
    RS_Social_AddFriend(&r->social, "alice", 0);
    RS_Social_AddIgnore(&r->social, "mallory");
    RS_Chat_Init(&r->chat, "Player");
    RS_CS2Host_SetSocial(&r->host, &r->social, r->filter_modes, 7);
    RS_CS2Host_SetChat(&r->host, &r->chat);
}

/* One instruction with one pushed int (or string) argument, through the VM
 * bound to the real host. */
static void
run_real(
    struct RealHost* r,
    struct CS2VM2* vm,
    int op,
    int has_int,
    int int_arg,
    char const* str_arg)
{
    struct CS2VM2_Script script;
    int n = 0;

    CS2VM2_ScriptInit(&script);
    script.script_id = op;
    script.op_count = 3;
    script.opcodes = calloc(3, sizeof(uint16_t));
    script.int_operands = calloc(3, sizeof(int));
    script.string_operands = calloc(3, sizeof(char*));
    assert(script.opcodes);
    assert(script.int_operands);
    assert(script.string_operands);
    if( has_int )
    {
        script.opcodes[n] = (uint16_t)CS2_OP_PUSH_CONSTANT_INT;
        script.int_operands[n++] = int_arg;
    }
    if( str_arg )
    {
        script.opcodes[n] = (uint16_t)CS2_OP_PUSH_CONSTANT_STRING;
        script.string_operands[n] = strdup(str_arg);
        assert(script.string_operands[n]);
        n++;
    }
    script.opcodes[n++] = (uint16_t)op;
    script.opcodes[n++] = (uint16_t)CS2_OP_RETURN;
    script.op_count = n;

    CS2VM2_Init(vm);
    CS2VM2_BindHost(vm, &r->host, RS_CS2Host_Exec);
    struct CS2VM2_Thread* t = CS2VM2_ThreadMain(vm);
    CS2VM2_ScriptPrepare(&script);
    CS2VM2_PushCallScript(t, &script);
    CS2VM2_RunScript(t);
    free_mem_script(&script);
}

static void
test_real_host(void)
{
    struct RealHost r;
    struct CS2VM2 vm;
    struct CS2VM2_Thread* t;
    struct CS2VM2_Str* s = NULL;
    int iv = 0;

    printf("osrs1: social and chat reads through the VM and the real host\n");
    real_host_init(&r);

    run_real(&r, &vm, CS2_OP_FRIEND_GETNAME_V1, 1, 0, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CHECK(t->strs_stack_top == 1, "friend_getname V1 pushes ONE string (no previous name), got %d",
          t->strs_stack_top);
    CS2VM2_PopStr(t, &s);
    CHECK(s && strcmp(s->text, "bob") == 0, "the friend's name, got \"%s\"", s ? s->text : "(null)");
    CS2VM2_Free(&vm);

    run_real(&r, &vm, CS2_OP_IGNORE_GETNAME_V1, 1, 0, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CHECK(t->strs_stack_top == 1, "ignore_getname V1 pushes one string, got %d", t->strs_stack_top);
    CS2VM2_PopStr(t, &s);
    CHECK(s && strcmp(s->text, "mallory") == 0, "the ignored name, got \"%s\"", s ? s->text : "(null)");
    CS2VM2_Free(&vm);

    /* History: newest first, every type in one list. */
    RS_Chat_AddMessage(&r.chat, 0, NULL, NULL, "Welcome to RuneScape.", 0);
    RS_Chat_AddMessage(&r.chat, 2, "<img=0>Zezima", "zezima", "hello world", 0);
    RS_Chat_AddMessage(&r.chat, 3, "Bob", "bob", "psst", 0);

    run_real(&r, &vm, CS2_OP_CHAT_GETHISTORYLENGTH_V1, 0, 0, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CHECK(t->ints_stack_top == 1, "chat_gethistorylength V1 pops nothing and pushes one");
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == 3, "the count of lines added, got %d", iv);
    CS2VM2_Free(&vm);

    run_real(&r, &vm, CS2_OP_OSRS1_CHAT_GETHISTORYTEXT, 1, 1, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CS2VM2_PopStr(t, &s);
    CHECK(s && strcmp(s->text, "hello world") == 0 && t->ints_stack_top == 0,
          "history text of line 1 (the second newest), got \"%s\"", s ? s->text : "(null)");
    CS2VM2_Free(&vm);

    run_real(&r, &vm, CS2_OP_OSRS1_CHAT_GETHISTORYTYPE, 1, 0, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == 3, "history type of line 0 (the newest), got %d", iv);
    CS2VM2_Free(&vm);

    run_real(&r, &vm, CS2_OP_OSRS1_CHAT_GETHISTORYNAME, 1, 1, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CS2VM2_PopStr(t, &s);
    CHECK(s && strcmp(s->text, "<img=0>Zezima") == 0, "history name is the printed name, crown and all, got \"%s\"",
          s ? s->text : "(null)");
    CS2VM2_Free(&vm);

    run_real(&r, &vm, CS2_OP_OSRS1_CHAT_GETHISTORYCHANNEL, 1, 1, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CHECK(t->strs_stack_top == 1, "history channel pushes one string");
    CS2VM2_Free(&vm);

    run_real(&r, &vm, CS2_OP_OSRS1_CHAT_GETHISTORYTYPE, 1, 99, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == -1, "an empty line's type is -1, got %d", iv);
    CS2VM2_Free(&vm);

    run_real(&r, &vm, CS2_OP_OSRS1_CHAT_GETHISTORYTEXT, 1, 99, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CS2VM2_PopStr(t, &s);
    CHECK(s && s->len == 0, "and its text \"\"");
    CS2VM2_Free(&vm);

    /* The length keeps counting once the list is full (scripts 80 and 192
     * keep it in varc 43 to notice a new line). */
    for( int i = 0; i < 120; i++ )
        RS_Chat_AddMessage(&r.chat, 0, NULL, NULL, "spam", 0);
    run_real(&r, &vm, CS2_OP_CHAT_GETHISTORYLENGTH_V1, 0, 0, NULL);
    t = CS2VM2_ThreadMain(&vm);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == 123 && r.chat.message_count == 100, "it counts past the 100 kept, got %d", iv);
    CS2VM2_Free(&vm);

    /* chat_sendpublic(mes): one string, and "::" is the cheat path. */
    {
        struct RS_CS2SocialSend send;
        run_real(&r, &vm, CS2_OP_CHAT_SENDPUBLIC_V1, 0, 0, "red:wave:hi all");
        t = CS2VM2_ThreadMain(&vm);
        CHECK(t->strs_stack_top == 0 && t->ints_stack_top == 0, "chat_sendpublic V1 pops one string only");
        CHECK(
            Cs2Outbox_TestTakeSend(&r.host.outbox, &send) &&
                send.kind == RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC &&
                strcmp(send.text, "red:wave:hi all") == 0 && send.chat_type == 0,
            "queues a public message, the prefixes left in the text (got kind %d \"%s\")",
            send.kind,
            send.text);
        CS2VM2_Free(&vm);

        run_real(&r, &vm, CS2_OP_CHAT_SENDPUBLIC_V1, 0, 0, "::tele 3222 3222");
        CHECK(Cs2Outbox_TestTakeSend(&r.host.outbox, &send) && send.kind == RS_CS2_SOCIAL_SEND_CHEAT &&
                  strcmp(send.text, "tele 3222 3222") == 0,
              "a \"::\" line is a cheat, the \"::\" stripped (got kind %d \"%s\")", send.kind, send.text);
        CHECK(!Cs2Outbox_TestTakeSend(&r.host.outbox, &send), "and nothing else is queued");
        CS2VM2_Free(&vm);
    }
}

/* ==========================================================================
 * 4. The real cache
 * ========================================================================== */

#define OSRS1_SCRIPT_MAX 1024

static struct CS2VM2_Script* g_scripts[OSRS1_SCRIPT_MAX];

/* The launch client's script format (ClientScript.java): a fastgstr name,
 * then op u16 with a string (3), a u8 (>= 100, 21, 38, 39) or an i32
 * operand, then a 12-byte trailer: u32 count, u16 int locals, u16 string
 * locals, u16 int args, u16 string args. No switch tables. */
static int
decode_osrs1_script(
    int id,
    unsigned char const* data,
    int size,
    struct RSCache_CS2_Script* out)
{
    int pos = 0;
    int const end = size - 12;

    RSCache_CS2_ScriptInit(out);
    if( end < 1 )
        return 0;
    out->script_id = id;
    out->op_count = (int)((uint32_t)data[end] << 24 | (uint32_t)data[end + 1] << 16 |
                          (uint32_t)data[end + 2] << 8 | data[end + 3]);
    out->local_int_count = data[end + 4] << 8 | data[end + 5];
    out->local_string_count = data[end + 6] << 8 | data[end + 7];
    out->int_argument_count = data[end + 8] << 8 | data[end + 9];
    out->string_argument_count = data[end + 10] << 8 | data[end + 11];
    if( out->op_count <= 0 || out->op_count > size )
        return 0;
    out->opcodes = calloc((size_t)out->op_count, sizeof(uint16_t));
    out->int_operands = calloc((size_t)out->op_count, sizeof(int));
    out->string_operands = calloc((size_t)out->op_count, sizeof(char*));
    assert(out->opcodes);
    assert(out->int_operands);
    assert(out->string_operands);

    /* The name. */
    if( data[0] == 0 )
        pos = 1;
    else
    {
        while( pos < end && data[pos] )
            pos++;
        pos++;
    }

    int n = 0;
    while( pos < end && n < out->op_count )
    {
        if( pos + 2 > end )
            return 0;
        int const op = data[pos] << 8 | data[pos + 1];
        pos += 2;
        out->opcodes[n] = (uint16_t)op;
        if( op == 3 )
        {
            int const start = pos;
            while( pos < end && data[pos] )
                pos++;
            if( pos >= end )
                return 0;
            out->string_operands[n] = malloc((size_t)(pos - start + 1));
            assert(out->string_operands[n]);
            memcpy(out->string_operands[n], data + start, (size_t)(pos - start));
            out->string_operands[n][pos - start] = '\0';
            pos++;
        }
        else if( op >= 100 || op == 21 || op == 38 || op == 39 )
        {
            if( pos + 1 > end )
                return 0;
            out->int_operands[n] = data[pos++];
        }
        else
        {
            if( pos + 4 > end )
                return 0;
            out->int_operands[n] = (int)((uint32_t)data[pos] << 24 | (uint32_t)data[pos + 1] << 16 |
                                         (uint32_t)data[pos + 2] << 8 | data[pos + 3]);
            pos += 4;
        }
        n++;
    }
    return n == out->op_count && pos == end;
}

/* The decoder's arrays are this file's (calloc). */
static void
free_decoded(struct RSCache_CS2_Script* src)
{
    if( src->string_operands )
        for( int i = 0; i < src->op_count; i++ )
            free(src->string_operands[i]);
    free(src->string_operands);
    free(src->opcodes);
    free(src->int_operands);
    RSCache_CS2_ScriptInit(src);
}

/* ---- the static stack check -------------------------------------------- */

#define SC_DEPTH_MAX 64
#define SC_UNKNOWN INT64_MIN

struct ScState
{
    int seen;
    int ni;
    int ns;
    int64_t iv[SC_DEPTH_MAX];
    char const* sv[SC_DEPTH_MAX];
};

struct ScShape
{
    int state; /* 0 not analysed, 1 in progress, 2 done, 3 failed */
    int ret_ints;
    int ret_strs;
    /* A recursive gosub (scripts 0 and 62 are quicksorts) reads the shape
     * the analysis in progress has not found yet: it is given a guess, and
     * the analysis runs again until the guess is what it found. */
    int guessed;
};

static struct ScShape g_shapes[OSRS1_SCRIPT_MAX];
static char g_sc_why[256];

static int
sc_is_branch(int op)
{
    return op == CS2_OP_BRANCH || op == CS2_OP_BRANCH_NOT || op == CS2_OP_BRANCH_EQUALS ||
           op == CS2_OP_BRANCH_LESS_THAN || op == CS2_OP_BRANCH_GREATER_THAN ||
           op == CS2_OP_BRANCH_LESS_THAN_OR_EQUALS || op == CS2_OP_BRANCH_GREATER_THAN_OR_EQUALS;
}

static int sc_analyse(int id);
static int sc_analyse_once(int id, struct CS2VM2_Script const* s, struct ScShape* shape);

#define SC_FAIL(...)                                                                               \
    do                                                                                             \
    {                                                                                              \
        snprintf(g_sc_why, sizeof(g_sc_why), __VA_ARGS__);                                         \
        return 0;                                                                                  \
    } while( 0 )

#define SC_POPI(st, var)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( (st)->ni <= 0 )                                                                        \
            SC_FAIL("pc %d %s: int stack underflow", pc, CS2_OpCode_String(op));                   \
        var = (st)->iv[--(st)->ni];                                                                \
    } while( 0 )
#define SC_POPS(st, var)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( (st)->ns <= 0 )                                                                        \
            SC_FAIL("pc %d %s: string stack underflow", pc, CS2_OpCode_String(op));                \
        var = (st)->sv[--(st)->ns];                                                                \
    } while( 0 )
#define SC_PUSHI(st, v)                                                                            \
    do                                                                                             \
    {                                                                                              \
        if( (st)->ni >= SC_DEPTH_MAX )                                                             \
            SC_FAIL("pc %d: int stack deeper than %d", pc, SC_DEPTH_MAX);                          \
        (st)->iv[(st)->ni++] = (v);                                                                \
    } while( 0 )
#define SC_PUSHS(st, v)                                                                            \
    do                                                                                             \
    {                                                                                              \
        if( (st)->ns >= SC_DEPTH_MAX )                                                             \
            SC_FAIL("pc %d: string stack deeper than %d", pc, SC_DEPTH_MAX);                       \
        (st)->sv[(st)->ns++] = (v);                                                                \
    } while( 0 )

/* One instruction's effect on the abstract state, as the launch client runs
 * it. The fixed shapes come from the VM's own table; the variable ones
 * (join, gosub, enum, the hook setters) are worked out from their operands
 * and the constants that fed them, the way ScriptRunner does at run time. */
static int
sc_step(
    struct CS2VM2_Script const* s,
    int pc,
    struct ScState* st)
{
    int const op = s->opcodes[pc];
    int const operand = s->int_operands[pc];
    int64_t iv;
    char const* sv;

    if( op == CS2_OP_UNDEFINED_WIRE_ID )
        SC_FAIL("pc %d: undefined wire id", pc);
    if( op == CS2_OP_PUSH_CONSTANT_INT )
    {
        SC_PUSHI(st, operand);
        return 1;
    }
    if( op == CS2_OP_PUSH_CONSTANT_STRING )
    {
        SC_PUSHS(st, s->string_operands[pc] ? s->string_operands[pc] : "");
        return 1;
    }
    if( op == CS2_OP_PUSH_INT_LOCAL || op == CS2_OP_POP_INT_LOCAL )
    {
        if( operand < 0 || operand >= s->local_int_count )
            SC_FAIL("pc %d: int local %d of %d", pc, operand, s->local_int_count);
    }
    if( op == CS2_OP_PUSH_STRING_LOCAL || op == CS2_OP_POP_STRING_LOCAL )
    {
        if( operand < 0 || operand >= s->local_string_count )
            SC_FAIL("pc %d: string local %d of %d", pc, operand, s->local_string_count);
    }
    if( op == CS2_OP_JOIN_STRING )
    {
        for( int i = 0; i < operand; i++ )
            SC_POPS(st, sv);
        SC_PUSHS(st, NULL);
        return 1;
    }
    if( op == CS2_OP_GOSUB_WITH_PARAMS )
    {
        if( operand < 0 || operand >= OSRS1_SCRIPT_MAX || !g_scripts[operand] )
            SC_FAIL("pc %d: gosub to missing script %d", pc, operand);
        struct CS2VM2_Script const* callee = g_scripts[operand];
        for( int i = 0; i < callee->int_argument_count; i++ )
            SC_POPI(st, iv);
        for( int i = 0; i < callee->string_argument_count; i++ )
            SC_POPS(st, sv);
        if( !sc_analyse(operand) )
            SC_FAIL("pc %d: callee %d does not check", pc, operand);
        for( int i = 0; i < g_shapes[operand].ret_ints; i++ )
            SC_PUSHI(st, SC_UNKNOWN);
        for( int i = 0; i < g_shapes[operand].ret_strs; i++ )
            SC_PUSHS(st, NULL);
        return 1;
    }
    if( op == CS2_OP_ENUM )
    {
        int64_t key, enum_id, out_type, in_type;
        SC_POPI(st, key);
        SC_POPI(st, enum_id);
        SC_POPI(st, out_type);
        SC_POPI(st, in_type);
        (void)key;
        (void)enum_id;
        (void)in_type;
        if( out_type == SC_UNKNOWN )
            SC_FAIL("pc %d: enum output type is not a constant", pc);
        if( out_type == 's' )
            SC_PUSHS(st, NULL);
        else
            SC_PUSHI(st, SC_UNKNOWN);
        return 1;
    }
    {
        int const wire = CS2VM2_DialectWireOf(&CS2VM2_DIALECT_OSRS_1, op);
        if( (wire >= 1400 && wire < 1500) || (wire >= 2400 && wire < 2500) )
        {
            /* ScriptRunner: [component,] descriptor, ['Y': count, count ints,]
             * the arguments last to first, the script id. */
            if( wire >= 2400 )
                SC_POPI(st, iv);
            SC_POPS(st, sv);
            if( !sv )
                SC_FAIL("pc %d %s: hook descriptor is not a constant", pc, CS2_OpCode_String(op));
            size_t len = strlen(sv);
            if( len > 0 && sv[len - 1] == 'Y' )
            {
                int64_t count;
                SC_POPI(st, count);
                if( count == SC_UNKNOWN )
                    SC_FAIL("pc %d: hook trigger count is not a constant", pc);
                for( int64_t i = 0; i < count; i++ )
                    SC_POPI(st, iv);
                len--;
            }
            for( size_t i = len; i > 0; i-- )
            {
                if( sv[i - 1] == 's' )
                {
                    char const* arg;
                    SC_POPS(st, arg);
                    (void)arg;
                }
                else
                    SC_POPI(st, iv);
            }
            SC_POPI(st, iv);
            return 1;
        }
    }

    (void)iv;
    (void)sv;
    struct CS2VM2OpcodeStack const* row = &g_cs2vm2_opcode_stack[op];
    if( row->known != 1 && row->known != 2 )
        SC_FAIL("pc %d %s: no stack signature (known %d)", pc, CS2_OpCode_String(op), row->known);
    for( int i = 0; i < row->int_in; i++ )
        SC_POPI(st, iv);
    for( int i = 0; i < row->str_in; i++ )
        SC_POPS(st, sv);
    for( int i = 0; i < row->int_out; i++ )
        SC_PUSHI(st, SC_UNKNOWN);
    for( int i = 0; i < row->str_out; i++ )
        SC_PUSHS(st, NULL);
    return 1;
}

/* Merge `in` into the state at `pc`; 1 when it changed (needs a visit). */
static int
sc_merge(
    struct ScState* states,
    int pc,
    struct ScState const* in,
    int* depth_mismatch)
{
    struct ScState* at = &states[pc];
    if( !at->seen )
    {
        *at = *in;
        at->seen = 1;
        return 1;
    }
    if( at->ni != in->ni || at->ns != in->ns )
    {
        *depth_mismatch = 1;
        return 0;
    }
    int changed = 0;
    for( int i = 0; i < at->ni; i++ )
        if( at->iv[i] != in->iv[i] && at->iv[i] != SC_UNKNOWN )
        {
            at->iv[i] = SC_UNKNOWN;
            changed = 1;
        }
    for( int i = 0; i < at->ns; i++ )
        if( at->sv[i] != in->sv[i] && at->sv[i] != NULL &&
            !(in->sv[i] && strcmp(at->sv[i], in->sv[i]) == 0) )
        {
            at->sv[i] = NULL;
            changed = 1;
        }
    return changed;
}

/* Every path through script `id` keeps both stacks from underflowing, meets
 * every join at one depth, and returns one shape. */
static int
sc_analyse(int id)
{
    struct CS2VM2_Script const* s = g_scripts[id];
    struct ScShape* shape = &g_shapes[id];

    if( shape->state == 2 )
        return 1;
    if( shape->state == 3 )
        return 0;
    if( shape->state == 1 )
    {
        shape->guessed = 1;
        return 1;
    }
    for( int attempt = 0;; attempt++ )
    {
        int const guess_ints = shape->ret_ints;
        int const guess_strs = shape->ret_strs;
        shape->guessed = 0;
        shape->state = 1;
        int const ok = sc_analyse_once(id, s, shape);
        if( !ok || !shape->guessed || (shape->ret_ints == guess_ints && shape->ret_strs == guess_strs) )
        {
            shape->state = ok ? 2 : 3;
            return ok;
        }
        if( attempt == 3 )
        {
            snprintf(g_sc_why, sizeof(g_sc_why), "recursive return shape does not settle");
            shape->state = 3;
            return 0;
        }
    }
}

static int
sc_analyse_once(
    int id,
    struct CS2VM2_Script const* s,
    struct ScShape* shape)
{
    (void)id;

    struct ScState* states = calloc((size_t)s->op_count + 1, sizeof(struct ScState));
    int* work = malloc(sizeof(int) * ((size_t)s->op_count + 1) * 4);
    int* queued = calloc((size_t)s->op_count + 1, sizeof(int));
    assert(states);
    assert(work);
    assert(queued);
    int nwork = 0;
    int const cap = (s->op_count + 1) * 4;
    (void)cap;
    int ok = 1;
    int returned = 0;
    struct ScState start;
    memset(&start, 0, sizeof(start));
    int mismatch = 0;

    sc_merge(states, 0, &start, &mismatch);
    work[nwork++] = 0;
    queued[0] = 1;
    while( nwork > 0 && ok )
    {
        int const pc = work[--nwork];
        queued[pc] = 0;
        if( pc >= s->op_count )
        {
            snprintf(g_sc_why, sizeof(g_sc_why), "runs off the end at pc %d", pc);
            ok = 0;
            break;
        }
        struct ScState st = states[pc];
        int const op = s->opcodes[pc];
        if( !sc_step(s, pc, &st) )
        {
            ok = 0;
            break;
        }
        if( op == CS2_OP_RETURN )
        {
            if( !returned )
            {
                shape->ret_ints = st.ni;
                shape->ret_strs = st.ns;
                returned = 1;
            }
            else if( shape->ret_ints != st.ni || shape->ret_strs != st.ns )
            {
                snprintf(g_sc_why, sizeof(g_sc_why), "pc %d returns (%d,%d), an earlier return (%d,%d)", pc,
                         st.ni, st.ns, shape->ret_ints, shape->ret_strs);
                ok = 0;
            }
            continue;
        }
        int succ[2];
        int nsucc = 0;
        if( sc_is_branch(op) )
        {
            int const target = pc + 1 + s->int_operands[pc];
            if( target < 0 || target > s->op_count )
            {
                snprintf(g_sc_why, sizeof(g_sc_why), "pc %d branches to %d", pc, target);
                ok = 0;
                break;
            }
            succ[nsucc++] = target;
            if( op != CS2_OP_BRANCH )
                succ[nsucc++] = pc + 1;
        }
        else
            succ[nsucc++] = pc + 1;
        for( int i = 0; i < nsucc; i++ )
        {
            if( sc_merge(states, succ[i], &st, &mismatch) && !queued[succ[i]] )
            {
                assert(nwork < cap);
                work[nwork++] = succ[i];
                queued[succ[i]] = 1;
            }
            if( mismatch )
            {
                snprintf(g_sc_why, sizeof(g_sc_why), "pc %d meets pc %d at a different depth", pc, succ[i]);
                ok = 0;
                break;
            }
        }
    }
    if( ok && !returned )
    {
        snprintf(g_sc_why, sizeof(g_sc_why), "never returns");
        ok = 0;
    }

    free(states);
    free(work);
    free(queued);
    return ok;
}

/* ---- end to end -------------------------------------------------------- */

#define E2E_VARS 4096
#define E2E_TEXTS 64

/* The VM is bound to the real RS_CS2Host (CS2VM_USER is the RS_CS2Host, so
 * the social and chat requests go to it verbatim); everything the launch
 * scripts ask that needs a game -- vars, components, the world -- is
 * answered here, from this state. */
static struct
{
    int varp[E2E_VARS];
    int varbit[E2E_VARS];
    int varc[E2E_VARS];
    char* varcstr[E2E_VARS];
    int next_component;
    int creates;
    int positions;
    int pos_x[E2E_TEXTS];
    int pos_y[E2E_TEXTS];
    int ntexts;
    char* texts[E2E_TEXTS];
    int other_requests;
} g_e2e;

static void
e2e_reset(void)
{
    for( int i = 0; i < E2E_VARS; i++ )
        free(g_e2e.varcstr[i]);
    for( int i = 0; i < g_e2e.ntexts; i++ )
        free(g_e2e.texts[i]);
    memset(&g_e2e, 0, sizeof(g_e2e));
    g_e2e.next_component = 1000;
}

static int
e2e_var_index(int id)
{
    assert(id >= 0);
    assert(id < E2E_VARS);
    return id;
}

static void
e2e_text(struct CS2VM2_Str const* text)
{
    if( g_e2e.ntexts >= E2E_TEXTS )
        return;
    g_e2e.texts[g_e2e.ntexts] = strdup(CS2VM2_StrText(text));
    assert(g_e2e.texts[g_e2e.ntexts]);
    g_e2e.ntexts++;
}

static int
e2e_has_text(char const* want)
{
    for( int i = 0; i < g_e2e.ntexts; i++ )
        if( strcmp(g_e2e.texts[i], want) == 0 )
            return 1;
    return 0;
}

static int
e2e_exec(
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest* request)
{
    switch( request->kind )
    {
    case CS2VM_HOST_REQUEST_PUSH_VAR:
        return CS2VM2_PushInt(vm, g_e2e.varp[e2e_var_index(request->u.PUSH_VAR.varp_id)]);
    case CS2VM_HOST_REQUEST_POP_VAR:
        g_e2e.varp[e2e_var_index(request->u.POP_VAR.varp_id)] = request->u.POP_VAR.value;
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_PUSH_VARBIT:
        return CS2VM2_PushInt(vm, g_e2e.varbit[e2e_var_index(request->u.PUSH_VARBIT.varbit_id)]);
    case CS2VM_HOST_REQUEST_POP_VARBIT:
        g_e2e.varbit[e2e_var_index(request->u.POP_VARBIT.varbit_id)] = request->u.POP_VARBIT.value;
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_PUSH_VARC_INT:
        return CS2VM2_PushInt(vm, g_e2e.varc[e2e_var_index(request->u.PUSH_VARC_INT.varc_id)]);
    case CS2VM_HOST_REQUEST_POP_VARC_INT:
        g_e2e.varc[e2e_var_index(request->u.POP_VARC_INT.varc_id)] = request->u.POP_VARC_INT.value;
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_PUSH_VARC_STRING_OLD:
    {
        char const* v = g_e2e.varcstr[e2e_var_index(request->u.PUSH_VARC_STRING_OLD.varc_id)];
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, v ? v : ""));
    }
    case CS2VM_HOST_REQUEST_POP_VARC_STRING_OLD:
    {
        int const id = e2e_var_index(request->u.POP_VARC_STRING_OLD.varc_id);
        free(g_e2e.varcstr[id]);
        g_e2e.varcstr[id] = strdup(CS2VM2_StrText(request->u.POP_VARC_STRING_OLD.value));
        assert(g_e2e.varcstr[id]);
        return CS2VM_EXECNO_OK;
    }
    case CS2VM_HOST_REQUEST_GOSUB_WITH_PARAMS:
    {
        int const id = request->u.GOSUB_WITH_PARAMS.script_id;
        assert(id >= 0);
        assert(id < OSRS1_SCRIPT_MAX);
        assert(g_scripts[id]);
        return CS2VM2_PushCallScript(vm, g_scripts[id]);
    }
    case CS2VM_HOST_REQUEST_CC_CREATE:
        g_e2e.creates++;
        CS2VM2_SetTargetComponentId(vm, request->u.CC_CREATE.dot_operand, g_e2e.next_component++);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_CC_SETPOSITION:
        if( g_e2e.positions < E2E_TEXTS )
        {
            g_e2e.pos_x[g_e2e.positions] = request->u.CC_SETPOSITION.x;
            g_e2e.pos_y[g_e2e.positions] = request->u.CC_SETPOSITION.y;
        }
        g_e2e.positions++;
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_CC_SETTEXT:
        e2e_text(request->u.CC_SETTEXT.text);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_IF_SETTEXT:
        e2e_text(request->u.IF_SETTEXT.text);
        return CS2VM_EXECNO_OK;
    /* Every component is 100 high with 300 of content: the scrollbar
     * script (72) divides by the content height. */
    case CS2VM_HOST_REQUEST_IF_GETHEIGHT:
    case CS2VM_HOST_REQUEST_CC_GETHEIGHT:
        return CS2VM2_PushInt(vm, 100);
    case CS2VM_HOST_REQUEST_IF_GETSCROLLHEIGHT:
    case CS2VM_HOST_REQUEST_CC_GETSCROLLHEIGHT:
        return CS2VM2_PushInt(vm, 300);
    case CS2VM_HOST_REQUEST_ENUM:
        if( request->u.ENUM.output_type == 's' )
            return CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm));
        return CS2VM2_PushInt(vm, 0);
    /* The real host: the store a launch client reads its friends and chat
     * from. */
    case CS2VM_HOST_REQUEST_FRIEND_COUNT:
    case CS2VM_HOST_REQUEST_FRIEND_GETNAME:
    case CS2VM_HOST_REQUEST_FRIEND_GETWORLD:
    case CS2VM_HOST_REQUEST_IGNORE_COUNT:
    case CS2VM_HOST_REQUEST_IGNORE_GETNAME:
    case CS2VM_HOST_REQUEST_CHAT_GETHISTORYLENGTH:
    case CS2VM_HOST_REQUEST_CHAT_PLAYERNAME:
    case CS2VM_HOST_REQUEST_CHAT_GETFILTER_PUBLIC:
    case CS2VM_HOST_REQUEST_CHAT_GETFILTER_PRIVATE:
    case CS2VM_HOST_REQUEST_CHAT_GETFILTER_TRADE:
    case CS2VM_HOST_REQUEST_OSRS1_CHAT_GETHISTORYTEXT:
    case CS2VM_HOST_REQUEST_OSRS1_CHAT_GETHISTORYTYPE:
    case CS2VM_HOST_REQUEST_OSRS1_CHAT_GETHISTORYNAME:
    case CS2VM_HOST_REQUEST_OSRS1_CHAT_GETHISTORYCHANNEL:
        return RS_CS2Host_Exec(vm, request);
    default:
        break;
    }

    /* Anything else: the instruction's own result shape, zeros and "". */
    {
        struct CS2VM2_Frame const* frame = CS2VM_FRAME(vm);
        int const op = frame->script->opcodes[frame->pc - 1];
        struct CS2VM2OpcodeStack const* row = &g_cs2vm2_opcode_stack[op];
        g_e2e.other_requests++;
        for( int i = 0; i < row->int_out; i++ )
            if( CS2VM2_PushInt(vm, 0) != CS2VM_EXECNO_OK )
                return CS2VM_EXECNO_ERROR;
        for( int i = 0; i < row->str_out; i++ )
            if( CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm)) != CS2VM_EXECNO_OK )
                return CS2VM_EXECNO_ERROR;
        return CS2VM_EXECNO_OK;
    }
}

/* Run script `id`, which takes no arguments; 1 when it ran to the end with
 * both stacks where the script's return shape leaves them. */
static int
e2e_run(
    struct RealHost* r,
    int id)
{
    struct CS2VM2 vm;

    assert(g_scripts[id]);
    assert(g_scripts[id]->int_argument_count == 0);
    assert(g_scripts[id]->string_argument_count == 0);
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &r->host, e2e_exec);
    struct CS2VM2_Thread* t = CS2VM2_ThreadMain(&vm);
    CS2VM2_PushCallScript(t, g_scripts[id]);
    int const result = CS2VM2_RunScript(t);
    int const ok = result != CS2VM_EXECNO_ERROR && t->frame_sp == 0 &&
                   t->ints_stack_top == g_shapes[id].ret_ints && t->strs_stack_top == g_shapes[id].ret_strs;
    if( !ok )
        printf("       script %d: result %d frames %d ints %d strs %d (error at script %d pc %d %s)\n", id,
               result, t->frame_sp, t->ints_stack_top, t->strs_stack_top, t->last_error_script_id,
               t->last_error_pc, CS2_OpCode_String(t->last_error_opcode));
    CS2VM2_Free(&vm);
    return ok;
}

/* Two decodes of one script agree on every field the VM reads. */
static int
same_decoded(
    struct RSCache_CS2_Script const* a,
    struct RSCache_CS2_Script const* b)
{
    if( a->op_count != b->op_count || a->local_int_count != b->local_int_count ||
        a->local_string_count != b->local_string_count || a->int_argument_count != b->int_argument_count ||
        a->string_argument_count != b->string_argument_count || a->switch_table_count != 0 )
        return 0;
    for( int pc = 0; pc < a->op_count; pc++ )
    {
        if( a->opcodes[pc] != b->opcodes[pc] )
            return 0;
        if( a->opcodes[pc] == 3 )
        {
            char const* sa = a->string_operands && a->string_operands[pc] ? a->string_operands[pc] : "";
            char const* sb = b->string_operands[pc] ? b->string_operands[pc] : "";
            if( strcmp(sa, sb) != 0 )
                return 0;
        }
        else if( a->int_operands[pc] != b->int_operands[pc] )
            return 0;
    }
    return 1;
}

/* Load every script of the clientscript table, resolved by `dialect`, into
 * g_scripts. Returns the count loaded. */
static int
load_scripts(
    struct RSCache_Dat2Disk* disk,
    struct RSCache_ReferenceTable const* table,
    struct CS2VM2_Dialect const* dialect,
    int verbose,
    int* decode_failures,
    int* undefined,
    int* distinct,
    int* library_mismatches)
{
    static int wires_seen[65536 / 32];
    int loaded = 0;

    memset(wires_seen, 0, sizeof(wires_seen));
    *library_mismatches = 0;
    *decode_failures = 0;
    *undefined = 0;
    for( int i = 0; i < table->id_count; i++ )
    {
        int const id = table->ids[i];
        struct RSCache_Dat2DiskArchive* archive = RSCache_Dat2DiskArchiveNewLoad(disk, 12, id);
        struct RSCache_CS2_Script src;
        RSCache_CS2_ScriptInit(&src);
        if( !archive || id < 0 || id >= OSRS1_SCRIPT_MAX ||
            !decode_osrs1_script(id, (unsigned char const*)archive->data, archive->data_size, &src) )
        {
            printf("       script %d does not decode\n", id);
            (*decode_failures)++;
            free_decoded(&src);
            if( archive )
                RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        /* The cache library's launch container (what the engine's loader
         * runs: the osrs1 table's clientscript_launch_v1) must read the same
         * script. */
        {
            struct RSCache_ClientScript* lib = RSCache_ClientScriptNewFromDecodeForm(
                id, (uint8_t const*)archive->data, archive->data_size,
                &clientscript_launch_v1, true);
            if( !lib || !same_decoded(&lib->script, &src) )
            {
                printf("       script %d: the cache library's launch decode disagrees\n", id);
                (*library_mismatches)++;
            }
            if( lib )
                RSCache_ClientScriptFree(lib);
        }
        RSCache_Dat2DiskArchiveFree(archive);
        for( int pc = 0; pc < src.op_count; pc++ )
            wires_seen[src.opcodes[pc] >> 5] |= 1 << (src.opcodes[pc] & 31);

        struct CS2VM2_Script* dst = malloc(sizeof(*dst));
        assert(dst);
        int const converted = CS2VM2_ScriptCopyFromRSCache(&src, dst, dialect);
        free_decoded(&src);
        if( !converted )
        {
            printf("       script %d does not convert\n", id);
            (*decode_failures)++;
            free(dst);
            continue;
        }
        if( verbose )
            for( int u = 0; u < dst->undefined_wire_count; u++ )
                printf("       script %d pc %d: wire %d is undefined\n", id, dst->undefined_wires[u].pc,
                       dst->undefined_wires[u].wire);
        *undefined += dst->undefined_wire_count;
        CS2VM2_ScriptPrepare(dst);
        g_scripts[id] = dst;
        loaded++;
    }
    *distinct = 0;
    for( int w = 0; w < 65536; w++ )
        if( wires_seen[w >> 5] & (1 << (w & 31)) )
            (*distinct)++;
    return loaded;
}

static void
free_scripts(void)
{
    for( int id = 0; id < OSRS1_SCRIPT_MAX; id++ )
    {
        if( g_scripts[id] )
        {
            CS2VM2_ScriptFree(g_scripts[id]);
            free(g_scripts[id]);
            g_scripts[id] = NULL;
        }
    }
    memset(g_shapes, 0, sizeof(g_shapes));
}

/* The static stack check over every loaded script; the count that fail. */
static int
stack_check_all(int verbose)
{
    int failures = 0;
    memset(g_shapes, 0, sizeof(g_shapes));
    for( int id = 0; id < OSRS1_SCRIPT_MAX; id++ )
    {
        if( !g_scripts[id] )
            continue;
        if( !sc_analyse(id) )
        {
            if( verbose )
                printf("       script %d: %s\n", id, g_sc_why);
            failures++;
        }
    }
    return failures;
}

static void
test_cache(void)
{
    char const* dir = getenv("TORIRS_OSRS1_CACHE");
    struct stat sb;
    char path[1024];

    if( !dir )
        dir = "../cache.osrs1";
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    printf("osrs1: the real cache (%s)\n", dir);
    if( stat(path, &sb) != 0 )
    {
        printf("  SKIP: no launch cache at %s (set TORIRS_OSRS1_CACHE)\n", dir);
        return;
    }

    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    CHECK(disk != NULL, "the cache opens");
    if( !disk )
        return;
    struct RSCache_ReferenceTable* table = RSCache_Dat2DiskReferenceTable(disk, 12);
    CHECK(table != NULL, "it has a clientscript table");
    if( !table )
    {
        RSCache_Dat2DiskFree(disk);
        return;
    }

    int decode_failures = 0;
    int undefined = 0;
    int distinct = 0;
    int library_mismatches = 0;
    int const loaded = load_scripts(disk, table, &CS2VM2_DIALECT_OSRS_1, 1, &decode_failures, &undefined, &distinct,
                                    &library_mismatches);
    CHECK(loaded == 209 && decode_failures == 0, "%d scripts load, %d fail to decode", loaded, decode_failures);
    CHECK(library_mismatches == 0, "the cache library's launch decoder reads all of them the same (%d differ)",
          library_mismatches);
    CHECK(undefined == 0, "%d undefined wire ids over %d distinct wire ids used", undefined, distinct);
    int const stack_failures = stack_check_all(1);
    CHECK(stack_failures == 0, "static stack check over %d scripts: %d failures", loaded, stack_failures);

    /* End to end. */
    {
        struct RealHost r;
        real_host_init(&r);

        /* Script 125, the friend list: CC_CREATE_V1, FRIEND_GETNAME_V1,
         * CC_SETPOSITION_V1, CC_SETSIZE_V1, a CC_SETONOP hook, a row per
         * friend. */
        e2e_reset();
        CHECK(g_scripts[125] && e2e_run(&r, 125), "script 125 (friend list) runs to the end, stacks balanced");
        CHECK(e2e_has_text("bob") && e2e_has_text("alice"), "it writes both friends' names");
        CHECK(e2e_has_text("<col=ffff00>World 7") || e2e_has_text("World 7"), "and bob's world");
        CHECK(e2e_has_text("Offline"), "and alice offline");
        CHECK(g_e2e.creates == 4, "creating two components per friend, got %d", g_e2e.creates);
        /* Names first (x 1), then worlds (x 101), a row 15 high per friend. */
        CHECK(g_e2e.positions == 4 && g_e2e.pos_x[0] == 1 && g_e2e.pos_y[0] == 0 && g_e2e.pos_y[1] == 15 &&
                  g_e2e.pos_x[2] == 101 && g_e2e.pos_y[3] == 15,
              "placing the rows 15 apart, the world column at 101 (got %d positions: (%d,%d) (%d,%d) (%d,%d))",
              g_e2e.positions, g_e2e.pos_x[0], g_e2e.pos_y[0], g_e2e.pos_x[1], g_e2e.pos_y[1], g_e2e.pos_x[2],
              g_e2e.pos_y[2]);

        /* Script 84, the chatbox: every line read with the OSRS1_ history
         * reads and written with IF_SETTEXT. */
        RS_Chat_AddMessage(&r.chat, 2, "<img=1>Zezima", "zezima", "hello world", 0);
        RS_Chat_AddMessage(&r.chat, 3, "Bob", "bob", "psst", 0);
        e2e_reset();
        CHECK(g_scripts[84] && e2e_run(&r, 84), "script 84 (chatbox lines) runs to the end, stacks balanced");
        CHECK(e2e_has_text("<img=1>Zezima: <col=0000ff>hello world"),
              "it renders the public line from the history columns");
        CHECK(e2e_has_text("From Bob: <col=800000>psst"), "and the private one");

        /* Script 192: notices a new line by the V1 history length. */
        e2e_reset();
        CHECK(g_scripts[192] && e2e_run(&r, 192), "script 192 runs to the end, stacks balanced");
        CHECK(g_e2e.varc[43] == 2, "and keeps the history length in varc 43, got %d", g_e2e.varc[43]);
        e2e_reset();
    }

    free_scripts();

    /* The check has teeth: the same bytes read as a later OldSchool's
     * (OSRS_229 -- the dialect this cache got before OSRS_1 existed) fail it,
     * on the commands whose shapes changed. */
    {
        int wrong_decode = 0;
        int wrong_undefined = 0;
        int wrong_distinct = 0;
        int wrong_library = 0;
        load_scripts(disk, table, &CS2VM2_DIALECT_OSRS_229, 0, &wrong_decode, &wrong_undefined, &wrong_distinct,
                     &wrong_library);
        int const wrong_failures = stack_check_all(0);
        CHECK(wrong_failures > 0, "read as OSRS_229 instead, %d scripts fail the stack check (%d undefined ids)",
              wrong_failures, wrong_undefined);
        free_scripts();
    }
    RSCache_Dat2DiskFree(disk);
}

int
main(void)
{
    printf("TEST: the OldSchool launch (rev 1) CS2 dialect\n");

    test_table();
    test_setters();
    test_real_host();
    test_cache();

    if( g_fail )
    {
        printf("osrs1 dialect: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("osrs1 dialect: all checks passed\n");
    return 0;
}
