/*
 * seq_osrs_v3: OldSchool sequences from rev 226 (RSCACHE_CODEC_SEQUENCE_V3).
 *
 * The opcode numbers move: 13 is the maya id, 14 the framed frame-sound list
 * (with a weight byte per sound), 15 the maya range, 16 the vertical offset;
 * 100 is the per-frame blend table. There is no positional list. An unknown
 * code is logged and stops the record. Rows are in ENCODE order.
 */

#include "seq_forms.h"

// clang-format off
#define SEQ_OSRS_V3_ROWS(F, ROW, PUT)                                                                       \
    ROW(F, 1,   RSCACHE_SEQ_FIELD_FRAMES,             seq_frames_get,           seq_frames_put)               \
    ROW(F, 2,   RSCACHE_SEQ_FIELD_FRAME_STEP,         seq_frame_step_get,       seq_frame_step_put)           \
    ROW(F, 3,   RSCACHE_SEQ_FIELD_INTERLEAVE,         seq_interleave_get,       seq_interleave_put)           \
    ROW(F, 4,   RSCACHE_SEQ_FIELD_STRETCHES,          seq_stretches_get,        seq_flag_put)                 \
    ROW(F, 5,   RSCACHE_SEQ_FIELD_FORCED_PRIORITY,    seq_forced_priority_get,  seq_forced_priority_put)      \
    ROW(F, 6,   RSCACHE_SEQ_FIELD_LEFT_HAND,          seq_left_hand_get,        seq_left_hand_put)            \
    ROW(F, 7,   RSCACHE_SEQ_FIELD_RIGHT_HAND,         seq_right_hand_get,       seq_right_hand_put)           \
    ROW(F, 8,   RSCACHE_SEQ_FIELD_MAX_LOOPS,          seq_max_loops_get,        seq_max_loops_put)            \
    ROW(F, 9,   RSCACHE_SEQ_FIELD_PRECEDENCE,         seq_precedence_get,       seq_precedence_put)           \
    ROW(F, 10,  RSCACHE_SEQ_FIELD_PRIORITY,           seq_priority_get,         seq_priority_put)             \
    ROW(F, 11,  RSCACHE_SEQ_FIELD_REPLY_MODE,         seq_reply_mode_get,       seq_reply_mode_put)           \
    ROW(F, 12,  RSCACHE_SEQ_FIELD_CHAT_FRAMES,        seq_chat_frames_get,      seq_chat_frames_put)          \
    ROW(F, 13,  RSCACHE_SEQ_FIELD_MAYA_ID,            seq_maya_id_get,          seq_maya_id_put)              \
    ROW(F, 14,  RSCACHE_SEQ_FIELD_FRAME_SOUNDS,       seq_sounds_framed_v3_get, seq_sounds_framed_v3_put)     \
    ROW(F, 15,  RSCACHE_SEQ_FIELD_MAYA_RANGE,         seq_maya_range_get,       seq_maya_range_put)           \
    ROW(F, 16,  RSCACHE_SEQ_FIELD_VERTICAL_OFFSET,    seq_vertical_offset_get,  seq_vertical_offset_put)      \
    ROW(F, 17,  RSCACHE_SEQ_FIELD_MAYA_MASKS,         seq_maya_masks_get,       seq_maya_masks_put)           \
    ROW(F, 18,  RSCACHE_SEQ_FIELD_DEBUG_NAME,         seq_debug_name_nul_get,   seq_debug_name_nul_put)       \
    ROW(F, 19,  RSCACHE_SEQ_FIELD_CROSS_WORLD_SOUNDS, seq_cross_world_get,      seq_flag_put)                 \
    ROW(F, 100, RSCACHE_SEQ_FIELD_BLEND_TABLE,        seq_blend_table_get,      seq_blend_table_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(seq_osrs_v3, SEQ_OSRS_V3_ROWS)

const struct RSCache_OpForm seq_osrs_v3 = {
    .name = "seq_osrs_v3",
    RSCACHE_OP_FORM_ROWS(seq_osrs_v3),
    .record_size = sizeof(struct RSCache_Dat2ConfigSequence),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigSequence, present),
    .record_init = seq_osrs_init,
    .unknown = seq_unknown_stop_logged,
    .finish = seq_finish_consumed,
    .encode_check = seq_osrs_v3_encodable,
};
