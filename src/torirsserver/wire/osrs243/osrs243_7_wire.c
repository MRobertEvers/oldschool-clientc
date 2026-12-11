/*
 * osrs243.7: osrs243 with wide loc npc obj ids (docs/PACK_REVCONFIG.md, "Wide ids
 * on the client"; 3rd/rsprot/spec/tables/osrs243_7.ini). The osrs243 wire with
 * RSProt's derived revision: its prot table (a fixed-size prot whose layout
 * widens is longer) and the layouts the packet specs state for it. Names and
 * opcodes are osrs243's.
 */
#define WIRE_REV 243
#define WIRE_RSPROT_REV RSPROT_REV_ID(RSPROT_FAMILY_OSRS, 243, 7)
#define WIRE_WIDE_IDS 7u
#define WIRE_NAME "osrs243_7"
#define WIRE_ENTRY ToriRSServer_Wire243_7
#define WIRE_APPEARANCE APPEARANCE_ENC_V6_WIDE_NPC_OBJ
/* NPC_INFO's TRANSFORMATION is four bytes: any client npc id. */
#define WIRE_NPC_TYPE_MAX 0x00FFFFFE
#include "torirsserver/wire/osrs243/osrs243_prots.h"
#include "3rd/rsprot/gen/osrs243_7_prot.h"

static const struct WireProtTable g_osrs243_7_prots = {
    rsprot_osrs243_7_server, RSPROT_OSRS243_7_SERVER_COUNT,
    rsprot_osrs243_7_client, RSPROT_OSRS243_7_CLIENT_COUNT,
    g_osrs243_server_names, (int)(sizeof(g_osrs243_server_names) / sizeof(g_osrs243_server_names[0])),
    g_osrs243_client_names, (int)(sizeof(g_osrs243_client_names) / sizeof(g_osrs243_client_names[0])),
    NULL, 0,
};
#define WIRE_PROTS g_osrs243_7_prots
#include "torirsserver/wire/osrs/osrs_wire.u.h"
