/*
 * Open an oracle region (test/oracle_pins.h): until test/oracle_leave.h,
 * `struct RSCache` is the old profile layout and the deleted ladder, pin and
 * identity helpers are oracle_pins.h's copies. Include around an oracle's
 * prototypes and sources only; no include guard, on purpose.
 */

#include "oracle_pins.h"

#define RSCache RSCacheOracle
#define RSCache_RevisionAtLeastOsrs oracle_revision_at_least_osrs
#define RSCache_RevisionAtLeastRs2 oracle_revision_at_least_rs2
#define RSCache_CodecVersionOr oracle_codec_version_or
#define RSCache_IsDat1 oracle_is_dat1
#define RSCache_IsOsrs oracle_is_osrs
#define RSCache_IsRs2Dat2 oracle_is_rs2_dat2
#define RSCache_HasQuirk oracle_has_quirk
#define RSCache_Dat2DiskProfile oracle_disk_profile
#define RSCACHE_GROUP_REVISION_UNKNOWN ORACLE_GROUP_REVISION_UNKNOWN
#define RSCACHE_CODEC_AUTO ORACLE_CODEC_AUTO
#define RSCACHE_TYPE_MODEL ORACLE_TYPE_MODEL
#define RSCACHE_TYPE_FRAME ORACLE_TYPE_FRAME
#define RSCACHE_TYPE_FRAMEMAP ORACLE_TYPE_FRAMEMAP
#define RSCACHE_TYPE_ANIMAYA ORACLE_TYPE_ANIMAYA
#define RSCACHE_TYPE_SPRITE ORACLE_TYPE_SPRITE
#define RSCACHE_TYPE_FONT ORACLE_TYPE_FONT
#define RSCACHE_TYPE_TEXTURE ORACLE_TYPE_TEXTURE
#define RSCACHE_TYPE_MAP_TERRAIN ORACLE_TYPE_MAP_TERRAIN
#define RSCACHE_TYPE_MAP_LOCS ORACLE_TYPE_MAP_LOCS
#define RSCACHE_TYPE_MAPSQUARES ORACLE_TYPE_MAPSQUARES
#define RSCACHE_TYPE_CLIENTSCRIPT ORACLE_TYPE_CLIENTSCRIPT
#define RSCACHE_TYPE_WORLDMAP ORACLE_TYPE_WORLDMAP
#define RSCACHE_TYPE_SOUND ORACLE_TYPE_SOUND
#define RSCACHE_TYPE_BAS ORACLE_TYPE_BAS
#define RSCACHE_TYPE_COUNT ORACLE_TYPE_COUNT
