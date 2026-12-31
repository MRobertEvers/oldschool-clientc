#ifndef UI_IFSTORE_H
#define UI_IFSTORE_H

#include "datatypes/dat1_config_component.h"

#include <stddef.h>
#include <stdint.h>

/*
 * ifstore: the dat1 interface definitions, kept ENCODED.
 *
 * The interface archive's "data" file is kept as it came out of the jagfile
 * (LostCity 289: 0.49 MB), with one uint32 per component id locating its
 * record and a table of which components each interface holds. A definition
 * is read when an interface opens, into an IfDef the caller fills on its own
 * stack -- a few hundred bytes of byte reads, the work the reference client
 * does for every component at boot -- instead of keeping all ~12,000 decoded
 * for the session (2.95 MB as RSCache_Dat1ConfigComponentList).
 *
 * The store reads both record variants (RSCache_Dat1ConfigComponentForm:
 * component_jag_v1 for rev 225, component_jag_v2 for 245.2 / 254 / 289); it
 * is told which at creation.
 */

typedef struct IfStore IfStore;

/** One definition, decoded in place: rscache's zero-heap record view. Its
 *  strings, children and scripts point into the store's bytes and are valid
 *  while the store is. */
typedef struct RSCache_Dat1ComponentView IfDef;

/** Index `len` bytes of an interfaces "data" file in record variant
 *  `form`, keeping a copy of the bytes. */
IfStore*
IfStore_NewDat1(
    const uint8_t* data,
    size_t len,
    const struct RSCache_Dat1ComponentForm* form);

void
IfStore_Free(IfStore* store);

/** The archive's declared component count: ids are 0 .. count-1. */
int
IfStore_Count(const IfStore* store);

/** Whether component `id` has a record (a declared id can have none). */
int
IfStore_Has(
    const IfStore* store,
    int id);

/**
 * The components interface `iface` holds (every record its 65535 preamble
 * set as their layer, the root itself included), as a range of
 * IfStore_Member indices in stream order. Returns 0 with an empty range when
 * no record names `iface` as its layer.
 */
int
IfStore_ChildRange(
    const IfStore* store,
    int iface,
    int* first,
    int* count);

/** The component id at member index `index` (IfStore_ChildRange). */
int
IfStore_Member(
    const IfStore* store,
    int index);

/** Decode component `id` (IfStore_Has) into `out`. No heap. */
void
IfStore_Decode(
    const IfStore* store,
    int id,
    IfDef* out);

/** A definition string, copied and terminated into `buf` (cut at cap - 1
 *  bytes); "" when the definition has none. Returns `buf`. */
char*
IfDef_StrCopy(
    struct RSCache_Dat1ComponentStr str,
    char* buf,
    size_t cap);

/** Bytes the store holds (its copy of the data and its tables). */
size_t
IfStore_Bytes(const IfStore* store);

#endif
