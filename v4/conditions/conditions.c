#include "conditions/conditions.h"

#include "cs1vm/cs1_opcode.h"
#include "ui/uitree.h"
#include "ui/uitree_host.h"

#include <assert.h>
#include <string.h>

struct Opcode
{
    uint8_t operands;
    uint8_t reads; /* of enum ConditionInput */
};

/* All that there are. */
static struct Opcode const k_opcodes[] = {
    [CS1_OP_RETURN] = { 0, 0                     },
    [CS1_OP_STAT_LEVEL] = { 1, CONDITION_STATS       },
    [CS1_OP_STAT_BASE_LEVEL] = { 1, CONDITION_STATS       },
    [CS1_OP_STAT_XP] = { 1, CONDITION_STATS       },
    [CS1_OP_INV_COUNT] = { 2, CONDITION_INVENTORIES },
    [CS1_OP_PUSH_VARP] = { 1, CONDITION_VARPS       },
    [CS1_OP_STAT_XP_REMAINING] = { 1, CONDITION_STATS       },
    [CS1_OP_PUSH_VARP_SCALED] = { 1, CONDITION_VARPS       },
    [CS1_OP_COMBAT_LEVEL] = { 0, CONDITION_STATS       },
    [CS1_OP_TOTAL_LEVEL] = { 0, CONDITION_STATS       },
    [CS1_OP_INV_CONTAINS] = { 2, CONDITION_INVENTORIES },
    [CS1_OP_RUNENERGY] = { 0, CONDITION_ENERGY      },
    [CS1_OP_RUNWEIGHT] = { 0, CONDITION_WEIGHT      },
    [CS1_OP_VARP_TESTBIT] = { 2, CONDITION_VARPS       },
    [CS1_OP_PUSH_VARBIT] = { 1, CONDITION_VARPS       },
    [CS1_OP_ARITH_SUB] = { 0, 0                     },
    [CS1_OP_ARITH_DIV] = { 0, 0                     },
    [CS1_OP_ARITH_MUL] = { 0, 0                     },
    [CS1_OP_COORD_X] = { 0, CONDITION_PLACE       },
    [CS1_OP_COORD_Z] = { 0, CONDITION_PLACE       },
    [CS1_OP_PUSH_CONSTANT] = { 1, 0                     },
};
#define OPCODES ((int)(sizeof(k_opcodes) / sizeof(k_opcodes[0])))

void
Conditions_Init(
    struct Conditions* c,
    struct UITree* tree,
    struct CacheProvider* provider,
    struct InvManager* invs,
    struct VarPManager* varps,
    struct RS_PlayerStats* stats)
{
    assert(c);
    memset(c, 0, sizeof(*c));
    RS_CS1Host_Init(&c->host, tree, provider, invs, varps, stats);
}

void
Conditions_MarkChanged(
    struct Conditions* c,
    enum ConditionInput what)
{
    assert(c);
    c->changed_inputs |= what;
}

static unsigned
find_script_inputs(
    int const* script,
    int length)
{
    unsigned reads = 0;

    for( int at = 0; at < length && script[at] > CS1_OP_RETURN && script[at] < OPCODES;
         at += 1 + k_opcodes[script[at]].operands )
        reads |= k_opcodes[script[at]].reads;
    return reads;
}

/* Of those that are there, when they are others: a component that comes is worked out at once. */
static void
collect_used_inputs(struct Conditions* c)
{
    struct UITree const* const tree = c->host.tree;
    struct UITreeNodeSet const* const all = &tree->cs1_scripts;

    if( c->script_count == all->count && c->tree_generation == tree->generation )
        return;
    c->script_count = all->count;
    c->tree_generation = tree->generation;
    c->changed_inputs |= CONDITION_COMPONENTS;
    c->used_inputs = 0;
    for( int i = 0; i < all->count; i++ )
    {
        int32_t const node = all->slots[i];
        int* const* const scripts = UITree_CompScripts(tree, node);

        for( int k = 0; k < UITree_CompScriptsCount(tree, node); k++ )
            if( scripts[k] )
                c->used_inputs |=
                    find_script_inputs(scripts[k], UITree_CompScriptsLengths(tree, node)[k]);
    }
}

bool
Conditions_DependOn(
    struct Conditions* c,
    enum ConditionInput what)
{
    assert(c);
    collect_used_inputs(c);
    return (c->used_inputs & what) != 0;
}

bool
Conditions_Update(struct Conditions* c)
{
    unsigned told;

    assert(c);
    collect_used_inputs(c);
    told = c->changed_inputs & (c->used_inputs | CONDITION_COMPONENTS);
    c->changed_inputs = 0;
    return told && RS_CS1Host_EvalTree(&c->host);
}

bool
Conditions_AnswerTree(
    struct UITreeHostRequest const* request,
    int* answer)
{
    int32_t node;

    assert(request);
    assert(answer);
    switch( request->kind )
    {
    case UITREE_HOST_IS_ACTIVE:
        node = request->u.is_active.node;
        *answer = node >= 0 && UITree_CompCs1Active(request->u.is_active.tree, node);
        return true;
    case UITREE_HOST_EVAL_TEXT_PLACEHOLDER:
        node = request->u.eval_text_placeholder.node;
        assert(request->u.eval_text_placeholder.script_idx < UITREE_CS1_VALUE_MAX);
        *answer = UITree_CompCs1Values(
            request->u.eval_text_placeholder.tree,
            node)[request->u.eval_text_placeholder.script_idx];
        return true;
    default:
        return false;
    }
}
