#ifndef V4_PLATFORM_HTTP_GET_H
#define V4_PLATFORM_HTTP_GET_H

/*
 * One file from a server by HTTP. It never waits:
 *
 *     get = HttpGet_New(host, port, "/title123");
 *     while( !HttpGet_Step(get) )       now and then
 *         ...
 *     HttpGet_TakeBody(get, &size)      NULL: there was none
 */
#include <stdbool.h>

struct HttpGet;

struct HttpGet*
HttpGet_New(
    char const* host,
    int port,
    char const* path);
void
HttpGet_Free(struct HttpGet* get); /* NULL is fine */

/* True: it is over, well or not. */
bool
HttpGet_Step(struct HttpGet* get);
/* Of an answer with the code 200: ToriMem_Process's, the caller's from here on. */
char*
HttpGet_TakeBody(
    struct HttpGet* get,
    int* size);

#endif
