/* platform/mouse_scale.h is about SDL. v3's window for Windows has the mouse in its own pixels. */
#include "platform/mouse_scale.h"

#include <assert.h>

void
MouseScale_Begin(struct PlatformWindow* window)
{
    assert(window);
}

void
MouseScale_End(struct PlatformWindow* window)
{
    assert(window);
}
