#ifndef V4_PLATFORM_POST_H
#define V4_PLATFORM_POST_H

/* One text to one web address, a step a frame: it waits for nothing but the name of a host that is
 * not a number, once. What does not arrive is lost. */
#include <stdbool.h>

struct Post;

/* `address`: http://host[:port]/path. Anything else is said, and nothing is sent: NULL. */
struct Post*
Post_New(
    char const* address,
    char const* text);
/* True: it is over, one way or the other. */
bool
Post_Step(struct Post* post);
void
Post_Free(struct Post* post); /* NULL is fine */

#endif
