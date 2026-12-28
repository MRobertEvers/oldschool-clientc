#ifndef SRC_DEVSTORE_DEVSTORE_SCRIPTS_H
#define SRC_DEVSTORE_DEVSTORE_SCRIPTS_H

/*
 * The scripts manifest of a generation (devstore.h, DEVSTORE_SCRIPTS_MANIFEST_
 * INDEX): the writing half, for the build service's publish, materialize and
 * the verifier. The reading half (DevStore_ScriptsManifestUnit / Text) is
 * declared in devstore.h; both are devstore_scripts.c, which links rscache.
 *
 * The index holds one group per compile unit, named by the unit's path as
 * its `unit` row spells it (the reference table's name hash: djb2, as every
 * named group), whose one file is the unit's rows: its `unit` row, then its
 * `script` rows ascending by id. One more group, named DEVSTORE_SCRIPTS_HEAD_
 * NAME (name hash 0), holds the head rows (`torirs-script-pack` .. `input`)
 * and then the `retired` rows. That is exactly what the resident compiler
 * answers per build (ssc_service.h: SSC_ServiceResult's `units` and
 * `head_text`), so a publish hands over what moved and nothing else.
 *
 * The group ids are the publisher's: it keeps each name's id from the
 * previous generation's reference table and gives a new name the next free
 * one. A reader finds a unit by its name hash and checks the path in its
 * `unit` row, so ids carry no meaning.
 *
 * The whole manifest text (byte for byte sscompile's pack.manifest) is the
 * groups joined (DevStore_ScriptsManifestJoin): the head rows, the unit rows
 * in path order, then every `script` and `retired` row in id order.
 */

#include "devstore.h"

#include <stddef.h>
#include <stdint.h>

/** The name of the group that is not a unit's (name hash 0). */
#define DEVSTORE_SCRIPTS_HEAD_NAME ""

/** One unit's group as a publish takes it: the unit path (its `unit` row's
 *  spelling) and its rows, or NULL rows for a unit that is gone. The same
 *  layout as ssc_service.h's SSC_ServiceUnitRows. */
struct DevStore_ScriptsUnit
{
    const char* path;
    const char* text;
    size_t length;
};

/** A group's name hash: djb2 of `name` (RSCache_ArchiveNameHashDat2); 0 for
 *  DEVSTORE_SCRIPTS_HEAD_NAME. */
int32_t
DevStore_ScriptsGroupNameHash(const char* name);

/**
 * One group's stored bytes (the idx-record bytes DevStore_WriterPut takes): an
 * uncompressed container of `text` followed by the 2-byte trailer `version &
 * 0xffff` (the group's version in the index's reference table). server:content's,
 * `*out_size` bytes.
 */
uint8_t*
DevStore_ScriptsGroupEncode(
    const char* text,
    size_t length,
    int version,
    size_t* out_size);

/** The publisher's two hands: put group `name_hash` with `bytes`, or remove
 *  it. Each returns 1, or 0 to stop the publish. */
typedef int (*DevStore_ScriptsPutGroup)(void* context, int32_t name_hash, const uint8_t* bytes, size_t size);
typedef int (*DevStore_ScriptsRemoveGroup)(void* context, int32_t name_hash);

/**
 * Hand a build's moved groups to the publisher: the head group when `head` is
 * not NULL (a build whose head did not move passes NULL), then every unit in
 * `units` (put, or removed when its rows are NULL), each encoded with
 * `version`. Two units whose paths hash alike are refused (0, nothing handed
 * over), as is a unit path that hashes to 0. 1, or 0 when refused or a hand
 * returned 0.
 */
int
DevStore_ScriptsManifestPublish(
    const char* head,
    size_t head_length,
    const struct DevStore_ScriptsUnit* units,
    int unit_count,
    int version,
    DevStore_ScriptsPutGroup put,
    DevStore_ScriptsRemoveGroup remove,
    void* context);

/**
 * The manifest text from its groups' rows: `head` (the head group's text) and
 * every unit's rows (`units`, NULL rows skipped), in any order. server:content's,
 * `*out_length` bytes plus a terminator. What DevStore_ScriptsManifestText
 * returns of a generation, and what materialize writes into `inputs` file 1.
 */
char*
DevStore_ScriptsManifestJoin(
    const char* head,
    size_t head_length,
    const struct DevStore_ScriptsUnit* units,
    int unit_count,
    size_t* out_length);

#endif
