#include "platform/http_get.h"

#include "mem/torirs_mem.h"
#include "platform/platform_window.h"
#include "platform/sockstream.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum
{
    CONNECT_TIMEOUT_MS = 5000,
    RECEIVE_TIMEOUT_MS = 15000,
    FIRST_BYTES = 64 * 1024
};

struct HttpGet
{
    struct SockStream* stream;
    bool connected;
    bool closed; /* by the other side: all that it had to say is here */
    char request_text[512];
    int size;
    int sent;
    uint64_t moved_ms; /* the last time that something did */
    char* reply;       /* ends with a 0 */
    int got;
    int room;
};

struct HttpGet*
HttpGet_New(
    char const* host,
    int port,
    char const* path)
{
    struct HttpGet* const get = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*get));

    assert(get);
    assert(host);
    assert(path);
    get->size = snprintf(
        get->request_text,
        sizeof(get->request_text),
        "GET %s HTTP/1.0\r\nHost: %s:%d\r\nUser-Agent: torirs\r\nConnection: close\r\n\r\n",
        path,
        host,
        port);
    assert(get->size < (int)sizeof(get->request_text));
    get->room = FIRST_BYTES;
    get->reply = ToriMem_Calloc(ToriMem_Process(), 1, (size_t)get->room + 1);
    assert(get->reply);
    get->moved_ms = PlatformWindow_Ticks64();
    get->stream = sockstream_new();
    assert(get->stream);
    sockstream_connect(get->stream, host, port, CONNECT_TIMEOUT_MS / 1000);
    return get;
}

void
HttpGet_Free(struct HttpGet* get)
{
    if( !get )
        return;
    sockstream_close(get->stream);
    sockstream_free(get->stream);
    ToriMem_Free(ToriMem_Process(), get->reply);
    ToriMem_Free(ToriMem_Process(), get);
}

/* Where it begins, and its size. False: it is not here whole. */
static bool
find_body(
    struct HttpGet const* get,
    char** body,
    int* size)
{
    char* const end = strstr(get->reply, "\r\n\r\n");
    char const* const length = strcasestr(get->reply, "\r\nContent-Length:");
    bool const has_length = length && length < end;
    int received;

    if( strncmp(get->reply, "HTTP/1.", 7) != 0 || !end )
        return false;
    *body = end + 4;
    received = get->got - (int)(*body - get->reply);
    *size = has_length ? atoi(length + strlen("\r\nContent-Length:")) : received;
    return *size >= 0 && *size <= received && (has_length || get->closed);
}

static bool
is_socket_error(int count)
{
    return count < 0 && count != SOCKSTREAM_ERROR_NODATA && count != SOCKSTREAM_ERROR_WOULDBLOCK;
}

/* All that has come. True: there is no more to wait for. */
static bool
receive_reply(
    struct HttpGet* get,
    uint64_t now)
{
    char* body;
    int size;
    int count;

    do
    {
        if( get->got == get->room )
        {
            get->room *= 2;
            get->reply = ToriMem_Realloc(ToriMem_Process(), get->reply, (size_t)get->room + 1);
            assert(get->reply);
        }
        count = sockstream_recv(get->stream, get->reply + get->got, get->room - get->got);
        if( count > 0 )
        {
            get->got += count;
            get->reply[get->got] = '\0';
            get->moved_ms = now;
        }
    } while( count > 0 );
    get->closed = count == SOCKSTREAM_ERROR_CLOSED;
    return find_body(get, &body, &size) || is_socket_error(count);
}

bool
HttpGet_Step(struct HttpGet* get)
{
    uint64_t const now = PlatformWindow_Ticks64();
    int count;

    assert(get);
    if( now - get->moved_ms > (get->connected ? RECEIVE_TIMEOUT_MS : CONNECT_TIMEOUT_MS) )
        return true;
    if( !get->connected )
    {
        int const is = sockstream_poll_connect(get->stream);

        get->connected = is == SOCKSTREAM_CONNECT_SUCCESS;
        if( get->connected )
            get->moved_ms = now;
        return is == SOCKSTREAM_CONNECT_FAILED;
    }
    if( get->sent < get->size )
    {
        count = sockstream_send(get->stream, get->request_text + get->sent, get->size - get->sent);
        get->sent += count > 0 ? count : 0;
        if( count > 0 )
            get->moved_ms = now;
        return is_socket_error(count);
    }
    return receive_reply(get, now);
}

char*
HttpGet_TakeBody(
    struct HttpGet* get,
    int* size)
{
    char const* const code = strchr(get->reply, ' ');
    char* body;
    char* taken;

    assert(get);
    assert(size);
    if( !code || atoi(code) != 200 || !find_body(get, &body, size) || *size == 0 )
        return NULL;
    taken = ToriMem_Alloc(ToriMem_Process(), (size_t)*size);
    assert(taken);
    memcpy(taken, body, (size_t)*size);
    return taken;
}
