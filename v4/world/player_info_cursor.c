#include "world/player_info_cursor.h"

#include "streams/rsprot_info.h"

#include <assert.h>

void
PlayerInfoCursor_Init(
    struct PlayerInfoCursor* c,
    int const* players,
    int player_count)
{
    assert(c);
    assert(players);
    assert(player_count >= 0);
    c->players = players;
    c->player_count = player_count;
    c->in_view_count = 0;
    c->player = -1;
}

int
PlayerInfoCursor_ReadEntry(
    struct PlayerInfoCursor* c,
    struct RsprotInfoOp const* entry)
{
    int value;

    assert(c);
    assert(entry);
    value = (int)entry->value;
    switch( entry->kind )
    {
    case RSPROT_OP_COUNT_RESET:
        c->in_view_count = 0;
        break;
    case RSPROT_OP_ADD_OLD:
    case RSPROT_OP_ADD_NEW:
        c->player = value;
        if( entry->kind == RSPROT_OP_ADD_OLD )
            c->player = value < c->player_count ? c->players[value] : -1;
        if( c->in_view_count < PLAYER_INFO_MAX_PLAYERS )
            c->in_view[c->in_view_count++] = c->player;
        break;
    case RSPROT_OP_SET_EXT:
        c->player = value < c->in_view_count ? c->in_view[value] : -1;
        break;
    case RSPROT_OP_SET_LOCAL_PLAYER:
    case RSPROT_OP_CLEAR_OLD:
        c->player = -1;
        break;
    default:
        break;
    }
    return c->player;
}
