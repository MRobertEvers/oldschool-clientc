#include "game/chat_lines_2004.h"

#include "chat/chat_rules_2004.h"
#include "chat/player_speeches.h"
#include "chat/word_filter.h"
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/store_read.h"
#include "game/chat_changes.h"
#include "game/core.h"
#include "game/plugin_changes.h"
#include "game/rs_social.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/jbase37.h"
#include "net/net_out.h"
#include "net/rev/revpacket.h"
#include "net/wordpack.h"
#include "playerdata/friends.h"
#include "revision/revision.h"
#include "session/session.h"
#include "streams/rsprot_info.h"
#include "task/asyncio.h"
#include "text/text_markup.h"
#include "world/actor_changes.h"
#include "world/entities.h"
#include "world/player_info_cursor.h"

#include <assert.h>
#include <filelist.h>
#include <stdio.h>
#include <string.h>

#define OUT net->rev, net->opcode_cipher, buf, sizeof(buf)

enum
{
    FIRST_RANK_NOT_IGNORABLE = 2,
    LAST_RANK_WITH_CROWN = 2 /* the ranks above wear this one's */
};

static struct ChatRules2004 const*
find_chat_rules(struct GameCore const* core)
{
    return ChatRules2004_FindByRevision(core->protocol->number);
}

/* ---- the word filter's lists ---- */

struct Task_LoadWordFilter
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct StoreRead read;
};

static struct WordFilterFile
find_word_list(
    struct RSCache_FileListDat* archive,
    char const* name)
{
    int const at = archive ? RSCache_FileListDatFindFileByName(archive, name) : -1;

    return at < 0 ? (struct WordFilterFile){ NULL, 0 }
                  : (struct WordFilterFile){ archive->files[at], archive->file_sizes[at] };
}

/* A cache without the lists is no reason to stop: then nothing is censored. */
static void
create_word_filter(
    struct GameCore* core,
    struct RSCache_FileListDat* archive)
{
    struct WordFilterFiles const files = {
        .bad_words = find_word_list(archive, "badenc.txt"),
        .domains = find_word_list(archive, "domainenc.txt"),
        .tlds = find_word_list(archive, "tldlist.txt"),
        .word_prefixes = find_word_list(archive, "fragmentsenc.txt"),
    };

    if( files.bad_words.bytes && files.domains.bytes && files.tlds.bytes &&
        files.word_prefixes.bytes )
        core->word_filter = WordFilter_New(&files, find_chat_rules(core)->word_filter);
    if( !core->word_filter )
        TORIRS_ERR("chat: the cache has no lists for the word filter\n");
    RSCache_FileListDatFree(archive);
}

static enum ToriRS_TaskStep
load_word_filter_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_LoadWordFilter* const self = (struct Task_LoadWordFilter*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_STORE(
        self,
        Configs_Provider(self->core->configs),
        &self->read,
        TaskArchiveBytes_SpaceKey(
            TASK_ARCHIVE_DAT1, RSCACHE_DAT1_DISK_TABLE_CONFIGS, RSCACHE_DAT1_CONFIG_CHAT_SYSTEM));
    create_word_filter(self->core, StoreRead_Jagfile(&self->read));
    PT_END(&self->pt);
}

static void
load_word_filter_free(struct ToriRS_Task* task)
{
    StoreRead_End(&((struct Task_LoadWordFilter*)task)->read);
    ToriMem_Free(ToriMem_Session(), task);
}

struct ToriRS_Task*
CreateTask_LoadWordFilter(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_load = { .step = load_word_filter_step,
                                                     .free = load_word_filter_free };
    struct Task_LoadWordFilter* const self = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*self));

    assert(self);
    assert(core);
    self->task.vtable = &k_load;
    snprintf(self->task.name, sizeof(self->task.name), "LoadWordFilter");
    self->core = core;
    PT_INIT(&self->pt);
    return &self->task;
}

/* ---- texts and names ---- */

static void
write_sentence_and_censor(
    struct GameCore const* core,
    char const* text,
    char shown[RS_CHAT_TEXT_LEN])
{
    Chat_FormatSentenceCase(text, find_chat_rules(core)->sentence_ends, shown, RS_CHAT_TEXT_LEN);
    if( core->word_filter )
        WordFilter_CensorText(core->word_filter, shown);
}

/* What was typed, as the others will see it: the wire's packing has few characters, and all others
 * become spaces. */
static void
write_sent_text(
    struct GameCore const* core,
    char const* typed,
    char shown[RS_CHAT_TEXT_LEN])
{
    uint8_t packed[WORDPACK_TEXT_MAX * 2];
    struct RSCache_Buffer wire;
    char* text;

    RSCache_BufferInit(&wire, packed, sizeof(packed));
    wordpack_pack(&wire, typed);
    text = wordpack_unpack_bytes(packed, (int)wire.position);
    write_sentence_and_censor(core, text, shown);
    ToriMem_Free(ToriMem_Net(), text);
}

static bool
is_moderator(
    struct GameCore const* core,
    int rank)
{
    return rank >= find_chat_rules(core)->first_moderator_rank;
}

static void
write_crowned_name(
    struct GameCore const* core,
    int rank,
    char const* name,
    char crowned[RS_CHAT_SENDER_LEN])
{
    int const crown = !is_moderator(core, rank)     ? 0
                      : rank > LAST_RANK_WITH_CROWN ? LAST_RANK_WITH_CROWN
                                                    : rank;

    RS_Chat_CrownedName(crown, name, crowned, RS_CHAT_SENDER_LEN);
}

/* `text` has no markup. `name` is who is ignored or answered by the line's menu; NULL: nobody. */
static void
add_plain_line(
    struct GameCore* core,
    int type,
    char const* shown_name,
    char const* name,
    char const* text)
{
    char escaped[RS_CHAT_TEXT_LEN];

    TextMarkup_EscapeAll(text, escaped, sizeof(escaped));
    GameCore_AddChatLine(core, type, shown_name, name, escaped);
}

/* ---- received ---- */

static bool
is_on_tutorial_island(struct GameCore* core)
{
    struct World const* const world = GameWorld_GetRootMap(core->world);
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);

    return player && RS_Chat_InTutorialArea(
                         world->_base_tile_x + player->grid_position.x,
                         world->_base_tile_z + player->grid_position.z);
}

static bool
is_muted(
    struct GameCore* core,
    char const* name,
    int rank)
{
    return is_on_tutorial_island(core) ||
           (rank < FIRST_RANK_NOT_IGNORABLE && PlayerData_IsIgnored(core->player_data, name));
}

static void
show_public_chat(
    struct GameCore* core,
    int pid,
    char const* name,
    struct PlayerSpeech const* speech)
{
    char shown[RS_CHAT_TEXT_LEN];
    char crowned[RS_CHAT_SENDER_LEN];
    char* text;
    int const type =
        is_moderator(core, speech->rank) ? RS_CHAT_TYPE_PUBLIC_MOD : RS_CHAT_TYPE_PUBLIC;

    if( !name[0] || is_muted(core, name, speech->rank) )
        return;
    text = wordpack_unpack_bytes(speech->packed_text, speech->packed_size);
    write_sentence_and_censor(core, text, shown);
    ToriMem_Free(ToriMem_Net(), text);
    GameWorld_SetPlayerOverheadText(core->world, pid, shown, speech->colour, speech->effect);
    write_crowned_name(core, speech->rank, name, crowned);
    add_plain_line(core, type, crowned, name, shown);
    GameCore_NotifyPluginsChatLine(core, type, name, shown);
}

/* As Client.java does it (getPlayerPosExtended): it is not filtered, and only the local player's
 * own goes into the chat, or one that begins with '~'. */
static void
show_forced_speech(
    struct GameCore* core,
    int pid,
    bool is_local_player,
    char const* name,
    char const* text)
{
    bool const is_for_chat = text[0] == '~';

    text += is_for_chat;
    GameWorld_SetPlayerOverheadText(core->world, pid, text, 0, 0);
    if( is_for_chat || is_local_player )
        add_plain_line(core, RS_CHAT_TYPE_PUBLIC, name, name, text);
}

void
GameCore_TakePlayerSpeeches(
    struct GameCore* core,
    int const* players,
    int player_count,
    struct RsprotInfoOp* ops,
    int count)
{
    struct PlayerInfoCursor cursor;

    PlayerSpeeches_Clear(&core->player_speeches);
    PlayerInfoCursor_Init(&cursor, players, player_count);
    for( int i = 0; i < count; i++ )
    {
        struct PlayerSpeech speech = { .player = PlayerInfoCursor_ReadEntry(&cursor, &ops[i]) };

        if( ops[i].kind == RSPROT_OP_SAY )
            speech.forced_text = ops[i].say.text;
        else if( ops[i].kind == RSPROT_OP_CHAT )
        {
            struct RsprotInfoChat const* const chat = &ops[i].chat;

            speech.packed_text = chat->data;
            speech.packed_size = chat->length;
            speech.rank = chat->type;
            speech.colour = chat->colour_effect >> 8;
            speech.effect = chat->colour_effect & 0xff;
        }
        else
            continue;
        if( ops[i].kind == RSPROT_OP_CHAT || speech.forced_text )
            PlayerSpeeches_AddSpeech(&core->player_speeches, &speech);
        ops[i].kind = RSPROT_OP_NONE;
    }
}

void
GameCore_ShowPublicChat(struct GameCore* core)
{
    struct PlayerSpeeches const* const said = &core->player_speeches;
    int const local_pid = GameWorld_LocalPid(core->world);

    for( int i = 0; i < said->count; i++ )
    {
        struct PlayerSpeech const* const speech = &said->items[i];
        int const pid = speech->player < 0 ? local_pid : speech->player;
        struct WorldEntity_Player const* const player = GameWorld_FindPlayer(core->world, pid);
        char const* name;

        if( !player )
            continue;
        name = GameWorld_GetPlayerName(core->world, player);
        if( speech->forced_text )
            show_forced_speech(core, pid, pid == local_pid, name, speech->forced_text);
        else
            show_public_chat(core, pid, name, speech);
    }
}

static void
add_private_message(
    struct GameCore* core,
    struct PktMessagePrivate const* message)
{
    int const rank = message->staff_mod;
    int const type =
        is_moderator(core, rank) ? RS_CHAT_TYPE_PRIVATE_FROM_MOD : RS_CHAT_TYPE_PRIVATE_FROM;
    char name[RS_SOCIAL_NAME_LEN];
    char crowned[RS_CHAT_SENDER_LEN];
    char shown[RS_CHAT_TEXT_LEN];

    RS_Social_DisplayName(message->sender, name, (int)sizeof(name));
    if( PlayerData_HasSeenMessage(core->player_data, message->message_id) ||
        is_muted(core, name, rank) )
        return;
    PlayerData_RememberMessage(core->player_data, message->message_id);
    write_sentence_and_censor(core, message->text, shown);
    write_crowned_name(core, rank, name, crowned);
    add_plain_line(core, type, crowned, name, shown);
    GameCore_NotifyPluginsChatLine(core, type, name, shown);
}

/* The server of 2004 sends "bob:tradereq:" as a game message. False: the text is no request. */
static bool
add_trade_or_duel_request(
    struct GameCore* core,
    char const* text)
{
    static struct
    {
        char const* suffix;
        enum RS_ChatMessageType type;
        char const* shown_text;
    } const k_requests[] = {
        { ":tradereq:", RS_CHAT_TYPE_TRADEREQ, "wishes to trade with you." },
        { ":duelreq:",  RS_CHAT_TYPE_DUELREQ,  "wishes to duel with you."  },
    };
    size_t const length = strlen(text);

    for( size_t i = 0; i < sizeof(k_requests) / sizeof(k_requests[0]); i++ )
    {
        size_t const suffix_length = strlen(k_requests[i].suffix);
        char name[RS_SOCIAL_NAME_LEN];

        if( length < suffix_length ||
            strcmp(text + length - suffix_length, k_requests[i].suffix) != 0 )
            continue;
        snprintf(name, sizeof(name), "%.*s", (int)(length - suffix_length), text);
        if( !is_muted(core, name, 0) )
            add_plain_line(core, k_requests[i].type, name, name, k_requests[i].shown_text);
        return true;
    }
    return false;
}

static void
add_game_message(
    struct GameCore* core,
    char const* text)
{
    if( add_trade_or_duel_request(core, text) )
        return;
    TORIRS_LOG("message_game: %s\n", text);
    add_plain_line(core, RS_CHAT_TYPE_GAME, NULL, NULL, text);
    GameCore_NotifyPluginsChatLine(core, RS_CHAT_TYPE_GAME, NULL, text);
}

bool
GameCore_AddChatLine2004(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    assert(core);
    assert(packet);
    if( !Interface_HasGameframe(core->interface) )
        return false;
    if( packet->packet_type == PKT_NAME_MESSAGE_PRIVATE )
        add_private_message(core, &packet->_message_private);
    else if( packet->packet_type == PKT_NAME_MESSAGE_GAME )
        add_game_message(core, packet->_message_game.text);
    else
        return false;
    return true;
}

/* ---- sent ---- */

void
GameCore_SendPublicChat(
    struct GameCore* core,
    struct ChatRequest const* request)
{
    char const* const name = core->chat_box.lines.username;
    char shown[RS_CHAT_TEXT_LEN];
    char crowned[RS_CHAT_SENDER_LEN];

    assert(request);
    SESSION_SEND(
        core->session,
        net_out_message_public(OUT, request->text, request->colour << 8 | request->effect));
    write_sent_text(core, request->text, shown);
    GameWorld_SetPlayerOverheadText(
        core->world, GameWorld_LocalPid(core->world), shown, request->colour, request->effect);
    write_crowned_name(core, Session_Player(core->session).staff_mod_level, name, crowned);
    add_plain_line(core, RS_CHAT_TYPE_PUBLIC, crowned, name, shown);
    /* Who has it off turns it on by speaking, but still does not see the others. */
    if( PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PUBLIC) == CHAT_FILTER_OFF )
        GameCore_SetChatFilter(core, RS_UI_CHAT_FILTER_PUBLIC, CHAT_FILTER_HIDE);
}

void
GameCore_SendPrivateMessage(
    struct GameCore* core,
    struct ChatRequest const* request)
{
    char shown[RS_CHAT_TEXT_LEN];

    assert(request);
    SESSION_SEND(
        core->session,
        net_out_message_private(OUT, (int64_t)strtobase37(request->to), request->text));
    write_sent_text(core, request->text, shown);
    add_plain_line(core, RS_CHAT_TYPE_PRIVATE_TO, request->to, request->to, shown);
    if( PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PRIVATE) == CHAT_FILTER_OFF )
        GameCore_SetChatFilter(core, RS_UI_CHAT_FILTER_PRIVATE, CHAT_FILTER_FRIENDS);
}
