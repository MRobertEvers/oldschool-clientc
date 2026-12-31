#ifndef V4_PLATFORM_HOST_ADDRESS_H
#define V4_PLATFORM_HOST_ADDRESS_H

#include <stdbool.h>
#include <stddef.h>

/* Looks the name in `host` up, and writes its IPv4 address there in digits ("192.168.1.150"). Waits
 * for the answer. False: there is none, and `host` is as it was. */
bool
HostAddress_ResolveName(
    char* host,
    size_t size);

#endif
