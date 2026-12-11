#ifndef RSCACHE_FORMS_SEQ_SEQ_FORMS_H
#define RSCACHE_FORMS_SEQ_SEQ_FORMS_H

/*
 * The seq area's canonical forms: opcode-stream tables for the driver in
 * src/forms/parts/opstream.h. One per byte layout; see each file's header.
 *
 *   form          record                            era (old codec id)
 *   seq_jag_v1    struct RSCache_Dat1ConfigSeq      dat1 (none)
 *   seq_osrs_v1   struct RSCache_Dat2ConfigSequence OldSchool pre-220 (SEQUENCE_V1)
 *   seq_osrs_v2   struct RSCache_Dat2ConfigSequence OldSchool 220..226 (SEQUENCE_V2)
 *   seq_osrs_v3   struct RSCache_Dat2ConfigSequence OldSchool 226+ (SEQUENCE_V3)
 *   seq_rs2_v1    struct RSCache_Dat2ConfigSequence RS2 530 (SEQUENCE_RS2_530)
 *   seq_rs2_v2    struct RSCache_Dat2ConfigSequence RS2 558..727 (SEQUENCE_RS2_727)
 *   bas_rs2_v1    struct RSCache_Dat2ConfigBas      u16 references (BAS_RS2_U16)
 *   bas_rs2_v2    struct RSCache_Dat2ConfigBas      RS2 727 BigSmart (BAS_RS2_727)
 *
 * The codec ids in brackets were deleted with the revision ladders; they are
 * named only because test oracles (test/oracle_pins.h) still spell them.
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
