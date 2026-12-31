#ifndef V4_PLATFORM_HTTP_POST_H
#define V4_PLATFORM_HTTP_POST_H

/* One text to one web address, and what that answers, a step a frame: it waits for nothing but the
 * name of a host that is not a number, once. What does not arrive is lost. No TLS: http alone. */
#include <stdbool.h>

struct HttpPost;

/* `address`: http://host[:port]/path. Anything else is said, and nothing is sent: NULL. `cookie`:
 * the whole header's value; NULL: none. */
struct HttpPost*
HttpPost_New(
    char const* address,
    char const* type, /* of the text */
    char const* cookie,
    char const* text);
/* True: it is over, one way or the other. It has v3's patience (platform_x_http.c): 5 s for the
 * connection, and 10 s for the next bytes. */
bool
HttpPost_Step(struct HttpPost* post);
/* All that came, so far: a line that says how it went, and the rest. "": nothing did. */
char const*
HttpPost_GetReply(struct HttpPost const* post);
/* Of one that is over: the answer itself, whatever that line says. NULL: none came, or not all of
 * it. */
char const*
HttpPost_GetBody(
    struct HttpPost const* post,
    int* size);
void
HttpPost_Free(struct HttpPost* post); /* NULL is fine */

#endif
