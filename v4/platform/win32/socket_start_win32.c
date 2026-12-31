#include "platform/socket_start.h"
#include "platform/sockstream.h"

#include <assert.h>

/* Winsock makes no socket before WSAStartup. It is given back with the process. */
void
Sockets_StartLibrary(void)
{
    int const failed = sockstream_init();

    assert(!failed);
    (void)failed;
}
