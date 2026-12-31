#ifndef V4_PLAYERDATA_FRIENDS_H
#define V4_PLAYERDATA_FRIENDS_H

/*
 * Friends, ignored players, and what the player lets in of the chat. Names are compared as the
 * server does: without regard to case, and a space is an underscore.
 *
 * The packets with these lists have rules of v3's (RS_ServerState_Apply), and those of a script are
 * v3's ops: both write into v3's struct. In 2004 the client changes the lists itself.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct PlayerData;
struct RS_Social;

struct RS_Social const*
PlayerData_GetFriends(struct PlayerData const* data);
bool
PlayerData_IsFriend(
    struct PlayerData const* data,
    char const* name);
bool
PlayerData_IsIgnored(
    struct PlayerData const* data,
    char const* name);
/* The friend's name as the list has it. NULL: no friend, or not in the game. */
char const*
PlayerData_FindOnlineFriend(
    struct PlayerData const* data,
    char const* name);
/* Until then there is nothing to add to. */
bool
PlayerData_IsFriendListLoaded(struct PlayerData const* data);
/* For the servers that never say it. */
void
PlayerData_MarkFriendListLoaded(struct PlayerData* data);
/* Another player logs in: both lists. */
void
PlayerData_ForgetFriends(struct PlayerData* data);
/* As in 2004: who is on `own_world` comes first, then who is on another, else as they came. */
void
PlayerData_OrderFriendsByWorld(
    struct PlayerData* data,
    int own_world);

/* ---- a name that the player types or chooses, in 2004 ---- */

enum NameListAnswer
{
    NAME_ADDED,
    NAME_LIST_IS_FULL,
    NAME_IS_FRIEND, /* so it is on the list already, or has to go from the other one first */
    NAME_IS_IGNORED,
    NAME_IS_OWN /* nothing is said of it */
};
enum NameListAnswer
PlayerData_AddFriend2004(
    struct PlayerData* data,
    char const* name,
    char const* own_name,
    bool is_member);
enum NameListAnswer
PlayerData_AddIgnored2004(
    struct PlayerData* data,
    char const* name);
/* False: it was not on the list. */
bool
PlayerData_RemoveFriend(
    struct PlayerData* data,
    char const* name);
bool
PlayerData_RemoveIgnored(
    struct PlayerData* data,
    char const* name);

/* ---- the chat ---- */

/* The server sends a private message a second time when it is not sure that it came. */
bool
PlayerData_HasSeenMessage(
    struct PlayerData const* data,
    int64_t message);
void
PlayerData_RememberMessage(
    struct PlayerData* data,
    int64_t message);
/* The next "X has logged in." or "... out." that is due at this client cycle. False: none is. */
bool
PlayerData_TakeFriendNotice(
    struct PlayerData* data,
    int cycle,
    char* text,
    size_t size);

enum ChatFilterMode /* the server's numbers */
{
    CHAT_FILTER_ON,
    CHAT_FILTER_FRIENDS,
    CHAT_FILTER_OFF,
    CHAT_FILTER_HIDE /* of the public chat: over the heads, and not in the chat box */
};
/* `filter`: enum RS_UIChatFilter (game/rs_ui_slots.h). */
int
PlayerData_GetChatFilter(
    struct PlayerData const* data,
    int filter);
void
PlayerData_SetChatFilter(
    struct PlayerData* data,
    int filter,
    int mode);
/* The mode that a click on the filter's button turns to. */
int
PlayerData_GetNextChatFilter(
    struct PlayerData const* data,
    int filter);
/* Over the head of who says it, by the filter of the public chat. */
bool
PlayerData_IsSpeechShown(
    struct PlayerData const* data,
    char const* speaker);

#endif
