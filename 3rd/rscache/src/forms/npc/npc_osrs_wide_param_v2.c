/*
 * npc_osrs_wide_param_v2: npc_osrs_wide_v2 with 4-byte param keys (opcode 249; docs/PACK_REVCONFIG.md,
 * "Wide ids on the client"). Not a Jagex layout: the forms of a derived
 * revision whose wide set has `param` (src/revisions/tables/osrs243_wide.c),
 * which the server's bodies also use for every record. Every other opcode is
 * npc_osrs_wide_v2's, byte for byte: its rows, with 249's get and put replaced
 * (RSCACHE_OP_ROWS_REPLACE).
 */

#include "npc_forms.h"

#define NPC_OSRS_WIDE_PARAM_V2_ROWS(F, ROW, PUT)                                                                  \
    RSCACHE_OP_ROWS_REPLACE(NPC_OSRS_WIDE_V2_ROWS, F, ROW, PUT, 249, npc_params_u32_get, npc_params_u32_put)

RSCACHE_OP_FORM_TABLES(npc_osrs_wide_param_v2, NPC_OSRS_WIDE_PARAM_V2_ROWS)

const struct RSCache_OpForm npc_osrs_wide_param_v2 = {
    .name = "npc_osrs_wide_param_v2",
    RSCACHE_OP_FORM_ROWS(npc_osrs_wide_param_v2),
    .record_size = sizeof(struct RSCache_Dat2ConfigNpc),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigNpc, present),
    .record_init = npc_dat2_init,
    .unknown = npc_unknown_stop_debug,
    .finish = npc_finish_consumed_footprint,
    .encode_check = npc_osrs_wide_param_v2_encode_check,
};
