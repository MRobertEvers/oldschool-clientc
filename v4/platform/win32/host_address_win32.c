/* As platform/host_address.c, by what Windows XP has: it has no inet_ntop. */
#include "platform/host_address.h"

#include <assert.h>
#include <string.h>
#include <winsock2.h>
#include <ws2tcpip.h>

bool
HostAddress_ResolveName(
    char* host,
    size_t size)
{
    struct addrinfo const hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo* found = NULL;
    char digits[16];
    bool written = false;

    assert(host);
    if( getaddrinfo(host, NULL, &hints, &found) == 0 && found )
        written = getnameinfo(
                      found->ai_addr,
                      (socklen_t)found->ai_addrlen,
                      digits,
                      sizeof(digits),
                      NULL,
                      0,
                      NI_NUMERICHOST) == 0 &&
                  strlen(digits) < size;
    if( found )
        freeaddrinfo(found);
    if( written )
        strcpy(host, digits);
    return written;
}
