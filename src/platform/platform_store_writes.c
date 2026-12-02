/*
 * Have the game thread's writes into the persisted store landed where a
 * worker reads? (platform/platform_worker_io.h, the game thread's side.)
 *
 *   browser  the page's IndexedDB write queue (web/torirs_idb.js
 *            writeSerials, through PlatformWeb_StoreWriteSerial): a group
 *            the game thread fetched is queued, committed in batches, and
 *            only then seen by the worker's own connection.
 *   native   a write lands before it returns: the JS5 client's
 *            RSCache_Dat2DiskWriteArchiveTo writes the group's sectors and
 *            then its idx record on this thread, and the worker's unbuffered
 *            handles read the file system; every mark has landed.
 *
 * Linked into the client only (the worker module has no game thread).
 */
#include "platform/platform_worker_io.h"

#if defined(__EMSCRIPTEN__)
#include "platform/platform_web_io.h"

uint32_t
ToriPlatform_StoreWriteMark(void)
{
    uint32_t committed = 0;

    return PlatformWeb_StoreWriteSerial(&committed);
}

int
ToriPlatform_StoreWritesLanded(uint32_t mark)
{
    uint32_t committed = 0;

    (void)PlatformWeb_StoreWriteSerial(&committed);
    return committed >= mark;
}

void
ToriPlatform_StoreFlushWrites(void)
{
    PlatformWeb_StoreFlush();
}
#else
uint32_t
ToriPlatform_StoreWriteMark(void)
{
    return 0;
}

int
ToriPlatform_StoreWritesLanded(uint32_t mark)
{
    (void)mark;
    return 1;
}

void
ToriPlatform_StoreFlushWrites(void)
{
}
#endif
