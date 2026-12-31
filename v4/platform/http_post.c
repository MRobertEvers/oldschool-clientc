#include "platform/http_post.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/platform_window.h"
#include "platform/sockstream.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PATIENCE_MS 20000

struct HttpPost
{
    struct SockStream* stream;
    bool connected;
    char* text;
    int size;
    int sent;
    uint64_t began_ms;
};

struct HttpPost*
HttpPost_New(
    char const* address,
    char const* text)
{
    struct HttpPost* post;
    char host[256];
    char path[256] = "/";
    int port = 80;
    size_t size;

    assert(address);
    assert(text);
    if( sscanf(address, "http://%255[^:/]:%d%255s", host, &port, path) < 2 &&
        sscanf(address, "http://%255[^:/]%255s", host, path) < 1 )
    {
        TORIRS_ERR("torirs4: --report-to %s: http://host:port/path\n", address);
        return NULL;
    }
    post = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*post));
    assert(post);
    size = strlen(text) + sizeof(host) + sizeof(path) + 256;
    post->text = ToriMem_Alloc(ToriMem_Process(), size);
    assert(post->text);
    post->size = snprintf(
        post->text,
        size,
        "POST %s HTTP/1.1\r\nHost: %s:%d\r\nContent-Type: text/plain\r\nContent-Length: "
        "%zu\r\nConnection: close\r\n\r\n%s",
        path,
        host,
        port,
        strlen(text),
        text);
    post->began_ms = PlatformWindow_Ticks64();
    post->stream = sockstream_new();
    assert(post->stream);
    sockstream_connect(post->stream, host, port, PATIENCE_MS / 1000);
    return post;
}

bool
HttpPost_Step(struct HttpPost* post)
{
    char answer[64];
    int count;

    assert(post);
    if( PlatformWindow_Ticks64() - post->began_ms > PATIENCE_MS )
        return true;
    if( !post->connected )
    {
        int const now = sockstream_poll_connect(post->stream);

        post->connected = now == SOCKSTREAM_CONNECT_SUCCESS;
        return now == SOCKSTREAM_CONNECT_FAILED;
    }
    if( post->sent < post->size )
    {
        count = sockstream_send(post->stream, post->text + post->sent, post->size - post->sent);
        post->sent += count > 0 ? count : 0;
        return false;
    }
    if( !sockstream_recv_waits(post->stream) )
        return false;
    count = sockstream_recv(post->stream, answer, sizeof(answer) - 1);
    answer[count > 0 ? count : 0] = '\0';
    TORIRS_REPORT(
        "torirs4: the report of that run was sent: %.*s\n", (int)strcspn(answer, "\r\n"), answer);
    return true;
}

void
HttpPost_Free(struct HttpPost* post)
{
    if( !post )
        return;
    sockstream_close(post->stream);
    sockstream_free(post->stream);
    ToriMem_Free(ToriMem_Process(), post->text);
    ToriMem_Free(ToriMem_Process(), post);
}
