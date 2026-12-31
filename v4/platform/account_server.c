#include "platform/account_server.h"

#include "game/game_host.h"
#include "io/io_item.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/http_post.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define PREFIX "auth/"

struct AccountServer
{
    char const* url;
    char const* ticket;
    /* A sign-in's, and the one for the site's login: one each at a time. NULL: free. */
    struct HttpPost* requests[2];
};

struct AccountServer*
AccountServer_New(
    char const* url,
    char const* ticket)
{
    struct AccountServer* const a = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*a));

    assert(a);
    a->url = url;
    a->ticket = ticket && ticket[0] ? ticket : NULL;
    return a;
}

void
AccountServer_Free(struct AccountServer* a)
{
    if( !a )
        return;
    HttpPost_Free(a->requests[0]);
    HttpPost_Free(a->requests[1]);
    ToriMem_Free(ToriMem_Net(), a);
}

/* NULL: there is none. */
static char const*
find_route(char const* endpoint)
{
    static char const* const routes[][2] = {
        { "token",    "/oauth/token"     },
        { "play",     "/game/play"       },
        { "revoke",   "/oauth/revoke"    },
        { "user",     "/account/players" },
        { "link",     "/account/link"    },
        { "userplay", "/account/play"    },
    };

    for( size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++ )
        if( strcmp(routes[i][0], endpoint) == 0 )
            return routes[i][1];
    return NULL;
}

/* NULL: there is nowhere to send it. */
static struct HttpPost*
start_request(
    struct AccountServer const* a,
    struct ToriRS_IOItem const* item)
{
    char const* const route = find_route(item->u.script.path + strlen(PREFIX));
    char address[512];
    char cookie[512];

    if( !route || !a->url || strncmp(a->url, "http://", 7) != 0 )
    {
        TORIRS_LOG(
            "io: no account server for '%s' (set TORIRS_AUTH_URL=http://host:port)\n",
            item->u.script.path);
        return NULL;
    }
    snprintf(address, sizeof(address), "%.*s%s", 7 + (int)strcspn(a->url + 7, "/"), a->url, route);
    if( a->ticket )
        snprintf(
            cookie,
            sizeof(cookie),
            "%s%s",
            strchr(a->ticket, '=') ? "" : "torirs_gate=",
            a->ticket);
    return HttpPost_New(
        address, "application/x-www-form-urlencoded", a->ticket ? cookie : NULL, item->data);
}

static void
finish_item(
    struct ToriRS_IOItem* item,
    struct HttpPost const* post)
{
    int size = 0;
    char const* const body = post ? HttpPost_GetBody(post, &size) : NULL;

    item->pending = IO_DONE;
    item->error_code = body ? 0 : -1;
    item->data = NULL;
    item->data_size = body ? size : 0;
    if( !body )
        return;
    item->data = ToriMem_Alloc(ToriMem_Net(), (size_t)size + 1);
    assert(item->data);
    memcpy(item->data, body, (size_t)size);
}

bool
AccountServer_HandleRequest(
    struct AccountServer* a,
    struct ToriRS_IOItem* item)
{
    int at = item->data_size;

    assert(a);
    if( item->kind != TORIRS_IOK_SCRIPT ||
        strncmp(item->u.script.path, PREFIX, strlen(PREFIX)) != 0 )
        return false;
    if( item->pending != IO_IN_PROGRESS )
    {
        struct HttpPost* const post = start_request(a, item);

        at = a->requests[0] != NULL;
        assert(!a->requests[at]);
        a->requests[at] = post;
        /* The form is the Task's own memory, but what is in an item is freed with it: so while it
         * waits there is nothing in it but the request's number. */
        item->data = NULL;
        item->data_size = at;
        item->pending = IO_IN_PROGRESS;
    }
    if( a->requests[at] && !HttpPost_Step(a->requests[at]) )
        return true;
    finish_item(item, a->requests[at]);
    HttpPost_Free(a->requests[at]);
    a->requests[at] = NULL;
    return true;
}
