#include "ssc_playerless.h"

#include "mem/torirs_mem.h"
#include "ss_meta.h"
#include "ss_opcode.h"
#include "ss_trigger.h"

#include <assert.h>
#include <string.h>

enum
{
    PL_STACK_MAX = 48,
    PL_DEPTH_MAX = 64,
    PL_MEMO_BUCKETS = 65536,
    PL_NPC_UNKNOWN = -1,
};

/*
 * One int value, as far as this check cares.
 *
 * `bound_if_true`: whenever the value is not 0, a player is bound.
 * `bound_if_false`: whenever it is 0, one is. A literal 1 states the first of
 * them when written on a path that has a player, and the second for free: it is
 * never 0. So a flag set beside a `p_finduid` still answers for it after the
 * paths have met.
 *
 * `bound_unless`: whenever the value is not that one, a player is bound. The
 * same thing for a value that is not a boolean: `$target = null;` before a hunt
 * and `$target = uid;` inside it, then `if ($target = null) return;`.
 */
struct PlVal
{
    int32_t constant;
    uint8_t is_const;
    uint8_t is_bool;
    uint8_t bound_if_true;
    uint8_t bound_if_false;
    uint8_t has_unless;
    int32_t bound_unless;
};

struct PlState
{
    uint8_t reached;
    /** A player is certainly bound. */
    uint8_t bound;
    /** The active npc is still the one the trigger ran for. */
    uint8_t own_npc;
    uint8_t depth;
    struct PlVal stack[PL_STACK_MAX];
};

/** What a call leaves: the state at its returns, joined, and its result. */
struct PlSummary
{
    const struct SSVM_Script* script;
    int32_t npc;
    uint8_t bound_in;
    uint8_t own_in;
    uint8_t done;
    struct PlState out;
    struct PlSummary* next;
};

struct PlRun
{
    const struct SSVM_Provider* provider;
    struct PlSummary* memo[PL_MEMO_BUCKETS];
    const struct SSVM_Script* chain[PL_DEPTH_MAX];
    int depth;
    /** One bit per instruction already reported, [script id]. */
    uint8_t** reported;
    SSC_PlayerlessFn fn;
    void* context;
    int count;
};

static struct PlVal
val_unknown(void)
{
    struct PlVal v;

    memset(&v, 0, sizeof(v));
    return v;
}

static struct PlVal
val_const(int32_t c, int bound)
{
    struct PlVal v = val_unknown();

    v.is_const = 1;
    v.constant = c;
    v.is_bool = c == 0 || c == 1;
    v.bound_if_true = (uint8_t)(c == 0 ? 1 : bound);
    v.bound_if_false = (uint8_t)(c == 0 ? bound : 1);
    v.has_unless = 1;
    v.bound_unless = c;
    return v;
}

/** The result of a command that binds a player when it answers true. */
static struct PlVal
val_finds_player(int bound)
{
    struct PlVal v = val_unknown();

    v.is_bool = 1;
    v.bound_if_true = 1;
    v.bound_if_false = (uint8_t)bound;
    return v;
}

static struct PlVal
val_join(struct PlVal a, int a_bound, struct PlVal b, int b_bound)
{
    struct PlVal v = val_unknown();

    v.is_const = a.is_const && b.is_const && a.constant == b.constant;
    v.constant = v.is_const ? a.constant : 0;
    v.is_bool = a.is_bool && b.is_bool;
    v.bound_if_true = (a.bound_if_true || a_bound) && (b.bound_if_true || b_bound);
    v.bound_if_false = (a.bound_if_false || a_bound) && (b.bound_if_false || b_bound);
    /* A path that has a player says nothing against the other's. */
    if( b_bound || (!a_bound && a.has_unless && b.has_unless && a.bound_unless == b.bound_unless) )
    {
        v.has_unless = a.has_unless;
        v.bound_unless = a.bound_unless;
    }
    else if( a_bound )
    {
        v.has_unless = b.has_unless;
        v.bound_unless = b.bound_unless;
    }
    return v;
}

static int
val_equal(struct PlVal a, struct PlVal b)
{
    return a.is_const == b.is_const && a.constant == b.constant && a.is_bool == b.is_bool &&
           a.bound_if_true == b.bound_if_true && a.bound_if_false == b.bound_if_false &&
           a.has_unless == b.has_unless && (!a.has_unless || a.bound_unless == b.bound_unless);
}

/* `into` takes `from`; 1 when that changed it. The two stacks meet at their
 * tops: a command whose result type is data (`npc_param`, `enum`) may have left
 * a value of the wrong stack under them, which nothing pops. */
static int
state_join(
    struct PlState* into,
    struct PlVal* into_locals,
    const struct PlState* from,
    const struct PlVal* from_locals,
    int locals)
{
    struct PlState joined;
    int changed = 0;

    if( !into->reached )
    {
        *into = *from;
        into->reached = 1;
        if( locals > 0 )
            memcpy(into_locals, from_locals, (size_t)locals * sizeof(*into_locals));
        return 1;
    }
    joined = *into;
    joined.bound = into->bound && from->bound;
    joined.own_npc = into->own_npc && from->own_npc;
    joined.depth = into->depth < from->depth ? into->depth : from->depth;
    memset(joined.stack, 0, sizeof(joined.stack));
    for( int i = 1; i <= joined.depth; i++ )
        joined.stack[joined.depth - i] =
            val_join(into->stack[into->depth - i], into->bound, from->stack[from->depth - i],
                     from->bound);
    for( int i = 0; i < locals; i++ )
    {
        struct PlVal const v = val_join(into_locals[i], into->bound, from_locals[i], from->bound);

        if( !val_equal(v, into_locals[i]) )
        {
            into_locals[i] = v;
            changed = 1;
        }
    }
    if( joined.bound != into->bound || joined.own_npc != into->own_npc ||
        joined.depth != into->depth )
        changed = 1;
    for( int i = 0; !changed && i < joined.depth; i++ )
        changed = !val_equal(joined.stack[i], into->stack[i]);
    *into = joined;
    into->reached = 1;
    return changed;
}

static void
push(struct PlState* s, struct PlVal v)
{
    if( s->depth == PL_STACK_MAX )
    {
        memmove(&s->stack[0], &s->stack[1], sizeof(s->stack) - sizeof(s->stack[0]));
        s->depth--;
    }
    s->stack[s->depth++] = v;
}

static struct PlVal
pop(struct PlState* s)
{
    return s->depth ? s->stack[--s->depth] : val_unknown();
}

/* A command that binds a player when it answers true, in its primary form. */
static int
op_finds_player(int opcode)
{
    return opcode == SS_OP_FINDUID || opcode == SS_OP_P_FINDUID || opcode == SS_OP_HUNTNEXT ||
           opcode == SS_OP_NPC_FINDHERO || opcode == SS_OP_P_FINDMUTUALFRIEND ||
           opcode == SS_OP_P_FINDVISIBLEPLAYER || opcode == SS_OP_PLAYER_ACTIVE;
}

/* A command that may leave another npc active than the trigger's. */
static int
op_changes_npc(int opcode)
{
    switch( opcode )
    {
    case SS_OP_NPC_ADD:
    case SS_OP_NPC_FIND:
    case SS_OP_NPC_FINDCAT:
    case SS_OP_NPC_FINDEXACT:
    case SS_OP_NPC_FINDNEXT:
    case SS_OP_NPC_FINDUID:
    case SS_OP_NPC_FINDOWNED:
    case SS_OP_NPC_FINDOWNED2:
    case SS_OP_NPC_FINDCOMBAT:
    case SS_OP_NPC_FINDFOLLOWER:
    case SS_OP_NPC_CHANGETYPE:
    case SS_OP_NPC_CHANGETYPE_KEEPALL:
        return 1;
    default:
        return 0;
    }
}

static int
op_is_player_var(int opcode)
{
    return opcode == SS_OP_PUSH_VARP || opcode == SS_OP_POP_VARP || opcode == SS_OP_PUSH_VARBIT ||
           opcode == SS_OP_POP_VARBIT;
}

static int
op_needs_player(const struct SSVM_Script* script, int pc)
{
    int const opcode = script->opcodes[pc];
    int const operand = script->int_operands[pc];
    const struct SSVM_OpcodeMeta* meta = SSVM_OpcodeMeta(opcode);

    if( op_is_player_var(opcode) )
        return !SSVM_VarOperandSecondary(script, operand);
    if( meta->has_dot && operand )
        return 0;
    return (meta->require & (SSVM_PTR_ACTIVE_PLAYER | SSVM_PTR_PROTECTED_PLAYER)) != 0;
}

static void
report(struct PlRun* run, const struct SSVM_Script* script, int pc)
{
    struct SSC_PlayerlessFinding f;
    uint8_t* bits = run->reported[script->id];

    if( !bits )
    {
        bits = (uint8_t*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)script->op_count / 8 + 1, 1);
        assert(bits);
        run->reported[script->id] = bits;
    }
    if( bits[pc / 8] & (1u << (pc % 8)) )
        return;
    bits[pc / 8] |= (uint8_t)(1u << (pc % 8));

    memset(&f, 0, sizeof(f));
    f.root = run->chain[0];
    f.script = script;
    f.pc = pc;
    f.opcode = script->opcodes[pc];
    for( int i = 0; i < script->line_count && script->line_pcs[i] <= pc; i++ )
        f.line = script->line_numbers[i];
    for( int i = 0; i < run->depth && i < (int)(sizeof(f.chain) / sizeof(f.chain[0])) - 1; i++ )
        f.chain[i] = run->chain[run->depth - 1 - i];
    run->count++;
    run->fn(run->context, &f);
}

/* What the branch says when it goes the way `equal` states. 0 when it cannot. */
static int
branch_on_equality(struct PlState* s, struct PlVal a, struct PlVal b, int equal)
{
    struct PlVal v = a;
    struct PlVal c = b;

    if( a.is_const && b.is_const )
        return (a.constant == b.constant) == equal;
    if( a.is_const )
    {
        v = b;
        c = a;
    }
    if( !c.is_const )
        return 1;
    if( equal ? c.constant != 0 : (c.constant == 0) )
        s->bound |= v.bound_if_true;
    else if( equal || (v.is_bool && c.constant == 1) )
        s->bound |= v.bound_if_false;
    if( !equal && v.has_unless && v.bound_unless == c.constant )
        s->bound = 1;
    return 1;
}

static const struct PlSummary*
run_script(struct PlRun* run, const struct SSVM_Script* script, int bound, int own_npc, int32_t npc);

static void
run_body(struct PlRun* run, struct PlSummary* sum)
{
    const struct SSVM_Script* script = sum->script;
    int const n = script->op_count;
    int const locals = script->int_local_count;
    struct PlState* at = (struct PlState*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)n + 1, sizeof(*at));
    struct PlVal* at_locals =
        (struct PlVal*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)(n + 1) * (size_t)locals + 1, sizeof(*at_locals));
    struct PlVal* mine = (struct PlVal*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)locals + 1, sizeof(*mine));
    int* work = (int*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)n + 1, sizeof(*work));
    uint8_t* queued = (uint8_t*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)n + 1, 1);
    int work_count = 0;

    assert(at);
    assert(at_locals);
    assert(mine);
    assert(work);
    assert(queued);

#define PL_FLOW(target, st)                                                                     \
    do                                                                                          \
    {                                                                                           \
        int const t_ = (target);                                                                \
        assert(t_ >= 0);                                                                        \
        if( t_ < n && state_join(&at[t_], &at_locals[(size_t)t_ * (size_t)locals], &(st), mine, \
                                 locals) &&                                                     \
            !queued[t_] )                                                                       \
        {                                                                                       \
            queued[t_] = 1;                                                                     \
            work[work_count++] = t_;                                                            \
        }                                                                                       \
    } while( 0 )

    {
        struct PlState first;

        memset(&first, 0, sizeof(first));
        first.reached = 1;
        first.bound = sum->bound_in;
        first.own_npc = sum->own_in;
        PL_FLOW(0, first);
    }

    while( work_count )
    {
        int pc = work[--work_count];
        int opcode = script->opcodes[pc];
        int operand = script->int_operands[pc];
        const struct SSVM_OpcodeMeta* meta = SSVM_OpcodeMeta(opcode);
        struct PlState s = at[pc];

        queued[pc] = 0;
        if( locals > 0 )
            memcpy(mine, &at_locals[(size_t)pc * (size_t)locals], (size_t)locals * sizeof(*mine));

        if( !s.bound && op_needs_player(script, pc) )
        {
            report(run, script, pc);
            /* Past it, there was one. */
            s.bound = 1;
        }

        switch( opcode )
        {
        case SS_OP_PUSH_CONSTANT_INT:
            push(&s, val_const(operand, s.bound));
            break;
        case SS_OP_PUSH_INT_LOCAL:
            push(&s, operand < locals ? mine[operand] : val_unknown());
            break;
        case SS_OP_POP_INT_LOCAL:
        {
            struct PlVal const v = pop(&s);

            if( operand < locals )
                mine[operand] = v;
            break;
        }
        case SS_OP_BRANCH:
            PL_FLOW(pc + operand + 1, s);
            continue;
        case SS_OP_BRANCH_NOT:
        case SS_OP_BRANCH_EQUALS:
        {
            struct PlVal const b = pop(&s);
            struct PlVal const a = pop(&s);
            struct PlState taken = s;

            if( branch_on_equality(&taken, a, b, opcode == SS_OP_BRANCH_EQUALS) )
                PL_FLOW(pc + operand + 1, taken);
            if( branch_on_equality(&s, a, b, opcode != SS_OP_BRANCH_EQUALS) )
                PL_FLOW(pc + 1, s);
            continue;
        }
        case SS_OP_BRANCH_LESS_THAN:
        case SS_OP_BRANCH_GREATER_THAN:
        case SS_OP_BRANCH_LESS_THAN_OR_EQUALS:
        case SS_OP_BRANCH_GREATER_THAN_OR_EQUALS:
            pop(&s);
            pop(&s);
            PL_FLOW(pc + operand + 1, s);
            break;
        case SS_OP_SWITCH:
        {
            struct PlVal const key = pop(&s);
            const struct SSVM_SwitchTable* table =
                operand < script->switch_table_count ? &script->switch_tables[operand] : NULL;
            int hit = 0;

            for( int i = 0; table && i < table->case_count; i++ )
            {
                if( key.is_const && key.constant != table->cases[i].key )
                    continue;
                hit = 1;
                PL_FLOW(pc + table->cases[i].delta + 1, s);
            }
            if( key.is_const && hit )
                continue;
            break;
        }
        case SS_OP_ERROR:
            continue; /* the script stops here, named */
        case SS_OP_RETURN:
            state_join(&sum->out, NULL, &s, NULL, 0);
            continue;
        case SS_OP_GOSUB_WITH_PARAMS:
        case SS_OP_JUMP_WITH_PARAMS:
        {
            const struct SSVM_Script* callee = SSVM_ProviderGet(run->provider, operand);
            const struct PlSummary* called;

            if( !callee )
                break;
            for( int i = 0; i < callee->int_arg_count; i++ )
                pop(&s);
            called = run_script(run, callee, s.bound, s.own_npc, sum->npc);
            if( !called->out.reached )
                continue; /* never returns, or is this very call again */
            s.bound = called->out.bound;
            s.own_npc = called->out.own_npc;
            for( int i = 0; i < called->out.depth; i++ )
                push(&s, called->out.stack[i]);
            if( opcode == SS_OP_JUMP_WITH_PARAMS )
            {
                state_join(&sum->out, NULL, &s, NULL, 0);
                continue;
            }
            break;
        }
        case SS_OP_NPC_TYPE:
            push(&s, s.own_npc && !operand && sum->npc != PL_NPC_UNKNOWN ? val_const(sum->npc, s.bound)
                                                                         : val_unknown());
            break;
        default:
            if( !meta->variadic )
                for( int i = 0; i < meta->int_in; i++ )
                    pop(&s);
            if( op_finds_player(opcode) && !operand )
                push(&s, val_finds_player(s.bound));
            else
                for( int i = 0; i < meta->int_out; i++ )
                    push(&s, val_unknown());
            if( op_changes_npc(opcode) && !(meta->has_dot && operand) )
                s.own_npc = 0;
            break;
        }
        PL_FLOW(pc + 1, s);
    }
#undef PL_FLOW

    ToriMem_Free(ToriMem_Compiler(), at);
    ToriMem_Free(ToriMem_Compiler(), at_locals);
    ToriMem_Free(ToriMem_Compiler(), mine);
    ToriMem_Free(ToriMem_Compiler(), work);
    ToriMem_Free(ToriMem_Compiler(), queued);
}

static const struct PlSummary*
run_script(struct PlRun* run, const struct SSVM_Script* script, int bound, int own_npc, int32_t npc)
{
    /* Another npc than the trigger's: its type decides nothing below. */
    int32_t const known = own_npc ? npc : PL_NPC_UNKNOWN;
    unsigned const bucket =
        ((unsigned)script->id * 2654435761u ^ (unsigned)known * 40503u ^ (unsigned)bound) %
        PL_MEMO_BUCKETS;
    struct PlSummary* sum;

    for( sum = run->memo[bucket]; sum; sum = sum->next )
        if( sum->script == script && sum->npc == known && sum->bound_in == bound &&
            sum->own_in == own_npc )
            return sum;

    sum = (struct PlSummary*)ToriMem_Calloc(ToriMem_Compiler(), 1, sizeof(*sum));
    assert(sum);
    sum->script = script;
    sum->npc = known;
    sum->bound_in = (uint8_t)bound;
    sum->own_in = (uint8_t)own_npc;
    sum->next = run->memo[bucket];
    run->memo[bucket] = sum;

    assert(run->depth < PL_DEPTH_MAX);
    run->chain[run->depth++] = script;
    run_body(run, sum);
    run->depth--;
    sum->done = 1;
    return sum;
}

/* The triggers the engine runs with no player: the npc's spawn, timer and swing
 * at another npc, and the queue entry an npc armed or whose player has left. */
static int
trigger_has_no_player(int trigger)
{
    return trigger == SS_TRIGGER_AI_SPAWN || trigger == SS_TRIGGER_AI_TIMER ||
           trigger == SS_TRIGGER_AI_DESPAWN ||
           (trigger >= SS_TRIGGER_AI_APNPC1 && trigger <= SS_TRIGGER_AI_OPNPC5) ||
           (trigger >= SS_TRIGGER_AI_QUEUE1 && trigger <= SS_TRIGGER_AI_QUEUE20);
}

/* The procs the engine itself runs over a dead npc (ToriRSServer_WorldNpcDied),
 * with no player when none had a part in the death. */
static int
proc_has_no_player(const struct SSVM_Script* script)
{
    return script->name && (strcmp(script->name, "[proc,slayer_on_npc_kill]") == 0 ||
                            strcmp(script->name, "[proc,collection_kc_on_kill]") == 0);
}

/* From the key, else from the name: a subject past what the key holds (a
 * server-only npc) leaves the key at -1. */
static int
script_trigger(const struct SSVM_Script* script)
{
    char word[64];
    size_t length;

    if( script->lookup_key != -1 )
        return SSVM_LookupKeyTrigger(script->lookup_key);
    if( !script->name || script->name[0] != '[' )
        return -1;
    length = strcspn(script->name + 1, ",]");
    if( length >= sizeof(word) )
        return -1;
    memcpy(word, script->name + 1, length);
    word[length] = '\0';
    return SSVM_TriggerFromName(word);
}

int
SSC_PlayerlessCheck(
    const struct SSVM_Provider* provider,
    SSC_PlayerlessFn fn,
    void* context)
{
    struct PlRun* run = (struct PlRun*)ToriMem_Calloc(ToriMem_Compiler(), 1, sizeof(*run));
    int count;

    assert(provider);
    assert(fn);
    assert(run);
    run->provider = provider;
    run->fn = fn;
    run->context = context;
    run->reported = (uint8_t**)ToriMem_Calloc(ToriMem_Compiler(), (size_t)provider->count + 1,
                                              sizeof(*run->reported));
    assert(run->reported);

    for( int32_t i = 0; i < provider->count; i++ )
    {
        const struct SSVM_Script* script = &provider->scripts[i];
        int32_t npc = PL_NPC_UNKNOWN;

        if( script->op_count == 0 || (!trigger_has_no_player(script_trigger(script)) &&
                                      !proc_has_no_player(script)) )
            continue;
        if( script->lookup_key != -1 && ((script->lookup_key >> 8) & 3) == SS_LOOKUP_TYPE )
            npc = (int32_t)((uint32_t)script->lookup_key >> 10);
        run_script(run, script, 0, 1, npc);
    }

    count = run->count;
    for( int i = 0; i < PL_MEMO_BUCKETS; i++ )
        for( struct PlSummary* sum = run->memo[i]; sum; )
        {
            struct PlSummary* next = sum->next;

            ToriMem_Free(ToriMem_Compiler(), sum);
            sum = next;
        }
    for( int32_t i = 0; i < provider->count; i++ )
        if( run->reported[i] )
            ToriMem_Free(ToriMem_Compiler(), run->reported[i]);
    ToriMem_Free(ToriMem_Compiler(), run->reported);
    ToriMem_Free(ToriMem_Compiler(), run);
    return count;
}
