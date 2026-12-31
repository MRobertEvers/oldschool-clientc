/*
 * UPDATE_STOCKMARKET_SLOT, a Grand Exchange offer slot: the number it goes out
 * under is the number of the body that is written.
 *
 * Revisions 241 to 243 have two packets of this name: the old one, 20 bytes,
 * and V2, 34. The server wrote V2's body under the old one's number, so the
 * client took 20 bytes and read the other 14 as packets: a senseless offer, or
 * another interface in the window's place, and then the end of the connection
 * (2026-12-31). check_frame_length said so in the log and nothing stopped.
 *
 * Here every wire the server has: a revision that writes the packet writes as
 * many bytes as that revision's client frames under that number, and at 241,
 * 242 and 243 the number is V2's and the client's V2 codec reads the offer back.
 *
 *   make -C src test-wire-stockmarket-slot
 */
#include "../torirs_server_wire.h"
#include "3rd/rsprot/gen/osrs241_prot.h"
#include "3rd/rsprot/gen/osrs242_prot.h"
#include "3rd/rsprot/gen/osrs243_prot.h"
#include "net/rev/pktnames.h"
#include "packets/update_stockmarket_slot_v2.h"
#include "rsprot_buf.h"
#include "rsprot_exec.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define V2_BYTES 34

static int g_failures;

static void
check(
    int ok,
    const char* wire,
    const char* what)
{
    printf("wire_stockmarket_slot: %-40s %-46s %s\n", wire, what, ok ? "ok" : "FAILED");
    if( !ok )
        g_failures++;
}

static int
v2_number(const char* wire)
{
    assert(wire);
    if( strcmp(wire, "osrs241") == 0 )
        return RSPROT_OSRS241_SERVER_UPDATE_STOCKMARKET_SLOT_V2;
    if( strcmp(wire, "osrs242") == 0 )
        return RSPROT_OSRS242_SERVER_UPDATE_STOCKMARKET_SLOT_V2;
    if( strcmp(wire, "osrs243") == 0 )
        return RSPROT_OSRS243_SERVER_UPDATE_STOCKMARKET_SLOT_V2;
    return -1;
}

int
main(void)
{
    int written = 0;
    int numbered = 0;

    for( int i = 0; i < ToriRSServer_WireCount(); i++ )
    {
        const struct ToriRSServerWire* wire = ToriRSServer_WireAt(i);
        int const opcode = wire->opcode ? wire->opcode(PKT_NAME_UPDATE_STOCKMARKET_SLOT) : -1;
        uint8_t bytes[64];
        struct RsprotBuf buf;
        int v2;

        if( opcode < 0 || !wire->payload || !wire->payload->update_stockmarket_slot )
            continue;
        written++;
        rsprot_buf_wrap(&buf, bytes, sizeof(bytes));
        wire->payload->update_stockmarket_slot(
            &buf, 3, 2, 1511, 123456789012LL, 1000, 40, 4938271560480LL);
        assert(rsprot_buf_ok(&buf));
        check(
            wire->payload_size(opcode) == (int)buf.wpos,
            wire->name,
            "as many bytes as its client frames");

        v2 = v2_number(wire->name);
        if( v2 < 0 )
            continue;
        numbered++;
        check(opcode == v2, wire->name, "under V2's number");
        check((int)buf.wpos == V2_BYTES, wire->name, "34 bytes");
        {
            MsgUpdateStockmarketSlotV2 m;
            RsprotBuf in;
            RsprotExec x;

            memset(&m, 0, sizeof(m));
            rsprot_buf_wrap_read(&in, bytes, buf.wpos);
            rsprot_exec_decode(&x, &in);
            if( v2 == RSPROT_OSRS241_SERVER_UPDATE_STOCKMARKET_SLOT_V2 )
                packet_update_stockmarket_slot_v2_osrs241_out(&x, &m);
            else if( v2 == RSPROT_OSRS242_SERVER_UPDATE_STOCKMARKET_SLOT_V2 )
                packet_update_stockmarket_slot_v2_osrs242_out(&x, &m);
            else
                packet_update_stockmarket_slot_v2_osrs243_out(&x, &m);
            check(
                rsprot_exec_ok(&x) && in.rpos == buf.wpos && m.slot == 3 && m.status == 2 &&
                    m.obj == 1511 && m.price == 123456789012LL && m.count == 1000 &&
                    m.completed_count == 40 && m.completed_gold == 4938271560480LL,
                wire->name,
                "the client reads the offer back");
        }
    }
    check(written >= 3, "all", "at least 241, 242 and 243 write it");
    check(numbered == 3, "all", "241, 242 and 243 were looked at");
    printf("wire_stockmarket_slot: %d failed\n", g_failures);
    return g_failures ? 1 : 0;
}
