/*
 * The revision-241 wire: wire/osrs/osrs_wire.u.h at 241. Every byte it writes
 * and reads is RSProt's for the revision (that file says how); this file says
 * only which revision it is.
 */
#define WIRE_REV 241
#define WIRE_NAME "osrs241"
#define WIRE_ENTRY ToriRSServer_Wire241
#include "torirsserver/wire/osrs241/osrs241_prots.h"
#define WIRE_PROTS g_osrs241_prots
#include "torirsserver/wire/osrs/osrs_wire.u.h"
