#ifndef RSCACHE_REVISIONS_SLOTS_MISC_H
#define RSCACHE_REVISIONS_SLOTS_MISC_H

/*
 * Per-revision initialisers for `struct RSCache_MiscSlots`
 * (src/forms/misc/misc_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.misc` member.
 *
 * OWNED BY THE MISC AREA AGENT. Replace a `{ 0 }` with the forms that revision
 * calls, as designated initialisers, e.g.
 *     #define RSCACHE_MISC_SLOTS_OSRS239 { .decode_x = x_v3_decode, ... }
 * Data only: no `if`, `switch`, `for`, `while` or `?:` (make check-forms).
 * `{ 0 }` means "not migrated yet": every member NULL.
 */

#include "../../forms/misc/misc_slots.h"

#define RSCACHE_MISC_SLOTS_LC225 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v1, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_LC245_2 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_LC254 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_LC289 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS377 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_OSRS184_KRONOS \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS184 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS230 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS231 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS232 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS233 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS234 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS235 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS236 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v1 \
    }
#define RSCACHE_MISC_SLOTS_OSRS237 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v2, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v2, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_OSRS238 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v2, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v2, \
        .clientscript = &clientscript_v2, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_OSRS239 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v2, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v2, \
        .clientscript = &clientscript_v2, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_OSRS241 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v2, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v2, \
        .clientscript = &clientscript_v2, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_OSRS242 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v2, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v2, \
        .clientscript = &clientscript_v2, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_OSRS243 \
    { \
        .map_terrain = &map_terrain_v2, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v2, \
        .hitsplat = &hitsplat_osrs_v1, \
        .underlay = &underlay_osrs_v1, \
        .overlay = &overlay_osrs_v1, \
        .overlay_encode = &overlay_osrs_v1, \
        .component = &component_osrs_v2, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v2, \
        .clientscript = &clientscript_v2, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS530 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_rs2_v1, \
        .overlay = &overlay_rs2_v1, \
        .overlay_encode = NULL, \
        .component = &component_rs2_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS558 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_rs2_v1, \
        .overlay = &overlay_rs2_v1, \
        .overlay_encode = NULL, \
        .component = &component_rs2_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS634 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_rs2_v1, \
        .overlay = &overlay_rs2_v1, \
        .overlay_encode = NULL, \
        .component = &component_rs2_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS634_VOID \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_rs2_v1, \
        .overlay = &overlay_rs2_v1, \
        .overlay_encode = NULL, \
        .component = &component_rs2_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS643 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_rs2_v1, \
        .overlay = &overlay_rs2_v1, \
        .overlay_encode = NULL, \
        .component = &component_rs2_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS643_VOID \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_plain_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_rs2_v1, \
        .overlay = &overlay_rs2_v1, \
        .overlay_encode = NULL, \
        .component = &component_rs2_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_osrs_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }
#define RSCACHE_MISC_SLOTS_RS727 \
    { \
        .map_terrain = &map_terrain_v1, \
        .map_locs = &map_locs_xtea_v1, \
        .idk = &idk_osrs_v1, \
        .hitsplat = &hitsplat_absent_v1, \
        .underlay = &underlay_rs2_v1, \
        .overlay = &overlay_rs2_v1, \
        .overlay_encode = NULL, \
        .component = &component_rs2_v1, \
        .component_jag = &component_jag_v2, \
        .worldmap_icons = &worldmap_icons_v1, \
        .clientscript = &clientscript_v1, \
        .spotanim = &spotanim_rs2_v1, \
        .spotanim_encode = &spotanim_osrs_v2 \
    }

#endif
