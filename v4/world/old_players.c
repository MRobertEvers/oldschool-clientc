#include "world/old_players.h"

#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "streams/rsprot_info.h"

#include <assert.h>
#include <string.h>

static void
keep(
    struct OldPlayers* old,
    int player,
    struct RsprotInfoAppearance const* said)
{
    uint8_t* bytes;

    assert(said->len >= 0);
    assert(said->len <= UINT8_MAX);
    if( !old->bytes[player] )
        old->since[player] = old->packet;
    bytes = ToriMem_Alloc(ToriMem_Session(), (size_t)said->len + 1);
    assert(bytes);
    bytes[0] = (uint8_t)said->len;
    memcpy(bytes + 1, said->appearance, (size_t)said->len);
    ToriMem_Free(ToriMem_Session(), old->bytes[player]);
    old->bytes[player] = bytes;
}

static void
add_speech(
    struct OldPlayers* old,
    struct OldPlayerSpeech speech)
{
    if( old->speech_count == old->speech_capacity )
    {
        old->speech_capacity = old->speech_capacity ? old->speech_capacity * 2 : 8;
        old->speeches = ToriMem_Realloc(
            ToriMem_Session(),
            old->speeches,
            (size_t)old->speech_capacity * sizeof(*old->speeches));
        assert(old->speeches);
    }
    old->speeches[old->speech_count++] = speech;
}

static void
add_public_chat(
    struct OldPlayers* old,
    int player,
    struct RsprotInfoChat const* chat)
{
    add_speech(
        old,
        (struct OldPlayerSpeech){
            .player = player,
            .packed_text = chat->data,
            .packed_size = chat->length,
            .rank = chat->type,
            .colour = chat->colour_effect >> 8,
            .effect = chat->colour_effect & 0xff,
        });
}

/* What was said of a newcomer before this packet. NULL: he is none, or it was nothing. */
static uint8_t*
known_of(
    struct OldPlayers const* old,
    struct RsprotInfoOp const* op)
{
    if( op->kind != RSPROT_OP_ADD_NEW || op->value >= OLD_PLAYERS_MOST ||
        old->since[op->value] == old->packet )
        return NULL;
    return old->bytes[op->value];
}

static int
count_known(
    struct OldPlayers const* old,
    struct RsprotInfoOp const* ops,
    int count)
{
    int known = 0;

    for( int i = 0; i < count; i++ )
        known += known_of(old, &ops[i]) != NULL;
    return known;
}

/* The list names a player by his place in one that it changes itself: as v3's
 * RS_EntityApply_PlayerInfo. */
static void
read_all(
    struct OldPlayers* old,
    int const* players,
    int player_count,
    struct RsprotInfoOp* ops,
    int count)
{
    int now[OLD_PLAYERS_MOST];
    int now_count = 0;
    int player = -1; /* the one that is spoken of. -1: he himself */

    for( int i = 0; i < count; i++ )
    {
        int const value = (int)ops[i].value;

        switch( ops[i].kind )
        {
        case RSPROT_OP_COUNT_RESET:
            now_count = 0;
            break;
        case RSPROT_OP_ADD_OLD:
        case RSPROT_OP_ADD_NEW:
            player = value;
            if( ops[i].kind == RSPROT_OP_ADD_OLD )
                player = value < player_count ? players[value] : -1;
            if( now_count < OLD_PLAYERS_MOST )
                now[now_count++] = player;
            break;
        case RSPROT_OP_SET_EXT:
            player = value < now_count ? now[value] : -1;
            break;
        case RSPROT_OP_SET_LOCAL_PLAYER:
        case RSPROT_OP_CLEAR_OLD:
            player = -1;
            break;
        case RSPROT_OP_APPEARANCE:
            if( player >= 0 && player < OLD_PLAYERS_MOST )
                keep(old, player, &ops[i].appearance);
            break;
        case RSPROT_OP_SAY:
            if( ops[i].say.text )
                add_speech(
                    old,
                    (struct OldPlayerSpeech){ .player = player, .forced_text = ops[i].say.text });
            ops[i].kind = RSPROT_OP_NONE;
            break;
        case RSPROT_OP_CHAT:
            add_public_chat(old, player, &ops[i].chat);
            ops[i].kind = RSPROT_OP_NONE;
            break;
        default:
            break;
        }
    }
}

static int
add_known(
    struct OldPlayers* old,
    struct RsprotInfoOp const* ops,
    int count,
    int known)
{
    int to = 0;

    if( old->capacity < count + known )
    {
        old->capacity = count + known;
        ToriMem_Free(ToriMem_Session(), old->ops);
        old->ops = ToriMem_Alloc(ToriMem_Session(), (size_t)old->capacity * sizeof(*old->ops));
        assert(old->ops);
    }
    for( int i = 0; i < count; i++ )
    {
        uint8_t* const bytes = known_of(old, &ops[i]);

        old->ops[to++] = ops[i];
        if( bytes )
            old->ops[to++] = (struct RsprotInfoOp){
                .kind = RSPROT_OP_APPEARANCE,
                .who = -1,
                .appearance = { .appearance = bytes + 1, .len = bytes[0] },
            };
    }
    return to;
}

int
OldPlayers_Read(
    struct OldPlayers* old,
    int const* players,
    int player_count,
    struct RsprotInfoOp** ops,
    int count)
{
    int known;

    assert(old);
    assert(players);
    assert(ops);
    old->speech_count = 0;
    if( count == 0 )
        return 0;
    assert(*ops);
    /* First what is new: then what is added is the newest that was said. */
    old->packet++;
    read_all(old, players, player_count, *ops, count);
    known = count_known(old, *ops, count);
    if( known == 0 )
        return count;
    count = add_known(old, *ops, count, known);
    *ops = old->ops;
    return count;
}

struct OldPlayers*
OldPlayers_New(void)
{
    struct OldPlayers* const old = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*old));

    assert(old);
    return old;
}

void
OldPlayers_Free(struct OldPlayers* old)
{
    if( !old )
        return;
    for( int i = 0; i < OLD_PLAYERS_MOST; i++ )
        ToriMem_Free(ToriMem_Session(), old->bytes[i]);
    ToriMem_Free(ToriMem_Session(), old->ops);
    ToriMem_Free(ToriMem_Session(), old->speeches);
    ToriMem_Free(ToriMem_Session(), old);
}
