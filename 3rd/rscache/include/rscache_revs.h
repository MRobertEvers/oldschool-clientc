#ifndef RSCACHE_REVS_H
#define RSCACHE_REVS_H

#include <stdint.h>

#include "../src/rscache_rev.h"

/*
 * The revision registry: every `struct RSCache_Rev` table the library ships.
 *
 * A table names, per datatype, the canonical form (src/forms/) that revision's
 * bytes are laid out in. One file per revision, src/revisions/tables/<name>.c.
 * Quirk builds are revisions of their own (osrs184_kronos, rs634_void).
 *
 * `struct RSCache::rev` points at one of these when the profile was made by a
 * revision function, RSCache_ProfileByName or RSCache_ProfileForIdentity with a
 * listed identity; otherwise it is NULL.
 */

extern const struct RSCache_Rev RSCACHE_REV_LC225;
extern const struct RSCache_Rev RSCACHE_REV_LC245_2;
extern const struct RSCache_Rev RSCACHE_REV_LC254;
extern const struct RSCache_Rev RSCACHE_REV_LC289;
extern const struct RSCache_Rev RSCACHE_REV_RS377;
extern const struct RSCache_Rev RSCACHE_REV_OSRS1;
extern const struct RSCache_Rev RSCACHE_REV_OSRS184;
extern const struct RSCache_Rev RSCACHE_REV_OSRS184_KRONOS;
extern const struct RSCache_Rev RSCACHE_REV_OSRS222;
extern const struct RSCache_Rev RSCACHE_REV_OSRS223;
extern const struct RSCache_Rev RSCACHE_REV_OSRS224;
extern const struct RSCache_Rev RSCACHE_REV_OSRS225;
extern const struct RSCache_Rev RSCACHE_REV_OSRS226;
extern const struct RSCache_Rev RSCACHE_REV_OSRS227;
extern const struct RSCache_Rev RSCACHE_REV_OSRS228;
extern const struct RSCache_Rev RSCACHE_REV_OSRS229;
extern const struct RSCache_Rev RSCACHE_REV_OSRS230;
extern const struct RSCache_Rev RSCACHE_REV_OSRS231;
extern const struct RSCache_Rev RSCACHE_REV_OSRS232;
extern const struct RSCache_Rev RSCACHE_REV_OSRS233;
extern const struct RSCache_Rev RSCACHE_REV_OSRS234;
extern const struct RSCache_Rev RSCACHE_REV_OSRS235;
extern const struct RSCache_Rev RSCACHE_REV_OSRS236;
extern const struct RSCache_Rev RSCACHE_REV_OSRS237;
extern const struct RSCache_Rev RSCACHE_REV_OSRS238;
extern const struct RSCache_Rev RSCACHE_REV_OSRS239;
extern const struct RSCache_Rev RSCACHE_REV_OSRS240;
extern const struct RSCache_Rev RSCACHE_REV_OSRS241;
extern const struct RSCache_Rev RSCACHE_REV_OSRS242;
extern const struct RSCache_Rev RSCACHE_REV_OSRS243;
/** osrs243 with wide ids, by RSCACHE_WIDE_* mask (not in rscache_revs[]:
 *  RSCache_ProfileWiden hands them out). */
/** osrs243's derived revisions (src/revisions/tables/osrs243_wide.c):
 *  osrs243_loc_npc_obj_seq_varp_varbit, osrs243_param, osrs243_loc_npc_obj_seq_varp_varbit_param; and each
 *  one's wide set (RSCACHE_WIDE_*). */
#define RSCACHE_REV_OSRS243_DERIVED_COUNT 3
extern const struct RSCache_Rev RSCACHE_REV_OSRS243_DERIVED[RSCACHE_REV_OSRS243_DERIVED_COUNT];
extern const uint32_t RSCACHE_REV_OSRS243_DERIVED_MASK[RSCACHE_REV_OSRS243_DERIVED_COUNT];
/** 1 where a client can take the set (RSProt has its table, the server a
 *  wire); 0 for the server's bodies only. */
extern const uint8_t RSCACHE_REV_OSRS243_DERIVED_CLIENT[RSCACHE_REV_OSRS243_DERIVED_COUNT];
extern const struct RSCache_Rev RSCACHE_REV_RS530;
extern const struct RSCache_Rev RSCACHE_REV_RS558;
extern const struct RSCache_Rev RSCACHE_REV_RS634;
extern const struct RSCache_Rev RSCACHE_REV_RS634_VOID;
extern const struct RSCache_Rev RSCACHE_REV_RS643;
extern const struct RSCache_Rev RSCACHE_REV_RS643_VOID;
extern const struct RSCache_Rev RSCACHE_REV_RS727;

/** Every table above, in this header's order. */
extern const struct RSCache_Rev* const rscache_revs[];
extern const int rscache_revs_count;

/**
 * Table by name: the canonical table names ("osrs239", "lc245_2",
 * "osrs184_kronos", "rs634_void", ...) and every name RSCache_ProfileByName
 * accepts ("kronos", "osrs184", "643", "void634", ...). NULL when unknown.
 */
const struct RSCache_Rev*
RSCache_RevByName(const char* name);

/**
 * The stock (quirk-free) table for an exact (game, epoch, revision), or NULL
 * when none is listed -- a lookup miss, not an error. No nearest-revision
 * borrowing. Quirk builds are not returned: (oldschool, dat2, 184) is the
 * stock osrs184 table, never osrs184_kronos; use RSCache_RevForIdentity or
 * RSCache_RevByName for those.
 */
const struct RSCache_Rev*
RSCache_RevFor(
    int game,
    int epoch,
    int revision);

/** Exact (game, epoch, revision, quirks) match, or NULL. */
const struct RSCache_Rev*
RSCache_RevForIdentity(
    int game,
    int epoch,
    int revision,
    uint32_t quirks);

#endif
