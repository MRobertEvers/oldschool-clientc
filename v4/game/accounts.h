#ifndef V4_GAME_ACCOUNTS_H
#define V4_GAME_ACCOUNTS_H

/*
 * SIGNING IN WITH AN ACCOUNT SERVER: a world whose manifest says `[net:boot] auth=oauth` takes no
 * password on the wire. The rules, the file and the requests are v3's (game/rs_title_accounts.h,
 * game/task_accounts_io.h), so whoever changes over stays signed in; the requests go out by the
 * platform (platform/account_server.h).
 *
 *     the first title    the file with the accounts of this machine is read, then the account
 *                        server is asked for those of the site's login. The title lists both
 *     a sign-in          first request: the password or the saved refresh token, for an access
 *                        token and a new refresh token. Second request: the access token, for a
 *                        one-time login token. With that the session begins
 *     the new token      is saved after the first request, for the old one is spent
 *     a refused token    its account is forgotten, and the form asks for the password
 *     a lost link        is taken up again by the session's own key. If the server does not know
 *                        that session any more, there is nothing to log in with: after five
 *                        attempts it is the title again, and a press of Play Now
 */

#include <stdbool.h>

struct GameCore;
struct TitleRequest;
struct ToriRS_Task;

/* NULL core->accounts: this world has no account server, and nothing of this is ever done. */
void
GameCore_OpenAccounts(struct GameCore* core);
/* At the end of the client: a refresh token that has just come is saved, because the old one is
 * not valid any more. */
void
GameCore_SavePendingToken(struct GameCore* core);
/* TITLE_FIND_ACCOUNTS, in a world with an account server: they are loaded the first time. */
struct ToriRS_Task*
CreateTask_LoadAccounts(struct GameCore* core);
/* What the player asks for on the title: TITLE_LOG_IN and the four behind it. */
void
GameCore_HandleAccountRequest(
    struct GameCore* core,
    struct TitleRequest const* asked);
/* There is one sign-in at a time: another request is ignored until it has ended. */
bool
GameCore_IsSigningIn(struct GameCore const* core);

#endif
