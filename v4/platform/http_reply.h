#ifndef V4_PLATFORM_HTTP_REPLY_H
#define V4_PLATFORM_HTTP_REPLY_H

#include <stdbool.h>

/* The body of an HTTP answer, of which `received` bytes have come, with a 0 behind them. `closed`:
 * the server has ended the connection, so more is not to come. NULL: it is not here whole. */
char const*
HttpReply_FindBody(
    char const* reply,
    int received,
    bool closed,
    int* size);

#endif
