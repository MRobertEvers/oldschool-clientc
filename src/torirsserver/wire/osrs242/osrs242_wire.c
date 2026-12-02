/*
 * The revision-242 wire: wire/osrs/osrs_wire.u.h at 242. Every byte it writes
 * and reads is RSProt's for the revision (that file says how); this file says
 * only which revision it is.
 */
#define WIRE_REV 242
#define WIRE_NAME "osrs242"
#define WIRE_ENTRY ToriRSServer_Wire242
#include "torirsserver/wire/osrs242/osrs242_prots.h"
#define WIRE_PROTS g_osrs242_prots
#include "torirsserver/wire/osrs/osrs_wire.u.h"
