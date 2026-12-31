#ifndef V4_PLATFORM_ACCOUNT_SERVER_H
#define V4_PLATFORM_ACCOUNT_SERVER_H

/*
 * THE ACCOUNT SERVER, for an item of v3's account Tasks (game/task_accounts_io.h): a SCRIPT called
 * `auth/<endpoint>` that lends the form to be sent. As v3's executor does it (platform_x_io.c), but
 * nobody waits: the item is IO_IN_PROGRESS until the answer is here, or it is clear that none
 * comes.
 *
 * By http alone, so for a server on this machine or its network. A real world's is behind https.
 */
#include <stdbool.h>

struct AccountServer;
struct ToriRS_IOItem;

/* `url`: http://host:port. NULL: there is none, and each item is refused. `ticket`: of the gate in
 * front of it, NULL without one. Both outlive it. */
struct AccountServer*
AccountServer_New(
    char const* url,
    char const* ticket);
void
AccountServer_Free(struct AccountServer* a); /* NULL is fine */
/* False: it is not for it. Else it has its answer, or is IO_IN_PROGRESS and to be offered again. */
bool
AccountServer_HandleRequest(
    struct AccountServer* a,
    struct ToriRS_IOItem* item);

#endif
