#include "net/rev/packets/pkt_player_appearance.h"
#include "torirsserver/torirs_server.h"
#include "torirsserver/torirs_server_wire.h"

#include "net/rev/pktnames.h"
#include "torirsserver/wire/osrs230/packetin.h"
#include "torirsserver/wire/osrs230/packetout.h"

#include "rsprot_buf.h"
#include "torirsserver/wire/core/wire_if_inbound.h"
#include "torirsserver/wire/core/wire_in.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

/*
 * Revision 230: the hybrid table this repo's own client speaks. Its payloads
 * are whatever torirs_server_encode.c has always written (`payload` NULL); only
 * the opcode numbering is this file's. See torirs_server_wire.h.
 */

/*
 * Both revisions resolve through the SAME tables the client reads
 * (`src/net/rev/<rev>/packetin.h`). That is the whole reason the numbers cannot
 * drift: there is one statement of "IF_OPENTOP is 96 at revision 239" and both
 * ends include it. The old file-local enum in torirs_server_encode.c was a second
 * copy, and a second copy of a number is a number that will disagree.
 */

static int
osrs230_opcode(int pkt_name)
{
    return packetin_wire_osrs230(pkt_name);
}

static int
osrs230_size(int wire_opcode)
{
    return packetin_size_osrs230(wire_opcode);
}

/*
 * Revision 230 addresses a zone sub-packet by its top-level opcode -- the
 * client resolves it in the same table -- so this is the same lookup.
 */
static int
osrs230_out_size(int wire_opcode)
{
    return osrs230_packetout_size(wire_opcode);
}

static int
osrs230_out_name(int wire_opcode)
{
    return osrs230_packetout_name(wire_opcode);
}

static int
osrs230_zone_sub(int pkt_name)
{
    return packetin_wire_osrs230(pkt_name);
}

/*
 * Client -> server. This revision's client writes the bodies the world
 * handlers read before their content ids became four bytes: an id in two. That
 * layout is this revision's form, and this is its translate into the canonical
 * bodies (wire/core/wire_in.h); every other body is already canonical and
 * passes as it came. A body shorter than its layout is dropped, as a socket's
 * bytes are.
 */
/* An obj in this revision's two bytes: 0xffff is its "no item", the
 * canonical -1 (WIRE_IF_OBJ_NONE). */
static int
obj16(struct RsprotBuf* r)
{
    int obj = rsprot_g2_12(r);

    return obj == WIRE_IF_OBJ_NONE_U16 ? WIRE_IF_OBJ_NONE : obj;
}

static int
osrs230_inbound_translate(
    int wire_opcode,
    int name,
    uint8_t const* in,
    int in_len,
    uint8_t* out,
    int out_cap,
    int* out_len)
{
    struct RsprotBuf r;
    struct RsprotBuf w;
    int need;

    (void)wire_opcode;
    assert(in || in_len == 0);
    assert(out);
    assert(out_len);
    *out_len = 0;
    rsprot_buf_wrap_read(&r, (void*)in, (size_t)in_len);
    rsprot_buf_wrap(&w, out, (size_t)out_cap);

    if( name >= PKTOUT_NAME_OPLOC1 && name <= PKTOUT_NAME_OPLOC5 )
        need = 6;
    else if( name >= PKTOUT_NAME_OPOBJ1 && name <= PKTOUT_NAME_OPOBJ5 )
        need = 6;
    else if( (name >= PKTOUT_NAME_OPHELD1 && name <= PKTOUT_NAME_OPHELD5) ||
             (name >= PKTOUT_NAME_INV_BUTTON1 && name <= PKTOUT_NAME_INV_BUTTON5) )
        need = 8;
    else if( name == PKTOUT_NAME_OPHELDU )
        need = 16;
    else if( name == PKTOUT_NAME_OPHELDT )
        need = 12;
    else if( name == PKTOUT_NAME_OPLOCU || name == PKTOUT_NAME_OPOBJU )
        need = 12;
    else if( name == PKTOUT_NAME_OPLOCT || name == PKTOUT_NAME_OPOBJT )
        need = 10;
    else if( name == PKTOUT_NAME_OPNPCU )
        need = 8;
    else if( name == PKTOUT_NAME_INV_BUTTOND )
        need = 16;
    else
    {
        /* Already canonical. */
        if( in_len > out_cap )
            return PKTOUT_NAME_NONE;
        if( in_len > 0 )
            memcpy(out, in, (size_t)in_len);
        *out_len = in_len;
        return name;
    }
    if( in_len < need )
        return PKTOUT_NAME_NONE;

    if( (name >= PKTOUT_NAME_OPLOC1 && name <= PKTOUT_NAME_OPLOC5) ||
        (name >= PKTOUT_NAME_OPOBJ1 && name <= PKTOUT_NAME_OPOBJ5) ||
        name == PKTOUT_NAME_OPLOCU || name == PKTOUT_NAME_OPOBJU || name == PKTOUT_NAME_OPLOCT ||
        name == PKTOUT_NAME_OPOBJT )
    {
        int x = rsprot_g2_12(&r);
        int z = rsprot_g2_12(&r);
        int id = rsprot_g2_12(&r);

        wire_in_tile(&w, x, z, id);
        if( name == PKTOUT_NAME_OPLOCU || name == PKTOUT_NAME_OPOBJU )
        {
            int use_obj = obj16(&r);
            int use_slot = rsprot_g2_12(&r);
            int use_com = rsprot_g2_12(&r);

            wire_in_useon(&w, use_obj, use_slot, use_com);
        }
        else if( name == PKTOUT_NAME_OPLOCT || name == PKTOUT_NAME_OPOBJT )
            rsprot_p4_1234(&w, rsprot_g4_1234(&r));
    }
    else if( name == PKTOUT_NAME_OPNPCU )
    {
        int index = rsprot_g2_12(&r);
        int use_obj = obj16(&r);
        int use_slot = rsprot_g2_12(&r);
        int use_com = rsprot_g2_12(&r);

        wire_in_index(&w, index);
        wire_in_useon(&w, use_obj, use_slot, use_com);
    }
    else if( name == PKTOUT_NAME_INV_BUTTOND )
    {
        int src_com = (int)rsprot_g4_4321(&r);
        int src_obj = rsprot_g2_21(&r);
        int src_slot = rsprot_g2_21_add128(&r);
        int dst_com = (int)rsprot_g4_1234(&r);
        int dst_obj = rsprot_g2_12_add128(&r);
        int dst_slot = rsprot_g2_12_add128(&r);

        wire_in_inv_buttond(&w, src_com, src_obj == WIRE_IF_OBJ_NONE_U16 ? WIRE_IF_OBJ_NONE : src_obj,
                            src_slot, dst_com,
                            dst_obj == WIRE_IF_OBJ_NONE_U16 ? WIRE_IF_OBJ_NONE : dst_obj, dst_slot);
    }
    else
    {
        /* OPHELD<n> / INV_BUTTON<n> / OPHELDU / OPHELDT: `obj, slot, com`. */
        int obj = obj16(&r);
        int slot = rsprot_g2_12(&r);
        int com = (int)rsprot_g4_1234(&r);

        wire_in_held(&w, obj, slot, com);
        if( name == PKTOUT_NAME_OPHELDU )
        {
            int use_obj = obj16(&r);
            int use_slot = rsprot_g2_12(&r);
            int use_com = (int)rsprot_g4_1234(&r);

            wire_in_held(&w, use_obj, use_slot, use_com);
        }
        else if( name == PKTOUT_NAME_OPHELDT )
            rsprot_p4_1234(&w, rsprot_g4_1234(&r));
    }
    return wire_in_done(&w, name, out_len);
}

static const struct ToriRSServerWire k_wire_osrs230 = {
    .name = "osrs230",
    .revision = 230,
    .opcode = osrs230_opcode,
    .payload_size = osrs230_size,
    .prot_name = NULL,
    .zone_sub_code = osrs230_zone_sub,
    .packetout_size = osrs230_out_size,
    .packetout_name = osrs230_out_name,
    .translate_in = osrs230_inbound_translate,
    .opcode_smart2 = 0, /* no opcode in this table reaches 0x80 */
    .appearance = APPEARANCE_ENC_CLASSIC,
    .npc_type_max = TORIRSSERVER_NPC_CONFIG_MAX,
    .local_pid = WIRE_PID_PACKET,
    .payload = NULL,    /* the lc254-shaped set torirs_server_encode.c writes */
};

const struct ToriRSServerWire*
ToriRSServer_Wire230(void)
{
    return &k_wire_osrs230;
}
