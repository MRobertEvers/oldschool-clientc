#include "playerdata/friends.h"

#include "game/rs_social.h"
#include "game/rs_ui_slots.h"
#include "playerdata/player_data_internal.h"

#include <assert.h>

enum
{
    LIST_SIZE_2004 = 100,
    FRIENDS_OF_MEMBER_2004 = 200
};

struct RS_Social const*
PlayerData_GetFriends(struct PlayerData const* data)
{
    assert(data);
    return &data->friends;
}

bool
PlayerData_IsFriend(
    struct PlayerData const* data,
    char const* name)
{
    assert(data);
    return RS_Social_IsFriend(&data->friends, name);
}

bool
PlayerData_IsIgnored(
    struct PlayerData const* data,
    char const* name)
{
    assert(data);
    return RS_Social_IsIgnored(&data->friends, name);
}

char const*
PlayerData_FindOnlineFriend(
    struct PlayerData const* data,
    char const* name)
{
    int friend;

    assert(data);
    friend = RS_Social_FriendIndex(&data->friends, name);
    return friend >= 0 && RS_Social_FriendWorld(&data->friends, friend) > 0
               ? data->friends.friend_name[friend]
               : NULL;
}

bool
PlayerData_IsFriendListLoaded(struct PlayerData const* data)
{
    assert(data);
    return data->friends.server_status == RS_SOCIAL_SERVER_CONNECTED;
}

void
PlayerData_MarkFriendListLoaded(struct PlayerData* data)
{
    assert(data);
    data->friends.server_status = RS_SOCIAL_SERVER_CONNECTED;
}

void
PlayerData_ForgetFriends(struct PlayerData* data)
{
    assert(data);
    RS_Social_ResetForLogin(&data->friends);
}

void
PlayerData_OrderFriendsByWorld(
    struct PlayerData* data,
    int own_world)
{
    struct RS_Social* friends;

    assert(data);
    friends = &data->friends;
    friends->node_id = own_world;
    RS_Social_SortReset(&friends->friend_sort);
    RS_Social_SortAppend(&friends->friend_sort, RS_SOCIAL_SORT_ONLINE_WORLD, true);
    RS_Social_SortAppend(&friends->friend_sort, RS_SOCIAL_SORT_ONLINE_STATUS, true);
}

/* ---- a name that the player types or chooses, in 2004 ---- */

enum NameListAnswer
PlayerData_AddFriend2004(
    struct PlayerData* data,
    char const* name,
    char const* own_name,
    bool is_member)
{
    assert(data);
    assert(name);
    assert(own_name);
    if( data->friends.friend_count >= (is_member ? FRIENDS_OF_MEMBER_2004 : LIST_SIZE_2004) )
        return NAME_LIST_IS_FULL;
    if( RS_Social_IsFriend(&data->friends, name) )
        return NAME_IS_FRIEND;
    if( RS_Social_IsIgnored(&data->friends, name) )
        return NAME_IS_IGNORED;
    if( RS_Social_SameName(name, own_name) )
        return NAME_IS_OWN;
    RS_Social_AddFriend(&data->friends, name, 0);
    return NAME_ADDED;
}

enum NameListAnswer
PlayerData_AddIgnored2004(
    struct PlayerData* data,
    char const* name)
{
    assert(data);
    assert(name);
    if( data->friends.ignore_count >= LIST_SIZE_2004 )
        return NAME_LIST_IS_FULL;
    if( RS_Social_IsIgnored(&data->friends, name) )
        return NAME_IS_IGNORED;
    if( RS_Social_IsFriend(&data->friends, name) )
        return NAME_IS_FRIEND;
    RS_Social_AddIgnore(&data->friends, name);
    return NAME_ADDED;
}

bool
PlayerData_RemoveFriend(
    struct PlayerData* data,
    char const* name)
{
    assert(data);
    return RS_Social_DelFriend(&data->friends, name);
}

bool
PlayerData_RemoveIgnored(
    struct PlayerData* data,
    char const* name)
{
    assert(data);
    return RS_Social_DelIgnore(&data->friends, name);
}

/* ---- the chat ---- */

bool
PlayerData_HasSeenMessage(
    struct PlayerData const* data,
    int64_t message)
{
    assert(data);
    return RS_Social_MessageSeen(&data->friends, message);
}

void
PlayerData_RememberMessage(
    struct PlayerData* data,
    int64_t message)
{
    assert(data);
    RS_Social_MessageRemember(&data->friends, message);
}

bool
PlayerData_TakeFriendNotice(
    struct PlayerData* data,
    int cycle,
    char* text,
    size_t size)
{
    assert(data);
    return RS_Social_TakeDueNotice(&data->friends, cycle, text, (int)size);
}

static void
assert_filter(int filter)
{
    assert(filter >= 0);
    assert(filter < RS_UI_CHAT_FILTER_COUNT);
    (void)filter;
}

int
PlayerData_GetChatFilter(
    struct PlayerData const* data,
    int filter)
{
    assert(data);
    assert_filter(filter);
    return data->chat_filters[filter];
}

void
PlayerData_SetChatFilter(
    struct PlayerData* data,
    int filter,
    int mode)
{
    assert(data);
    assert_filter(filter);
    data->chat_filters[filter] = mode;
}

int
PlayerData_GetNextChatFilter(
    struct PlayerData const* data,
    int filter)
{
    static int const k_modes[RS_UI_CHAT_FILTER_COUNT] = { [RS_UI_CHAT_FILTER_PUBLIC] = 4,
                                                          [RS_UI_CHAT_FILTER_PRIVATE] = 3,
                                                          [RS_UI_CHAT_FILTER_TRADE] = 3 };

    assert(filter != RS_UI_CHAT_FILTER_REPORT);
    return (PlayerData_GetChatFilter(data, filter) + 1) % k_modes[filter];
}

bool
PlayerData_IsSpeechShown(
    struct PlayerData const* data,
    char const* speaker)
{
    int const mode = PlayerData_GetChatFilter(data, RS_UI_CHAT_FILTER_PUBLIC);

    return mode == CHAT_FILTER_ON || mode == CHAT_FILTER_HIDE ||
           (mode == CHAT_FILTER_FRIENDS && PlayerData_IsFriend(data, speaker));
}
