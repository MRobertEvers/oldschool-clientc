/*
 * seq_rs2_v1: RuneScape 2 rev 530 sequences (RSCACHE_CODEC_SEQUENCE_RS2_530).
 *
 * Opcodes 1..12 as OldSchool; 13 is the nested per-frame sound table
 * (seq_sounds_rs2_*), 14 a payload-free flag. Nothing else: an unlisted code
 * stops the record (no `unknown` hook), leaving `_consumed` just past it.
 * Frame sounds an RS2 sound table cannot carry are refused by encode_check.
 * Rows are in ENCODE order.
 */

#include "seq_forms.h"

// clang-format off
#define SEQ_RS2_V1_ROWS(F, ROW, PUT)                                                                        \
    ROW(F, 1,  RSCACHE_SEQ_FIELD_FRAMES,             seq_frames_get,           seq_frames_put)               \
    ROW(F, 2,  RSCACHE_SEQ_FIELD_FRAME_STEP,         seq_frame_step_get,       seq_frame_step_put)           \
    ROW(F, 3,  RSCACHE_SEQ_FIELD_INTERLEAVE,         seq_interleave_get,       seq_interleave_put)           \
    ROW(F, 4,  RSCACHE_SEQ_FIELD_STRETCHES,          seq_stretches_get,        seq_flag_put)                 \
    ROW(F, 5,  RSCACHE_SEQ_FIELD_FORCED_PRIORITY,    seq_forced_priority_get,  seq_forced_priority_put)      \
    ROW(F, 6,  RSCACHE_SEQ_FIELD_LEFT_HAND,          seq_left_hand_get,        seq_left_hand_put)            \
    ROW(F, 7,  RSCACHE_SEQ_FIELD_RIGHT_HAND,         seq_right_hand_get,       seq_right_hand_put)           \
    ROW(F, 8,  RSCACHE_SEQ_FIELD_MAX_LOOPS,          seq_max_loops_get,        seq_max_loops_put)            \
    ROW(F, 9,  RSCACHE_SEQ_FIELD_PRECEDENCE,         seq_precedence_get,       seq_precedence_put)           \
    ROW(F, 10, RSCACHE_SEQ_FIELD_PRIORITY,           seq_priority_get,         seq_priority_put)             \
    ROW(F, 11, RSCACHE_SEQ_FIELD_REPLY_MODE,         seq_reply_mode_get,       seq_reply_mode_put)           \
    ROW(F, 12, RSCACHE_SEQ_FIELD_CHAT_FRAMES,        seq_chat_frames_get,      seq_chat_frames_put)          \
    ROW(F, 13, RSCACHE_SEQ_FIELD_FRAME_SOUNDS,       seq_sounds_rs2_get,       seq_sounds_rs2_put)           \
    ROW(F, 14, RSCACHE_SEQ_FIELD_RS2_530_SOUND_FLAG, seq_rs2_sound_flag_get,   seq_flag_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(seq_rs2_v1, SEQ_RS2_V1_ROWS)

const struct RSCache_OpForm seq_rs2_v1 = {
    .name = "seq_rs2_v1",
    RSCACHE_OP_FORM_ROWS(seq_rs2_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigSequence),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigSequence, present),
    .record_init = seq_rs2_init,
    .unknown = NULL,
    .finish = seq_finish_consumed,
    .encode_check = seq_rs2_encodable,
};
