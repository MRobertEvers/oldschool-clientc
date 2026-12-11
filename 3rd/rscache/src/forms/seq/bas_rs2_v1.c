/*
 * bas_rs2_v1: RS2 BAS before rev 727 (RSCACHE_CODEC_BAS_RS2_U16): every
 * sequence reference is u16, 65535 meaning -1. Also the layout
 * RSCache_Dat2ConfigBasNewDecode (no profile) has always used.
 *
 * Rows are in ENCODE order; only 1 and 40..42 have puts (the stored motion
 * fields), writing u16; a reference above 65534 is refused by encode_check.
 * An unknown code is logged and stops the record. See bas_parts.c.
 */

#include "seq_forms.h"

// clang-format off
#define BAS_RS2_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1 , RSCACHE_OP_NO_FIELD, bas_idle_walk_u16_get,     bas_idle_walk_u16_put)  \
    ROW(F, 2 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 3 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 4 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 5 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 6 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 7 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 8 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 9 , RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 26, RSCACHE_OP_NO_FIELD, bas_skip_u8_u8_get,        NULL)               \
    ROW(F, 27, RSCACHE_OP_NO_FIELD, bas_skip_u8_6u16_get,      NULL)               \
    ROW(F, 28, RSCACHE_OP_NO_FIELD, bas_skip_u8_list_get,      NULL)               \
    ROW(F, 29, RSCACHE_OP_NO_FIELD, bas_skip_u8_get,           NULL)               \
    ROW(F, 30, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 31, RSCACHE_OP_NO_FIELD, bas_skip_u8_get,           NULL)               \
    ROW(F, 32, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 33, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 34, RSCACHE_OP_NO_FIELD, bas_skip_u8_get,           NULL)               \
    ROW(F, 35, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 36, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 37, RSCACHE_OP_NO_FIELD, bas_skip_u8_get,           NULL)               \
    ROW(F, 38, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 39, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 40, RSCACHE_OP_NO_FIELD, bas_walk_back_u16_get,     bas_walk_back_u16_put)  \
    ROW(F, 41, RSCACHE_OP_NO_FIELD, bas_walk_left_u16_get,     bas_walk_left_u16_put)  \
    ROW(F, 42, RSCACHE_OP_NO_FIELD, bas_walk_right_u16_get,    bas_walk_right_u16_put) \
    ROW(F, 43, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 44, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 45, RSCACHE_OP_NO_FIELD, bas_skip_u16_get,          NULL)               \
    ROW(F, 46, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 47, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 48, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 49, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 50, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 51, RSCACHE_OP_NO_FIELD, bas_seq_skip_u16_get,      NULL)               \
    ROW(F, 52, RSCACHE_OP_NO_FIELD, bas_seq_list_u16_get,      NULL)               \
    ROW(F, 53, RSCACHE_OP_NO_FIELD, bas_skip_flag_get,         NULL)               \
    ROW(F, 54, RSCACHE_OP_NO_FIELD, bas_skip_u8_u8_get,        NULL)               \
    ROW(F, 55, RSCACHE_OP_NO_FIELD, bas_skip_u8_u16_get,       NULL)               \
    ROW(F, 56, RSCACHE_OP_NO_FIELD, bas_skip_u8_3u16_get,      NULL)
// clang-format on

RSCACHE_OP_FORM_TABLES(bas_rs2_v1, BAS_RS2_V1_ROWS)

const struct RSCache_OpForm bas_rs2_v1 = {
    .name = "bas_rs2_v1",
    RSCACHE_OP_FORM_ROWS(bas_rs2_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigBas),
    .presence_offset = RSCACHE_OP_NO_PRESENCE,
    .record_init = bas_init,
    .unknown = bas_unknown_stop_logged,
    .finish = bas_finish,
    .encode_check = bas_u16_encodable,
};
