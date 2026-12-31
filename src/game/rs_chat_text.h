#ifndef SRC_GAME_RS_CHAT_TEXT_H
#define SRC_GAME_RS_CHAT_TEXT_H

/*
 * The text of a chat line: the crown before a name, sentence case, escaped
 * tags, the type a public line is filed as, and where the tutorial shows
 * none. Functions over what they are given, with no state: PLAYER_INFO's
 * rules (game/rs_entity_apply.c) need these and neither the message store
 * (game/rs_chat.h, which includes this) nor the packet model
 * (game/rs_server_state.h, which does too).
 */

#include <stddef.h>

/**
 * The chat crowns (the reference's class292): the mod-icon image a sender's
 * crown index draws as, or -1 for none (0, or an index past the table). Sets
 * `*out_ignorable` to whether the ignore list may silence its wearer; NULL
 * when the caller does not ask. Shared by every line that names a speaker:
 * public chat (PLAYER_INFO) and clan chat.
 */
int
RS_Chat_CrownImage(
    int crown,
    int* out_ignorable);

/**
 * Is a local player standing on world tile (x, z) in the tutorial area, where
 * the reference shows no friend-channel or private line (deob Statics.method6894
 * sets client.field765 from the local player's tile every frame; client.java
 * class243.field2995 and field2953 add a line only while it is 0)? Tutorial
 * Island and its cave, less the strip of the mainland the island's box reaches.
 */
int
RS_Chat_InTutorialArea(
    int world_x,
    int world_z);

/** Is crown index `crown` a moderator's (class278.field3430: player and Jagex
 *  moderators)? A private line from one is typed PRIVATE_FROM_MOD. 0 for an
 *  index past the table. */
int
RS_Chat_CrownIsStaff(int crown);

/** `<img=N>name` for a crowned speaker, plain `name` otherwise, into `out`. */
void
RS_Chat_CrownedName(
    int crown,
    char const* name,
    char* out,
    size_t cap);

/** The chat types a public line is filed as (deob class95.method3131): 1 for
 *  a staff crown's (class278.field3430), 2 otherwise, and 91 / 90 for the
 *  same line sent by the autotyper. */
int
RS_Chat_PublicType(
    int crown,
    int autotyper);

/**
 * A player's typed line put into sentence case, as the reference does to
 * every public line it reads (deob Statics.method10915): the first letter of
 * the line and of each sentence (after '.', '?' or '!') is a capital, every
 * letter straight after a letter is lower case, and a capital after a space
 * or a symbol stays. `text` is cp1252, as the wire's; `out` is the same
 * length.
 */
void
RS_Chat_SentenceCase(
    char const* text,
    char* out,
    size_t cap);

/** `name` past a leading crown image (`<img=N>` for a crown's N), as the
 *  reference strips one before a friend or ignore test (Statics.method11885);
 *  `name` itself when it has none. */
char const*
RS_Chat_Uncrowned(char const* name);

/** Escape a player's text for display (class2.method12): `<` and `>` become
 *  `<lt>` and `<gt>`, truncated to fit `cap`. */
void
RS_ServerState_EscapeTags(
    char const* text,
    char* out,
    size_t cap);

#endif
