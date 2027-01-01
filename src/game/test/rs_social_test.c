/*
 * The CLIENT half of friends / ignore / private chat, as a test.
 *
 * Why this file exists. When the feature landed, the server half had two
 * permanent checks (`ToriRSServer --selftest`'s "the friend service" section and
 * `test-torirsserver-embed`'s social block) and the client half had **none** — the
 * store, the CS2 host ops and the friend-transmit repaint channel were proved
 * once, by hand, in a headless run, and nothing would have gone red if any of
 * them regressed. Every failure this feature actually hit was on the client
 * side, so that was the half without a net:
 *
 *   - `IF_SETONFRIENDTRANSMIT` (2420) sitting in the SETON *discard* group.
 *     The panel then paints once at mount and never again; the add still
 *     reaches the server, so the server-side tests stay green while the list
 *     the player sees stays empty.
 *   - `CC_SETONFRIENDTRANSMIT` (1420) missing from the CC discard group. Not a
 *     no-op: a signature-driven SETON op with no entry in the generated stack
 *     table reaches the meta stub, which *asserts* — the client dies.
 *   - `chat_sendprivate`'s two string pops in the wrong order, which addresses
 *     the message to its own body. Ten opcodes in this family had wrong or
 *     unknown stack shapes for exactly this reason.
 *   - `friend_getname` pushing one string instead of two, which shifts the
 *     string stack under clientscript 125 rather than failing where it happens.
 *
 * So the assertions below are chosen to be the ones those bugs break, and they
 * are driven through the real VM dispatch and the real RS_CS2Host_Exec rather
 * than by calling the handlers directly — a table edit that stops routing an
 * opcode is precisely the regression, and a direct call would not see it.
 *
 * No cache and no server: the provider is an empty dat2 build cache, because
 * nothing on this path reads one. That is deliberate — a gate that skips when
 * a cache is missing is a gate that eventually only ever skips.
 */

#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_host.h"
#include "cs2vm2/cs2vm2_script.h"
#include "engine/dat2/dat2_buildcache.h"
#include "game/rs_chat.h"
#include "game/rs_cs2_host.h"
#include "game/rs_social.h"
#include "game/rs_ui_slots.h"
#include "game/test/cs2_outbox_take.h"
#include "inv/inv_manager.h"
#include "ui/uitree.h"

/* The generated stack-shape table, included for its own sake: the MANUAL_STACK
 * block in gen_opcode_stack.py is the only thing standing between this family
 * and the name-based guess that got it wrong, and a regeneration that loses it
 * would otherwise be invisible until a script desynced. */
#include "cs2vm2/cs2vm2_opcode_stack.gen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
 * Part 1 — the store (rs_social.c)
 * ========================================================================== */

static void
test_store(void)
{
    struct RS_Social social;
    char name[RS_SOCIAL_NAME_LEN];

    printf("social: the client's friend/ignore store\n");

    RS_Social_Init(&social);

    /*
     * -1 while the friend server has not said "loaded", the real count after.
     * Both directions matter and for different reasons: script 125 renders a
     * negative count as "Loading friends list", and script 681 refuses every
     * list mutation with "system busy" while it is negative — so an answer
     * that is negative *after* loading disables the panel's buttons, and one
     * that is non-negative *before* it paints an empty list as though the
     * server had answered.
     */
    /* J4: the deob's 3600 answers -2 while the friend server status is 0,
     * -1 while it is 1, the count at 2 (Statics.method7997); script 125
     * tells -2 (`<= -2`) and -1 apart, though both draw "Loading". */
    social.server_status = RS_SOCIAL_SERVER_LOADING;
    CHECK(RS_Social_FriendCount(&social) == -2, "a friend list at status 0 reads -2, got %d",
        RS_Social_FriendCount(&social));
    social.server_status = RS_SOCIAL_SERVER_CONNECTING;
    CHECK(RS_Social_FriendCount(&social) == -1, "at status 1 -1, got %d", RS_Social_FriendCount(&social));
    social.server_status = RS_SOCIAL_SERVER_CONNECTED;
    CHECK(RS_Social_FriendCount(&social) == 0, "and as its real count once it has");

    CHECK(RS_Social_AddFriend(&social, "bob", 1) == 1, "bob can be added");
    CHECK(RS_Social_FriendCount(&social) == 1, "and the list is one long");
    CHECK(RS_Social_FriendWorld(&social, 0) == 1, "carrying the world he is on");

    /*
     * One player, three spellings. Names reach this store lowercase from a
     * packet, capitalised from a chat line and with spaces from a typed
     * prompt; keyed by display string they were three players, and "Del
     * Friend" on a row the panel drew as "Bob" then deleted nothing.
     */
    CHECK(RS_Social_AddFriend(&social, "Bob", 1) == 0, "adding him again under another case does nothing");
    CHECK(RS_Social_FriendCount(&social) == 1, "so he is still one entry");
    CHECK(RS_Social_IsFriend(&social, "BOB"), "and any spelling finds him");

    /* The panel is handed the name as it was given, not title-cased: the
     * rev-239 client shows a Username unchanged (deob class7.method35), so a
     * wire "iGud PK" is "iGud PK", never "IGud PK". */
    RS_Social_FriendName(&social, 0, name, (int)sizeof(name));
    CHECK(strcmp(name, "bob") == 0, "the panel is handed the name as stored, got \"%s\"", name);
    RS_Social_AddFriend(&social, "iGud PK", 1);
    RS_Social_FriendName(&social, 1, name, (int)sizeof(name));
    CHECK(strcmp(name, "iGud PK") == 0, "a wire spelling keeps its case, got \"%s\"", name);
    CHECK(RS_Social_DelFriend(&social, "igud_pk") == 1, "and is still found by its key");

    RS_Social_DisplayName("bob_smith", name, (int)sizeof(name));
    CHECK(strcmp(name, "Bob Smith") == 0, "underscores become spaces and words capitalise, got \"%s\"", name);

    /* Deletion closes the gap rather than swapping the tail in: the panel
     * draws the list in index order and a swap silently reorders it. */
    RS_Social_AddFriend(&social, "carol", 0);
    RS_Social_AddFriend(&social, "dave", 2);
    CHECK(RS_Social_DelFriend(&social, "Carol") == 1, "carol can be deleted under a different case");
    CHECK(RS_Social_FriendCount(&social) == 2, "leaving two");
    RS_Social_FriendName(&social, 1, name, (int)sizeof(name));
    CHECK(strcmp(name, "dave") == 0, "and the gap closes rather than the tail being swapped in, got \"%s\"", name);

    CHECK(RS_Social_DelFriend(&social, "nobody") == 0, "deleting a stranger changes nothing");

    /* J4: the ignore count is -1 until the friend server has loaded (deob
     * 3621: method1217, status 2, or -1). Not "never negative": that lets
     * script 681 add an ignore and script 129 draw an empty list before the
     * server had answered. */
    social.server_status = RS_SOCIAL_SERVER_LOADING;
    CHECK(RS_Social_IgnoreCount(&social) == -1, "the ignore count is -1 while loading, got %d",
        RS_Social_IgnoreCount(&social));
    social.server_status = RS_SOCIAL_SERVER_CONNECTING;
    CHECK(RS_Social_IgnoreCount(&social) == -1, "and at status 1");
    social.server_status = RS_SOCIAL_SERVER_CONNECTED;
    CHECK(RS_Social_IgnoreCount(&social) == 0, "the ignore list starts empty once loaded");
    CHECK(RS_Social_AddIgnore(&social, "eve") == 1, "eve can be ignored");
    CHECK(RS_Social_IsIgnored(&social, "Eve"), "and is found under any spelling");
    CHECK(!RS_Social_IsFriend(&social, "eve"), "without joining the friend list");
    CHECK(RS_Social_IgnoreCount(&social) == 1, "and counts one");
}

/* ==========================================================================
 * Part 2 — VM dispatch, against a recording host
 *
 * What this isolates from part 3: whether the opcode reaches a handler at all,
 * and in what shape. A routing table that drops an opcode into a discard group
 * is invisible to anything that calls the handler directly.
 * ========================================================================== */

struct RecordingHost
{
    int calls;
    enum CS2VM_HostRequestKind kind;
    int social_index;
    int chat_public_mode;
    int chat_private_mode;
    int chat_trade_mode;
    int chat_type;
    char seen_name[64];
    char seen_text[64];
};

static int
recording_host_exec(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request)
{
    struct RecordingHost* host = (struct RecordingHost*)thread->vm->user;

    host->calls++;
    host->kind = request->kind;
    if( request->kind == CS2VM_HOST_REQUEST_FRIEND_GETNAME )
    {
        host->social_index = request->u.FRIEND_GETNAME.index;
        snprintf(
            host->seen_name,
            sizeof(host->seen_name),
            "%s",
            CS2VM2_StrText(request->u.FRIEND_GETNAME.name));
    }
    else if( request->kind == CS2VM_HOST_REQUEST_FRIEND_ADD )
    {
        host->social_index = request->u.FRIEND_ADD.index;
        snprintf(
            host->seen_name,
            sizeof(host->seen_name),
            "%s",
            CS2VM2_StrText(request->u.FRIEND_ADD.name));
    }
    switch( request->kind )
    {
#define RECORD_CHAT(req_name)                                                                      \
    case CS2VM_HOST_REQUEST_##req_name:                                                            \
        host->chat_public_mode = request->u.req_name.public_mode;                                  \
        host->chat_private_mode = request->u.req_name.private_mode;                                \
        host->chat_trade_mode = request->u.req_name.trade_mode;                                    \
        host->chat_type = request->u.req_name.type;                                                \
        snprintf(                                                                                  \
            host->seen_name,                                                                       \
            sizeof(host->seen_name),                                                               \
            "%s",                                                                                  \
            CS2VM2_StrText(request->u.req_name.name));                                             \
        snprintf(                                                                                  \
            host->seen_text,                                                                       \
            sizeof(host->seen_text),                                                               \
            "%s",                                                                                  \
            CS2VM2_StrText(request->u.req_name.text));                                             \
        break
        RECORD_CHAT(CHAT_SETFILTER);
        RECORD_CHAT(CHAT_SENDPUBLIC);
        RECORD_CHAT(CHAT_SENDPRIVATE);
#undef RECORD_CHAT
    default:
        return CS2VM_EXECNO_OK;
    }
    return CS2VM_EXECNO_OK;
}

/*
 * Assemble and run a one-opcode script. `pushes[i]` is an int constant unless
 * it is STR_PUSH, in which case `strs[str_cursor++]` goes on the string stack
 * instead — which is how the real scripts interleave the two stacks.
 */
#define STR_PUSH 0x7f000001

static void
run_op(
    struct RecordingHost* host,
    int op,
    int operand,
    int const* pushes,
    int push_count,
    char const* const* strs,
    int* out_top_int,
    int* out_int_depth)
{
    struct CS2VM2 vm;
    struct CS2VM2_Script script;
    int const op_count = push_count + 2;
    int str_cursor = 0;

    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, host, recording_host_exec);

    CS2VM2_ScriptInit(&script);
    script.script_id = 9995;
    script.op_count = op_count;
    script.opcodes = calloc((size_t)op_count, sizeof(uint16_t));
    script.int_operands = calloc((size_t)op_count, sizeof(int));
    script.string_operands = calloc((size_t)op_count, sizeof(char*));

    for( int i = 0; i < push_count; i++ )
    {
        if( pushes[i] == STR_PUSH )
        {
            script.opcodes[i] = (uint16_t)CS2_OP_PUSH_CONSTANT_STRING;
            script.string_operands[i] = strdup(strs && strs[str_cursor] ? strs[str_cursor] : "");
            str_cursor++;
            continue;
        }
        script.opcodes[i] = (uint16_t)CS2_OP_PUSH_CONSTANT_INT;
        script.int_operands[i] = pushes[i];
    }
    script.opcodes[push_count] = (uint16_t)op;
    script.int_operands[push_count] = operand;
    script.opcodes[push_count + 1] = (uint16_t)CS2_OP_RETURN;

    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(&vm);
    CS2VM2_ScriptPrepare(&script); /* what a loader does */
    CS2VM2_PushCallScript(thread, &script);
    CS2VM2_RunScript(thread);

    if( out_int_depth )
        *out_int_depth = thread->ints_stack_top;
    if( out_top_int )
    {
        *out_top_int = 0;
        CS2VM2_PopInt(thread, out_top_int);
    }

    CS2VM2_Free(&vm);
    for( int i = 0; i < push_count; i++ )
        free(script.string_operands[i]);
    free(script.opcodes);
    free(script.int_operands);
    free(script.string_operands);
}

/* The friend names in list order, joined with spaces, for one CHECK. */
static char const*
friend_order(struct RS_Social const* social)
{
    static char order[512];
    order[0] = '\0';
    for( int i = 0; i < social->friend_count; i++ )
    {
        if( i )
            strcat(order, " ");
        strcat(order, social->friend_name[i]);
    }
    return order;
}

/* ==========================================================================
 * Part 1b — sort chains (FRIENDLIST_SORT_* / IGNORELIST_SORT_*)
 * ========================================================================== */

static void
test_sort_chains(void)
{
    struct RS_Social social;

    printf("social: friend / ignore list sort chains\n");

    RS_Social_Init(&social);
    social.node_id = 5;
    RS_Social_AddFriend(&social, "dave", 0);
    RS_Social_AddFriend(&social, "bob", 7);
    RS_Social_AddFriend(&social, "carol", 5);
    RS_Social_AddFriend(&social, "alice", 7);

    /* No chain: the client's natural order, by name. */
    RS_Social_SortFriends(&social);
    CHECK(strcmp(friend_order(&social), "alice bob carol dave") == 0,
        "apply with no chain sorts by name, got \"%s\"", friend_order(&social));

    /* A chaining step defers on a tie: online first, then world descending,
     * and alice/bob (both world 7) keep their existing order -- the sort is
     * stable, like Arrays.sort. */
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_ONLINE_STATUS, true);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_WORLD, false);
    RS_Social_SortFriends(&social);
    CHECK(strcmp(friend_order(&social), "alice bob carol dave") == 0,
        "online, then world descending, stable on ties, got \"%s\"", friend_order(&social));

    /* Own world first; a tie there defers to the next step. */
    RS_Social_SortReset(&social.friend_sort);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_ONLINE_WORLD, true);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_NAME, false);
    RS_Social_SortFriends(&social);
    CHECK(strcmp(friend_order(&social), "carol dave bob alice") == 0,
        "our world first, the rest by name descending, got \"%s\"", friend_order(&social));

    /* A step after a terminal comparator is dropped, as the client drops it:
     * name ascending decides everything and the world step never runs. */
    RS_Social_SortReset(&social.friend_sort);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_NAME, true);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_WORLD, true);
    CHECK(social.friend_sort.count == 1, "a step after a terminal comparator is not added");
    RS_Social_SortFriends(&social);
    CHECK(strcmp(friend_order(&social), "alice bob carol dave") == 0,
        "the terminal name step alone orders the list, got \"%s\"", friend_order(&social));

    /* "Both online" decides outright; a pair that is not both online defers to
     * the next step. Offline dave meets world ascending there, and world 0
     * sorts first. */
    RS_Social_SortReset(&social.friend_sort);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_ONLINE_NAME, false);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_WORLD, true);
    RS_Social_SortFriends(&social);
    CHECK(strcmp(friend_order(&social), "dave carol bob alice") == 0,
        "both online orders by name descending; offline dave defers to world, got \"%s\"",
        friend_order(&social));

    /* The world-change serial: each change takes the next serial, so the
     * friend who changed most recently sorts last ascending. */
    int bob = -1;
    for( int i = 0; i < social.friend_count; i++ )
        if( strcmp(social.friend_name[i], "bob") == 0 )
            bob = i;
    CHECK(bob >= 0, "bob is on the list for the serial check");
    RS_Social_SetFriendWorld(&social, bob, 9);
    RS_Social_SortReset(&social.friend_sort);
    RS_Social_SortAppend(&social.friend_sort, RS_SOCIAL_SORT_LAST_WORLD_CHANGE, true);
    RS_Social_SortFriends(&social);
    CHECK(strcmp(social.friend_name[social.friend_count - 1], "bob") == 0,
        "the latest world change sorts last, got \"%s\"", friend_order(&social));

    /* A friend first reported offline gets a negated serial and sorts first. */
    RS_Social_AddFriend(&social, "erin", 0);
    RS_Social_SortFriends(&social);
    CHECK(strcmp(social.friend_name[0], "erin") == 0,
        "a first report of offline negates the serial, got \"%s\"", friend_order(&social));

    /* The name sorts compare the Username key (deob class628 ->
     * class7.method28), not the shown spelling: "Amy" and "amy" sort the
     * same, and a capital does not jump the list. */
    {
        struct RS_Social cased;

        RS_Social_Init(&cased);
        RS_Social_AddFriend(&cased, "bob", 0);
        RS_Social_AddFriend(&cased, "Zed", 0);
        RS_Social_AddFriend(&cased, "Amy\xa0" "Lee", 0);
        RS_Social_AddFriend(&cased, "amy_k", 0);
        RS_Social_AddFriend(&cased, "aZz", 0);
        RS_Social_AddFriend(&cased, "abc", 0);
        RS_Social_SortFriends(&cased);
        CHECK(strcmp(friend_order(&cased), "abc amy_k Amy\xa0" "Lee aZz bob Zed") == 0,
            "names sort by their key, case and separators folded, got \"%s\"", friend_order(&cased));
    }

    /* Ignores: name, either direction. */
    RS_Social_AddIgnore(&social, "zed");
    RS_Social_AddIgnore(&social, "amy");
    RS_Social_SortAppend(&social.ignore_sort, RS_SOCIAL_SORT_LEGACY, false);
    RS_Social_SortIgnores(&social);
    CHECK(strcmp(social.ignore_name[0], "zed") == 0, "ignore list sorts by name descending");
}

static void
test_vm_dispatch(void)
{
    printf("social: CS2 dispatch — the opcode reaches a handler, in the right shape\n");

    /* FRIEND_GETNAME(index): one int arg, and the host sees it. */
    {
        struct RecordingHost host;
        int const pushes[1] = { 3 };
        memset(&host, 0, sizeof(host));
        run_op(&host, CS2_OP_FRIEND_GETNAME_V2, 0, pushes, 1, NULL, NULL, NULL);
        CHECK(host.calls == 1, "friend_getname reaches the host");
        CHECK(host.kind == CS2VM_HOST_REQUEST_FRIEND_GETNAME, "as a FRIEND_GETNAME request");
        CHECK(host.social_index == 3, "carrying the index it was given, got %d", host.social_index);
    }

    /* FRIEND_ADD(username): one string arg. */
    {
        struct RecordingHost host;
        int const pushes[1] = { STR_PUSH };
        char const* strs[1] = { "bob" };
        memset(&host, 0, sizeof(host));
        run_op(&host, CS2_OP_FRIEND_ADD, 0, pushes, 1, strs, NULL, NULL);
        CHECK(host.calls == 1, "friend_add reaches the host");
        CHECK(host.kind == CS2VM_HOST_REQUEST_FRIEND_ADD, "as a FRIEND_ADD request");
        CHECK(strcmp(host.seen_name, "bob") == 0, "with the name, got \"%s\"", host.seen_name);
    }

    /*
     * CHAT_SENDPRIVATE(username, mes) — the transposition test.
     *
     * Both arguments are strings, so a swapped pop order type-checks, runs,
     * and sends the message body to a player named after the message. The
     * host-op stage caught this by hand: `MESSAGE_PRIVATE to=hi_there "Guest"`.
     */
    {
        struct RecordingHost host;
        int const pushes[2] = { STR_PUSH, STR_PUSH };
        char const* strs[2] = { "bob", "hi there" };
        memset(&host, 0, sizeof(host));
        run_op(&host, CS2_OP_CHAT_SENDPRIVATE, 0, pushes, 2, strs, NULL, NULL);
        CHECK(host.calls == 1, "chat_sendprivate reaches the host");
        CHECK(host.kind == CS2VM_HOST_REQUEST_CHAT_SENDPRIVATE, "as a CHAT_SENDPRIVATE request");
        CHECK(strcmp(host.seen_name, "bob") == 0, "addressed to the first argument, got \"%s\"", host.seen_name);
        CHECK(strcmp(host.seen_text, "hi there") == 0, "with the second as the body, got \"%s\"", host.seen_text);
    }

    /*
     * CHAT_SENDPUBLIC(mes, chat_type) — the mixed-arity twin of the test
     * above.
     *
     * The transposition the case above guards cannot happen here: ints and
     * strings are separate stacks, so a string argument and an int argument
     * never contend for a slot. What this pins instead is that the opcode is
     * read as one of EACH — copying its private twin's two-string shape pops a
     * string nobody pushed, and the submit aborts with the line still in the
     * box — and that the int lands in the request's chat type. It was
     * read as the packet's colour and effect until 2026-12-31, so a line for
     * the friends chat (2) was said aloud.
     */
    {
        struct RecordingHost host;
        int const pushes[2] = { STR_PUSH, 2 };
        char const* strs[1] = { "hi there" };
        memset(&host, 0, sizeof(host));
        run_op(&host, CS2_OP_CHAT_SENDPUBLIC_V2, 0, pushes, 2, strs, NULL, NULL);
        CHECK(host.calls == 1, "chat_sendpublic reaches the host");
        CHECK(host.kind == CS2VM_HOST_REQUEST_CHAT_SENDPUBLIC, "as a CHAT_SENDPUBLIC request");
        CHECK(
            strcmp(host.seen_text, "hi there") == 0,
            "with the first argument as the body, got \"%s\"",
            host.seen_text);
        CHECK(host.chat_type == 2, "and the second as the chat type, got %d", host.chat_type);
    }

    /* CHAT_SETFILTER(public, private, trade) — three ints in source order. */
    {
        struct RecordingHost host;
        int const pushes[3] = { 1, 2, 0 };
        memset(&host, 0, sizeof(host));
        run_op(&host, CS2_OP_CHAT_SETFILTER, 0, pushes, 3, NULL, NULL, NULL);
        CHECK(host.calls == 1, "chat_setfilter reaches the host");
        CHECK(host.kind == CS2VM_HOST_REQUEST_CHAT_SETFILTER, "as a CHAT_SETFILTER request");
        CHECK(
            host.chat_public_mode == 1 && host.chat_private_mode == 2 &&
                host.chat_trade_mode == 0,
            "with its three modes in source order, got %d/%d/%d",
            host.chat_public_mode,
            host.chat_private_mode,
            host.chat_trade_mode);
    }

    /*
     * IF_SETONFRIENDTRANSMIT (2420) — the load-bearing one.
     *
     * This registration IS the friends panel's whole reactive path. Put it
     * back in the SETON discard group and every server-side test stays green
     * while the list paints once at mount and never again. Stack shape:
     * int [scriptId, widgetUid], string [signature]; an empty signature takes
     * no further args.
     */
    {
        struct RecordingHost host;
        /* The uid and the script id are opaque here — the assertion is about
         * routing, not about which component or script. Deliberately not a real
         * interface id: this file resolves no names through the pack, so it may
         * not spell one either. */
        int const pushes[3] = { 0xC0DE, STR_PUSH, 0xBEEF };
        char const* strs[1] = { "" };
        memset(&host, 0, sizeof(host));
        run_op(&host, CS2_OP_IF_SETONFRIENDTRANSMIT, 0, pushes, 3, strs, NULL, NULL);
        CHECK(host.calls == 1, "if_setonfriendtransmit reaches the host rather than being discarded");
        CHECK(
            host.kind == CS2VM_HOST_REQUEST_IF_SETONFRIENDTRANSMIT,
            "as its own request kind, so the slot resolver can find the hook");
    }

    /*
     * CC_SETONFRIENDTRANSMIT (1420) — the twin, which is discarded on purpose.
     *
     * "Discarded" has to mean *parsed and dropped*, not "not routed": an
     * unrouted signature-driven SETON op falls through to the stack-meta stub,
     * which asserts and kills the client. The property asserted here is that
     * the op consumes exactly its own operands — a sentinel pushed underneath
     * must still be on the stack, and be the only thing left.
     *
     * A CC_* registration takes its component from the *operand* (active/dot),
     * not from the int stack, so unlike its IF twin there is no widget uid to
     * push: int [scriptId], string [signature].
     */
    {
        struct RecordingHost host;
        int const pushes[3] = { 0x5EED, 631, STR_PUSH };
        char const* strs[1] = { "" };
        int top = 0, depth = 0;
        memset(&host, 0, sizeof(host));
        run_op(&host, CS2_OP_CC_SETONFRIENDTRANSMIT, 0, pushes, 3, strs, &top, &depth);
        CHECK(depth == 1, "cc_setonfriendtransmit consumes exactly its own operands, %d left", depth);
        CHECK(top == 0x5EED, "leaving the sentinel below it untouched, got 0x%X", top);
        CHECK(
            host.kind == CS2VM_HOST_REQUEST_CC_SETONFRIENDTRANSMIT,
            "and retains its own request kind while the host drops it deliberately");
    }
}

/* ==========================================================================
 * Part 3 — the real host, over a real store
 * ========================================================================== */

static int
call_social(
    struct CS2VM2_Thread* t,
    int opcode,
    int index,
    char const* name)
{
    struct CS2VM_HostRequest req;
    memset(&req, 0, sizeof(req));
    req.kind = CS2VM_HostRequestKindOf(opcode);
    switch( req.kind )
    {
#define SET_SOCIAL_REQUEST(name_)                                           \
    case CS2VM_HOST_REQUEST_##name_:                                        \
        req.u.name_.opcode = opcode;                                \
        req.u.name_.index = index;                                  \
        req.u.name_.name = name ? CS2VM2_StrDup(t, name) : NULL;   \
        break
        SET_SOCIAL_REQUEST(FRIEND_COUNT);
        SET_SOCIAL_REQUEST(FRIEND_GETNAME);
        SET_SOCIAL_REQUEST(FRIEND_GETWORLD);
        SET_SOCIAL_REQUEST(FRIEND_GETRANK);
        SET_SOCIAL_REQUEST(FRIEND_ADD);
        SET_SOCIAL_REQUEST(FRIEND_DEL);
        SET_SOCIAL_REQUEST(IGNORE_ADD);
        SET_SOCIAL_REQUEST(IGNORE_DEL);
        SET_SOCIAL_REQUEST(FRIEND_TEST);
        SET_SOCIAL_REQUEST(IGNORE_COUNT);
        SET_SOCIAL_REQUEST(IGNORE_GETNAME);
        SET_SOCIAL_REQUEST(IGNORE_TEST);
#undef SET_SOCIAL_REQUEST
    default:
        assert(0 && "call_social: unexpected opcode");
        return CS2VM_EXECNO_ERROR;
    }
    return RS_CS2Host_Exec(t, &req);
}

static void
test_host_ops(void)
{
    struct UITree* tree = UITree_New(256);
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    struct InvManager invs;
    struct RS_CS2Host host;
    struct RS_Social social;
    struct RS_Chat chat;
    struct CS2VM2 vm;
    int filter_modes[3] = { 0, 0, 0 };
    int iv = 0;
    struct CS2VM2_Str* sv = NULL;
    struct CS2VM2_Str* sv2 = NULL;

    printf("social: the host ops answer from the store, and the mutators do both halves\n");

    InvManager_Init(&invs);
    RS_CS2Host_Init(&host, tree, provider, &invs, NULL, NULL, NULL);
    RS_CS2Host_MakeTables(&host);
    RS_Social_Init(&social);
    RS_Chat_Init(&chat, "Player");
    RS_Social_AddFriend(&social, "bob", 7);
    RS_CS2Host_SetSocial(&host, &social, filter_modes, 7);
    RS_CS2Host_SetChat(&host, &chat);

    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &host, RS_CS2Host_Exec);
    struct CS2VM2_Thread* t = CS2VM2_ThreadMain(&vm);

    /* friend_count: the value clientscript 125 branches on. */
    call_social(t, CS2_OP_FRIEND_COUNT, 0, NULL);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == 1, "friend_count answers the store, got %d", iv);

    social.server_status = RS_SOCIAL_SERVER_LOADING;
    call_social(t, CS2_OP_FRIEND_COUNT, 0, NULL);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == -2, "and answers -2 while the friend server is still loading, got %d", iv);
    call_social(t, CS2_OP_IGNORE_COUNT, 0, NULL);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == -1, "ignore_count answers -1 then (deob 3621), got %d", iv);
    social.server_status = RS_SOCIAL_SERVER_CONNECTED;
    call_social(t, CS2_OP_IGNORE_COUNT, 0, NULL);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == 0, "and the count once loaded, got %d", iv);

    /*
     * friend_getname pushes TWO strings — the display name and the player's
     * previous name. Pushing one shifts clientscript 125's string stack and
     * fails somewhere else entirely, which is why it is asserted here.
     */
    call_social(t, CS2_OP_FRIEND_GETNAME_V2, 0, NULL);
    CHECK(CS2VM2_PopStr(t, &sv) == CS2VM_EXECNO_OK, "friend_getname pushes a second string");
    CHECK(sv && sv->len == 0, "which is empty for a friend who never renamed");
    CHECK(CS2VM2_PopStr(t, &sv2) == CS2VM_EXECNO_OK, "and a first");
    CHECK(sv2 && strcmp(sv2->text, "bob") == 0, "which is the name as stored, got \"%s\"", sv2 ? sv2->text : "(null)");

    /* A renamed friend's previous name and rank, as UPDATE_FRIENDLIST gave them. */
    snprintf(social.friend_previous_name[0], RS_SOCIAL_NAME_LEN, "%s", "Old\xa0" "Bob");
    social.friend_rank[0] = 3;
    call_social(t, CS2_OP_FRIEND_GETNAME_V2, 0, NULL);
    CS2VM2_PopStr(t, &sv);
    CS2VM2_PopStr(t, &sv2);
    CHECK(sv && strcmp(sv->text, "Old\xa0" "Bob") == 0, "the second string is the previous name as the wire spelled it, got \"%s\"", sv ? sv->text : "(null)");
    call_social(t, CS2_OP_FRIEND_GETRANK, 0, NULL);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == 3, "friend_getrank answers the stored rank, got %d", iv);
    social.friend_previous_name[0][0] = '\0';

    /* map_world: the header reads "World N" off this, and a friend row is only
     * green when friend_getworld equals it. Stubbed to 0 it read "World 0". */
    {
        struct CS2VM_HostRequest req;
        memset(&req, 0, sizeof(req));
        req.kind = CS2VM_HOST_REQUEST_MAP_WORLD;
        RS_CS2Host_Exec(t, &req);
        CS2VM2_PopInt(t, &iv);
        CHECK(iv == 7, "map_world answers this client's world, got %d", iv);
    }

    call_social(t, CS2_OP_FRIEND_GETWORLD, 0, NULL);
    CS2VM2_PopInt(t, &iv);
    CHECK(iv == 7, "friend_getworld answers the stored world, got %d", iv);

    /*
     * J5: an add only ASKS. The rev-239 client's 3605 and 3607 (class58
     * .method1188 / method1218) send FRIENDLIST_ADD / IGNORELIST_ADD and
     * change nothing locally: the row appears when the server's
     * UPDATE_FRIENDLIST / UPDATE_IGNORELIST does (index 236 [24673]: the add,
     * the answer at [24675]). A script that reads the list straight after
     * asking sees it unchanged. Deletes are local and sent (method1233,
     * method1171).
     */
    {
        struct RS_CS2SocialSend send;
        char name[] = "carol";
        int lines = RS_Chat_TypeCount(&chat, 30);

        host.friend_transmit_dirty = 0;
        call_social(t, CS2_OP_FRIEND_ADD, 0, name);
        CHECK(!RS_Social_IsFriend(&social, "carol"), "friend_add does not write the local store");
        call_social(t, CS2_OP_FRIEND_COUNT, 0, NULL);
        CS2VM2_PopInt(t, &iv);
        CHECK(iv == 1, "so friend_count straight after still reads 1, got %d", iv);
        CHECK(host.friend_transmit_dirty == 0, "nor flags a repaint");
        CHECK(Cs2Outbox_TestTakeSend(&host.outbox, &send), "it queues a packet for the server");
        CHECK(
            send.kind == RS_CS2_SOCIAL_SEND_FRIEND_ADD && strcmp(send.name, "carol") == 0,
            "naming the player asked for, got kind=%d \"%s\"",
            send.kind,
            send.name);

        call_social(t, CS2_OP_IGNORE_ADD, 0, name);
        CHECK(!RS_Social_IsIgnored(&social, "carol"), "ignore_add does not write the local store either");
        CHECK(Cs2Outbox_TestTakeSend(&host.outbox, &send) && send.kind == RS_CS2_SOCIAL_SEND_IGNORE_ADD,
            "and queues IGNORELIST_ADD");
        CHECK(RS_Chat_TypeCount(&chat, 30) == lines, "a request that is sent prints nothing");

        /* The client's own refusals, each a type-30 line and no packet. */
        {
            char bob[] = "Bob";
            char me[] = "my name";
            struct RS_ChatNode const* line;

            call_social(t, CS2_OP_FRIEND_ADD, 0, bob);
            line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
            CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "a friend already listed is not sent");
            CHECK(line && strcmp(line->text, "Bob is already on your friend list") == 0,
                "and says so, got \"%s\"", line ? line->text : "(none)");
            call_social(t, CS2_OP_IGNORE_ADD, 0, bob);
            line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
            CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "an ignore of a friend is not sent");
            CHECK(line && strcmp(line->text, "Please remove Bob from your friend list first") == 0,
                "and says so, got \"%s\"", line ? line->text : "(none)");

            snprintf(host.local_player_name, sizeof(host.local_player_name), "%s", "My\xa0" "Name");
            call_social(t, CS2_OP_FRIEND_ADD, 0, me);
            line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
            CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "the local player is not sent");
            CHECK(line && strcmp(line->text, "You can't add yourself to your own friend list") == 0,
                "got \"%s\"", line ? line->text : "(none)");
            call_social(t, CS2_OP_IGNORE_ADD, 0, me);
            line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
            CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "nor as an ignore");
            CHECK(line && strcmp(line->text, "You can't add yourself to your own ignore list") == 0,
                "got \"%s\"", line ? line->text : "(none)");
            host.local_player_name[0] = '\0';

            RS_Social_AddIgnore(&social, "eve");
            {
                char eve[] = "Eve";

                call_social(t, CS2_OP_FRIEND_ADD, 0, eve);
                line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
                CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "an ignored player is not befriended");
                CHECK(line && strcmp(line->text, "Please remove Eve from your ignore list first") == 0,
                    "got \"%s\"", line ? line->text : "(none)");
                call_social(t, CS2_OP_IGNORE_ADD, 0, eve);
                line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
                CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "nor ignored twice");
                CHECK(line && strcmp(line->text, "Eve is already on your ignore list") == 0,
                    "got \"%s\"", line ? line->text : "(none)");
            }
            RS_Social_DelIgnore(&social, "eve");
        }

        /*
         * A free account's lists are full at 200 friends and 100 ignores, a
         * member's at 400 (deob Statics.method1180 / class58.method1182 on
         * the login's member byte, client.field770): refused with the
         * reference's line, and nothing sent.
         */
        {
            char dave[] = "Dave";
            char added[RS_SOCIAL_NAME_LEN];
            struct RS_ChatNode const* line;
            int had_friends = social.friend_count;
            int had_ignores = social.ignore_count;

            for( int i = social.friend_count; i < RS_SOCIAL_FRIEND_FREE_MAX; i++ )
            {
                snprintf(added, sizeof(added), "pal%d", i);
                RS_Social_AddFriend(&social, added, 0);
            }
            for( int i = social.ignore_count; i < RS_SOCIAL_IGNORE_FREE_MAX; i++ )
            {
                snprintf(added, sizeof(added), "pest%d", i);
                RS_Social_AddIgnore(&social, added);
            }
            CHECK(social.friend_count == 200 && social.ignore_count == 100, "200 friends and 100 ignores");

            host.member = 0;
            call_social(t, CS2_OP_FRIEND_ADD, 0, dave);
            line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
            CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "a free account's 201st friend is not sent");
            CHECK(line && strcmp(line->text,
                                 "Your friend list is full. Max of 200 for free users, and 400 for members") == 0,
                "and the list is full, got \"%s\"", line ? line->text : "(none)");
            call_social(t, CS2_OP_IGNORE_ADD, 0, dave);
            line = RS_Chat_NodeByTypeAndLine(&chat, 30, 0);
            CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "nor its 101st ignore");
            CHECK(line && strcmp(line->text,
                                 "Your ignore list is full. Max of 100 for free users, and 400 for members") == 0,
                "got \"%s\"", line ? line->text : "(none)");

            host.member = 1;
            call_social(t, CS2_OP_FRIEND_ADD, 0, dave);
            CHECK(Cs2Outbox_TestTakeSend(&host.outbox, &send) && send.kind == RS_CS2_SOCIAL_SEND_FRIEND_ADD,
                "a member's 201st friend is asked for");
            call_social(t, CS2_OP_IGNORE_ADD, 0, dave);
            CHECK(Cs2Outbox_TestTakeSend(&host.outbox, &send) && send.kind == RS_CS2_SOCIAL_SEND_IGNORE_ADD,
                "and its 101st ignore");
            CHECK(!RS_Social_FriendListFull(&social, 1) && !RS_Social_IgnoreListFull(&social, 1),
                "a member's lists are not full below 400");
            CHECK(RS_Social_FriendListFull(&social, 2), "only the byte 1 is a member (`field770 == 1`)");

            for( int i = had_friends; i < RS_SOCIAL_FRIEND_FREE_MAX; i++ )
            {
                snprintf(added, sizeof(added), "pal%d", i);
                RS_Social_DelFriend(&social, added);
            }
            for( int i = had_ignores; i < RS_SOCIAL_IGNORE_FREE_MAX; i++ )
            {
                snprintf(added, sizeof(added), "pest%d", i);
                RS_Social_DelIgnore(&social, added);
            }
            host.member = 0;
        }

        /* Deletes stay local and are sent. */
        RS_Social_AddFriend(&social, "carol", 0);
        call_social(t, CS2_OP_FRIEND_DEL, 0, name);
        CHECK(!RS_Social_IsFriend(&social, "carol"), "friend_del drops her locally");
        CHECK(Cs2Outbox_TestTakeSend(&host.outbox, &send), "and queues the delete");
        CHECK(send.kind == RS_CS2_SOCIAL_SEND_FRIEND_DEL, "as a delete, got kind=%d", send.kind);
        CHECK(!Cs2Outbox_TestTakeSend(&host.outbox, &send), "the queue drains empty");
    }

    /* Both history forms have fixed generated stack contracts.  The basic
     * form still includes friend-state (six results); EX appends its two
     * reserved values (eight).  An under-push here shifts every later local in
     * rebuildchatbox even when the history lookup misses. */
    {
        struct CS2VM_HostRequest req;
        int ints_before = t->ints_stack_top;
        int strs_before = t->strs_stack_top;

        memset(&req, 0, sizeof(req));
        req.kind = CS2VM_HOST_REQUEST_CHAT_GETHISTORY_BYUID_PRE195;
        req.u.CHAT_GETHISTORY_BYUID_PRE195.opcode = CS2_OP_CHAT_GETHISTORY_BYUID_PRE195;
        req.u.CHAT_GETHISTORY_BYUID_PRE195.uid = 999;
        CHECK(RS_CS2Host_Exec(t, &req) == CS2VM_EXECNO_OK, "basic history lookup completes");
        CHECK(t->ints_stack_top - ints_before == 3 && t->strs_stack_top - strs_before == 3,
              "basic history pushes 3 ints/3 strings, got %d/%d",
              t->ints_stack_top - ints_before, t->strs_stack_top - strs_before);
        t->ints_stack_top = ints_before;
        t->strs_stack_top = strs_before;

        memset(&req, 0, sizeof(req));
        req.kind = CS2VM_HOST_REQUEST_CHAT_GETHISTORY_BYUID;
        req.u.CHAT_GETHISTORY_BYUID.opcode = CS2_OP_CHAT_GETHISTORY_BYUID;
        req.u.CHAT_GETHISTORY_BYUID.uid = 999;
        CHECK(RS_CS2Host_Exec(t, &req) == CS2VM_EXECNO_OK, "extended history lookup completes");
        CHECK(t->ints_stack_top - ints_before == 4 && t->strs_stack_top - strs_before == 4,
              "extended history pushes 4 ints/4 strings, got %d/%d",
              t->ints_stack_top - ints_before, t->strs_stack_top - strs_before);
        t->ints_stack_top = ints_before;
        t->strs_stack_top = strs_before;
    }

    /* chat_sendprivate through the real host: the queued packet must carry the
     * addressee and the body in the fields their names claim. */
    {
        struct CS2VM_HostRequest req;
        struct RS_CS2SocialSend send;
        char to[] = "bob";
        char body[] = "hi there";

        memset(&req, 0, sizeof(req));
        req.kind = CS2VM_HOST_REQUEST_CHAT_SENDPRIVATE;
        req.u.CHAT_SENDPRIVATE.opcode = CS2_OP_CHAT_SENDPRIVATE;
        req.u.CHAT_SENDPRIVATE.name = CS2VM2_StrDup(t, to);
        req.u.CHAT_SENDPRIVATE.text = CS2VM2_StrDup(t, body);
        RS_CS2Host_Exec(t, &req);

        CHECK(Cs2Outbox_TestTakeSend(&host.outbox, &send), "chat_sendprivate queues a message");
        CHECK(
            send.kind == RS_CS2_SOCIAL_SEND_MESSAGE_PRIVATE,
            "as a private message, got kind=%d",
            send.kind);
        CHECK(strcmp(send.name, "bob") == 0, "to the addressee, got \"%s\"", send.name);
        CHECK(strcmp(send.text, "hi there") == 0, "carrying the body, got \"%s\"", send.text);
    }

    /* docheat through the real host: the chatbox's own "::foo" handler
     * (distinct from app.c's TORIRS_NET_CHEAT dev hook) must queue the raw
     * text, "::"-prefix already stripped by the caller script. */
    {
        struct CS2VM_HostRequest req;
        struct RS_CS2SocialSend send;
        char cheat[] = "tele 0,50,50";

        memset(&req, 0, sizeof(req));
        req.kind = CS2VM_HOST_REQUEST_DOCHEAT;
        req.u.DOCHEAT.opcode = CS2_OP_DOCHEAT;
        req.u.DOCHEAT.text = CS2VM2_StrDup(t, cheat);
        RS_CS2Host_Exec(t, &req);

        CHECK(Cs2Outbox_TestTakeSend(&host.outbox, &send), "docheat queues a cheat send");
        CHECK(send.kind == RS_CS2_SOCIAL_SEND_CHEAT, "as a cheat, got kind=%d", send.kind);
        CHECK(strcmp(send.text, "tele 0,50,50") == 0, "carrying the text, got \"%s\"", send.text);
    }

    /* The chat modes are a pointer into RS_UISlots, not a copy: chat_setfilter
     * and the IF1 privacy bar are two writers of one value. */
    {
        struct CS2VM_HostRequest req;
        memset(&req, 0, sizeof(req));
        req.kind = CS2VM_HOST_REQUEST_CHAT_SETFILTER;
        req.u.CHAT_SETFILTER.opcode = CS2_OP_CHAT_SETFILTER;
        req.u.CHAT_SETFILTER.public_mode = 0;
        req.u.CHAT_SETFILTER.private_mode = 2;
        req.u.CHAT_SETFILTER.trade_mode = 1;
        RS_CS2Host_Exec(t, &req);
        CHECK(
            filter_modes[RS_UI_CHAT_FILTER_PRIVATE] == 2,
            "chat_setfilter writes through to the UI's own modes, got %d",
            filter_modes[RS_UI_CHAT_FILTER_PRIVATE]);
    }

    /* Notify is what the four social packets call; without it the store
     * changes and nothing repaints. */
    host.friend_transmit_dirty = 0;
    RS_CS2Host_NotifyFriendChanged(&host);
    CHECK(host.friend_transmit_dirty != 0, "NotifyFriendChanged raises the repaint flag");

    /* The real client's notice drain is the host's cycle tick: a queued
     * logout notice reaches the chatbox as type 5 between ten and eleven
     * seconds (500..550 cycles) later (deob class58.method1165). */
    {
        int const lines = chat.message_count;
        int ticks = 0;

        RS_Social_FriendWorldNotice(&social, "bob", 0, host.client_clock);
        while( chat.message_count == lines && ticks < 1000 )
        {
            RS_CS2Host_Tick(&host);
            ticks++;
        }
        CHECK(chat.message_count == lines + 1, "the host's cycle tick files a due notice");
        CHECK(ticks > 500 && ticks <= 550, "ten to eleven seconds after it was queued, got %d cycles", ticks);
        CHECK(chat.newest && chat.newest->type == RS_CHAT_TYPE_PRIVATE_SYSTEM &&
                  strcmp(chat.newest->text, "bob has logged out.") == 0,
            "as \"bob has logged out.\", typed 5");
    }

    CS2VM2_Free(&vm);
    RS_Chat_Free(&chat);
    UITree_Free(tree);
    dat2_buildcache_free(bc);
}

/* ==========================================================================
 * Part 4 — the generated stack table
 *
 * gen_opcode_stack.py used to guess this family from the opcode *name*
 * ("FRIEND_*" means one int arg; "NAME" in the name means it returns a
 * string"). That guess was wrong for 23 opcodes. The MANUAL_STACK block that
 * replaced it is data in a script nothing else checks, so a regeneration that
 * loses it would be silent until a real clientscript desynced.
 * ========================================================================== */

struct StackWant
{
    int opcode;
    char const* label;
    int int_in, str_in, int_out, str_out;
};

static void
test_stack_table(void)
{
    static struct StackWant const wants[] = {
        { CS2_OP_FRIEND_COUNT,       "friend_count() -> int",                  0, 0, 1, 0 },
        { CS2_OP_FRIEND_GETNAME_V2,  "friend_getname(index) -> name, prev",    1, 0, 0, 2 },
        { CS2_OP_FRIEND_GETWORLD,    "friend_getworld(index) -> world",        1, 0, 1, 0 },
        { CS2_OP_FRIEND_ADD,         "friend_add(username)",                   0, 1, 0, 0 },
        { CS2_OP_IGNORE_GETNAME_V2,  "ignore_getname(index) -> name, prev",    1, 0, 0, 2 },
        { CS2_OP_CHAT_SETFILTER,     "chat_setfilter(public, private, trade)", 3, 0, 0, 0 },
        { CS2_OP_CHAT_SENDPRIVATE,   "chat_sendprivate(username, mes)",        0, 2, 0, 0 },
        { CS2_OP_CHAT_SENDPUBLIC_V2, "chat_sendpublic(mes, chat_type)",        1, 1, 0, 0 },
        { CS2_OP_DOCHEAT,            "docheat(text)",                          0, 1, 0, 0 },
    };

    printf("social: the generated stack shapes (MANUAL_STACK, not the name guess)\n");

    for( size_t i = 0; i < sizeof(wants) / sizeof(wants[0]); i++ )
    {
        struct StackWant const* w = &wants[i];
        struct CS2VM2OpcodeStack const* got = &g_cs2vm2_opcode_stack[w->opcode];

        CHECK(got->known == 1, "%s has a stated shape", w->label);
        CHECK(
            got->int_in == w->int_in && got->str_in == w->str_in && got->int_out == w->int_out &&
                got->str_out == w->str_out,
            "%s is (%d,%d,%d,%d), got (%d,%d,%d,%d)",
            w->label,
            w->int_in,
            w->str_in,
            w->int_out,
            w->str_out,
            got->int_in,
            got->str_in,
            got->int_out,
            got->str_out);
    }
}

/* ==========================================================================
 * The message dedupe ring (RS_Social::message_ring)
 * ========================================================================== */

static void
test_message_ring(void)
{
    struct RS_Social social;

    printf("-- the message dedupe ring\n");
    RS_Social_Init(&social);

    /* A ring never written holds 0 in every slot, so a 0 key reads as seen. */
    CHECK(RS_Social_MessageSeen(&social, 0), "a zero key is seen in an empty ring");
    CHECK(RS_Social_MessageSeenOrRemember(&social, 0),
        "a zero key is a duplicate in an empty ring");
    CHECK(social.message_ring.head == 0, "a duplicate is not remembered (head %d)",
        social.message_ring.head);

    CHECK(!RS_Social_MessageSeenOrRemember(&social, 77), "a new id is not a duplicate");
    CHECK(social.message_ring.head == 1, "the new id took slot 0 (head %d)",
        social.message_ring.head);
    CHECK(RS_Social_MessageSeenOrRemember(&social, 77), "the same id again is a duplicate");
    CHECK(social.message_ring.head == 1, "the duplicate moved nothing (head %d)",
        social.message_ring.head);

    /* Seen does not remember: the channel paths check, then may drop the line
     * for an ignored sender without remembering it. */
    {
        int64_t const key = ((int64_t)301 << 32) + 5;

        CHECK(!RS_Social_MessageSeen(&social, key), "a channel key is not seen yet");
        CHECK(!RS_Social_MessageSeen(&social, key), "checking it twice did not remember it");
        RS_Social_MessageRemember(&social, key);
        CHECK(RS_Social_MessageSeen(&social, key), "remembered, it is seen");
        CHECK(social.message_ring.head == 2, "it took slot 1 (head %d)", social.message_ring.head);
    }

    /* Fill every slot with a non-zero id: the oldest is overwritten, the head
     * wraps, and once no slot holds 0 a zero key is new. */
    for( int i = 0; i < RS_SOCIAL_MESSAGE_RING; i++ )
        RS_Social_MessageRemember(&social, 1000 + i);
    CHECK(social.message_ring.head == 2, "the head wrapped back to 2 (head %d)",
        social.message_ring.head);
    CHECK(!RS_Social_MessageSeen(&social, 77), "the oldest id was overwritten");
    CHECK(RS_Social_MessageSeen(&social, 1000), "the newest ids are kept");
    CHECK(RS_Social_MessageSeen(&social, 1000 + RS_SOCIAL_MESSAGE_RING - 1), "the last id is kept");
    CHECK(!RS_Social_MessageSeen(&social, 0), "no slot holds 0 any more");
    CHECK(!RS_Social_MessageSeenOrRemember(&social, 0), "so a zero key is new");
    CHECK(RS_Social_MessageSeen(&social, 0), "and is remembered");
    CHECK(social.message_ring.head == 3, "in slot 2 (head %d)", social.message_ring.head);
}

int
main(void)
{
    printf("TEST: friends / ignore / private chat — the client half\n");

    test_store();
    test_sort_chains();
    test_message_ring();
    test_vm_dispatch();
    test_host_ops();
    test_stack_table();

    if( g_fail )
    {
        printf("social: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("social: all checks passed\n");
    return 0;
}
