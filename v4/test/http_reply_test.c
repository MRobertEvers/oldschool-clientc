/* What of an HTTP answer is its body, and when it is here whole (platform/http_reply.c). */
#include "platform/http_reply.h"

#include <stdio.h>
#include <string.h>

static int g_failures;
#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                            \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* NULL: not whole. */
static char const*
find_body(
    char const* reply,
    bool closed,
    int* size)
{
    return HttpReply_FindBody(reply, (int)strlen(reply), closed, size);
}

int
main(void)
{
    char const* body;
    int size = -1;

    CHECK(!find_body("", true, &size));
    CHECK(!find_body("HTTP/1.0 200 OK\r\nContent-Length: 2\r\n", true, &size));
    CHECK(!find_body("SSH-2.0\r\n\r\nab", true, &size));
    CHECK(!find_body("HTTP/1.0 200 OK\r\nContent-Length: 3\r\n\r\nab", false, &size));
    CHECK(!find_body("HTTP/1.0 200 OK\r\nContent-Length: 3\r\n\r\nab", true, &size));
    CHECK(!find_body("HTTP/1.0 200 OK\r\nContent-Length: -1\r\n\r\nab", true, &size));
    body = find_body("HTTP/1.0 200 OK\r\ncontent-LENGTH: 2\r\nA: b\r\n\r\nabc", false, &size);
    CHECK(body && strcmp(body, "abc") == 0 && size == 2);
    /* A length that stands in the body is none. */
    CHECK(!find_body("HTTP/1.0 200 OK\r\n\r\n\r\nContent-Length: 2\r\nab", false, &size));
    body = find_body("HTTP/1.0 200 OK\r\n\r\nab", true, &size);
    CHECK(body && strcmp(body, "ab") == 0 && size == 2);
    CHECK(!find_body("HTTP/1.0 200 OK\r\n\r\nab", false, &size));
    if( g_failures == 0 )
        printf("http_reply: PASS\n");
    return g_failures != 0;
}
