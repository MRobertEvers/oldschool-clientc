#ifndef V4_PLATFORM_HTTP_POST_H
#define V4_PLATFORM_HTTP_POST_H

/* One text to one web address, a step a frame: it waits for nothing but the name of a host that is
 * not a number, once. What does not arrive is lost. */
#include <stdbool.h>

struct HttpPost;

/* `address`: http://host[:port]/path. Anything else is said, and nothing is sent: NULL. */
struct HttpPost*
HttpPost_New(
    char const* address,
    char const* text);
/* True: it is over, one way or the other. */
bool
HttpPost_Step(struct HttpPost* post);
void
HttpPost_Free(struct HttpPost* post); /* NULL is fine */

#endif
