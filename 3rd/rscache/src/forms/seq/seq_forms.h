#ifndef RSCACHE_FORMS_SEQ_SEQ_FORMS_H
#define RSCACHE_FORMS_SEQ_SEQ_FORMS_H

/*
 * The seq area's canonical forms: opcode-stream tables for the driver in
 * src/forms/parts/opstream.h. One per byte layout; see each file's header.
 *
 *   form          record                         today's codec id
 *   seq_jag_v1    struct RSCache_Dat1ConfigSeq     (dat1, no id)
 *   seq_osrs_v1   struct RSCache_Dat2ConfigSequence RSCACHE_CODEC_SEQUENCE_V1
 *   seq_osrs_v2   struct RSCache_Dat2ConfigSequence RSCACHE_CODEC_SEQUENCE_V2
 *   seq_osrs_v3   struct RSCache_Dat2ConfigSequence RSCACHE_CODEC_SEQUENCE_V3
 *   seq_rs2_v1    struct RSCache_Dat2ConfigSequence RSCACHE_CODEC_SEQUENCE_RS2_530
 *   seq_rs2_v2    struct RSCache_Dat2ConfigSequence RSCACHE_CODEC_SEQUENCE_RS2_727
 *   bas_rs2_v1    struct RSCache_Dat2ConfigBas      RSCACHE_CODEC_BAS_RS2_U16
 *   bas_rs2_v2    struct RSCache_Dat2ConfigBas      RSCACHE_CODEC_BAS_RS2_727
 *
 * OWNED BY THE SEQ AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat1_config_seq.h"
#include "../../datatypes/dat2_config_bas.h"
#include "../../datatypes/dat2_config_sequence.h"

extern const struct RSCache_OpForm seq_jag_v1;
extern const struct RSCache_OpForm seq_osrs_v1;
extern const struct RSCache_OpForm seq_osrs_v2;
extern const struct RSCache_OpForm seq_osrs_v3;
extern const struct RSCache_OpForm seq_rs2_v1;
extern const struct RSCache_OpForm seq_rs2_v2;
extern const struct RSCache_OpForm bas_rs2_v1;
extern const struct RSCache_OpForm bas_rs2_v2;

#endif
