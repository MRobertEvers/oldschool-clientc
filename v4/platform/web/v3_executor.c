/*
 * What v3's library calls of v3's executor for a browser, which v4 does not have (io_web.c is in
 * its place): it wants to be given one, and hands it the keys of maps before revision 237, which no
 * browser of v4 plays.
 */
#include "platform/platform_web_io.h"

struct PlatformWeb_IO
{
    int nothing;
};

struct PlatformWeb_IO*
PlatformWeb_IO_New(void)
{
    static struct PlatformWeb_IO the_one;

    return &the_one;
}

void
PlatformWeb_IO_Free(struct PlatformWeb_IO* px)
{
    (void)px;
}

/* Called by platform_web_api.c, which declares it itself. */
int
PlatformWeb_MapKeyStore(
    struct PlatformWeb_IO* px,
    int square);
int
PlatformWeb_MapKeyStore(
    struct PlatformWeb_IO* px,
    int square)
{
    (void)px;
    (void)square;
    return 0;
}
