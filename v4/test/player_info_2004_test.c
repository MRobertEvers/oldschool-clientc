/*
 * What a PLAYER_INFO of 2004 leaves to the client: how a player looks who comes back into sight,
 * and what is said in it:
 * `make -C v4 test-old_player_info`.
 */
#include "game/chat_lines_2004.h"
#include "game/core.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "streams/rsprot_info.h"
#include "world/appearance_cache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

#define OP(what, number)                                                                           \
    (struct RsprotInfoOp)                                                                          \
    {                                                                                              \
        .kind = (what), .who = -1, .value = (number)                                               \
    }
#define LOOKS(text)                                                                                \
    (struct RsprotInfoOp)                                                                          \
    {                                                                                              \
        .kind = RSPROT_OP_APPEARANCE, .who = -1, .appearance = {                                   \
            .appearance = (uint8_t const*)(text),                                                  \
            .len = (int)strlen(text)                                                               \
        }                                                                                          \
    }
#define SAYS(words)                                                                                \
    (struct RsprotInfoOp)                                                                          \
    {                                                                                              \
        .kind = RSPROT_OP_SAY, .who = -1, .say = {.text = (words) }                                \
    }

static bool
is_look(
    struct RsprotInfoOp const* op,
    char const* text)
{
    return op->kind == RSPROT_OP_APPEARANCE && op->appearance.len == (int)strlen(text) &&
           memcmp(op->appearance.appearance, text, strlen(text)) == 0;
}

/* Of it only what is said is used here. */
static struct GameCore g_core;

int
main(void)
{
    struct PlayerSpeeches const* const said = &g_core.player_speeches;
    struct AppearanceCache* old;
    struct RsprotInfoOp* ops;
    int const none[1] = { -1 };
    int const both[2] = { 5, 9 };
    int const one[1] = { 5 };
    static uint8_t const packed[2] = { 1, 2 };
    struct RsprotInfoOp chat[] = {
        { .kind = RSPROT_OP_ADD_OLD, .who = -1, .value = 1                               },
        { .kind = RSPROT_OP_CHAT,
         .who = -1,
         .chat = { .colour_effect = 3 << 8 | 2, .type = 1, .length = 2, .data = packed } },
    };
    /* Two come; of the second it is said how he old, and of himself. */
    struct RsprotInfoOp come[] = {
        OP(RSPROT_OP_SET_LOCAL_PLAYER, 0), OP(RSPROT_OP_COUNT_RESET, 0),
        OP(RSPROT_OP_ADD_NEW, 5),          OP(RSPROT_OP_ADD_NEW, 9),
        OP(RSPROT_OP_SET_LOCAL_PLAYER, 0), LOOKS("himself"),
        OP(RSPROT_OP_SET_EXT, 1),          LOOKS("a hat"),
    };
    /* He goes, and the other one has news. */
    struct RsprotInfoOp go[] = {
        OP(RSPROT_OP_COUNT_RESET, 2), OP(RSPROT_OP_ADD_OLD, 0), OP(RSPROT_OP_CLEAR_OLD, 1),
        OP(RSPROT_OP_SET_EXT, 0),     LOOKS("shoes"),
    };
    struct RsprotInfoOp back[] = {
        OP(RSPROT_OP_COUNT_RESET, 1),
        OP(RSPROT_OP_ADD_OLD, 0),
        OP(RSPROT_OP_ADD_NEW, 9),
        OP(RSPROT_OP_DELTA_XZ, 0),
    };
    struct RsprotInfoOp back_in_another[] = {
        OP(RSPROT_OP_COUNT_RESET, 0),
        OP(RSPROT_OP_ADD_NEW, 9),
        OP(RSPROT_OP_SET_EXT, 0),
        LOOKS("a crown"),
    };
    /* What a server says first after a lost link was resumed: nothing of how the player looks. */
    struct RsprotInfoOp resumed[] = {
        OP(RSPROT_OP_COUNT_RESET, 0),
        OP(RSPROT_OP_SET_LOCAL_PLAYER, 0),
        OP(RSPROT_OP_DELTA_XZ, 0),
    };
    struct RsprotInfoOp speak[] = {
        OP(RSPROT_OP_COUNT_RESET, 2),
        OP(RSPROT_OP_SET_LOCAL_PLAYER, 0),
        SAYS("One"),
        OP(RSPROT_OP_ADD_OLD, 0),
        OP(RSPROT_OP_ADD_OLD, 1),
        OP(RSPROT_OP_SET_EXT, 1),
        SAYS("Two"),
    };

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    old = AppearanceCache_New();
    ops = come;
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 8) == 8);
    CHECK(ops == come);
    ops = go;
    CHECK(AppearanceCache_CompletePacket(old, both, 2, &ops, 5) == 5);
    CHECK(ops == go);

    ops = back;
    CHECK(AppearanceCache_CompletePacket(old, one, 1, &ops, 4) == 5);
    CHECK(ops[2].kind == RSPROT_OP_ADD_NEW && ops[2].value == 9);
    CHECK(is_look(&ops[3], "a hat"));
    CHECK(ops[4].kind == RSPROT_OP_DELTA_XZ);
    printf("ok   he looks as he did when he was last in sight\n");

    ops = back_in_another;
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 4) == 5);
    CHECK(is_look(&ops[2], "a crown"));
    CHECK(is_look(&ops[4], "a crown"));
    ops = &back[2];
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 1) == 2);
    CHECK(is_look(&ops[1], "a crown"));
    ops = &come[2];
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 1) == 2);
    CHECK(is_look(&ops[1], "shoes"));
    printf("ok   the newest is kept\n");

    GameCore_TakePlayerSpeeches(&g_core, both, 2, speak, 7);
    CHECK(said->count == 2);
    CHECK(said->items[0].player == -1 && strcmp(said->items[0].forced_text, "One") == 0);
    CHECK(said->items[1].player == 9 && strcmp(said->items[1].forced_text, "Two") == 0);
    CHECK(speak[2].kind == RSPROT_OP_NONE && speak[6].kind == RSPROT_OP_NONE);
    GameCore_TakePlayerSpeeches(&g_core, both, 2, &back[3], 1);
    CHECK(said->count == 0);
    GameCore_TakePlayerSpeeches(&g_core, both, 2, chat, 2);
    CHECK(said->count == 1);
    CHECK(said->items[0].player == 9 && !said->items[0].forced_text);
    CHECK(said->items[0].packed_text == packed && said->items[0].packed_size == 2);
    CHECK(said->items[0].rank == 1);
    CHECK(said->items[0].colour == 3 && said->items[0].effect == 2);
    CHECK(chat[1].kind == RSPROT_OP_NONE); /* v3 would show it as it came */
    PlayerSpeeches_Free(&g_core.player_speeches);
    printf("ok   what is said, by whom, and once\n");

    ops = resumed;
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 3) == 3);
    CHECK(ops == resumed);
    AppearanceCache_HandleWorldReset(old);
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 3) == 4);
    CHECK(ops[1].kind == RSPROT_OP_SET_LOCAL_PLAYER);
    CHECK(is_look(&ops[2], "himself"));
    CHECK(ops[3].kind == RSPROT_OP_DELTA_XZ);
    ops = resumed;
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 3) == 3);
    printf("ok   the local player looks as before when a session was resumed, and is told once\n");

    AppearanceCache_Free(old);
    old = AppearanceCache_New();
    AppearanceCache_HandleWorldReset(old);
    ops = resumed;
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 3) == 3);
    ops = &back[2];
    CHECK(AppearanceCache_CompletePacket(old, none, 0, &ops, 1) == 1);
    AppearanceCache_Free(old);
    printf("old_player_info: PASS\n");
    return 0;
}
