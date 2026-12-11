#ifndef RSCACHE_FORMS_NPC_NPC_FORMS_H
#define RSCACHE_FORMS_NPC_NPC_FORMS_H

/*
 * The npc area's canonical forms: opcode-stream tables for the driver in
 * src/forms/parts/opstream.h. One per byte layout; see each file's header for
 * what it adds to its predecessor.
 *
 *   form          record                        era flags it replaces
 *   npc_jag_v1    struct RSCache_Dat1ConfigNpc  (dat1 npc.dat, no flags)
 *   npc_osrs_v1   struct RSCache_Dat2ConfigNpc  0               (before 210)
 *   npc_osrs_v2   struct RSCache_Dat2ConfigNpc  REV210_HEAD_ICONS
 *   npc_osrs_v3   struct RSCache_Dat2ConfigNpc  + REV231_FOOTPRINT
 *   npc_osrs_v4   struct RSCache_Dat2ConfigNpc  + REV233_OP111
 *   npc_osrs_v5   struct RSCache_Dat2ConfigNpc  + REV234_FLAGS
 *   npc_osrs_v6   struct RSCache_Dat2ConfigNpc  + REV235_OVERLAP
 *   npc_osrs_v7   struct RSCache_Dat2ConfigNpc  + REV236_FLAGS
 *   npc_osrs_v8   struct RSCache_Dat2ConfigNpc  + REV237_INT_MODEL_IDS|ENTITY_OPS
 *   npc_osrs_v9   struct RSCache_Dat2ConfigNpc  + REV241_RECOLOR_ALL
 *   npc_rs2_v1    struct RSCache_Dat2ConfigNpc  RS2             (RS2 dat2 < build 669, dat1/unset profiles)
 *   npc_rs2_v2    struct RSCache_Dat2ConfigNpc  RS2_BUILD669    (RS2 build 669+, rev 727)
 *
 * OWNED BY THE NPC AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat1_config_npc.h"
#include "../../datatypes/dat2_config_npc.h"

extern const struct RSCache_OpForm npc_jag_v1;
extern const struct RSCache_OpForm npc_osrs_v1;
extern const struct RSCache_OpForm npc_osrs_v2;
extern const struct RSCache_OpForm npc_osrs_v3;
extern const struct RSCache_OpForm npc_osrs_v4;
extern const struct RSCache_OpForm npc_osrs_v5;
extern const struct RSCache_OpForm npc_osrs_v6;
extern const struct RSCache_OpForm npc_osrs_v7;
extern const struct RSCache_OpForm npc_osrs_v8;
extern const struct RSCache_OpForm npc_osrs_v9;
extern const struct RSCache_OpForm npc_osrs_wide_v3;
extern const struct RSCache_OpForm npc_osrs_wide_param_v3;
extern const struct RSCache_OpForm npc_osrs_param_v1;
extern const struct RSCache_OpForm npc_rs2_v1;
extern const struct RSCache_OpForm npc_rs2_v2;

#endif
