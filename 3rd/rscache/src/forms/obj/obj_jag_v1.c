/*
 * obj_jag_v1: a dat1 (jagfile) "obj.dat" entry, `struct RSCache_Dat1ConfigObj`.
 * ObjType.decode in the LostCity JavaClient; every dat1 revision (lc225 ..
 * lc289) uses it -- the pre-forms decoder took no era flag.
 *
 *   1 model u16   2/3 name/desc (newline-terminated)   4-6 zoom/xan/yan u16
 *   7/8 xof/yof s16   9 flag   10 u16   11 stackable   12 cost i32   16 members
 *   23/25 worn model u16 + s8 offset   24/26 u16
 *   30-34 ops ("hidden" -> NULL, spelling kept in op_hidden[])
 *   35-39 inventory ops   40 recolours (u8 count, u16 pairs)   78/79 90-93 95
 *   97/98 u16   100-109 count obj/co u16 pairs   110-112 resize u16
 *   113 ambient s8   114 contrast s8 * 5
 *
 * The record has no presence bits and its ENCODE ORDER IS DATA: dat1 config
 * records are not sorted, so every get appends its code to `opcodes[]` (after
 * the payload) and the encoder replays that list. A record with more than
 * RSCACHE_DAT1_OBJ_OPCODES_MAX opcodes is rejected (the pre-forms DecodeOp
 * silently stopped recording, so the re-encode lost the tail: bug O7). Table order cannot express a per-record order, so the
 * decode rows have no put and one encode-only row (PUT 1, first) writes the
 * whole record -- encode-order rule 4 (src/forms/parts/README.md) taken to the
 * whole stream. `encode_check` refuses a list naming a code this layout does
 * not have, where the old encoder returned 0 part-way through.
 *
 * An unknown code ends the stream (RSCACHE_OP_END_UNKNOWN);
 * RSCache_Dat1ConfigObjDecodeOne turns that, running out of bytes and a
 * rejected opcode into a NULL record. The pre-forms decoder asserted on
 * malformed data instead.
 */

#include "obj_forms.h"

#include "../../datatypes/dat1_config_obj.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <ctype.h>
#include <string.h>

#define OBJ_JAG(record) ((struct RSCache_Dat1ConfigObj*)(record))
#define OBJ_CJAG(record) ((const struct RSCache_Dat1ConfigObj*)(record))

/* Zero, then the type's defaults (dat1_config_obj.h, RSCache_Dat1ConfigObjInit,
 * which calls this). */
static void
obj_jag_set_defaults(struct RSCache_Dat1ConfigObj* obj)
{
    assert(obj);
    memset(obj, 0, sizeof(struct RSCache_Dat1ConfigObj));

    obj->model = 0;
    obj->name = NULL;
    obj->desc = NULL;
    obj->recol_s = NULL;
    obj->recol_d = NULL;
    obj->recol_count = 0;
    obj->zoom2d = 2000;
    obj->xan2d = 0;
    obj->yan2d = 0;
    obj->zan2d = 0;
    obj->xof2d = 0;
    obj->yof2d = 0;
    obj->code9 = false;
    obj->code10 = -1;
    obj->stackable = false;
    obj->cost = 1;
    obj->members = false;
    obj->manwearOffsetY = 0;
    obj->womanwearOffsetY = 0;
    obj->manwear = -1;
    obj->manwear2 = -1;
    obj->womanwear = -1;
    obj->womanwear2 = -1;
    obj->manwear3 = -1;
    obj->womanwear3 = -1;
    obj->manhead = -1;
    obj->manhead2 = -1;
    obj->womanhead = -1;
    obj->womanhead2 = -1;
    obj->certlink = -1;
    obj->certtemplate = -1;
    obj->resizex = 128;
    obj->resizey = 128;
    obj->resizez = 128;
    obj->ambient = 0;
    obj->contrast = 0;
    obj->countobj = NULL;
    obj->countco = NULL;
    obj->countobj_count = 0;

    for( int i = 0; i < 5; i++ )
    {
        obj->op[i] = NULL;
        obj->iop[i] = NULL;
        obj->op_hidden[i] = NULL;
    }
}

static void
obj_jag_init(void* record)
{
    obj_jag_set_defaults(OBJ_JAG(record));
}

/* Recorded after the payload so a declined opcode never reaches the encoder.
 * Past RSCACHE_DAT1_OBJ_OPCODES_MAX the record is rejected: an order the
 * encoder cannot replay whole is not kept in part (bug O7). */
static bool
obj_jag_noted(
    struct RSCache_Dat1ConfigObj* obj,
    const struct RSCache_OpState* state)
{
    _Static_assert(
        sizeof(obj->opcodes) / sizeof(obj->opcodes[0]) == RSCACHE_DAT1_OBJ_OPCODES_MAX,
        "opcodes[] is RSCACHE_DAT1_OBJ_OPCODES_MAX long");
    if( obj->opcode_count >= RSCACHE_DAT1_OBJ_OPCODES_MAX )
        return false;
    obj->opcodes[obj->opcode_count++] = state->code;
    return true;
}

/* A field read with GET (a u16, s16, i32 or s8 read). */
#define OBJ_JAG_SCALAR(NAME, FIELD, GET)                                                           \
    static bool obj_jag_##NAME##_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        OBJ_JAG(record)->FIELD = GET(buffer);                                                      \
        return obj_jag_noted(OBJ_JAG(record), state);                                              \
    }

OBJ_JAG_SCALAR(model, model, g2_12)
OBJ_JAG_SCALAR(zoom2d, zoom2d, g2_12)
OBJ_JAG_SCALAR(xan2d, xan2d, g2_12)
OBJ_JAG_SCALAR(yan2d, yan2d, g2_12)
OBJ_JAG_SCALAR(code10, code10, g2_12)
OBJ_JAG_SCALAR(cost, cost, g4_1234)
OBJ_JAG_SCALAR(manwear2, manwear2, g2_12)
OBJ_JAG_SCALAR(womanwear2, womanwear2, g2_12)
OBJ_JAG_SCALAR(manwear3, manwear3, g2_12)
OBJ_JAG_SCALAR(womanwear3, womanwear3, g2_12)
OBJ_JAG_SCALAR(manhead, manhead, g2_12)
OBJ_JAG_SCALAR(womanhead, womanhead, g2_12)
OBJ_JAG_SCALAR(manhead2, manhead2, g2_12)
OBJ_JAG_SCALAR(womanhead2, womanhead2, g2_12)
OBJ_JAG_SCALAR(zan2d, zan2d, g2_12)
OBJ_JAG_SCALAR(certlink, certlink, g2_12)
OBJ_JAG_SCALAR(certtemplate, certtemplate, g2_12)
OBJ_JAG_SCALAR(resizex, resizex, g2_12)
OBJ_JAG_SCALAR(resizey, resizey, g2_12)
OBJ_JAG_SCALAR(resizez, resizez, g2_12)
OBJ_JAG_SCALAR(ambient, ambient, g1s)

#undef OBJ_JAG_SCALAR

/* 7/8: g2s_12 already yields -32768..32767, so the range fold below never fires;
 * kept as the decoder had it. */
static bool
obj_jag_xof2d_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    obj->xof2d = g2s_12(buffer);
    if( obj->xof2d > 32767 )
        obj->xof2d -= 65536;
    return obj_jag_noted(obj, state);
}

static bool
obj_jag_yof2d_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    obj->yof2d = g2s_12(buffer);
    if( obj->yof2d > 32767 )
        obj->yof2d -= 65536;
    return obj_jag_noted(obj, state);
}

static bool
obj_jag_contrast_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    OBJ_JAG(record)->contrast = g1s(buffer) * 5;
    return obj_jag_noted(OBJ_JAG(record), state);
}

static bool
obj_jag_code9_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    OBJ_JAG(record)->code9 = true;
    return obj_jag_noted(OBJ_JAG(record), state);
}

static bool
obj_jag_stackable_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    OBJ_JAG(record)->stackable = true;
    return obj_jag_noted(OBJ_JAG(record), state);
}

static bool
obj_jag_members_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    OBJ_JAG(record)->members = true;
    return obj_jag_noted(OBJ_JAG(record), state);
}

static bool
obj_jag_name_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    RSCACHE_FREE(obj->name);
    obj->name = gstrnl(buffer);
    return obj_jag_noted(obj, state);
}

static bool
obj_jag_desc_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    RSCACHE_FREE(obj->desc);
    obj->desc = gstrnl(buffer);
    return obj_jag_noted(obj, state);
}

static bool
obj_jag_manwear_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    obj->manwear = g2_12(buffer);
    obj->manwearOffsetY = g1s(buffer);
    return obj_jag_noted(obj, state);
}

static bool
obj_jag_womanwear_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    obj->womanwear = g2_12(buffer);
    obj->womanwearOffsetY = g1s(buffer);
    return obj_jag_noted(obj, state);
}

/* 30-34. An op spelled "hidden" (any case, exactly six letters) reads NULL, as
 * ObjType.decode has it; its spelling goes to op_hidden[] so the encoder can
 * write it back (bug O4: it wrote an empty op, test_dat1_encode's obj 3006).
 * Whichever op the record states last wins; the slot's earlier string and
 * spelling are freed (bug O6). */
static bool
obj_jag_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    int idx = state->code - 30;
    char* action = gstrnl(buffer);
    assert(action);
    RSCACHE_FREE(obj->op_hidden[idx]);
    obj->op_hidden[idx] = NULL;
    {
        const char* hidden_str = "hidden";
        int is_hidden = 1;
        int len = (int)strlen(action);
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

        RSCACHE_FREE(obj->op[idx]);
        if( is_hidden )
        {
            obj->op[idx] = NULL;
            obj->op_hidden[idx] = action;
        }
        else
        {
            obj->op[idx] = action;
        }
    }
    return obj_jag_noted(obj, state);
}

static bool
obj_jag_iop_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    int idx = state->code - 35;
    RSCACHE_FREE(obj->iop[idx]);
    obj->iop[idx] = gstrnl(buffer);
    return obj_jag_noted(obj, state);
}

/* 40. A repeated 40 replaces the arrays; the earlier ones are freed (bug O6:
 * the pre-forms decoder leaked them). */
static bool
obj_jag_recol_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    int count = g1(buffer);
    RSCACHE_FREE(obj->recol_s);
    RSCACHE_FREE(obj->recol_d);
    obj->recol_s = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(int));
    assert(obj->recol_s);
    obj->recol_d = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(int));
    assert(obj->recol_d);
    obj->recol_count = count;
    for( int i = 0; i < count; i++ )
    {
        obj->recol_s[i] = g2_12(buffer);
        obj->recol_d[i] = g2_12(buffer);
    }
    return obj_jag_noted(obj, state);
}

static bool
obj_jag_countobj_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigObj* obj = OBJ_JAG(record);
    if( obj->countobj == NULL || obj->countco == NULL )
    {
        obj->countobj = RSCACHE_MALLOC(10 * sizeof(int));
        assert(obj->countobj);
        obj->countco = RSCACHE_MALLOC(10 * sizeof(int));
        assert(obj->countco);
        obj->countobj_count = 10;
        memset(obj->countobj, 0, 10 * sizeof(int));
        memset(obj->countco, 0, 10 * sizeof(int));
    }
    obj->countobj[state->code - 100] = g2_12(buffer);
    obj->countco[state->code - 100] = g2_12(buffer);
    return obj_jag_noted(obj, state);
}

/* ---- encode: replay the decoded opcode order ------------------------------ */

/* The payload of one opcode; the code byte is already written. */
static void
obj_jag_put_payload(
    const struct RSCache_Dat1ConfigObj* obj,
    int opcode,
    struct RSCache_Buffer* buffer)
{
    if( opcode >= 30 && opcode < 35 )
    {
        const char* act = obj->op[opcode - 30];
        if( !act )
            act = obj->op_hidden[opcode - 30];
        pstrnl(buffer, act ? act : "");
        return;
    }
    if( opcode >= 35 && opcode < 40 )
    {
        const char* act = obj->iop[opcode - 35];
        pstrnl(buffer, act ? act : "");
        return;
    }
    if( opcode >= 100 && opcode < 110 )
    {
        p2_12(buffer, obj->countobj[opcode - 100]);
        p2_12(buffer, obj->countco[opcode - 100]);
        return;
    }

    switch( opcode )
    {
    case 1:
        p2_12(buffer, obj->model);
        break;
    case 2:
        pstrnl(buffer, obj->name ? obj->name : "");
        break;
    case 3:
        pstrnl(buffer, obj->desc ? obj->desc : "");
        break;
    case 4:
        p2_12(buffer, obj->zoom2d);
        break;
    case 5:
        p2_12(buffer, obj->xan2d);
        break;
    case 6:
        p2_12(buffer, obj->yan2d);
        break;
    case 7:
        p2s_12(buffer, obj->xof2d);
        break;
    case 8:
        p2s_12(buffer, obj->yof2d);
        break;
    case 9:
    case 11:
    case 16:
        /* Bare flags: the opcode byte is the whole payload. */
        break;
    case 10:
        p2_12(buffer, obj->code10);
        break;
    case 12:
        p4_1234(buffer, obj->cost);
        break;
    case 23:
        p2_12(buffer, obj->manwear);
        p1s(buffer, obj->manwearOffsetY);
        break;
    case 24:
        p2_12(buffer, obj->manwear2);
        break;
    case 25:
        p2_12(buffer, obj->womanwear);
        p1s(buffer, obj->womanwearOffsetY);
        break;
    case 26:
        p2_12(buffer, obj->womanwear2);
        break;
    case 40:
        p1(buffer, obj->recol_count);
        for( int rec = 0; rec < obj->recol_count; rec++ )
        {
            p2_12(buffer, obj->recol_s[rec]);
            p2_12(buffer, obj->recol_d[rec]);
        }
        break;
    case 78:
        p2_12(buffer, obj->manwear3);
        break;
    case 79:
        p2_12(buffer, obj->womanwear3);
        break;
    case 90:
        p2_12(buffer, obj->manhead);
        break;
    case 91:
        p2_12(buffer, obj->womanhead);
        break;
    case 92:
        p2_12(buffer, obj->manhead2);
        break;
    case 93:
        p2_12(buffer, obj->womanhead2);
        break;
    case 95:
        p2_12(buffer, obj->zan2d);
        break;
    case 97:
        p2_12(buffer, obj->certlink);
        break;
    case 98:
        p2_12(buffer, obj->certtemplate);
        break;
    case 110:
        p2_12(buffer, obj->resizex);
        break;
    case 111:
        p2_12(buffer, obj->resizey);
        break;
    case 112:
        p2_12(buffer, obj->resizez);
        break;
    case 113:
        p1s(buffer, obj->ambient);
        break;
    case 114:
        /* The decoder multiplies by five, so the wire value is the fifth. */
        p1s(buffer, obj->contrast / 5);
        break;
    default:
        /* encode_check refused every code this layout does not list. */
        assert(!"obj_jag_v1: unencodable opcode past encode_check");
        break;
    }
}

static uint32_t
obj_jag_payload_bound(const struct RSCache_Dat1ConfigObj* obj, int opcode)
{
    const char* str = NULL;

    assert(obj);
    if( opcode >= 30 && opcode < 35 )
    {
        str = obj->op[opcode - 30];
        if( !str )
            str = obj->op_hidden[opcode - 30];
        return (str ? (uint32_t)strlen(str) : 0u) + 1u;
    }
    if( opcode >= 35 && opcode < 40 )
    {
        str = obj->iop[opcode - 35];
        return (str ? (uint32_t)strlen(str) : 0u) + 1u;
    }
    if( opcode >= 100 && opcode < 110 )
        return 4u;
    if( opcode == 2 || opcode == 3 )
    {
        str = opcode == 2 ? obj->name : obj->desc;
        return (str ? (uint32_t)strlen(str) : 0u) + 1u;
    }
    if( opcode == 40 )
        return 1u + (uint32_t)(obj->recol_count > 0 ? obj->recol_count : 0) * 4u;
    if( opcode == 23 || opcode == 25 )
        return 3u;
    if( opcode == 12 )
        return 4u;
    if( opcode == 9 || opcode == 11 || opcode == 16 )
        return 0u; /* bare flags */
    if( opcode == 113 || opcode == 114 )
        return 1u;
    /* Every other code this layout has is a u16 (a code it lacks is refused
     * before anything is written). */
    return 2u;
}

static void
obj_jag_replay_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat1ConfigObj* obj = OBJ_CJAG(record);
    (void)row;
    for( int i = 0; i < obj->opcode_count; i++ )
    {
        p1(buffer, obj->opcodes[i]);
        obj_jag_put_payload(obj, obj->opcodes[i], buffer);
    }
}

static bool obj_jag_encodable(int opcode);

/* The old encoder returned 0 on reaching a code it had no case for; refusing
 * the record up front returns the same 0. A code past a byte aborted there (in
 * p1, before the switch) and aborts here. */
static bool
obj_jag_encode_check(const void* record)
{
    const struct RSCache_Dat1ConfigObj* obj = OBJ_CJAG(record);
    for( int i = 0; i < obj->opcode_count; i++ )
    {
        int code = obj->opcodes[i];
        assert(code < 256);
        if( !obj_jag_encodable(code) )
            return false;
        /* A value the code's payload cannot carry: 40's count is one byte,
         * and 100-109 index arrays a hand-built record may not have. */
        if( code == 40 && (obj->recol_count < 0 || obj->recol_count > 255) )
            return false;
        if( code == 40 && obj->recol_count > 0 && (!obj->recol_s || !obj->recol_d) )
            return false;
        if( code >= 100 && code < 110 && (!obj->countobj || !obj->countco) )
            return false;
    }
    return true;
}

// clang-format off
#define OBJ_JAG_V1_ROWS(F, ROW, PUT)                                                               \
    PUT(F, 1,   RSCACHE_OP_NO_FIELD,                         obj_jag_replay_put)                    \
    ROW(F, 1,   RSCACHE_OP_NO_FIELD, obj_jag_model_get,        NULL)                                \
    ROW(F, 2,   RSCACHE_OP_NO_FIELD, obj_jag_name_get,         NULL)                                \
    ROW(F, 3,   RSCACHE_OP_NO_FIELD, obj_jag_desc_get,         NULL)                                \
    ROW(F, 4,   RSCACHE_OP_NO_FIELD, obj_jag_zoom2d_get,       NULL)                                \
    ROW(F, 5,   RSCACHE_OP_NO_FIELD, obj_jag_xan2d_get,        NULL)                                \
    ROW(F, 6,   RSCACHE_OP_NO_FIELD, obj_jag_yan2d_get,        NULL)                                \
    ROW(F, 7,   RSCACHE_OP_NO_FIELD, obj_jag_xof2d_get,        NULL)                                \
    ROW(F, 8,   RSCACHE_OP_NO_FIELD, obj_jag_yof2d_get,        NULL)                                \
    ROW(F, 9,   RSCACHE_OP_NO_FIELD, obj_jag_code9_get,        NULL)                                \
    ROW(F, 10,  RSCACHE_OP_NO_FIELD, obj_jag_code10_get,       NULL)                                \
    ROW(F, 11,  RSCACHE_OP_NO_FIELD, obj_jag_stackable_get,    NULL)                                \
    ROW(F, 12,  RSCACHE_OP_NO_FIELD, obj_jag_cost_get,         NULL)                                \
    ROW(F, 16,  RSCACHE_OP_NO_FIELD, obj_jag_members_get,      NULL)                                \
    ROW(F, 23,  RSCACHE_OP_NO_FIELD, obj_jag_manwear_get,      NULL)                                \
    ROW(F, 24,  RSCACHE_OP_NO_FIELD, obj_jag_manwear2_get,     NULL)                                \
    ROW(F, 25,  RSCACHE_OP_NO_FIELD, obj_jag_womanwear_get,    NULL)                                \
    ROW(F, 26,  RSCACHE_OP_NO_FIELD, obj_jag_womanwear2_get,   NULL)                                \
    ROW(F, 30,  RSCACHE_OP_NO_FIELD, obj_jag_op_get,           NULL)                                \
    ROW(F, 31,  RSCACHE_OP_NO_FIELD, obj_jag_op_get,           NULL)                                \
    ROW(F, 32,  RSCACHE_OP_NO_FIELD, obj_jag_op_get,           NULL)                                \
    ROW(F, 33,  RSCACHE_OP_NO_FIELD, obj_jag_op_get,           NULL)                                \
    ROW(F, 34,  RSCACHE_OP_NO_FIELD, obj_jag_op_get,           NULL)                                \
    ROW(F, 35,  RSCACHE_OP_NO_FIELD, obj_jag_iop_get,          NULL)                                \
    ROW(F, 36,  RSCACHE_OP_NO_FIELD, obj_jag_iop_get,          NULL)                                \
    ROW(F, 37,  RSCACHE_OP_NO_FIELD, obj_jag_iop_get,          NULL)                                \
    ROW(F, 38,  RSCACHE_OP_NO_FIELD, obj_jag_iop_get,          NULL)                                \
    ROW(F, 39,  RSCACHE_OP_NO_FIELD, obj_jag_iop_get,          NULL)                                \
    ROW(F, 40,  RSCACHE_OP_NO_FIELD, obj_jag_recol_get,        NULL)                                \
    ROW(F, 78,  RSCACHE_OP_NO_FIELD, obj_jag_manwear3_get,     NULL)                                \
    ROW(F, 79,  RSCACHE_OP_NO_FIELD, obj_jag_womanwear3_get,   NULL)                                \
    ROW(F, 90,  RSCACHE_OP_NO_FIELD, obj_jag_manhead_get,      NULL)                                \
    ROW(F, 91,  RSCACHE_OP_NO_FIELD, obj_jag_womanhead_get,    NULL)                                \
    ROW(F, 92,  RSCACHE_OP_NO_FIELD, obj_jag_manhead2_get,     NULL)                                \
    ROW(F, 93,  RSCACHE_OP_NO_FIELD, obj_jag_womanhead2_get,   NULL)                                \
    ROW(F, 95,  RSCACHE_OP_NO_FIELD, obj_jag_zan2d_get,        NULL)                                \
    ROW(F, 97,  RSCACHE_OP_NO_FIELD, obj_jag_certlink_get,     NULL)                                \
    ROW(F, 98,  RSCACHE_OP_NO_FIELD, obj_jag_certtemplate_get, NULL)                                \
    ROW(F, 100, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 101, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 102, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 103, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 104, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 105, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 106, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 107, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 108, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 109, RSCACHE_OP_NO_FIELD, obj_jag_countobj_get,     NULL)                                \
    ROW(F, 110, RSCACHE_OP_NO_FIELD, obj_jag_resizex_get,      NULL)                                \
    ROW(F, 111, RSCACHE_OP_NO_FIELD, obj_jag_resizey_get,      NULL)                                \
    ROW(F, 112, RSCACHE_OP_NO_FIELD, obj_jag_resizez_get,      NULL)                                \
    ROW(F, 113, RSCACHE_OP_NO_FIELD, obj_jag_ambient_get,      NULL)                                \
    ROW(F, 114, RSCACHE_OP_NO_FIELD, obj_jag_contrast_get,     NULL)
// clang-format on

RSCACHE_OP_FORM_TABLES(obj_jag_v1, OBJ_JAG_V1_ROWS)

const struct RSCache_OpForm obj_jag_v1 = {
    .name = "obj_jag_v1",
    RSCACHE_OP_FORM_ROWS(obj_jag_v1),
    .record_size = sizeof(struct RSCache_Dat1ConfigObj),
    .presence_offset = RSCACHE_OP_NO_PRESENCE,
    .record_init = obj_jag_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = obj_jag_encode_check,
};

/* Exactly the codes this form decodes: the replay writes each of them. */
static bool
obj_jag_encodable(int opcode)
{
    return opcode > 0 && opcode < 256 && obj_jag_v1__index[opcode] != 0;
}

#undef OBJ_CJAG
#undef OBJ_JAG
