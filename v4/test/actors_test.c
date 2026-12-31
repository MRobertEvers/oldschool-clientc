/*
 * What a PLAYER_INFO and an NPC_INFO ask, change and note (actors/actors.h): `make -C v4
 * test-actors`. On an empty map; the lists of operations are written by hand. That the rules
 * themselves are v3's is what the recordings compare.
 */
#include "actors/actors.h"
#include "features/features.h"
#include "game/rs_social.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/gameproto_revisions.h"
#include "streams/rsprot_info.h"
#include "world/actor_changes.h"
#include "world/entities.h"
#include "world/game_world.h"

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
#define COUNT(a) (int)(sizeof(a) / sizeof((a)[0]))

enum
{
    MAP_SIZE = 104,
    LOCAL_PID = 1,
    SLOT = 5,
    OUTER_TYPE = 100, /* the varps show 101 of it */
    SHOWN_TYPE = 101,
    HIDDEN_TYPE = 200 /* the varps show nothing of it */
};

static struct GameWorld* g_world;
static struct Actors* g_actors;
static struct RS_Social g_friends;
static struct ActorsRules g_rules;
static int g_question_count[4]; /* by kind */

static void
answer_questions(void)
{
    struct ActorQuestion q;

    memset(g_question_count, 0, sizeof(g_question_count));
    while( Actors_NextQuestion(g_actors, &q) )
    {
        struct ActorAnswer a = { 0 };

        g_question_count[q.kind]++;
        if( q.kind == QUESTION_SHOWN_NPC )
            a.shown = q.type == OUTER_TYPE ? SHOWN_TYPE : -1;
        else if( q.kind == QUESTION_NPC_TYPE )
        {
            CHECK(
                q.outer == OUTER_TYPE ? q.type == SHOWN_TYPE
                                      : q.type == HIDDEN_TYPE && q.outer == HIDDEN_TYPE);
            a.npc = (struct RS_EntityNpcType){
                .size = 1,
                .turn_speed = 32,
                .idle = { .readyanim = q.type },
                .name = q.type == SHOWN_TYPE ? "Cook" : "Ghost",
                .actions = { "Talk-to", "", "", "", "" }
            };
        }
        else
            a.duration = 100;
        Actors_SetAnswer(g_actors, &a);
    }
}

static void
apply_npc_info(
    struct RsprotInfoOp const* ops,
    int count)
{
    Actors_BeginNpcs(g_actors, g_world, &g_rules, WORLDVIEW_ROOT, ops, count);
    answer_questions();
    Actors_ApplyPacket(g_actors);
}

static struct ActorNote
read_note(enum ActorNoteKind kind)
{
    struct ActorNote note;

    CHECK(Actors_NextNote(g_actors, &note));
    if( note.kind != kind )
        printf("     note %d, and not %d\n", note.kind, kind);
    CHECK(note.kind == kind);
    return note;
}

static bool
has_no_more_notes(void)
{
    struct ActorNote note;

    return !Actors_NextNote(g_actors, &note);
}

/* An npc is added, and later blocks of the same packet rename and hit it. */
static void
test_npc_added(void)
{
    struct RsprotInfoOp const ops[] = {
        { .kind = RSPROT_OP_COUNT_RESET, .value = 0                                     },
        { .kind = RSPROT_OP_ADD_NEW,     .value = SLOT                                  },
        { .kind = RSPROT_OP_NPCTYPE,     .value = OUTER_TYPE                            },
        { .kind = RSPROT_OP_DELTA_XZ,    .delta_xz = { .dx = 2, .dz = 3, .jump = true } },
        { .kind = RSPROT_OP_SET_EXT,     .value = 0                                     },
        { .kind = RSPROT_OP_NAME_CHANGE, .name_change = { "Gordon" }                    },
        { .kind = RSPROT_OP_DAMAGE,
         .damage = { .damage_type = 3, .soaked = true, .soak_type = 4 }                 },
        { .kind = RSPROT_OP_HEADBAR,     .headbar = { .type = 7, .duration = 10 }       },
        { .kind = RSPROT_OP_HEAD_CUSTOM, .body = { .reset = true }                      },
    };
    struct WorldEntity_NPC const* npc;
    struct ActorNote note;

    apply_npc_info(ops, COUNT(ops));
    CHECK(g_question_count[QUESTION_SHOWN_NPC] == 1);
    CHECK(g_question_count[QUESTION_NPC_TYPE] == 1);
    CHECK(g_question_count[QUESTION_HITSPLAT] == 2);
    CHECK(g_question_count[QUESTION_HEALTH_BAR] == 1);
    npc = GameWorld_FindNpc(g_world, SLOT);
    CHECK(npc);
    CHECK(npc->npc_id == SHOWN_TYPE);
    CHECK(npc->base_npc_id == OUTER_TYPE);
    CHECK(!npc->multinpc_hidden);
    CHECK(npc->pathing.route_x[0] == 12);
    CHECK(npc->pathing.route_z[0] == 13);
    CHECK(strcmp(npc->labels->name, "Gordon") == 0);
    CHECK(read_note(NPC_CREATED).number == SLOT);
    note = read_note(NPC_ADDED);
    CHECK(note.number == SLOT);
    CHECK(note.npc->pathing.route_x[0] == 12);
    CHECK(strcmp(note.npc->labels->name, "Cook") == 0);
    CHECK(read_note(NPC_HEAD_OVERRIDE_CHANGED).number == SLOT);
    CHECK(has_no_more_notes());
    printf("ok   an npc is added: each question once; the note has it as it was then\n");
}

/* The server removes it and adds it again with another type: the same entity. */
static void
test_npc_type_changed(void)
{
    struct RsprotInfoOp const ops[] = {
        { .kind = RSPROT_OP_COUNT_RESET, .value = 1           },
        { .kind = RSPROT_OP_CLEAR_OLD,   .value = 0           },
        { .kind = RSPROT_OP_ADD_NEW,     .value = SLOT        },
        { .kind = RSPROT_OP_NPCTYPE,     .value = HIDDEN_TYPE },
    };
    int const entity = GameWorld_FindNpc(g_world, SLOT)->element_id;
    struct WorldEntity_NPC const* npc;

    apply_npc_info(ops, COUNT(ops));
    npc = GameWorld_FindNpc(g_world, SLOT);
    CHECK(npc);
    CHECK(npc->element_id == entity);
    CHECK(npc->base_npc_id == HIDDEN_TYPE);
    CHECK(npc->multinpc_hidden);
    CHECK(strcmp(read_note(NPC_TYPE_CHANGED).npc->labels->name, "Ghost") == 0);
    CHECK(has_no_more_notes());
    printf("ok   an npc gets another type, which the varps hide\n");
}

/* An empty BAS_CHANGE: its stances are its type's again, and no op of this packet names that
 * type. */
static void
test_npc_stances_reset(void)
{
    struct RsprotInfoOp const ops[] = {
        { .kind = RSPROT_OP_COUNT_RESET, .value = 1 },
        { .kind = RSPROT_OP_ADD_OLD, .value = 0 },
        { .kind = RSPROT_OP_SET_EXT, .value = 0 },
        { .kind = RSPROT_OP_BAS_CHANGE },
    };

    apply_npc_info(ops, COUNT(ops));
    CHECK(g_question_count[QUESTION_NPC_TYPE] == 1);
    CHECK(GameWorld_FindNpc(g_world, SLOT)->idle_animations.readyanim == HIDDEN_TYPE);
    CHECK(has_no_more_notes());
    printf("ok   the stances of an npc are its type's again\n");
}

static void
test_npc_removed(void)
{
    struct RsprotInfoOp const ops[] = {
        { .kind = RSPROT_OP_COUNT_RESET, .value = 0 }
    };

    apply_npc_info(ops, COUNT(ops));
    CHECK(!GameWorld_FindNpc(g_world, SLOT));
    CHECK(read_note(NPC_REMOVED).number == SLOT);
    CHECK(has_no_more_notes());
    printf("ok   an npc is removed\n");
}

/* The text of every chat line outlives the packet's own buffers. */
static void
test_player_notes(void)
{
    struct RsprotInfoOp const ops[] = {
        { .kind = RSPROT_OP_SET_LOCAL_PLAYER },
        { .kind = RSPROT_OP_SAY, .say = { "one" } },
        { .kind = RSPROT_OP_SEQUENCE, .sequence = { .sequence_id = 808 } },
        { .kind = RSPROT_OP_SAY, .say = { "two" } },
        { .kind = RSPROT_OP_SPOTANIM, .spotanim = { .spotanim_id = 9 } },
    };
    struct ActorNote note;

    Actors_BeginPlayers(g_actors, g_world, &g_rules, ops, COUNT(ops));
    answer_questions();
    Actors_ApplyPacket(g_actors);
    note = read_note(PLAYER_CHAT_LINE);
    CHECK(note.number == LOCAL_PID);
    CHECK(strcmp(note.text, "one") == 0);
    CHECK(strcmp(note.sender, "Player") == 0);
    CHECK(!note.sender_name);
    CHECK(read_note(PLAYER_SEQUENCE_STARTED).sequence == 808);
    CHECK(strcmp(read_note(PLAYER_CHAT_LINE).text, "two") == 0);
    CHECK(read_note(PLAYER_GRAPHIC_ATTACHED).number == LOCAL_PID);
    CHECK(has_no_more_notes());
    CHECK(
        strcmp(
            GameWorld_GetOverheadText(g_world, &GameWorld_FindPlayer(g_world, LOCAL_PID)->chat),
            "two") == 0);
    printf("ok   chat, a sequence and a graphic of a player are noted in order\n");
}

static char*
unpack_test_chat(
    uint8_t const* data,
    int length)
{
    char* const text = ToriMem_Calloc(ToriMem_Net(), 6, 1);

    (void)data;
    (void)length;
    memcpy(text, "hello", 6);
    return text;
}

/* The local player says something, with this crown and on this tile. Is it noted? */
static bool
is_heard(
    int crown,
    int x,
    int z)
{
    static uint8_t const packed = 0;
    struct RsprotInfoOp const ops[] = {
        { .kind = RSPROT_OP_SET_LOCAL_PLAYER },
        { .kind = RSPROT_OP_CHAT, .chat = { .type = crown, .length = 1, .data = &packed } },
    };
    struct WorldEntity_Player* const player = GameWorld_LocalPlayer(g_world);
    struct ActorNote note;
    bool heard;

    player->grid_position.x = x % 64;
    player->grid_position.z = z % 64;
    g_world->root->_base_tile_x = x / 64 * 64;
    g_world->root->_base_tile_z = z / 64 * 64;
    Actors_BeginPlayers(g_actors, g_world, &g_rules, ops, COUNT(ops));
    answer_questions();
    Actors_ApplyPacket(g_actors);
    heard = Actors_NextNote(g_actors, &note);
    CHECK(!heard || (note.kind == PLAYER_CHAT_LINE && strcmp(note.text, "Hello") == 0));
    CHECK(has_no_more_notes());
    return heard;
}

static void
test_who_is_heard(void)
{
    struct GameProtoRevTable rev = *g_rules.rev;
    struct WorldEntity_Player* const player = GameWorld_LocalPlayer(g_world);

    rev.chat_unpack = unpack_test_chat;
    g_rules.rev = &rev;
    CHECK(!is_heard(0, 3200, 3200)); /* no name yet */
    GameWorld_SetPlayerName(g_world, LOCAL_PID, "Bob");
    CHECK(is_heard(0, 3200, 3200));
    CHECK(!is_heard(0, 3100, 3100)); /* Tutorial Island */
    CHECK(is_heard(0, 3142, 3060));  /* the mainland within its box */
    (void)RS_Social_AddIgnore(&g_friends, "Bob");
    CHECK(!is_heard(0, 3200, 3200));
    CHECK(is_heard(2, 3200, 3200)); /* a Jagex moderator's crown */
    (void)RS_Social_DelIgnore(&g_friends, "Bob");
    player->hidden = true;
    CHECK(!is_heard(0, 3200, 3200));
    g_rules.staff_mod_level = 2;
    CHECK(is_heard(0, 3200, 3200));
    printf("ok   who is heard: names, ignores, hidden players, Tutorial Island\n");
}

int
main(void)
{
    struct WorldEntityFacet_IdleAnimations const stances = { 0 };
    int index;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    g_world = GameWorld_New();
    g_world->root->_scene_size = MAP_SIZE;
    for( int i = 0; i < COLLISION_LEVELS; i++ )
        if( !g_world->root->collision_maps[i] )
            g_world->root->collision_maps[i] =
                collision_map_new(ToriMem_Scene(), MAP_SIZE, MAP_SIZE);
    g_world->root->load_complete = true;
    g_world->sync.local_pid = LOCAL_PID;
    index = World_PlayerSpawn(g_world->root, GameWorld_NewEntityId(g_world), 0, 10, 10, stances);
    RS_EntitySync_RegisterPlayer(&g_world->sync, LOCAL_PID, 1, index);
    g_rules = (struct ActorsRules){ .rev = GameProtoRev_ByName("osrs243"), .friends = &g_friends };
    g_actors = Actors_New();
    test_npc_added();
    test_npc_type_changed();
    test_npc_stances_reset();
    test_npc_removed();
    test_player_notes();
    test_who_is_heard();
    Actors_Free(g_actors);
    GameWorld_Free(g_world);
    printf("actors: PASS\n");
    return 0;
}
