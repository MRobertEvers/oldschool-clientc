/* Where a screenshot is kept in a browser: with the player's other files. */
#include "platform/screenshot.h"
#include "platform/web/browser_reads.h"

bool
Screenshot_SaveFile(
    char const* path,
    void const* png,
    int size)
{
    BrowserReads_SaveScreenshot(path, png, size);
    return true;
}
