/*
 * Wide ids on the wire (docs/PACK_REVCONFIG.md, "Wide ids on the client"):
 * each osrs243 wire against the client's codec for the same revision.
 *
 * A wide set is a revision of its own: osrs243_<set> (RSProt's derived
 * revision, 3rd/rsprot/spec/tables/osrs243_<set>.ini, the set's types joined
 * with '_' in bit order: osrs243_loc_npc_obj_seq_varp_varbit). The server reaches it as that
 * wire (ToriRSServer_WireByName, the vtable the running server calls); the
 * client as the generated codec packet_<x>_osrs243_<set>_{out,in}, which is
 * what its src/net/rev/osrs243_<set> executor runs. Nothing here sets a flag:
 * the revision is the only switch. Per widened packet and per set a table file
 * names (k_sets):
 *
 *   - osrs243 and every set carry an id up to 65,535 both ways;
 *   - a set naming the packet's type carries 70,001 and 0x00FFFFFE, and the
 *     packet is two bytes longer per id field;
 *   - a set not naming it writes the bytes osrs243 writes;
 *   - no other set has a wire.

 * Outbound packets are written by the server's wire and read by the client's
 * codec. Inbound packets are written by the client's codec and translated by
 * the server's wire into the canonical body the world handlers read
 * (wire/core/wire_in.h), whose ids are four bytes at every revision.
 *
 * NPC_INFO's TRANSFORMATION value is a stream constant, not a packet: its
 * writer (streams/npc_info_layout.c) is checked per revision for width.
 *
 *   make -C src test-wide-ids-wire
 */
#include "rsprot_buf.h"
#include "rscache_profile.h"
#include "rscache_revs.h"

#include "../torirs_server_wire.h"
#include "../torirs_server_zone.h"
#include "../wire/core/wire_if_inbound.h"

#include "net/rev/pktnames.h"
#include "packets/if_buttond.h"
#include "packets/if_setanim.h"
#include "packets/obj_customise.h"
#include "packets/loc_anim.h"
#include "packets/if_buttonx.h"
#include "packets/if_setnpchead.h"
#include "packets/if_setobject.h"
#include "packets/loc_add_change_v2.h"
#include "packets/obj_add.h"
#include "packets/obj_count.h"
#include "packets/obj_del.h"
#include "packets/obj_enabled_ops.h"
#include "packets/oploc6.h"
#include "packets/opnpc6.h"
#include "packets/opobj1_v2.h"
#include "packets/resume_p_objdialog.h"
#include "packets/update_inv_full.h"
#include "packets/update_inv_partial.h"
#include "packets/varp_large.h"
#include "packets/varp_long.h"
#include "packets/varp_small.h"
#include "rsprot_exec.h"
#include "rsprot_rev.h"
#include "streams/npc_info_layout.h"
#include "streams/player_info_layout.h"
#include "3rd/rsprot/gen/osrs243_prot.h"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#define WIDE_LOC 1
#define WIDE_NPC 2
#define WIDE_OBJ 4
#define WIDE_SEQ 8
#define WIDE_VARP 16
#define WIDE_VARBIT 32
#define MASKS 64
#define CLIENT_SET (WIDE_LOC | WIDE_NPC | WIDE_OBJ | WIDE_SEQ | WIDE_VARP | WIDE_VARBIT)
/* The wide sets a table file names (3rd/rsprot/spec/tables/osrs243_<set>.ini):
 * each has a wire and a client codec; no other set has either. */
static const int k_sets[] = { CLIENT_SET };
#define SET_COUNT ((int)(sizeof(k_sets) / sizeof(k_sets[0])))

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
    if( !ok || getenv("WIDE_IDS_WIRE_VERBOSE") )
        printf("wide_ids_wire: %-72s %s\n", what, ok ? "ok" : "FAILED");
}

/* One packet's wire bytes. */
struct Bytes
{
    uint8_t data[512];
    int size;
};

/* The client's codec for one prot, indexed by the wide mask (0 = osrs243). */
#define BY_MASK(P, DIR)                                                                            \
    {                                                                                              \
        [0] = P##_osrs243_##DIR, [CLIENT_SET] = P##_osrs243_loc_npc_obj_seq_varp_varbit_##DIR     \
    }

static const struct ToriRSServerWire*
wire_for(int mask)
{
    const struct ToriRSServerWire* wire;

    /* By the set's name: osrs243_<types in bit order>. */
    assert(mask == 0 || mask == CLIENT_SET);
    wire = ToriRSServer_WireByName(mask == 0 ? "osrs243" : "osrs243_loc_npc_obj_seq_varp_varbit");
    assert(wire);
    assert(wire->payload);
    assert(wire->translate_in);
    return wire;
}

static RsprotRev
rev_for(int mask)
{
    return (RsprotRev){ mask == 0 ? RSPROT_OSRS_ID(243)
                                  : RSPROT_REV_ID(RSPROT_FAMILY_OSRS, 243, mask) };
}

/* Decode `in` with a client codec into `m`; every byte must be read. */
#define READ_BACK(CODEC, IN, M, OK)                                                                \
    do                                                                                             \
    {                                                                                              \
        RsprotBuf c_;                                                                              \
        RsprotExec x_;                                                                             \
        rsprot_buf_wrap_read(&c_, (void*)(IN)->data, (size_t)(IN)->size);                          \
        rsprot_exec_decode(&x_, &c_);                                                              \
        CODEC(&x_, &(M));                                                                          \
        (OK) = rsprot_exec_ok(&x_) && !c_.err && (int)c_.rpos == (IN)->size;                       \
    } while( 0 )

/* Encode `m` with a client codec into `out`. */
#define WRITE_WITH(CODEC, M, OUT)                                                                  \
    do                                                                                             \
    {                                                                                              \
        RsprotBuf c_;                                                                              \
        RsprotExec x_;                                                                             \
        rsprot_buf_wrap(&c_, (OUT)->data, sizeof((OUT)->data));                                    \
        rsprot_exec_encode(&x_, &c_);                                                              \
        CODEC(&x_, &(M));                                                                          \
        assert(rsprot_exec_ok(&x_));                                                               \
        (OUT)->size = (int)c_.wpos;                                                                \
    } while( 0 )

/* ------------------------------------------------------------------ */
/* Outbound: the server's wire writes, the client's codec reads         */
/* ------------------------------------------------------------------ */

static int
zone(
    int mask,
    int pkt_name,
    int kind,
    int id,
    struct Bytes* out)
{
    const struct ToriRSServerWire* wire = wire_for(mask);
    struct ToriRSServerZoneEvent event;
    struct RsprotBuf buf;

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

static int
w_loc_add(int mask, int id, struct Bytes* out)
{
    return zone(mask, PKT_NAME_LOC_ADD_CHANGE, TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE, id, out);
}
static int
w_obj_add(int mask, int id, struct Bytes* out)
{
    return zone(mask, PKT_NAME_OBJ_ADD, TORIRSSERVER_ZONE_EV_OBJ_ADD, id, out);
}
static int
w_obj_del(int mask, int id, struct Bytes* out)
{
    return zone(mask, PKT_NAME_OBJ_DEL, TORIRSSERVER_ZONE_EV_OBJ_DEL, id, out);
}
static int
w_obj_count(int mask, int id, struct Bytes* out)
{
    return zone(mask, PKT_NAME_OBJ_COUNT, TORIRSSERVER_ZONE_EV_OBJ_COUNT, id, out);
}
static int
w_obj_reveal(int mask, int id, struct Bytes* out)
{
    return zone(mask, PKT_NAME_OBJ_REVEAL, TORIRSSERVER_ZONE_EV_OBJ_ADD, id, out);
}

#define COM_UID ((149 << 16) | 3)

static int
w_loc_anim(int mask, int id, struct Bytes* out)
{
    return zone(mask, PKT_NAME_LOC_ANIM, TORIRSSERVER_ZONE_EV_LOC_ANIM, id, out);
}

static int
r_loc_anim(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgLocAnim*) = BY_MASK(packet_loc_anim, out);
    MsgLocAnim m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok && m.loc_properties_packed == ((10 << 2) | 1);
}

static int
w_if_setanim(int mask, int id, struct Bytes* out)
{
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->if_setanim(&buf, COM_UID, id);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_if_setanim(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgIfSetAnim*) = BY_MASK(packet_if_setanim, out);
    MsgIfSetAnim m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.anim;
    return ok && m.combined_id == COM_UID;
}

static int
r_loc_add(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgLocAddChangeV2*) =
        BY_MASK(packet_loc_add_change_v2, out);
    Rsprot_MsgLocAddChangeV2_opsElem ops[256];
    MsgLocAddChangeV2 m;
    int ok;

    memset(&m, 0, sizeof(m));
    m.ops = ops;
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok && m.loc_properties_packed == ((10 << 2) | 1);
}

static int
r_obj_add(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgObjAdd*) = BY_MASK(packet_obj_add, out);
    MsgObjAdd m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok && m.quantity == 7;
}

static int
r_obj_del(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgObjDel*) = BY_MASK(packet_obj_del, out);
    MsgObjDel m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok;
}

static int
r_obj_count(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgObjCount*) = BY_MASK(packet_obj_count, out);
    MsgObjCount m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok && m.new_quantity == 7;
}

static int
r_obj_enabled_ops(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgObjEnabledOps*) =
        BY_MASK(packet_obj_enabled_ops, out);
    MsgObjEnabledOps m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok;
}

/* Slot 0 holds `id`, slot 1 is empty, slot 2 holds 995. */
static int
w_inv_full(int mask, int id, struct Bytes* out)
{
    int ids[3] = { id, -1, 995 };
    int counts[3] = { 300, 0, 1 };
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->inv_full(&buf, -1, 93, ids, counts, 3);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_inv_full(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgUpdateInvFull*) =
        BY_MASK(packet_update_inv_full, out);
    static MsgUpdateInvFullSlot slots[MSG_UPDATE_INV_FULL_MAX_SLOTS];
    MsgUpdateInvFull m;
    int ok;

    memset(&m, 0, sizeof(m));
    m.slots = slots;
    READ_BACK(k[mask], in, m, ok);
    *id = slots[0].id;
    return ok && m.capacity == 3 && slots[0].count == 300 && slots[1].id == -1 &&
           slots[2].id == 995;
}

static int
w_inv_partial(int mask, int id, struct Bytes* out)
{
    int slot_ids[2] = { 4, 9 };
    int ids[2] = { id, -1 };
    int counts[2] = { 2, 0 };
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->inv_partial(&buf, -1, 93, slot_ids, ids, counts, 2);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_inv_partial(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgUpdateInvPartial*) =
        BY_MASK(packet_update_inv_partial, out);
    static MsgUpdateInvPartialSlot slots[MSG_UPDATE_INV_PARTIAL_MAX_SLOTS];
    MsgUpdateInvPartial m;
    int ok;

    memset(&m, 0, sizeof(m));
    m.slots = slots;
    READ_BACK(k[mask], in, m, ok);
    *id = slots[0].id;
    return ok && m.count == 2 && slots[0].slot == 4 && slots[1].slot == 9 && slots[1].id == -1;
}


static int
w_if_setobject(int mask, int id, struct Bytes* out)
{
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->if_setobject(&buf, COM_UID, id, 12);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_if_setobject(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgIfSetObject*) =
        BY_MASK(packet_if_setobject, out);
    MsgIfSetObject m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.obj;
    return ok && m.combined_id == COM_UID && m.count == 12;
}

static int
w_if_setnpchead(int mask, int id, struct Bytes* out)
{
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->if_setnpchead(&buf, COM_UID, id);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_if_setnpchead(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgIfSetNpcHead*) =
        BY_MASK(packet_if_setnpchead, out);
    MsgIfSetNpcHead m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.npc;
    return ok && m.combined_id == COM_UID;
}

/* NPC_INFO TRANSFORMATION: the revision's writer, read at the width the
 * revision's stream declares (spec/streams/npc_info.ini). */
static int
w_transformation(int mask, int id, struct Bytes* out)
{
    const NpcInfoV6Write* k = npc_info_v6_write(rev_for(mask));
    struct RsprotBuf buf;

    assert(k);
    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    k->transformation.value(&buf, id);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_transformation(int mask, const struct Bytes* in, int* id)
{
    RsprotBuf c;

    rsprot_buf_wrap_read(&c, (void*)in->data, (size_t)in->size);
    *id = (mask & WIDE_NPC) ? (int)rsprot_g4_1234(&c) : (int)rsprot_g2_21(&c);
    return !c.err && (int)c.rpos == in->size;
}

/* NPC_INFO's and PLAYER_INFO's SEQUENCE id: the stream layouts' writers (the
 * readers are the same constants, checked by width here). */
static int
w_npc_sequence(int mask, int id, struct Bytes* out)
{
    const NpcInfoV6Write* k = npc_info_v6_write(rev_for(mask));
    struct RsprotBuf buf;

    assert(k);
    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    k->sequence.id(&buf, id);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_npc_sequence(int mask, const struct Bytes* in, int* id)
{
    RsprotBuf c;

    rsprot_buf_wrap_read(&c, (void*)in->data, (size_t)in->size);
    *id = (mask & WIDE_SEQ) ? (int)rsprot_g4_1234(&c) : (int)rsprot_g2_21_add128(&c);
    return !c.err && (int)c.rpos == in->size;
}

static int
w_player_sequence(int mask, int id, struct Bytes* out)
{
    const PlayerInfoV6Write* k = player_info_v6_write(rev_for(mask));
    struct RsprotBuf buf;

    assert(k);
    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    k->sequence.id(&buf, id);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_player_sequence(int mask, const struct Bytes* in, int* id)
{
    RsprotBuf c;

    rsprot_buf_wrap_read(&c, (void*)in->data, (size_t)in->size);
    *id = (mask & WIDE_SEQ) ? (int)rsprot_g4_1234(&c) : (int)rsprot_g2_12(&c);
    return !c.err && (int)c.rpos == in->size;
}

/* ------------------------------------------------------------------ */
/* Inbound: the client's codec writes, the server's wire translates     */
/* ------------------------------------------------------------------ */

/* The canonical body the wire hands the world for `in`, or 0. */
static int
translate(
    int mask,
    int wire_opcode,
    const struct Bytes* in,
    struct Bytes* body,
    int* name)
{
    const struct ToriRSServerWire* wire = wire_for(mask);

    *name = wire->translate_in(wire_opcode, wire->packetout_name(wire_opcode), in->data, in->size,
                               body->data, (int)sizeof(body->data), &body->size);
    return *name != PKTOUT_NAME_NONE;
}

static int
w_opobj1(int mask, int id, struct Bytes* out)
{
    static void (*const k[MASKS])(RsprotExec*, MsgOpObj1V2*) = BY_MASK(packet_opobj1_v2, in);
    MsgOpObj1V2 m;

    memset(&m, 0, sizeof(m));
    m.x = 3222;
    m.z = 3218;
    m.id = id;
    WRITE_WITH(k[mask], m, out);
    return 1;
}

static int
r_opobj1(int mask, const struct Bytes* in, int* id)
{
    struct Bytes body;
    RsprotBuf c;
    int name;
    int x, z;

    if( !translate(mask, RSPROT_OSRS243_CLIENT_OPOBJ1_V2, in, &body, &name) )
        return 0;
    rsprot_buf_wrap_read(&c, body.data, (size_t)body.size);
    x = rsprot_g2_12(&c);
    z = rsprot_g2_12(&c);
    *id = (int)rsprot_g4_1234(&c);
    return name == PKTOUT_NAME_OPOBJ1 && x == 3222 && z == 3218 && !c.err &&
           (int)c.rpos == body.size;
}

static int
w_oploc6(int mask, int id, struct Bytes* out)
{
    static void (*const k[MASKS])(RsprotExec*, MsgOpLoc6*) = BY_MASK(packet_oploc6, in);
    MsgOpLoc6 m = { .id = id };

    WRITE_WITH(k[mask], m, out);
    return 1;
}

static int
w_opnpc6(int mask, int id, struct Bytes* out)
{
    static void (*const k[MASKS])(RsprotExec*, MsgOpNpc6*) = BY_MASK(packet_opnpc6, in);
    MsgOpNpc6 m = { .id = id };

    WRITE_WITH(k[mask], m, out);
    return 1;
}

/* OPLOC6 / OPNPC6 (examine): `p4 id`. */
static int
r_examine(int mask, int wire_opcode, int want, const struct Bytes* in, int* id)
{
    struct Bytes body;
    RsprotBuf c;
    int name;

    if( !translate(mask, wire_opcode, in, &body, &name) )
        return 0;
    rsprot_buf_wrap_read(&c, body.data, (size_t)body.size);
    *id = (int)rsprot_g4_1234(&c);
    return name == want && !c.err && (int)c.rpos == body.size;
}

static int
r_oploc6(int mask, const struct Bytes* in, int* id)
{
    return r_examine(mask, RSPROT_OSRS243_CLIENT_OPLOC6, PKTOUT_NAME_OPLOC6, in, id);
}

static int
r_opnpc6(int mask, const struct Bytes* in, int* id)
{
    return r_examine(mask, RSPROT_OSRS243_CLIENT_OPNPC6, PKTOUT_NAME_OPNPC6, in, id);
}

static int
w_if_buttonx(int mask, int id, struct Bytes* out)
{
    static void (*const k[MASKS])(RsprotExec*, MsgIfButtonX*) = BY_MASK(packet_if_buttonx, in);
    MsgIfButtonX m;

    memset(&m, 0, sizeof(m));
    m.combined_id = COM_UID;
    m.sub = 5;
    m.obj = id;
    m.op = 2;
    WRITE_WITH(k[mask], m, out);
    return 1;
}

static int
r_if_buttonx(int mask, const struct Bytes* in, int* id)
{
    struct Bytes body;
    struct WireIfButton button;
    int name;

    if( !translate(mask, RSPROT_OSRS243_CLIENT_IF_BUTTONX, in, &body, &name) )
        return 0;
    if( name != PKTOUT_NAME_IF_BUTTONX || !wire_if_button_read_body(body.data, body.size, 0, &button) )
        return 0;
    *id = button.object_id;
    return button.component_id == COM_UID && button.sub == 5 && button.op == 2;
}

static int
w_resume_objdialog(int mask, int id, struct Bytes* out)
{
    static void (*const k[MASKS])(RsprotExec*, MsgResumePObjDialog*) =
        BY_MASK(packet_resume_p_objdialog, in);
    MsgResumePObjDialog m = { .obj = id };

    WRITE_WITH(k[mask], m, out);
    return 1;
}

static int
r_resume_objdialog(int mask, const struct Bytes* in, int* id)
{
    struct Bytes body;
    int32_t obj;
    int name;

    if( !translate(mask, RSPROT_OSRS243_CLIENT_RESUME_P_OBJDIALOG, in, &body, &name) )
        return 0;
    if( name != PKTOUT_NAME_RESUME_P_OBJDIALOG ||
        !wire_resume_object_read_body(body.data, body.size, &obj) )
        return 0;
    *id = obj;
    return 1;
}

/* A drag between two cells, both carrying `id`: the canonical INV_BUTTOND
 * (wire_in_inv_buttond) keeps both objs whole. */
static int
w_if_buttond(int mask, int id, struct Bytes* out)
{
    static void (*const k[MASKS])(RsprotExec*, MsgIfButtonD*) = BY_MASK(packet_if_buttond, in);
    MsgIfButtonD m;

    memset(&m, 0, sizeof(m));
    m.selected_combined_id = COM_UID;
    m.selected_sub = 2;
    m.selected_obj = id;
    m.target_combined_id = COM_UID;
    m.target_sub = 7;
    m.target_obj = id;
    WRITE_WITH(k[mask], m, out);
    return 1;
}

static int
r_if_buttond(int mask, const struct Bytes* in, int* id)
{
    struct Bytes body;
    RsprotBuf c;
    int name;
    int src_obj;
    int dst_obj;

    if( !translate(mask, RSPROT_OSRS243_CLIENT_IF_BUTTOND, in, &body, &name) )
        return 0;
    rsprot_buf_wrap_read(&c, body.data, (size_t)body.size);
    (void)rsprot_g4_4321(&c);
    src_obj = (int)rsprot_g4_1234(&c);
    (void)rsprot_g2_21_add128(&c);
    (void)rsprot_g4_1234(&c);
    dst_obj = (int)rsprot_g4_1234(&c);
    (void)rsprot_g2_12_add128(&c);
    *id = src_obj;
    return name == PKTOUT_NAME_INV_BUTTOND && src_obj == dst_obj && !c.err &&
           (int)c.rpos == body.size;
}

/* VARP_SMALL / VARP_LARGE / VARP_LONG: the varp id is the id field; the
 * value rides along and must come back too. */
static int
w_varp_small(int mask, int id, struct Bytes* out)
{
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->varp_small(&buf, id, 77);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_varp_small(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgVarpSmall*) = BY_MASK(packet_varp_small, out);
    MsgVarpSmall m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok && m.value == 77;
}

static int
w_varp_large(int mask, int id, struct Bytes* out)
{
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->varp_large(&buf, id, 0x12345678);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_varp_large(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgVarpLarge*) = BY_MASK(packet_varp_large, out);
    MsgVarpLarge m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok && m.value == 0x12345678;
}

static int
w_varp_long(int mask, int id, struct Bytes* out)
{
    struct RsprotBuf buf;

    rsprot_buf_wrap(&buf, out->data, sizeof(out->data));
    wire_for(mask)->payload->varp_long(&buf, id, ((int64_t)0x01020304 << 32) | 0x05060708);
    out->size = (int)buf.wpos;
    return 1;
}

static int
r_varp_long(int mask, const struct Bytes* in, int* id)
{
    static void (*const k[MASKS])(RsprotExec*, MsgVarpLong*) = BY_MASK(packet_varp_long, out);
    MsgVarpLong m;
    int ok;

    memset(&m, 0, sizeof(m));
    READ_BACK(k[mask], in, m, ok);
    *id = m.id;
    return ok && m.high == 0x01020304 && m.low == 0x05060708;
}

/* ------------------------------------------------------------------ */

struct Case
{
    const char* name;
    unsigned bit;
    int (*write)(int mask, int id, struct Bytes* out);
    int (*read)(int mask, const struct Bytes* in, int* id);
    /* Id fields the packet carries: what wide adds, two bytes each. */
    int id_fields;
    /* A narrow layout aborts on an id that does not fit (RSPROT_ID). 0 for the
     * one stream constant, whose narrow writer is a bare primitive. */
    int refuses;
};

static const struct Case k_cases[] = {
    { "LOC_ADD_CHANGE", WIDE_LOC, w_loc_add, r_loc_add, 1, 1 },
    { "OBJ_ADD", WIDE_OBJ, w_obj_add, r_obj_add, 1, 1 },
    { "OBJ_DEL", WIDE_OBJ, w_obj_del, r_obj_del, 1, 1 },
    { "OBJ_COUNT", WIDE_OBJ, w_obj_count, r_obj_count, 1, 1 },
    { "OBJ_ENABLED_OPS", WIDE_OBJ, w_obj_reveal, r_obj_enabled_ops, 1, 1 },
    /* Three slots, each an id field (the empty one too: id + 1 = 0). */
    { "UPDATE_INV_FULL", WIDE_OBJ, w_inv_full, r_inv_full, 3, 1 },
    { "UPDATE_INV_PARTIAL", WIDE_OBJ, w_inv_partial, r_inv_partial, 2, 1 },
    { "IF_SETOBJECT", WIDE_OBJ, w_if_setobject, r_if_setobject, 1, 1 },
    { "IF_SETANIM", WIDE_SEQ, w_if_setanim, r_if_setanim, 1, 1 },
    { "LOC_ANIM", WIDE_SEQ, w_loc_anim, r_loc_anim, 1, 1 },
    { "IF_SETNPCHEAD", WIDE_NPC, w_if_setnpchead, r_if_setnpchead, 1, 1 },
    { "NPC_INFO TRANSFORMATION", WIDE_NPC, w_transformation, r_transformation, 1, 0 },
    { "NPC_INFO SEQUENCE", WIDE_SEQ, w_npc_sequence, r_npc_sequence, 1, 0 },
    { "PLAYER_INFO SEQUENCE", WIDE_SEQ, w_player_sequence, r_player_sequence, 1, 0 },
    { "OPOBJ1 (in)", WIDE_OBJ, w_opobj1, r_opobj1, 1, 1 },
    { "OPLOC6 (in)", WIDE_LOC, w_oploc6, r_oploc6, 1, 1 },
    { "OPNPC6 (in)", WIDE_NPC, w_opnpc6, r_opnpc6, 1, 1 },
    { "IF_BUTTONX (in)", WIDE_OBJ, w_if_buttonx, r_if_buttonx, 1, 1 },
    { "IF_BUTTOND (in)", WIDE_OBJ, w_if_buttond, r_if_buttond, 2, 1 },
    { "RESUME_P_OBJDIALOG (in)", WIDE_OBJ, w_resume_objdialog, r_resume_objdialog, 1, 1 },
    { "VARP_SMALL", WIDE_VARP, w_varp_small, r_varp_small, 1, 1 },
    { "VARP_LARGE", WIDE_VARP, w_varp_large, r_varp_large, 1, 1 },
    { "VARP_LONG", WIDE_VARP, w_varp_long, r_varp_long, 1, 1 },
};

#define CASE_COUNT ((int)(sizeof(k_cases) / sizeof(k_cases[0])))

/* 1 when writing `id` with case `c` at `mask` aborts (the refusal of a narrow
 * layout), in a child so the test goes on. */
static int
write_aborts(const struct Case* c, int mask, int id)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        struct Bytes b;

        /* The refusal's message is the expected outcome, not noise. */
        if( !freopen("/dev/null", "w", stderr) )
            _exit(3);
        c->write(mask, id, &b);
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

int
main(void)
{
    struct Bytes base[CASE_COUNT];
    char what[160];

    /* osrs243 itself: the reference bytes every narrow row must equal. */
    for( int i = 0; i < CASE_COUNT; i++ )
    {
        int got = -2;

        memset(&base[i], 0, sizeof(base[i]));
        snprintf(what, sizeof(what), "osrs243: %s carries 15056", k_cases[i].name);
        check(k_cases[i].write(0, 15056, &base[i]) && k_cases[i].read(0, &base[i], &got) &&
                  got == 15056,
              what);
    }

    /* osrs243 refuses an id its layout cannot hold, and keeps 65535 and the
     * -1 "none". */
    for( int i = 0; i < CASE_COUNT; i++ )
    {
        if( !k_cases[i].refuses )
            continue;
        snprintf(what, sizeof(what), "osrs243: %s refuses id 70001 (aborts)", k_cases[i].name);
        check(write_aborts(&k_cases[i], 0, 70001), what);
        snprintf(what, sizeof(what), "osrs243: %s writes id 65534", k_cases[i].name);
        check(!write_aborts(&k_cases[i], 0, 65534), what);
    }

    for( int set = 0; set < SET_COUNT; set++ )
    {
        int const mask = k_sets[set];

        for( int i = 0; i < CASE_COUNT; i++ )
        {
            const struct Case* c = &k_cases[i];
            struct Bytes b;
            int got = -2;

            snprintf(what, sizeof(what), "osrs243_%d: %s carries 15056", mask, c->name);
            check(c->write(mask, 15056, &b) && c->read(mask, &b, &got) && got == 15056, what);
            if( (mask & c->bit) == 0 )
            {
                snprintf(what, sizeof(what), "osrs243_%d: %s is osrs243's, byte for byte", mask,
                         c->name);
                check(b.size == base[i].size &&
                          memcmp(b.data, base[i].data, (size_t)b.size) == 0,
                      what);
                if( c->refuses )
                {
                    snprintf(what, sizeof(what), "osrs243_%d: %s refuses id 70001 (aborts)",
                             mask, c->name);
                    check(write_aborts(c, mask, 70001), what);
                }
                continue;
            }
            snprintf(what, sizeof(what), "osrs243_%d: %s is %d byte(s) longer", mask, c->name,
                     2 * c->id_fields);
            check(b.size == base[i].size + 2 * c->id_fields, what);
            snprintf(what, sizeof(what), "osrs243_%d: %s carries 70001", mask, c->name);
            got = -2;
            check(c->write(mask, 70001, &b) && c->read(mask, &b, &got) && got == 70001, what);
            snprintf(what, sizeof(what), "osrs243_%d: %s carries 0x00FFFFFE", mask, c->name);
            got = -2;
            check(c->write(mask, 0x00FFFFFE, &b) && c->read(mask, &b, &got) && got == 0x00FFFFFE,
                  what);
        }
    }

    /* "No item" is -1 in the canonical body at every revision, whatever
     * sentinel the revision's own layout carries; and a wide revision's obj
     * 65535 is an obj, not "no item". */
    for( int set = -1; set < SET_COUNT; set++ )
    {
        int const mask = set < 0 ? 0 : k_sets[set];
        struct Bytes b;
        int got = 0;

        snprintf(what, sizeof(what), "osrs243%s%.0d: IF_BUTTONX's no item (-1) reads as -1",
                 mask ? "." : "", mask);
        check(w_if_buttonx(mask, -1, &b) && r_if_buttonx(mask, &b, &got) && got == -1, what);
        snprintf(what, sizeof(what), "osrs243%s%.0d: IF_BUTTOND's no item (-1) reads as -1",
                 mask ? "." : "", mask);
        got = 0;
        check(w_if_buttond(mask, -1, &b) && r_if_buttond(mask, &b, &got) && got == -1, what);
        if( mask & WIDE_OBJ )
        {
            snprintf(what, sizeof(what), "osrs243_%d: obj 65535 is an obj, not no item", mask);
            got = 0;
            check(w_if_buttonx(mask, 65535, &b) && r_if_buttonx(mask, &b, &got) && got == 65535,
                  what);
        }
    }

    /* OBJ_CUSTOMISE (not sent by this server; the client's codec both ways):
     * the set's obj id is four bytes, osrs243's refuses one past 65,535, and
     * the model stays two bytes in both (model ids past 65,535 have no layout
     * here, docs/PACK_REVCONFIG.md). */
    {
        MsgObjCustomise m;
        struct Bytes b;
        int ok;

        memset(&m, 0, sizeof(m));
        m.id = 70001;
        m.model = 1234;
        m.quantity = 5;
        WRITE_WITH(packet_obj_customise_osrs243_loc_npc_obj_seq_varp_varbit_out, m, &b);
        memset(&m, 0, sizeof(m));
        READ_BACK(packet_obj_customise_osrs243_loc_npc_obj_seq_varp_varbit_out, &b, m, ok);
        check(ok && m.id == 70001 && m.model == 1234,
              "osrs243_loc_npc_obj_seq_varp_varbit: OBJ_CUSTOMISE carries obj 70001");
    }

    /* Only the sets a table file names have a wire: the partial ones are gone,
     * and the old numeric spelling names nothing. */
    for( int mask = 1; mask < MASKS; mask++ )
    {
        int named = 0;

        for( int set = 0; set < SET_COUNT; set++ )
            named |= k_sets[set] == mask;
        snprintf(what, sizeof(what), "set %d: %s", mask, named ? "has a wire" : "has no wire");
        check((ToriRSServer_WireForWideIds(ToriRSServer_WireByName("osrs243"), (uint32_t)mask) !=
               NULL) == named,
              what);
    }
    check(ToriRSServer_WireByName("osrs243_7") == NULL, "osrs243_7 names no wire");

    /* rscache's derived tables a client can take are exactly the derived
     * wires, by name: one list of sets, wherever it is kept. */
    for( int i = 0; i < RSCACHE_REV_OSRS243_DERIVED_COUNT; i++ )
    {
        const struct RSCache_Rev* rev = &RSCACHE_REV_OSRS243_DERIVED[i];
        const struct ToriRSServerWire* wire = ToriRSServer_WireByName(rev->name);

        snprintf(what, sizeof(what), "%s: %s", rev->name,
                 RSCACHE_REV_OSRS243_DERIVED_CLIENT[i] ? "a client set has a wire of its name"
                                                       : "a server-only set has no wire");
        check((wire != NULL) == (RSCACHE_REV_OSRS243_DERIVED_CLIENT[i] != 0), what);
        if( wire )
        {
            snprintf(what, sizeof(what), "%s: the wire's set is the table's", rev->name);
            check(wire->wide_ids == RSCACHE_REV_OSRS243_DERIVED_MASK[i], what);
        }
    }
    for( int i = 0; i < ToriRSServer_WireCount(); i++ )
    {
        const struct ToriRSServerWire* wire = ToriRSServer_WireAt(i);

        if( !wire->wide_ids )
            continue;
        snprintf(what, sizeof(what), "wire %s: a client revision of its set in rscache", wire->name);
        check(RSCache_RevDerivedClient(&RSCACHE_REV_OSRS243, wire->wide_ids) ==
                  RSCache_RevByName(wire->name),
              what);
    }

    printf("wide_ids_wire: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
