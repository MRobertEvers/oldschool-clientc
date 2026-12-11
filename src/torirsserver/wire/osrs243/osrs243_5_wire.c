/*
 * osrs243.5: osrs243 with wide loc obj ids (docs/PACK_REVCONFIG.md, "Wide ids
 * on the client"; 3rd/rsprot/spec/tables/osrs243_5.ini). The osrs243 wire with
 * RSProt's derived revision: its prot table (a fixed-size prot whose layout
 * widens is longer) and the layouts the packet specs state for it. Names and
 * opcodes are osrs243's.
 */
#define WIRE_REV 243
#define WIRE_RSPROT_REV RSPROT_REV_ID(RSPROT_FAMILY_OSRS, 243, 5)
#define WIRE_WIDE_IDS 5u
#define WIRE_NAME "osrs243_5"
#define WIRE_ENTRY ToriRSServer_Wire243_5
#define WIRE_APPEARANCE APPEARANCE_ENC_V6_WIDE_OBJ
#include "torirsserver/wire/osrs243/osrs243_prots.h"
#include "3rd/rsprot/gen/osrs243_5_prot.h"

static const struct WireProtTable g_osrs243_5_prots = {
    rsprot_osrs243_5_server, RSPROT_OSRS243_5_SERVER_COUNT,
    rsprot_osrs243_5_client, RSPROT_OSRS243_5_CLIENT_COUNT,
    g_osrs243_server_names, (int)(sizeof(g_osrs243_server_names) / sizeof(g_osrs243_server_names[0])),
    g_osrs243_client_names, (int)(sizeof(g_osrs243_client_names) / sizeof(g_osrs243_client_names[0])),
    NULL, 0,
};
#define WIRE_PROTS g_osrs243_5_prots
#include "torirsserver/wire/osrs/osrs_wire.u.h"
