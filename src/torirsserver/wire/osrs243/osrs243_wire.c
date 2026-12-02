/*
 * The revision-243 wire: wire/osrs/osrs_wire.u.h at 243. Every byte it writes
 * and reads is RSProt's for the revision (that file says how); this file says
 * only which revision it is.
 */
#define WIRE_REV 243
#define WIRE_NAME "osrs243"
#define WIRE_ENTRY ToriRSServer_Wire243
#include "torirsserver/wire/osrs243/osrs243_prots.h"
#define WIRE_PROTS g_osrs243_prots
#include "torirsserver/wire/osrs/osrs_wire.u.h"
