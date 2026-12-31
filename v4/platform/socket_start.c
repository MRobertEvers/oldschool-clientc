#include "platform/socket_start.h"

#include <signal.h>

/* A write to a peer that is gone fails, and does not end the program. */
void
Sockets_StartLibrary(void)
{
    signal(SIGPIPE, SIG_IGN);
}
