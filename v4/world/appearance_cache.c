#include "world/appearance_cache.h"

#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "streams/rsprot_info.h"

#include <assert.h>
#include <string.h>

static void
store_appearance(
    struct AppearanceCache* old,
    int player,
    struct RsprotInfoAppearance const* said)
{
    uint8_t* bytes;

    assert(said->len >= 0);
    assert(said->len <= UINT8_MAX);
    if( !old->appearances[player] )
        old->first_packet[player] = old->packet;
    bytes = ToriMem_Alloc(ToriMem_Session(), (size_t)said->len + 1);
    assert(bytes);
    bytes[0] = (uint8_t)said->len;
    memcpy(bytes + 1, said->appearance, (size_t)said->len);
    ToriMem_Free(ToriMem_Session(), old->appearances[player]);
    old->appearances[player] = bytes;
}

static void
add_speech(
    struct AppearanceCache* old,
    struct PlayerSpeech speech)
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
    struct AppearanceCache* old,
    int player,
    struct RsprotInfoChat const* chat)
{
    add_speech(
        old,
        (struct PlayerSpeech){
            .player = player,
            .packed_text = chat->data,
            .packed_size = chat->length,
            .rank = chat->type,
            .colour = chat->colour_effect >> 8,
            .effect = chat->colour_effect & 0xff,
        });
}

/* What was said before this packet of a player who comes with it, or of the local one, who is made
 * anew. NULL: `op` is about nobody new, or nothing was said. */
static uint8_t*
find_missing_appearance(
    struct AppearanceCache const* old,
    struct RsprotInfoOp const* op)
{
    uint32_t player = op->value;

    if( op->kind == RSPROT_OP_SET_LOCAL_PLAYER && old->local_player_is_new )
        player = APPEARANCE_CACHE_LOCAL_PLAYER;
    else if( op->kind != RSPROT_OP_ADD_NEW )
        return NULL;
    if( player >= APPEARANCE_CACHE_PLAYERS || old->first_packet[player] == old->packet )
        return NULL;
    return old->appearances[player];
}

static int
count_missing_appearances(
    struct AppearanceCache const* old,
    struct RsprotInfoOp const* ops,
    int count)
{
    int known = 0;

    for( int i = 0; i < count; i++ )
        known += find_missing_appearance(old, &ops[i]) != NULL;
    return known;
}

/* The list names a player by his place in one that it changes itself: as v3's
 * RS_EntityApply_PlayerInfo. */
static void
store_packet_appearances(
    struct AppearanceCache* old,
    int const* players,
    int player_count,
    struct RsprotInfoOp* ops,
    int count)
{
    int now[APPEARANCE_CACHE_PLAYERS];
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
            if( now_count < APPEARANCE_CACHE_PLAYERS )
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
            if( player < APPEARANCE_CACHE_LOCAL_PLAYER )
                store_appearance(
                    old, player < 0 ? APPEARANCE_CACHE_LOCAL_PLAYER : player, &ops[i].appearance);
            break;
        case RSPROT_OP_SAY:
            if( ops[i].say.text )
                add_speech(
                    old, (struct PlayerSpeech){ .player = player, .forced_text = ops[i].say.text });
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
insert_missing_appearances(
    struct AppearanceCache* old,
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
        uint8_t* const bytes = find_missing_appearance(old, &ops[i]);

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
AppearanceCache_CompletePacket(
    struct AppearanceCache* old,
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
    store_packet_appearances(old, players, player_count, *ops, count);
    known = count_missing_appearances(old, *ops, count);
    if( known > 0 )
    {
        count = insert_missing_appearances(old, *ops, count, known);
        *ops = old->ops;
    }
    old->local_player_is_new = false;
    return count;
}

/* One for each session with a 2004 server. */
struct AppearanceCache*
AppearanceCache_New(void)
{
    struct AppearanceCache* const old = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*old));

    assert(old);
    return old;
}

void
AppearanceCache_HandleWorldReset(struct AppearanceCache* old)
{
    assert(old);
    old->local_player_is_new = true;
}

void
AppearanceCache_Free(struct AppearanceCache* old)
{
    if( !old )
        return;
    for( int i = 0; i < APPEARANCE_CACHE_PLAYERS; i++ )
        ToriMem_Free(ToriMem_Session(), old->appearances[i]);
    ToriMem_Free(ToriMem_Session(), old->ops);
    ToriMem_Free(ToriMem_Session(), old->speeches);
    ToriMem_Free(ToriMem_Session(), old);
}
