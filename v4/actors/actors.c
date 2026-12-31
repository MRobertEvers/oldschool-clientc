#include "actors/actors.h"

#include "game/rs_chat_text.h"
#include "game/rs_social.h"
#include "mem/torirs_mem.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "streams/rsprot_info.h"
#include "world/actor_changes.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <string.h>

/* The login's staff level of a moderator. */
#define FIRST_MODERATOR_LEVEL 2

struct AnsweredQuestion
{
    struct ActorQuestion question;
    struct ActorAnswer answer;
};

/* A note, and what it points at. */
struct NoteRecord
{
    struct ActorNote note;
    char* strings; /* all of them, one after the other */
    struct
    {
        struct WorldEntity_NPC npc;
        struct WorldMoverLabels labels;
    }* npc_copy;
};

struct Actors
{
    struct GameWorld* world;
    struct ActorsRules rules;
    struct RsprotInfoOp const* ops;
    int op_count;
    bool is_npc_info;
    int view;
    struct AnsweredQuestion* questions;
    int question_count;
    int question_capacity;
    int next_question;
    struct NoteRecord* notes;
    int note_count;
    int note_cap;
    int next_note;
};

struct Actors*
Actors_New(void)
{
    struct Actors* const a = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*a));

    assert(a);
    return a;
}

static void
free_note(struct NoteRecord* k)
{
    ToriMem_Free(ToriMem_Session(), k->strings);
    ToriMem_Free(ToriMem_Session(), k->npc_copy);
    *k = (struct NoteRecord){ 0 };
}

static void
free_notes(struct Actors* a)
{
    for( int i = 0; i < a->note_count; i++ )
        free_note(&a->notes[i]);
    a->note_count = 0;
    a->next_note = 0;
}

void
Actors_Free(struct Actors* a)
{
    if( !a )
        return;
    free_notes(a);
    ToriMem_Free(ToriMem_Session(), a->notes);
    ToriMem_Free(ToriMem_Session(), a->questions);
    ToriMem_Free(ToriMem_Session(), a);
}

/* ---- what must be known before ---- */

static struct AnsweredQuestion*
find_question(
    struct Actors* a,
    enum ActorQuestionKind kind,
    int type,
    int outer)
{
    for( int i = 0; i < a->question_count; i++ )
    {
        struct ActorQuestion const* const q = &a->questions[i].question;

        if( q->kind == kind && q->type == type && q->outer == outer )
            return &a->questions[i];
    }
    return NULL;
}

static void
add_question(
    struct Actors* a,
    enum ActorQuestionKind kind,
    int type,
    int outer)
{
    if( find_question(a, kind, type, outer) )
        return;
    if( a->question_count == a->question_capacity )
    {
        a->question_capacity = a->question_capacity ? a->question_capacity * 2 : 32;
        a->questions = ToriMem_Realloc(
            ToriMem_Session(), a->questions, (size_t)a->question_capacity * sizeof(*a->questions));
        assert(a->questions);
    }
    a->questions[a->question_count++] = (struct AnsweredQuestion){
        .question = { kind, type, outer }
    };
}

/* How he walks goes back to his type's: whichever of them that is. */
static void
add_questions_for_all_npcs(struct Actors* a)
{
    struct WorldEntity_NPC const* npc;

    for( int at = -1; (npc = GameWorld_NextNpc(a->world, &at)); )
        if( npc->npc_id >= 0 )
            add_question(a, QUESTION_NPC_TYPE, npc->npc_id, npc->base_npc_id);
}

static void
begin_packet(
    struct Actors* a,
    struct GameWorld* w,
    struct ActorsRules const* rules,
    struct RsprotInfoOp const* ops,
    int count)
{
    bool all = false;

    assert(a);
    assert(w);
    assert(rules);
    assert(rules->rev);
    assert(rules->friends);
    assert(a->next_note == a->note_count); /* somebody has not read what the last packet did */
    free_notes(a);
    a->world = w;
    a->rules = *rules;
    a->ops = ops;
    a->op_count = count;
    a->question_count = 0;
    a->next_question = 0;
    for( int i = 0; i < count; i++ )
    {
        struct RsprotInfoOp const* const op = &ops[i];

        if( op->kind == RSPROT_OP_NPCTYPE )
            add_question(a, QUESTION_SHOWN_NPC, (int)op->value, -1);
        else if( op->kind == RSPROT_OP_CHANGE_TYPE )
            add_question(a, QUESTION_SHOWN_NPC, op->change_type.npc_type, -1);
        else if( op->kind == RSPROT_OP_BAS_CHANGE && !all )
        {
            all = true;
            add_questions_for_all_npcs(a);
        }
        else if( op->kind == RSPROT_OP_HEADBAR && !op->headbar.remove )
            add_question(a, QUESTION_HEALTH_BAR, op->headbar.type, -1);
        else if( op->kind == RSPROT_OP_DAMAGE || op->kind == RSPROT_OP_DAMAGE2 )
        {
            if( op->damage.damage_type >= 0 )
                add_question(a, QUESTION_HITSPLAT, op->damage.damage_type, -1);
            if( op->damage.soaked && op->damage.soak_type >= 0 )
                add_question(a, QUESTION_HITSPLAT, op->damage.soak_type, -1);
        }
    }
}

void
Actors_BeginPlayers(
    struct Actors* a,
    struct GameWorld* w,
    struct ActorsRules const* rules,
    struct RsprotInfoOp const* ops,
    int count)
{
    begin_packet(a, w, rules, ops, count);
    a->is_npc_info = false;
    a->view = WORLDVIEW_ROOT;
}

void
Actors_BeginNpcs(
    struct Actors* a,
    struct GameWorld* w,
    struct ActorsRules const* rules,
    int view,
    struct RsprotInfoOp const* ops,
    int count)
{
    begin_packet(a, w, rules, ops, count);
    a->is_npc_info = true;
    a->view = view;
}

bool
Actors_NextQuestion(
    struct Actors* a,
    struct ActorQuestion* out)
{
    assert(a);
    if( a->next_question == a->question_count )
        return false;
    *out = a->questions[a->next_question].question;
    return true;
}

void
Actors_SetAnswer(
    struct Actors* a,
    struct ActorAnswer const* answer)
{
    struct AnsweredQuestion* const f = &a->questions[a->next_question];
    int const outer = f->question.type;

    assert(answer);
    assert(a->next_question < a->question_count);
    a->next_question++;
    f->answer = *answer;
    /* One who is not to be seen is what the server calls him. */
    if( f->question.kind == QUESTION_SHOWN_NPC )
        add_question(a, QUESTION_NPC_TYPE, answer->shown >= 0 ? answer->shown : outer, outer);
}

static struct ActorAnswer const*
get_answer(
    struct Actors* a,
    enum ActorQuestionKind kind,
    int type,
    int outer)
{
    struct AnsweredQuestion const* const f = find_question(a, kind, type, outer);

    assert(f);
    return &f->answer;
}

/* ---- what it did ---- */

static struct NoteRecord*
add_note(
    struct Actors* a,
    enum ActorNoteKind kind,
    int number)
{
    if( a->note_count == a->note_cap )
    {
        a->note_cap = a->note_cap ? a->note_cap * 2 : 32;
        a->notes =
            ToriMem_Realloc(ToriMem_Session(), a->notes, (size_t)a->note_cap * sizeof(*a->notes));
        assert(a->notes);
    }
    a->notes[a->note_count] = (struct NoteRecord){
        .note = { .kind = kind, .number = number }
    };
    return &a->notes[a->note_count++];
}

static char*
copy_string(
    char** to,
    char const* text)
{
    char* const copy = *to;
    size_t const size = text ? strlen(text) + 1 : 0;

    if( !text )
        return NULL;
    memcpy(copy, text, size);
    *to += size;
    return copy;
}

static void
copy_note_strings(
    struct NoteRecord* k,
    char const* sender,
    char const* sender_name,
    char const* text)
{
    char* to;

    k->strings = ToriMem_Alloc(
        ToriMem_Session(),
        (sender ? strlen(sender) + 1 : 0) + (sender_name ? strlen(sender_name) + 1 : 0) +
            strlen(text) + 1);
    assert(k->strings);
    to = k->strings;
    k->note.sender = copy_string(&to, sender);
    k->note.sender_name = copy_string(&to, sender_name);
    k->note.text = copy_string(&to, text);
}

static void
copy_note_npc(
    struct NoteRecord* k,
    struct WorldEntity_NPC const* npc)
{
    k->npc_copy = ToriMem_Alloc(ToriMem_Session(), sizeof(*k->npc_copy));
    assert(k->npc_copy);
    k->npc_copy->npc = *npc;
    k->npc_copy->labels = *npc->labels;
    k->npc_copy->npc.labels = &k->npc_copy->labels;
    k->note.npc = &k->npc_copy->npc;
}

bool
Actors_NextNote(
    struct Actors* a,
    struct ActorNote* out)
{
    assert(a);
    if( a->next_note > 0 && a->next_note <= a->note_count )
        free_note(&a->notes[a->next_note - 1]);
    if( a->next_note == a->note_count )
        return false;
    *out = a->notes[a->next_note++].note;
    return true;
}

/* ---- v3's rules ask here, while they run ---- */

static int
get_shown_npc(
    void* a,
    int type)
{
    return get_answer(a, QUESTION_SHOWN_NPC, type, -1)->shown;
}

static int
get_npc_type(
    void* a,
    int type,
    int outer,
    struct RS_EntityNpcType* out)
{
    if( type < 0 )
        return 0;
    *out = get_answer(a, QUESTION_NPC_TYPE, type, outer)->npc;
    return 1;
}

static void
get_hitsplat_timing(
    void* a,
    int type,
    int* duration,
    int* policy)
{
    struct ActorAnswer const* const known = get_answer(a, QUESTION_HITSPLAT, type, -1);

    *duration = known->duration;
    *policy = known->policy;
}

static int
get_health_bar_linger(
    void* a,
    int type)
{
    return get_answer(a, QUESTION_HEALTH_BAR, type, -1)->duration;
}

static int
find_deck(
    void* a,
    int x,
    int z,
    int* out_x,
    int* out_z)
{
    return GameWorld_FindDeckAtTile(((struct Actors*)a)->world, x, z, out_x, out_z);
}

static void
get_npc_origin(
    void* a,
    int view,
    int* x,
    int* z,
    int* level)
{
    GameWorld_GetNpcInfoOrigin(((struct Actors*)a)->world, view, x, z, level);
}

static bool
is_on_tutorial_island(struct GameWorld* w)
{
    struct World const* const map = GameWorld_GetRootMap(w);
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(w);

    return player && RS_Chat_InTutorialArea(
                         map->_base_tile_x + player->grid_position.x,
                         map->_base_tile_z + player->grid_position.z);
}

/* As v3's RS_ServerState_PublicChatShown: somebody without a name yet says nothing; an ignored
 * player is not heard, unless their crown forbids it; a hidden player is heard by moderators alone;
 * and on Tutorial Island nobody is. */
static bool
is_chat_shown(
    void* c,
    char const* sender,
    bool ignorable,
    bool hidden)
{
    struct Actors* const a = c;

    return sender && !(ignorable && RS_Social_IsIgnored(a->rules.friends, sender)) &&
           (!hidden || a->rules.staff_mod_level >= FIRST_MODERATOR_LEVEL) &&
           !is_on_tutorial_island(a->world);
}

static int
create_player(
    void* a,
    int x,
    int z,
    int level)
{
    struct WorldEntityFacet_IdleAnimations const walks = RS_EntityApply_PlayerSpawnIdle();

    return GameWorld_AddPlayer(((struct Actors*)a)->world, x, z, level, &walks);
}

static int
create_npc(
    void* c,
    int type,
    int outer,
    int x,
    int z,
    int level)
{
    struct Actors* const a = c;
    /* No type at all (-1) is one of defaults: what the server says of it later must have a
     * place. */
    struct RS_EntityNpcType const* const facts =
        &get_answer(a, QUESTION_NPC_TYPE, type, outer)->npc;
    int const at = GameWorld_AddNpc(a->world, type, outer, x, z, level, facts->size, &facts->idle);

    RS_EntityApply_NpcSpawned(a->world->root, at, facts);
    return at;
}

static void
change_npc_type(
    void* c,
    int at,
    int entity,
    int type,
    int outer)
{
    struct Actors* const a = c;
    struct WorldEntity_NPC const* const npc = GameWorld_GetNpc(a->world, at);

    if( type >= 0 )
        RS_EntityApply_NpcRetyped(
            a->world->root, at, type, &get_answer(a, QUESTION_NPC_TYPE, type, outer)->npc);
    copy_note_npc(add_note(a, NPC_TYPE_CHANGED, npc->server_slot), npc);
}

static void
record_appearance(
    struct Actors* a,
    int pid,
    char const* said)
{
    char name[RS_SOCIAL_NAME_LEN];

    copy_note_strings(add_note(a, PLAYER_APPEARANCE_CHANGED, pid), NULL, NULL, said);
    if( !a->rules.formats_display_names || !said[0] )
        return;
    RS_Social_DisplayName(said, name, (int)sizeof(name));
    GameWorld_SetPlayerName(a->world, pid, name);
}

static void
record_note(
    void* c,
    struct RS_EntityNote const* n)
{
    struct Actors* const a = c;
    bool const player = n->pid >= 0;

    if( n->kind == RS_ENTITY_NOTE_PLAYER_APPEARANCE )
        record_appearance(a, n->pid, n->appearance->name);
    else if( n->kind == RS_ENTITY_NOTE_PLAYER_SEQ )
        add_note(a, PLAYER_SEQUENCE_STARTED, n->pid)->note.sequence = n->seq;
    else if( n->kind == RS_ENTITY_NOTE_SPOTANIM )
        add_note(
            a, player ? PLAYER_GRAPHIC_ATTACHED : NPC_GRAPHIC_ATTACHED, player ? n->pid : n->slot);
    else if( n->kind == RS_ENTITY_NOTE_CHAT )
    {
        struct NoteRecord* const k = add_note(a, PLAYER_CHAT_LINE, n->pid);

        k->note.chat_type = n->chat_type;
        copy_note_strings(k, n->sender, n->sender_key, n->text);
    }
    else if( n->kind == RS_ENTITY_NOTE_NPC_SPAWNED )
        add_note(a, NPC_CREATED, n->slot);
    else if( n->kind == RS_ENTITY_NOTE_NPC_ADDED )
        copy_note_npc(add_note(a, NPC_ADDED, n->slot), GameWorld_GetNpc(a->world, n->idx));
    else if( n->kind == RS_ENTITY_NOTE_NPC_GONE )
        add_note(a, NPC_REMOVED, n->slot);
}

static struct RS_EntityApplyHost
make_apply_host(struct Actors* a)
{
    return (struct RS_EntityApplyHost){
        .ctx = a,
        .npc_resolve = get_shown_npc,
        .npc_type = get_npc_type,
        .hitsplat = get_hitsplat_timing,
        .headbar_persist = get_health_bar_linger,
        .home_view = find_deck,
        .npc_origin = get_npc_origin,
        .public_chat_shown = is_chat_shown,
        .player_spawn = create_player,
        .npc_spawn = create_npc,
        .npc_retype = change_npc_type,
        .present = record_note,
    };
}

/* Which npcs the server gave a body or a head of their own; v3 says nothing of it. */
static void
record_npc_override_changes(struct Actors* a)
{
    int slot = -1;

    for( int i = 0; i < a->op_count; i++ )
    {
        struct RsprotInfoOp const* const op = &a->ops[i];

        if( op->kind == RSPROT_OP_SET_EXT )
            slot = GameWorld_GetTrackedNpcSlot(a->world, a->view, (int)op->value);
        else if( op->kind == RSPROT_OP_BODY_CUSTOM && slot >= 0 )
            add_note(a, NPC_BODY_OVERRIDE_CHANGED, slot);
        else if( op->kind == RSPROT_OP_HEAD_CUSTOM && slot >= 0 )
            add_note(a, NPC_HEAD_OVERRIDE_CHANGED, slot);
    }
}

void
Actors_ApplyPacket(struct Actors* a)
{
    struct RS_EntityApplyHost const host = make_apply_host(a);
    struct RS_EntityApplyIn in = {
        .world = a->world->root, .esync = &a->world->sync, .rev = a->rules.rev, .host = &host
    };

    assert(a->next_question == a->question_count);
    GameWorld_FillSceneFrame(a->world, WORLDVIEW_ROOT, &in.frame);
    if( a->is_npc_info )
    {
        RS_EntityApply_NpcInfo(&in, a->view, a->ops, a->op_count);
        record_npc_override_changes(a);
    }
    else
        RS_EntityApply_PlayerInfo(&in, a->ops, a->op_count);
    a->ops = NULL;
}

void
Actors_ChangeNpcType(
    struct GameWorld* w,
    int at,
    int type,
    bool hidden,
    struct RS_EntityNpcType const* facts)
{
    GameWorld_SetNpcHidden(w, at, hidden);
    if( GameWorld_GetNpc(w, at)->npc_id == type )
        return;
    assert(facts);
    RS_EntityApply_NpcRetyped(w->root, at, type, facts);
}
