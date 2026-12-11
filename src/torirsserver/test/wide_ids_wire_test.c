/*
 * Wide ids on the wire (docs/PACK_REVCONFIG.md, "Wide ids on the client"):
 * the osrs243 server writer against the client's reader, narrow and wide.
 *
 * The writer is reached through the revision's payload vtable
 * (ToriRSServer_WireByName("osrs243"), the function pointers the running
 * server calls); the reader is the generated codec the client's
 * src/net/rev/osrs243/osrs243_exec.c arm runs (packet_<x>_osrs243_out in
 * decode mode). The two ends share that codec, so a field whose width follows
 * the process's wide set (rsprot_wide_ids_set) is read back at the width it
 * was written -- which is what this checks, per widened packet:
 *
 *   - off (the default): the bytes of every packet are recorded, and an id up
 *     to 65,535 survives;
 *   - on (`loc npc obj`): an id above 65,535 survives, each packet is two
 *     bytes longer per id field, and nothing else moved;
 *   - off again: the bytes are exactly the first run's (narrow unchanged).
 *
 * NPC_INFO's TRANSFORMATION block is checked the same way at its reader
 * (rsprot_info_transformation), the server's branch writing what it reads.
 *
 *   make -C src test-wide-ids-wire
 */
#include "rsprot_buf.h"

#include "../torirs_server_wire.h"
#include "../torirs_server_zone.h"

#include "packets/loc_add_change_v2.h"
#include "packets/obj_add.h"
#include "packets/obj_count.h"
#include "packets/obj_del.h"
#include "packets/obj_enabled_ops.h"
#include "packets/update_inv_full.h"
#include "packets/update_inv_partial.h"
#include "rsprot_exec.h"
#include "streams/rsprot_info.h"
#include "streams/rsprot_info_blocks.h"

#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

static void
check(
    int ok,
    const char* what)
{
    g_checks++;
    if( !ok )
        g_failures++;
    printf("wide_ids_wire: %-64s %s\n", what, ok ? "ok" : "FAILED");
}

/* One packet's bytes, as the server writes them. */
struct Bytes
{
    uint8_t data[512];
    int size;
};

static const struct ToriRSServerWire*
wire243(void)
{
    const struct ToriRSServerWire* wire = ToriRSServer_WireByName("osrs243");

    if( !wire || !wire->payload || !wire->payload->zone_payload || !wire->payload->inv_full ||
        !wire->payload->inv_partial )
    {
        printf("wide_ids_wire: the osrs243 wire has no zone or inventory writer\n");
        return NULL;
    }
    return wire;
}

static int
zone(
    int pkt_name,
    int kind,
    int id,
    struct Bytes* out)
{
    const struct ToriRSServerWire* wire = wire243();
    struct ToriRSServerZoneEvent event;
    struct RsprotBuf buf;

    if( !wire )
        return 0;
    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.pos = (3 << 4) | 5;
    event.id = id;
    event.count = 7;
    event.old_count = 3;
    event.shape = 10;
    event.angle = 1;
    ToriRSServer_LocOpsDefault(&event.ops);
    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    if( !wire->payload->zone_payload(&buf, pkt_name, &event, event.pos, (10 << 2) | 1) )
        return 0;
    out->size = (int)buf.wpos;
    return 1;
}

/* Decode `in` with the client's codec into `m`; every byte must be read. */
#define READ_BACK(CODEC, IN, M)                                                                    \
    do                                                                                             \
    {                                                                                              \
        RsprotBuf c_;                                                                              \
        RsprotExec x_;                                                                             \
        rsprot_buf_wrap_read(&c_, (IN)->data, (IN)->size);                                         \
        rsprot_exec_decode(&x_, &c_);                                                              \
        CODEC(&x_, &(M));                                                                          \
        ok_ = rsprot_exec_ok(&x_) && !c_.err && (int)c_.rpos == (IN)->size;                        \
    } while( 0 )

static int
read_loc_add(
    const struct Bytes* in,
    int* id)
{
    Rsprot_MsgLocAddChangeV2_opsElem ops[256];
    MsgLocAddChangeV2 m;
    int ok_;

    memset(&m, 0, sizeof(m));
    m.ops = ops;
    READ_BACK(packet_loc_add_change_v2_osrs243_out, in, m);
    *id = m.id;
    return ok_ && m.loc_properties_packed == ((10 << 2) | 1);
}

static int
read_obj_add(
    const struct Bytes* in,
    int* id)
{
    MsgObjAdd m;
    int ok_;

    memset(&m, 0, sizeof(m));
    READ_BACK(packet_obj_add_osrs243_out, in, m);
    *id = m.id;
    return ok_ && m.quantity == 7;
}

static int
read_obj_del(
    const struct Bytes* in,
    int* id)
{
    MsgObjDel m;
    int ok_;

    memset(&m, 0, sizeof(m));
    READ_BACK(packet_obj_del_osrs243_out, in, m);
    *id = m.id;
    return ok_;
}

static int
read_obj_count(
    const struct Bytes* in,
    int* id)
{
    MsgObjCount m;
    int ok_;

    memset(&m, 0, sizeof(m));
    READ_BACK(packet_obj_count_osrs243_out, in, m);
    *id = m.id;
    return ok_ && m.new_quantity == 7;
}

static int
read_obj_enabled_ops(
    const struct Bytes* in,
    int* id)
{
    MsgObjEnabledOps m;
    int ok_;

    memset(&m, 0, sizeof(m));
    READ_BACK(packet_obj_enabled_ops_osrs243_out, in, m);
    *id = m.id;
    return ok_;
}

/* Slot 0 holds `id`, slot 1 is empty, slot 2 holds 995. */
static int
inv_full(
    int id,
    struct Bytes* out)
{
    const struct ToriRSServerWire* wire = wire243();
    int ids[3] = { id, -1, 995 };
    int counts[3] = { 300, 0, 1 };
    struct RsprotBuf buf;

    if( !wire )
        return 0;
    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire->payload->inv_full(&buf, -1, 93, ids, counts, 3);
    out->size = (int)buf.wpos;
    return 1;
}

static int
read_inv_full(
    const struct Bytes* in,
    int* id)
{
    static MsgUpdateInvFullSlot slots[MSG_UPDATE_INV_FULL_MAX_SLOTS];
    MsgUpdateInvFull m;
    int ok_;

    memset(&m, 0, sizeof(m));
    m.slots = slots;
    READ_BACK(packet_update_inv_full_osrs243_out, in, m);
    *id = slots[0].id;
    return ok_ && m.capacity == 3 && slots[0].count == 300 && slots[1].id == -1 &&
           slots[2].id == 995;
}

static int
inv_partial(
    int id,
    struct Bytes* out)
{
    const struct ToriRSServerWire* wire = wire243();
    int slot_ids[2] = { 4, 9 };
    int ids[2] = { id, -1 };
    int counts[2] = { 2, 0 };
    struct RsprotBuf buf;

    if( !wire )
        return 0;
    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire->payload->inv_partial(&buf, -1, 93, slot_ids, ids, counts, 2);
    out->size = (int)buf.wpos;
    return 1;
}

static int
read_inv_partial(
    const struct Bytes* in,
    int* id)
{
    static MsgUpdateInvPartialSlot slots[MSG_UPDATE_INV_PARTIAL_MAX_SLOTS];
    MsgUpdateInvPartial m;
    int ok_;

    memset(&m, 0, sizeof(m));
    m.slots = slots;
    READ_BACK(packet_update_inv_partial_osrs243_out, in, m);
    *id = slots[0].id;
    return ok_ && m.count == 2 && slots[0].slot == 4 && slots[1].slot == 9 && slots[1].id == -1;
}

/* NPC_INFO TRANSFORMATION: the server's branch (torirs_server_encode.c) and
 * the client's reader. */
static int
transformation(
    int npc_type,
    struct Bytes* out)
{
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    if( rsprot_wide_ids() & RSPROT_WIDE_NPC )
        rsprot_p4_1234(&buf, npc_type);
    else
        rsprot_p2_21(&buf, npc_type);
    out->size = (int)buf.wpos;
    return 1;
}

static int
read_transformation(
    const struct Bytes* in,
    int* id)
{
    RsprotInfoOp ops[8];
    uint8_t bytes[64];
    RsprotInfoList list;
    RsprotInfoBlocks t;
    RsprotInfoValueEnc enc = { .value = rsprot_g2_21 }; /* npc_info_osrs243.c's */
    RsprotBuf c;

    rsprot_info_list_init(&list, ops, 8, bytes, sizeof(bytes));
    rsprot_info_list_begin(&list);
    rsprot_buf_wrap_read(&c, (void*)in->data, in->size);
    memset(&t, 0, sizeof(t));
    t.b = &c;
    t.out = &list;
    if( !rsprot_info_transformation(&t, 1, &enc) )
        return 0;
    *id = t.retyped_type;
    return t.retyped && (int)c.rpos == in->size;
}

struct Case
{
    const char* name;
    unsigned bit;
    int (*write)(int id, struct Bytes* out);
    int (*read)(const struct Bytes* in, int* id);
    /* Id fields the packet carries: what wide adds, two bytes each. */
    int id_fields;
};

static int
w_loc_add(int id, struct Bytes* out)
{
    return zone(PKT_NAME_LOC_ADD_CHANGE, TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE, id, out);
}
static int
w_obj_add(int id, struct Bytes* out)
{
    return zone(PKT_NAME_OBJ_ADD, TORIRSSERVER_ZONE_EV_OBJ_ADD, id, out);
}
static int
w_obj_del(int id, struct Bytes* out)
{
    return zone(PKT_NAME_OBJ_DEL, TORIRSSERVER_ZONE_EV_OBJ_DEL, id, out);
}
static int
w_obj_count(int id, struct Bytes* out)
{
    return zone(PKT_NAME_OBJ_COUNT, TORIRSSERVER_ZONE_EV_OBJ_COUNT, id, out);
}
static int
w_obj_reveal(int id, struct Bytes* out)
{
    return zone(PKT_NAME_OBJ_REVEAL, TORIRSSERVER_ZONE_EV_OBJ_ADD, id, out);
}

static const struct Case k_cases[] = {
    { "LOC_ADD_CHANGE (loc)", RSPROT_WIDE_LOC, w_loc_add, read_loc_add, 1 },
    { "OBJ_ADD (obj)", RSPROT_WIDE_OBJ, w_obj_add, read_obj_add, 1 },
    { "OBJ_DEL (obj)", RSPROT_WIDE_OBJ, w_obj_del, read_obj_del, 1 },
    { "OBJ_COUNT (obj)", RSPROT_WIDE_OBJ, w_obj_count, read_obj_count, 1 },
    { "OBJ_ENABLED_OPS (obj)", RSPROT_WIDE_OBJ, w_obj_reveal, read_obj_enabled_ops, 1 },
    /* Three slots, each an id field (the empty one too: id + 1 = 0). */
    { "UPDATE_INV_FULL (obj)", RSPROT_WIDE_OBJ, inv_full, read_inv_full, 3 },
    { "UPDATE_INV_PARTIAL (obj)", RSPROT_WIDE_OBJ, inv_partial, read_inv_partial, 2 },
    { "NPC_INFO TRANSFORMATION (npc)", RSPROT_WIDE_NPC, transformation, read_transformation, 1 },
};

#define CASE_COUNT ((int)(sizeof(k_cases) / sizeof(k_cases[0])))

int
main(void)
{
    struct Bytes narrow[CASE_COUNT];
    char what[160];

    /* Off: the revision's own widths. */
    rsprot_wide_ids_set(0);
    for( int i = 0; i < CASE_COUNT; i++ )
    {
        int got = -2;

        memset(&narrow[i], 0, sizeof(narrow[i]));
        snprintf(what, sizeof(what), "narrow: %s carries 15056", k_cases[i].name);
        check(k_cases[i].write(15056, &narrow[i]) && k_cases[i].read(&narrow[i], &got) &&
                  got == 15056,
              what);
    }

    /* On: four bytes, an id past 16 bits survives. */
    rsprot_wide_ids_set(RSPROT_WIDE_LOC | RSPROT_WIDE_NPC | RSPROT_WIDE_OBJ);
    for( int i = 0; i < CASE_COUNT; i++ )
    {
        struct Bytes wide;
        struct Bytes small;
        int got = -2;

        snprintf(what, sizeof(what), "wide: %s carries 70001", k_cases[i].name);
        check(k_cases[i].write(70001, &wide) && k_cases[i].read(&wide, &got) && got == 70001, what);
        snprintf(what, sizeof(what), "wide: %s carries 0x00FFFFFE", k_cases[i].name);
        check(k_cases[i].write(0x00FFFFFE, &wide) && k_cases[i].read(&wide, &got) &&
                  got == 0x00FFFFFE,
              what);
        snprintf(what, sizeof(what), "wide: %s is %d byte(s) longer", k_cases[i].name,
                 2 * k_cases[i].id_fields);
        check(k_cases[i].write(15056, &small) &&
                  small.size == narrow[i].size + 2 * k_cases[i].id_fields,
              what);
    }

    /* Only the named types widen. */
    rsprot_wide_ids_set(RSPROT_WIDE_LOC);
    for( int i = 0; i < CASE_COUNT; i++ )
    {
        struct Bytes b;

        snprintf(what, sizeof(what), "wide=loc: %s is %s", k_cases[i].name,
                 k_cases[i].bit == RSPROT_WIDE_LOC ? "wide" : "narrow");
        check(k_cases[i].write(15056, &b) &&
                  (k_cases[i].bit == RSPROT_WIDE_LOC ? b.size != narrow[i].size
                                                     : b.size == narrow[i].size &&
                                                           memcmp(b.data, narrow[i].data,
                                                                  (size_t)b.size) == 0),
              what);
    }

    /* Off again: byte for byte the first run. */
    rsprot_wide_ids_set(0);
    for( int i = 0; i < CASE_COUNT; i++ )
    {
        struct Bytes b;

        snprintf(what, sizeof(what), "off: %s is byte-for-byte unchanged", k_cases[i].name);
        check(k_cases[i].write(15056, &b) && b.size == narrow[i].size &&
                  memcmp(b.data, narrow[i].data, (size_t)b.size) == 0,
              what);
    }

    printf("wide_ids_wire: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
