/*
 * npc_jag_v1: a dat1 (jagfile) "npc.dat" entry, `struct RSCache_Dat1ConfigNpc`.
 * NpcType.decode in the LostCity JavaClient; every dat1 revision (lc225 ..
 * lc289) uses it -- the dat1 decoder never had an era gate (its DecodeOp
 * ignored its flags word).
 *
 *   1  models (u8 count, u16 each)    2/3 name/desc (newline-terminated)
 *   12 size (signed byte)    13 readyanim    14 walkanim
 *   16 animHasAlpha    17 walkanim + back/right/left turns
 *   30..39 ops (30..34 stored, "hidden" any case clears; 35..39 read, dropped)
 *   40 recolour pairs    60 head models    90/91/92 resize x/y/z
 *   93 minimap off    95 vislevel    97/98 resize h/v    99 alwaysontop
 *   100 ambient (g1b)    101 contrast (g1b * 5)    102 headicon    103 turnspeed
 *
 * The record has no presence bits: every row is NO_FIELD and each `put`
 * writes its opcode when the value differs from the type's default, which is
 * what the encoder always did (so an op slot that read "hidden", stored as
 * NULL, is not written back). An unknown code stops the entry silently; the
 * public decoder asserts on it (dat1_config_npc.c).
 */

#include "npc_forms.h"

#include "../../datatypes/dat1_config_npc.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <ctype.h>
#include <string.h>

#define NPCJ(record) ((struct RSCache_Dat1ConfigNpc*)(record))
#define NPCJ_C(record) ((const struct RSCache_Dat1ConfigNpc*)(record))

/* Zero, then the type's defaults (RSCache_Dat1ConfigNpcInit calls this). */
static void
npc_jag_init(void* record)
{
    struct RSCache_Dat1ConfigNpc* npc = NPCJ(record);
    memset(npc, 0, sizeof(struct RSCache_Dat1ConfigNpc));
    npc->name = NULL;
    npc->desc = NULL;
    npc->size = 1;
    npc->models = NULL;
    npc->models_count = 0;
    npc->heads = NULL;
    npc->heads_count = 0;
    npc->readyanim = -1;
    npc->walkanim = -1;
    npc->walkanim_b = -1;
    npc->walkanim_r = -1;
    npc->walkanim_l = -1;
    npc->animHasAlpha = false;
    npc->recol_s = NULL;
    npc->recol_d = NULL;
    npc->recol_count = 0;
    npc->resizex = -1;
    npc->resizey = -1;
    npc->resizez = -1;
    npc->minimap = true;
    npc->vislevel = -1;
    npc->resizeh = 128;
    npc->resizev = 128;
    npc->alwaysontop = false;
    npc->headicon = -1;
    npc->turnspeed = 32;
    npc->ambient = 0;
    npc->contrast = 0;
}

static int*
npc_jag_alloc_ints(int count)
{
    /* At least one element: a zero count must not read as a failed allocation. */
    int* values = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(int));
    assert(values);
    return values;
}

/* A u8-counted u16 list into a fresh array (1 models, 60 heads). Neither ever
 * freed a list an earlier opcode allocated (a repeat leaks, as before). */
static void
npc_jag_read_ids(
    struct RSCache_Buffer* buffer,
    int** ids,
    int* count)
{
    int n = g1(buffer);
    *ids = npc_jag_alloc_ints(n);
    *count = n;
    for( int i = 0; i < n; i++ )
        (*ids)[i] = g2(buffer);
}

static void
npc_jag_put_ids(
    struct RSCache_Buffer* buffer,
    int code,
    const int* ids,
    int count)
{
    if( count <= 0 )
        return;
    assert(ids);
    p1(buffer, code);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
        p2(buffer, ids[i]);
}

static bool
npc_jag_models_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_jag_read_ids(buffer, &NPCJ(record)->models, &NPCJ(record)->models_count);
    return true;
}

static void
npc_jag_models_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    npc_jag_put_ids(buffer, row->code, NPCJ_C(record)->models, NPCJ_C(record)->models_count);
}

static bool
npc_jag_heads_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_jag_read_ids(buffer, &NPCJ(record)->heads, &NPCJ(record)->heads_count);
    return true;
}

static void
npc_jag_heads_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    npc_jag_put_ids(buffer, row->code, NPCJ_C(record)->heads, NPCJ_C(record)->heads_count);
}

static bool
npc_jag_name_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCACHE_FREE(NPCJ(record)->name);
    NPCJ(record)->name = gstringnewline(buffer);
    return true;
}

static void
npc_jag_name_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( !NPCJ_C(record)->name )
        return;
    p1(buffer, row->code);
    pjstr(buffer, NPCJ_C(record)->name, RSCACHE_JSTR_TERMINATOR_NEWLINE);
}

static bool
npc_jag_desc_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCACHE_FREE(NPCJ(record)->desc);
    NPCJ(record)->desc = gstringnewline(buffer);
    return true;
}

static void
npc_jag_desc_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( !NPCJ_C(record)->desc )
        return;
    p1(buffer, row->code);
    pjstr(buffer, NPCJ_C(record)->desc, RSCACHE_JSTR_TERMINATOR_NEWLINE);
}

/* The scalar opcodes differ only in member, width and default: a get/put pair
 * each, the put writing when the value is not the default. */
#define NPC_JAG_SCALAR(NAME, MEMBER, GET, PUT, DEFAULT)                                            \
    static bool npc_jag_##NAME##_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        NPCJ(record)->MEMBER = GET(buffer);                                                        \
        return true;                                                                               \
    }                                                                                              \
    static void npc_jag_##NAME##_put(                                                              \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        if( NPCJ_C(record)->MEMBER == (DEFAULT) )                                                  \
            return;                                                                                \
        p1(buffer, row->code);                                                                     \
        PUT(buffer, NPCJ_C(record)->MEMBER);                                                       \
    }

NPC_JAG_SCALAR(size, size, g1b, p1b, 1)
NPC_JAG_SCALAR(readyanim, readyanim, g2, p2, -1)
NPC_JAG_SCALAR(resizex, resizex, g2, p2, -1)
NPC_JAG_SCALAR(resizey, resizey, g2, p2, -1)
NPC_JAG_SCALAR(resizez, resizez, g2, p2, -1)
NPC_JAG_SCALAR(vislevel, vislevel, g2, p2, -1)
NPC_JAG_SCALAR(resizeh, resizeh, g2, p2, 128)
NPC_JAG_SCALAR(resizev, resizev, g2, p2, 128)
NPC_JAG_SCALAR(ambient, ambient, g1b, p1b, 0)
NPC_JAG_SCALAR(headicon, headicon, g2, p2, -1)
NPC_JAG_SCALAR(turnspeed, turnspeed, g2, p2, 32)

#undef NPC_JAG_SCALAR

/* Stored pre-scaled by 5 (`g1b * 5`); the put undoes it. */
static bool
npc_jag_contrast_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCJ(record)->contrast = g1b(buffer) * 5;
    return true;
}

static void
npc_jag_contrast_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( NPCJ_C(record)->contrast == 0 )
        return;
    p1(buffer, row->code);
    p1b(buffer, NPCJ_C(record)->contrast / 5);
}

/* Payload-free opcodes: one bool each, written when it is not the default. */
static bool
npc_jag_anim_has_alpha_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    NPCJ(record)->animHasAlpha = true;
    return true;
}

static void
npc_jag_anim_has_alpha_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( NPCJ_C(record)->animHasAlpha )
        p1(buffer, row->code);
}

static bool
npc_jag_minimap_off_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    NPCJ(record)->minimap = false;
    return true;
}

static void
npc_jag_minimap_off_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( !NPCJ_C(record)->minimap )
        p1(buffer, row->code);
}

static bool
npc_jag_alwaysontop_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    NPCJ(record)->alwaysontop = true;
    return true;
}

static void
npc_jag_alwaysontop_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( NPCJ_C(record)->alwaysontop )
        p1(buffer, row->code);
}

/* Opcode 14: the walk animation alone -- written only when no turn is set
 * (rule 2: 17 then 14, each deciding from the values). */
static bool
npc_jag_walk_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCJ(record)->walkanim = g2(buffer);
    return true;
}

static bool
npc_jag_has_turns(const struct RSCache_Dat1ConfigNpc* npc)
{
    return npc->walkanim_b != -1 || npc->walkanim_r != -1 || npc->walkanim_l != -1;
}

static void
npc_jag_walk_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat1ConfigNpc* npc = NPCJ_C(record);
    if( npc_jag_has_turns(npc) || npc->walkanim == -1 )
        return;
    p1(buffer, row->code);
    p2(buffer, npc->walkanim);
}

/* Opcode 17: walk + back/right/left. */
static bool
npc_jag_walk_turns_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigNpc* npc = NPCJ(record);
    (void)state;
    npc->walkanim = g2(buffer);
    npc->walkanim_b = g2(buffer);
    npc->walkanim_r = g2(buffer);
    npc->walkanim_l = g2(buffer);
    return true;
}

static void
npc_jag_walk_turns_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat1ConfigNpc* npc = NPCJ_C(record);
    if( !npc_jag_has_turns(npc) )
        return;
    p1(buffer, row->code);
    p2(buffer, npc->walkanim);
    p2(buffer, npc->walkanim_b);
    p2(buffer, npc->walkanim_r);
    p2(buffer, npc->walkanim_l);
}

/* Opcodes 30..39: a newline-terminated op. 35..39 are read and dropped; an op
 * spelled "hidden" (any case, exactly six letters) clears its slot. */
static bool
npc_jag_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigNpc* npc = NPCJ(record);
    char* action = gstringnewline(buffer);
    int op_idx = state->code - 30;
    if( op_idx >= 5 )
    {
        RSCACHE_FREE(action);
        return true;
    }
    if( action != NULL )
    {
        char* hidden_str = "hidden";
        int is_hidden = 1;
        int len = strlen(action);
        if( len == 6 )
        {
            for( int i = 0; i < len; i++ )
            {
                if( tolower(action[i]) != hidden_str[i] )
                {
                    is_hidden = 0;
                    break;
                }
            }
        }
        else
        {
            is_hidden = 0;
        }

        if( is_hidden )
        {
            RSCACHE_FREE(action);
            RSCACHE_FREE(npc->op[op_idx]);
            npc->op[op_idx] = NULL;
        }
        else
        {
            RSCACHE_FREE(npc->op[op_idx]);
            npc->op[op_idx] = action;
        }
    }
    else
    {
        RSCACHE_FREE(npc->op[op_idx]);
        npc->op[op_idx] = NULL;
    }
    return true;
}

static void
npc_jag_op_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    int i = row->code - 30;
    assert(i >= 0);
    assert(i < 5);
    if( !NPCJ_C(record)->op[i] )
        return;
    p1(buffer, row->code);
    pjstr(buffer, NPCJ_C(record)->op[i], RSCACHE_JSTR_TERMINATOR_NEWLINE);
}

/* Opcode 40: recolour pairs (never freed a previous list). */
static bool
npc_jag_recol_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigNpc* npc = NPCJ(record);
    (void)state;
    int count = g1(buffer);
    npc->recol_s = npc_jag_alloc_ints(count);
    npc->recol_d = npc_jag_alloc_ints(count);
    npc->recol_count = count;
    for( int i = 0; i < count; i++ )
    {
        npc->recol_s[i] = g2(buffer);
        npc->recol_d[i] = g2(buffer);
    }
    return true;
}

static void
npc_jag_recol_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat1ConfigNpc* npc = NPCJ_C(record);
    if( npc->recol_count <= 0 )
        return;
    assert(npc->recol_s);
    assert(npc->recol_d);
    p1(buffer, row->code);
    p1(buffer, npc->recol_count);
    for( int i = 0; i < npc->recol_count; i++ )
    {
        p2(buffer, npc->recol_s[i]);
        p2(buffer, npc->recol_d[i]);
    }
}

// clang-format off
#define NPC_JAG_V1_ROWS(F, ROW, PUT)                                                               \
    ROW(F, 1,   RSCACHE_OP_NO_FIELD, npc_jag_models_get,         npc_jag_models_put)              \
    ROW(F, 2,   RSCACHE_OP_NO_FIELD, npc_jag_name_get,           npc_jag_name_put)                \
    ROW(F, 3,   RSCACHE_OP_NO_FIELD, npc_jag_desc_get,           npc_jag_desc_put)                \
    ROW(F, 12,  RSCACHE_OP_NO_FIELD, npc_jag_size_get,           npc_jag_size_put)                \
    ROW(F, 13,  RSCACHE_OP_NO_FIELD, npc_jag_readyanim_get,      npc_jag_readyanim_put)           \
    ROW(F, 17,  RSCACHE_OP_NO_FIELD, npc_jag_walk_turns_get,     npc_jag_walk_turns_put)          \
    ROW(F, 14,  RSCACHE_OP_NO_FIELD, npc_jag_walk_get,           npc_jag_walk_put)                \
    ROW(F, 16,  RSCACHE_OP_NO_FIELD, npc_jag_anim_has_alpha_get, npc_jag_anim_has_alpha_put)      \
    ROW(F, 30,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             npc_jag_op_put)                  \
    ROW(F, 31,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             npc_jag_op_put)                  \
    ROW(F, 32,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             npc_jag_op_put)                  \
    ROW(F, 33,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             npc_jag_op_put)                  \
    ROW(F, 34,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             npc_jag_op_put)                  \
    ROW(F, 40,  RSCACHE_OP_NO_FIELD, npc_jag_recol_get,          npc_jag_recol_put)               \
    ROW(F, 60,  RSCACHE_OP_NO_FIELD, npc_jag_heads_get,          npc_jag_heads_put)               \
    ROW(F, 90,  RSCACHE_OP_NO_FIELD, npc_jag_resizex_get,        npc_jag_resizex_put)             \
    ROW(F, 91,  RSCACHE_OP_NO_FIELD, npc_jag_resizey_get,        npc_jag_resizey_put)             \
    ROW(F, 92,  RSCACHE_OP_NO_FIELD, npc_jag_resizez_get,        npc_jag_resizez_put)             \
    ROW(F, 93,  RSCACHE_OP_NO_FIELD, npc_jag_minimap_off_get,    npc_jag_minimap_off_put)         \
    ROW(F, 95,  RSCACHE_OP_NO_FIELD, npc_jag_vislevel_get,       npc_jag_vislevel_put)            \
    ROW(F, 97,  RSCACHE_OP_NO_FIELD, npc_jag_resizeh_get,        npc_jag_resizeh_put)             \
    ROW(F, 98,  RSCACHE_OP_NO_FIELD, npc_jag_resizev_get,        npc_jag_resizev_put)             \
    ROW(F, 99,  RSCACHE_OP_NO_FIELD, npc_jag_alwaysontop_get,    npc_jag_alwaysontop_put)         \
    ROW(F, 100, RSCACHE_OP_NO_FIELD, npc_jag_ambient_get,        npc_jag_ambient_put)             \
    ROW(F, 101, RSCACHE_OP_NO_FIELD, npc_jag_contrast_get,       npc_jag_contrast_put)            \
    ROW(F, 102, RSCACHE_OP_NO_FIELD, npc_jag_headicon_get,       npc_jag_headicon_put)            \
    ROW(F, 103, RSCACHE_OP_NO_FIELD, npc_jag_turnspeed_get,      npc_jag_turnspeed_put)           \
    ROW(F, 35,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             NULL)                            \
    ROW(F, 36,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             NULL)                            \
    ROW(F, 37,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             NULL)                            \
    ROW(F, 38,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             NULL)                            \
    ROW(F, 39,  RSCACHE_OP_NO_FIELD, npc_jag_op_get,             NULL)
// clang-format on

RSCACHE_OP_FORM_TABLES(npc_jag_v1, NPC_JAG_V1_ROWS)

const struct RSCache_OpForm npc_jag_v1 = {
    .name = "npc_jag_v1",
    RSCACHE_OP_FORM_ROWS(npc_jag_v1),
    .record_size = sizeof(struct RSCache_Dat1ConfigNpc),
    .presence_offset = RSCACHE_OP_NO_PRESENCE,
    .record_init = npc_jag_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = NULL,
};
