#include "platform/http_reply.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* What stands behind "Content-Length:", in capitals or not. NULL: the server has not said it. */
static char const*
find_content_length(
    char const* reply,
    char const* end)
{
    static char const k_name[] = "\r\nContent-Length:";

    for( char const* at = reply; at < end; at++ )
        if( strncasecmp(at, k_name, sizeof(k_name) - 1) == 0 )
            return at + sizeof(k_name) - 1;
    return NULL;
}

char const*
HttpReply_FindBody(
    char const* reply,
    int received,
    bool closed,
    int* size)
{
    char const* const end = strstr(reply, "\r\n\r\n");
    char const* length;

    assert(size);
    if( strncmp(reply, "HTTP/1.", 7) != 0 || !end )
        return NULL;
    length = find_content_length(reply, end);
    received -= (int)(end + 4 - reply);
    *size = length ? atoi(length) : received;
    return *size >= 0 && *size <= received && (length || closed) ? end + 4 : NULL;
}
