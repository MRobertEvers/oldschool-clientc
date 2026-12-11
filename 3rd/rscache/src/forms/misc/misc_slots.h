#ifndef RSCACHE_FORMS_MISC_SLOTS_H
#define RSCACHE_FORMS_MISC_SLOTS_H

/*
 * The misc area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * misc datatype, the canonical form a revision calls.
 *
 * Covers: everything else: sprites, fonts, textures, frames, framemaps, animaya, skeletal bases, components, maps/mapsquares, spotanim, flo, idk, enum/struct/param/db/var/inv, healthbar/hitsplat, mapelement, worldmap, soundscape, defaults, clientscript.
 *
 * OWNED BY THE MISC AREA AGENT. Only that agent edits this file, its
 * src/forms/misc/ directory and src/revisions/slots/slots_misc.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that).
 */

#include "clientscript_forms.h"
#include "component_forms.h"
#include "component_jag_forms.h"
#include "flo_forms.h"
#include "hitsplat_forms.h"
#include "idk_forms.h"
#include "map_forms.h"
#include "param_record_forms.h"
#include "spotanim_forms.h"
#include "varbit_forms.h"
#include "worldmap_forms.h"

struct RSCache_MiscSlots
{
    /** Map square terrain tile stream (map_terrain_v1 u8, v2 u16). Stated
     *  for every revision, dat1 included: a dat1 profile handed to the dat2
     *  map entry points decoded u8. */
    const struct RSCache_MapTerrainForm* map_terrain;
    /** How a square's loc archive is stored (map_locs_plain_v1,
     *  map_locs_xtea_v1): the answer RSCache_MapLocsEncrypted gives. */
    const struct RSCache_MapLocsForm* map_locs;
    /** What RSCache_Dat2ConfigIdkEncodeProfile writes identkits with
     *  (idk_osrs_v1, idk_osrs_v2). Every idk form decodes alike. */
    const struct RSCache_OpForm* idk;
    /** Config group 32 as hitsplats (hitsplat_osrs_v1), or not a hitsplat
     *  stream at all (hitsplat_absent_v1: RS2, dat1). */
    const struct RSCache_OpForm* hitsplat;
    /** Floor types: the underlay and overlay forms (underlay_osrs_v1 /
     *  overlay_osrs_v1; underlay_rs2_v1 / overlay_rs2_v1 on RS2 dat2). */
    const struct RSCache_OpForm* underlay;
    const struct RSCache_OpForm* overlay;
    /** The form RSCache_Dat2ConfigOverlayEncode's OldSchool shape is for
     *  (overlay_osrs_v1), or NULL where it cannot write the revision's
     *  overlays (RS2, whose own form overlay_rs2_v1 encodes them through
     *  RSCache_Dat2ConfigOverlayEncodeProfile). */
    const struct RSCache_OpForm* overlay_encode;
    /** Interface components (component_osrs_v1 u16 model ids, component_osrs_v2
     *  i32, component_rs2_v1): what RSCache_Dat2ComponentDecodeRevFromProfile
     *  answers. */
    const struct RSCache_ComponentForm* component;
    /** dat1 interface component records (component_jag_v1 for 225,
     *  component_jag_v2): what RSCache_Dat1ConfigComponentForm answers.
     *  Stated for every table, as the old default (2) applied to all. */
    const struct RSCache_Dat1ComponentForm* component_jag;
    /** World map compositemap files (worldmap_icons_v1 with each record's
     *  group/file ids, worldmap_icons_v2 without: OldSchool 238 on). */
    const struct RSCache_WorldMapIconsForm* worldmap_icons;
    /** Clientscript trailer (clientscript_v1, clientscript_v2 with the long
     *  stack counts: OldSchool 237 on). What RSCache_ClientScriptEncode
     *  writes and RSCache_ClientScriptProfileForm answers. */
    const struct RSCache_ClientScriptForm* clientscript;
    /** dat2 spotanims (spotanim_osrs_v1, spotanim_rs2_v1: RS2 727). */
    const struct RSCache_OpForm* spotanim;
    /** What RSCache_Dat2ConfigSpotanimEncodeProfile writes with:
     *  spotanim_osrs_v2 (a hand-built model id as opcode 3) wherever the old
     *  `revision >= 237` held -- in every lineage -- else spotanim_osrs_v1. */
    const struct RSCache_OpForm* spotanim_encode;
    /** dat2 structs and invs (param_record_forms.h): struct_osrs_v1 /
     *  inv_osrs_v1 (3-byte param keys) on every table, struct_osrs_param_v1 /
     *  inv_osrs_param_v1 where the wide set has `param`. What the profile
     *  entry points RSCache_Dat2Config{Struct,Inv}{Decode,Encode}Profile use. */
    const struct RSCache_OpForm* struct_config;
    const struct RSCache_OpForm* inv;
    /** Varbits (varbit_forms.h): varbit_osrs_v1 (two-byte basevar) on every
     *  table -- dat1's varbit records are the same stream -- and
     *  varbit_osrs_wide_v1 where the wide set has varbit. What
     *  RSCache_Dat2ConfigVarbit{Decode,Encode}Profile use. */
    const struct RSCache_OpForm* varbit;
};

#endif
