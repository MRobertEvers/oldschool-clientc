#include "world/appearance_cache.h"

#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "streams/rsprot_info.h"
#include "world/player_info_cursor.h"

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

static void
store_packet_appearances(
    struct AppearanceCache* old,
    int const* players,
    int player_count,
    struct RsprotInfoOp const* ops,
    int count)
{
    struct PlayerInfoCursor cursor;

    PlayerInfoCursor_Init(&cursor, players, player_count);
    for( int i = 0; i < count; i++ )
    {
        int const player = PlayerInfoCursor_ReadEntry(&cursor, &ops[i]);

        if( ops[i].kind == RSPROT_OP_APPEARANCE && player < APPEARANCE_CACHE_LOCAL_PLAYER )
            store_appearance(
                old, player < 0 ? APPEARANCE_CACHE_LOCAL_PLAYER : player, &ops[i].appearance);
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
    ToriMem_Free(ToriMem_Session(), old);
}
