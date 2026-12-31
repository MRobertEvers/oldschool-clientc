/*
 * The clipboard in a browser. A page may write to it while it answers the player's own key, and may
 * not simply read it: it is given what is pasted, in an event that comes with Ctrl+V (hands.js).
 */
#include "platform/platform_clipboard.h"
#include "platform/web/browser_page.h"

#include <assert.h>

int
PlatformClipboard_SetText(char const* text)
{
    assert(text);
    BrowserPage_CopyText(text);
    return 1;
}

int
PlatformClipboard_GetText(
    char* out,
    size_t out_size)
{
    assert(out);
    assert(out_size > 0);
    return BrowserPage_TakePastedText(out, (int)out_size);
}
