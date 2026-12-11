#ifndef RSCACHE_REVISIONS_H
#define RSCACHE_REVISIONS_H

#include "rscache_profile.h"
#include "../../include/rscache_revs.h"

/*
 * One explicit profile per supported revision.
 *
 * Modelled on how rsprot organises protocol revisions: each revision is
 * declared in its own file, by name, rather than inferred. Looking up "what is
 * OSRS revision 230" is a matter of opening rev_dat2_osrs230.c, and a revision
 * can never be broken by an edit made for a different one.
 *
 * Unlike rsprot these modules are *thin*. rsprot copy-forwards a complete
 * ~800-file tree per revision, which is affordable on the JVM; duplicating
 * ~19k lines of C per revision is not. Here a revision module declares identity
 * — game, epoch, revision, quirks — plus the handful of codec versions where
 * the derivation rule in a datatype would get it wrong. The codecs themselves
 * are shared and versioned (`decode_x_v3`).
 *
 * ## Adding a revision
 *
 * 1. Add `rev_<epoch>_<name>.c` here with a single
 *    `RSCache_Profile<Name>(void)` starting from `RSCache_ProfileZero()`, and
 *    set all four identity fields (game, epoch, revision, quirks), any codec
 *    pins an unmigrated datatype still reads, and `cache.rev`.
 * 2. Declare it below and add it to the table in revisions.c.
 * 3. Add its `#include` to rscache_unity.c.
 * 4. Add its table, src/revisions/tables/<name>.c, with a slots macro in every
 *    src/revisions/slots/slots_<area>.h, and register it (src/rscache_rev.c,
 *    include/rscache_revs.h). A profile without a table cannot decode the
 *    migrated datatypes: they assert `rev`.
 *
 * Do not add per-revision field logic to a datatype's decoder. If a revision
 * needs a field the shared codec does not have, either extend the codec behind a
 * flag (RSCache_<Type>Flags) or add a new codec version — never branch on
 * `cache->revision` inside a codec body, or the knowledge ends up spread across
 * every datatype instead of in one profile.
 */

/* --- dat1 / jagfile era ------------------------------------------------- */

/** LostCity rev 225 (manifests/manifest_rs225lc.ini): the 225 interface
 *  record (component codec 1). */
struct RSCache
RSCache_ProfileDat1Lc225(void);

/** LostCity rev 254 (`cache254.lostcity`, manifests/manifest_rs254lc.ini). */
struct RSCache
RSCache_ProfileDat1Lc254(void);

/** RevConfig rev 245.2 (`cache254`). */
struct RSCache
RSCache_ProfileDat1Lc245_2(void);

/** LostCity rev 289 (manifests/manifest_rs289lc.ini). Format-identical to 254;
 *  declared so revision=289 resolves. */
struct RSCache
RSCache_ProfileDat1Lc289(void);

/** RS2 rev 377 on dat1 (`cache.rs377`): lc254's config layouts, the 377 synth
 *  (filter + rt4 mixer). */
struct RSCache
RSCache_ProfileDat1Rs377(void);

/* --- dat2 / js5 era ----------------------------------------------------- */

/** Rev 530 / January 2009 (`2009scape/Server/data/cache`). */
struct RSCache
RSCache_ProfileDat2Rs530(void);

/**
 * Rev 558 / 2009-12-09 (`cache.rs558_20091209_ancientcurses`), the Ancient
 * Curses source cache. Inside the 530 lineage: FRAMEMAP_V3 but still FRAME_V1,
 * since FRAME_V2 starts at 610.
 */
struct RSCache
RSCache_ProfileDat2Rs558(void);

/**
 * Rev 634 (`cache.void634`). Between 558 and 643 and takes pins from both: 643's
 * loc/frame geometry, 558's sequence flags, and an obj codec of its own — the
 * build-670 opcode table still at u16 model ids. Decode only.
 */
struct RSCache
RSCache_ProfileDat2Rs634(void);

/**
 * `cache.void634`: revision 634 plus RSCACHE_QUIRK_VOID_RS634_NO_XTEAS, since
 * that repack rewrote its map locs in plaintext. A build property, not a
 * revision one, which is why it is a second profile and not a pin.
 */
struct RSCache
RSCache_ProfileDat2Void634(void);

/** The 643 / RS2 branch (`cache.643`). game=rs2 epoch=dat2 revision=643. */
struct RSCache
RSCache_ProfileDat2Rs643(void);

/** `cache.void634` as manifests/manifest_rs634void.ini states it: revision 643
 *  plus RSCACHE_QUIRK_VOID_RS634_NO_XTEAS. 643's forms throughout. */
struct RSCache
RSCache_ProfileDat2Rs643Void(void);

/**
 * The 727 / pre-EoC branch (`cache.rs727_preeoc`). game=rs2 epoch=dat2
 * revision=727. Shares 643's container and geometry codecs; pins its own npc
 * and obj codecs, whose streams changed at build 669/670. Decode only — there
 * is no 727 encoder (EXCEPTIONS.md B23).
 */
struct RSCache
RSCache_ProfileDat2Rs727(void);

/** Kronos-flavoured OSRS 184 (`cache.kronos`). Carries RSCACHE_QUIRK_KRONOS. */
struct RSCache
RSCache_ProfileDat2Osrs184Kronos(void);

/** Stock OSRS 184 (no quirks; `cache.osrs184`, OpenRS2 #109): the Kronos
 *  table's forms, loc layout included (no ambient_sound_retain byte). */
struct RSCache
RSCache_ProfileDat2Osrs184(void);

/** OSRS 230 (`cache.osrs230`, manifests/manifest_osrs230.ini). */
struct RSCache
RSCache_ProfileDat2Osrs230(void);

/** OSRS 231 — npc footprintSize. */
struct RSCache
RSCache_ProfileDat2Osrs231(void);

/** OSRS 232 — model faceZOffsets, sprite alpha. */
struct RSCache
RSCache_ProfileDat2Osrs232(void);

/** OSRS 233. Format-identical to 230 for every
 *  datatype this library decodes; declared so revision=233 resolves. */
struct RSCache
RSCache_ProfileDat2Osrs233(void);

/** OSRS 234 — npc/loc/seq flag opcodes. */
struct RSCache
RSCache_ProfileDat2Osrs234(void);

/** OSRS 235 — npc overlap fields; 4-byte container revisions. */
struct RSCache
RSCache_ProfileDat2Osrs235(void);

/** OSRS 236 — npc idleAnimRestart / zbuf. */
struct RSCache
RSCache_ProfileDat2Osrs236(void);

/** OSRS 237 — EntityOps, int model ids, long params, CS2 longs. */
struct RSCache
RSCache_ProfileDat2Osrs237(void);

/** OSRS 238 — obj untradeable; worldmap groupId/fileId removed. */
struct RSCache
RSCache_ProfileDat2Osrs238(void);

/** OSRS 239 (`cache.osrs239`, manifests/manifest_osrs239.ini). */
struct RSCache
RSCache_ProfileDat2Osrs239(void);

/** OSRS 241 (`cache.osrs241`, OpenRS2 #2746) — 239's gates. */
struct RSCache
RSCache_ProfileDat2Osrs241(void);

/** OSRS 242 (`cache.osrs242`, OpenRS2 #2772; first taken as #2757). */
struct RSCache
RSCache_ProfileDat2Osrs242(void);

/** OSRS 243 (`cache.osrs243`, OpenRS2 #2778; first taken as #2777). */
struct RSCache
RSCache_ProfileDat2Osrs243(void);

/* --- lookup ------------------------------------------------------------- */

/**
 * Profile by name, matching the manifest/CLI vocabulary: "lc254", "lc245_2",
 * "osrs230", "osrs239", "osrs184" (stock), "kronos" / "osrs184_kronos", "rs377",
 * "530", "643", "rs643_void", "727".
 * Returns false and leaves *out untouched when the name is unknown.
 */
bool
RSCache_ProfileByName(
    const char* name,
    struct RSCache* out);

/**
 * Profile from a fully stated identity.
 *
 * The four fields are authoritative and returned verbatim. The revision registry
 * is consulted only for `codec[]` pins on an exact (game, epoch, revision)
 * match — there is no nearest-lower borrow and no guessing. Quirks from the
 * caller override the registry row when both are present.
 */
struct RSCache
RSCache_ProfileForIdentity(
    int game,
    int epoch,
    int revision,
    uint32_t quirks);

#endif
