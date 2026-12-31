#include "platform/http_post.h"

#include "log/torirs_log.h"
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
    RECEIVE_TIMEOUT_MS = 10000,
    MAX_REPLY_SIZE = 8192 /* an answer that is longer is none */
};

struct HttpPost
{
    struct SockStream* stream;
    bool connected;
    bool closed; /* by the other side: all that it had to say is here */
    char* text;
    int size;
    int sent;
    uint64_t moved_ms; /* the last time that something did */
    char reply[MAX_REPLY_SIZE];
    int got;
};

struct HttpPost*
HttpPost_New(
    char const* address,
    char const* type,
    char const* cookie,
    char const* text)
{
    struct HttpPost* post;
    char host[256];
    char path[256] = "/";
    int port = 80;
    size_t size;

    assert(address);
    assert(type);
    assert(text);
    if( sscanf(address, "http://%255[^:/]:%d%255s", host, &port, path) < 2 &&
        sscanf(address, "http://%255[^:/]%255s", host, path) < 1 )
    {
        TORIRS_ERR("torirs4: %s: nothing is sent but to http://host:port/path\n", address);
        return NULL;
    }
    post = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*post));
    assert(post);
    size = strlen(text) + (cookie ? strlen(cookie) : 0) + sizeof(host) + sizeof(path) + 256;
    post->text = ToriMem_Alloc(ToriMem_Process(), size);
    assert(post->text);
    post->size = snprintf(
        post->text,
        size,
        "POST %s HTTP/1.0\r\nHost: %s:%d\r\nUser-Agent: torirs\r\nAccept: application/json\r\n"
        "Content-Type: %s\r\nContent-Length: %zu\r\n%s%s%sConnection: close\r\n\r\n%s",
        path,
        host,
        port,
        type,
        strlen(text),
        cookie ? "Cookie: " : "",
        cookie ? cookie : "",
        cookie ? "\r\n" : "",
        text);
    assert(post->size < (int)size);
    post->moved_ms = PlatformWindow_Ticks64();
    post->stream = sockstream_new();
    assert(post->stream);
    sockstream_connect(post->stream, host, port, CONNECT_TIMEOUT_MS / 1000);
    return post;
}

char const*
HttpPost_GetReply(struct HttpPost const* post)
{
    assert(post);
    return post->reply;
}

char const*
HttpPost_GetBody(
    struct HttpPost const* post,
    int* size)
{
    char const* const end = strstr(post->reply, "\r\n\r\n");
    char const* const length = strcasestr(post->reply, "\r\nContent-Length:");
    bool const has_length = length && length < end;
    int received;

    assert(size);
    if( strncmp(post->reply, "HTTP/1.", 7) != 0 || !end )
        return NULL;
    received = post->got - (int)(end + 4 - post->reply);
    *size = has_length ? atoi(length + strlen("\r\nContent-Length:")) : received;
    if( *size < 0 || *size > received || (!has_length && !post->closed) )
        return NULL;
    return end + 4;
}

static bool
is_socket_error(int count)
{
    return count < 0 && count != SOCKSTREAM_ERROR_NODATA && count != SOCKSTREAM_ERROR_WOULDBLOCK;
}

bool
HttpPost_Step(struct HttpPost* post)
{
    uint64_t const now = PlatformWindow_Ticks64();
    int count;

    assert(post);
    if( now - post->moved_ms > (post->connected ? RECEIVE_TIMEOUT_MS : CONNECT_TIMEOUT_MS) )
        return true;
    if( !post->connected )
    {
        int const is = sockstream_poll_connect(post->stream);

        post->connected = is == SOCKSTREAM_CONNECT_SUCCESS;
        if( post->connected )
            post->moved_ms = now;
        return is == SOCKSTREAM_CONNECT_FAILED;
    }
    if( post->sent < post->size )
    {
        count = sockstream_send(post->stream, post->text + post->sent, post->size - post->sent);
        if( count > 0 )
            post->moved_ms = now;
        post->sent += count > 0 ? count : 0;
        return is_socket_error(count);
    }
    count = sockstream_recv(post->stream, post->reply + post->got, MAX_REPLY_SIZE - 1 - post->got);
    if( count > 0 )
    {
        post->got += count;
        post->moved_ms = now;
        return HttpPost_GetBody(post, &count) != NULL || post->got == MAX_REPLY_SIZE - 1;
    }
    post->closed = count == SOCKSTREAM_ERROR_CLOSED;
    return is_socket_error(count);
}

void
HttpPost_Free(struct HttpPost* post)
{
    if( !post )
        return;
    sockstream_close(post->stream);
    sockstream_free(post->stream);
    /* There may have been a password in the one, and a token in the other. */
    memset(post->text, 0, (size_t)post->size);
    ToriMem_Free(ToriMem_Process(), post->text);
    memset(post, 0, sizeof(*post));
    ToriMem_Free(ToriMem_Process(), post);
}
