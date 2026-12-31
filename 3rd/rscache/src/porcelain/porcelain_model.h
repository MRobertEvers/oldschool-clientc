#ifndef RSCACHE_PORCELAIN_MODEL_H
#define RSCACHE_PORCELAIN_MODEL_H

/*
 * Porcelain (src/porcelain/README.md): loads AND decodes, from an open dat2
 * disk. The plumbing it calls is public; an application that loads its own
 * bytes calls that instead. Plumbing never includes this header.
 */

struct RSCache_Dat2Disk;
struct RSCache_Model;

/** Load model archive `model_id` from the models table and decode it
 *  with the disk's profile (RSCache_ModelNewDecodeProfile). The disk must
 *  have been told its profile (RSCache_Dat2DiskSetProfile; asserted). NULL,
 *  with a message, when the archive is absent. */
struct RSCache_Model*
RSCache_PorcelainModelNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int model_id);

#endif
