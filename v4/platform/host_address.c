#include "platform/host_address.h"

#include <arpa/inet.h>
#include <sys/socket.h>

#include <assert.h>
#include <netdb.h>

bool
HostAddress_ResolveName(
    char* host,
    size_t size)
{
    struct addrinfo const hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo* found = NULL;
    bool written = false;

    assert(host);
    if( getaddrinfo(host, NULL, &hints, &found) == 0 && found )
        written =
            inet_ntop(
                AF_INET, &((struct sockaddr_in*)found->ai_addr)->sin_addr, host, (socklen_t)size) !=
            NULL;
    if( found )
        freeaddrinfo(found);
    return written;
}
