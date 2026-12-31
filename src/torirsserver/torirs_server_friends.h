#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_FRIENDS_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_FRIENDS_H

#include <stddef.h>
#include <stdint.h>

/*
 * The friend / ignore / private-chat service.
 *
 * This is the port of LostCity's `engine/src/server/friend/FriendServer.ts` +
 * `FriendServerRepository.ts`. In the reference that is a *separate process*
 * reached over a WebSocket, with a worker thread on the world's side; the whole
 * of that machinery exists to survive a multi-process, multi-world 2004
 * deployment, and this server is one process and one world. So what is ported
 * is the reference's **message vocabulary and its rules**, as ordinary
 * in-process calls. See docs/archive/2026-08/FRIENDS_PRIVATE_CHAT.md §5 for the list of what is
 * deliberately left behind (the socket, the JSON framing, the thread, the
 * per-world player tables, the nine RELAY_* admin opcodes, the moderation
 * tables and the automated ban).
 *
 * Three properties of the reference are load-bearing and are kept:
 *
 * 1. **Keyed by base-37 name, never by player slot.** `getFollowers` — "who has
 *    alice in their list" — has to answer for people who are *not logged in*,
 *    which a per-`ToriRSServerPlayer` array structurally cannot do. Every entry here
 *    outlives the player slot that created it.
 *
 * 2. **Process-scoped, not world-scoped.** The store is a file-static in
 *    torirs_server_friends.c rather than a field on `struct ToriRSServer`, because
 *    `serve()` (torirs_server_main.c) `memset`s the world at the top of every
 *    connection. A roster on the world would be erased between two sessions of
 *    the same process, which is exactly the case this service exists to
 *    handle: alice adds bob while bob is offline. The reference gets this for
 *    free by being a different process; here it is a deliberate choice, and
 *    `ToriRSServer_FriendsReset` is the only thing that clears it.
 *
 * 3. **`isVisibleTo` is the whole social-visibility policy** and is ported
 *    verbatim (FriendServerRepository.ts:332-355). Staff bypass, then
 *    ignored-by-target, then OFF, then FRIENDS-iff-mutual, else visible; an
 *    unknown player defaults to OFF.
 *
 * ------------------------------------------------------------------
 * PERSISTENCE: THERE IS NONE. THIS IS IN-MEMORY ONLY, AND ON PURPOSE.
 * ------------------------------------------------------------------
 *
 * A restart loses every friend list, every ignore list and every chat mode.
 * There is no `ToriRSServer_FriendsSave`, no `ToriRSServer_FriendsLoad`, and no file
 * format — deliberately, and this paragraph is the loudness that decision was
 * required to come with (docs/archive/2026-08/FRIENDS_PRIVATE_CHAT.md §6, and
 * docs/archive/2026-07/osrs230_mockserver.md §3.15, which records what happens when intent is
 * written down and later read as fact).
 *
 * The reasoning, in short, because a reader who does not know it will "fix"
 * this by wiring the save file and be wrong:
 *
 *   - `ToriRSServer_SavePlayer` / `ToriRSServer_LoadPlayer` have **no callers at all**,
 *     so a returning player is not a case anything in this server can be tested
 *     against today.
 *   - The reference does **not** put friend lists in the player save either. It
 *     keeps name-keyed `friendlist` / `ignorelist` tables, precisely because
 *     followers must be enumerable while their owner is offline. So wiring the
 *     player save would not give this feature persistence; it needs a second,
 *     name-keyed store either way.
 *
 * The follow-up, when someone wants it, is the reference's shape: one
 * name-keyed file owned and written by this module, reusing the write-then-
 * rename and the name sanitisation already in torirs_server_save.c. That is a
 * separate work item with its own test. What must NOT happen is a
 * `ToriRSServer_FriendsSave()` with no callers.
 */

struct ToriRSServerPlayer;

enum
{
    /*
     * Storage ceilings, not policy. These size C arrays, which is the one kind
     * of number torirs_server_ids.h says stays in C ("content decides how much of the
     * array is used and the loader checks it fits"). The *caps* — how many
     * friends a player may actually have — are content's and come from
     * `.constant`s; see ToriRSServer_FriendsCapFriends below. A content cap larger
     * than the ceiling here is reported at resolve time rather than silently
     * clamped.
     */

    /*
     * Names the service knows about at once, logged in or not. Entries are
     * created on demand — being *listed* by somebody is enough — and never
     * recycled inside one process run, which is what makes an offline follower
     * enumerable.
     *
     * It has to comfortably exceed the friend cap, not merely equal it: one
     * player with a full list occupies that many roster slots plus their own.
     */
    TORIRSSERVER_SOCIAL_ROSTER_MAX = 512,
    /* Per-list ceilings. The lists themselves are grown on demand, so a roster
     * of 512 names that nobody has listed costs 512 small structs and no
     * arrays. */
    TORIRSSERVER_SOCIAL_FRIENDS_MAX = 256,
    TORIRSSERVER_SOCIAL_IGNORES_MAX = 128,
    /* A display name's text, with its terminator: twelve characters is what
     * base 37 and the login screen allow; room for a multi-byte character. */
    TORIRSSERVER_SOCIAL_DISPLAY_MAX = 32,
};

/*
 * The private-chat mode, as the wire encodes it.
 *
 * A protocol encoding rather than content: these are the numbers the client
 * puts in CHAT_SETMODE and reads back out of CHAT_FILTER_SETTINGS, so no
 * content file could state them and none could be checked against one. Same
 * three values as the reference's `ChatModePrivate` (ChatModes.ts).
 *
 * `public` has a fourth value (HIDE = 3) and `tradeduel` has the same three;
 * both are stored and echoed and read by nothing, here as in the reference.
 */
enum ToriRSServerChatModePrivate
{
    TORIRSSERVER_CHAT_PRIVATE_ON = 0,
    TORIRSSERVER_CHAT_PRIVATE_FRIENDS = 1,
    TORIRSSERVER_CHAT_PRIVATE_OFF = 2,
};

/** MESSAGE_GAME's chat type for a friend notification (RSProx's
 *  `chattype_friendnotification`, 30): what Jagex answers a refused add with. */
#define TORIRSSERVER_CHATTYPE_FRIENDNOTIFICATION 30

/**
 * What a mutation did.
 *
 * The reference returns nothing from all four of these and even *commented out*
 * its own `console.error`s on the failure paths — it is silent when you add
 * someone twice, silent when the list is full, silent when you delete a name
 * that is not there. That silence is the ported behaviour, so no caller of this
 * module may turn a non-OK result into a message to the player: inventing one
 * would be inventing a behaviour the reference does not have
 * (docs/archive/2026-08/FRIENDS_PRIVATE_CHAT.md §2.3). The one answer there is is Jagex's own,
 * recorded: a friend add of a name that names no player
 * (TORIRSSERVER_SOCIAL_INVALID_NAME) is told "Unable to add friend - unknown
 * player." (handle_social_list). The result exists so the *caller* knows
 * whether anything changed and therefore whether to send an update packet, and
 * so the selftest can assert on the cap.
 */
enum ToriRSServerSocialResult
{
    TORIRSSERVER_SOCIAL_OK = 0,
    /** Already in the list (add), or not in it (delete). Nothing changed. */
    TORIRSSERVER_SOCIAL_UNCHANGED,
    /** Refused by the content cap. */
    TORIRSSERVER_SOCIAL_FULL,
    /** The name does not round-trip through base 37 — the reference's
     *  `fromBase37(name) === 'invalid_name'` check. */
    TORIRSSERVER_SOCIAL_INVALID_NAME,
    /** The service itself is out of roster slots. An engine ceiling being hit,
     *  which is a bug report rather than a game outcome; it is reported to
     *  stderr where it happens. */
    TORIRSSERVER_SOCIAL_NO_ROOM,
};

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

/**
 * Drop the entire roster.
 *
 * Deliberately **not** called from `ToriRSServer_WorldReset`: the world is reset
 * between socket sessions and the roster is the thing that has to survive that.
 * The callers are the selftest (so one section cannot see another's names) and
 * a host that genuinely wants a clean process.
 *
 * Also drops the cached content caps, so a content reload re-reads them.
 */
void
ToriRSServer_FriendsReset(void);

/* ------------------------------------------------------------------ */
/* Presence — the reference's PLAYER_LOGIN / PLAYER_LOGOUT            */
/* ------------------------------------------------------------------ */

/**
 * Register a name as online in this world.
 *
 * `private_mode` is clamped to the three valid values exactly as the reference
 * does (out of range becomes ON, FriendServer.ts:120-123). `staff_level > 1`
 * makes the name staff, which is the one thing that bypasses `isVisibleTo`.
 *
 * Returns 0 when the roster is full, 1 otherwise. The caller sends the list
 * dump and the follower broadcast; this function sends nothing, because this
 * module owns no encoder.
 */
int
ToriRSServer_FriendsLogin(
    int64_t name37,
    int public_mode,
    int private_mode,
    int trade_mode,
    int staff_level);

/**
 * Mark a name offline. The entry, its lists and its modes stay — only `world`
 * goes to 0, because a follower must still be able to see the name in their
 * list with "Offline" beside it.
 *
 * (The reference deletes the row here and reloads it from its database on the
 * next login. With no database, deleting would be losing the list.)
 */
void
ToriRSServer_FriendsLogout(int64_t name37);

/**
 * A player online as `old37` is now called `new37` (a display name set on
 * Tutorial Island): its lists, modes and presence move to the new name, the
 * old spelling becomes the new name's previous one, and every list holding
 * the old name holds the new one instead -- a friend follows the account, as
 * Jagex's do (RSProx index 236 [3]: "Tianzhen", previous name "00sanguine").
 * The old key stays behind offline with empty lists. 0 when the roster cannot
 * track `new37`. The caller sets the new spelling
 * (ToriRSServer_FriendsSetDisplayName) and tells the followers.
 */
int
ToriRSServer_FriendsRename(
    int64_t old37,
    int64_t new37);

/**
 * The spelling a name is shown in: its player's display name, as given at
 * login (the save's `display_name`) or by a rename, which is what Jagex sends
 * in every friend and ignore row (RSProx index 236: "Eden Cosine", "iGud PK",
 * "Kill 777"). Base 37 is the key and keeps neither capitals nor spaces, so a
 * name whose player has not been seen since the roster started is shown as
 * base 37 spells it.
 */
void
ToriRSServer_FriendsSetDisplayName(
    int64_t name37,
    const char* display);

void
ToriRSServer_FriendsDisplayName(
    int64_t name37,
    char* out,
    size_t cap);

/** The spelling before the name's last rename, "" for none. */
void
ToriRSServer_FriendsPreviousName(
    int64_t name37,
    char* out,
    size_t cap);

/** Is this name online, and on which world? 0 = offline or unknown. This is the
 *  raw answer; `ToriRSServer_FriendsGet` is the one that applies `isVisibleTo`. */
int
ToriRSServer_FriendsWorld(int64_t name37);

/** The reference's PLAYER_CHAT_SETMODE. `private_mode` is clamped as at login.
 *  Modes live here rather than on `struct ToriRSServerPlayer` so there is one copy:
 *  `isVisibleTo` is the thing that reads them, and it answers for names whose
 *  player slot is long gone. */
void
ToriRSServer_FriendsSetChatModes(
    int64_t name37,
    int public_mode,
    int private_mode,
    int trade_mode);

/** Read the three modes back, for the CHAT_FILTER_SETTINGS echo. Any out
 *  pointer may be NULL. Unknown name yields the reference's defaults. */
void
ToriRSServer_FriendsChatModes(
    int64_t name37,
    int* out_public,
    int* out_private,
    int* out_trade);

/* ------------------------------------------------------------------ */
/* Mutation — FRIENDLIST_ADD / DEL, IGNORELIST_ADD / DEL               */
/* ------------------------------------------------------------------ */

enum ToriRSServerSocialResult
ToriRSServer_FriendsAdd(
    int64_t name37,
    int64_t target37);

enum ToriRSServerSocialResult
ToriRSServer_FriendsDel(
    int64_t name37,
    int64_t target37);

enum ToriRSServerSocialResult
ToriRSServer_FriendsIgnoreAdd(
    int64_t name37,
    int64_t target37);

enum ToriRSServerSocialResult
ToriRSServer_FriendsIgnoreDel(
    int64_t name37,
    int64_t target37);

/* ------------------------------------------------------------------ */
/* Queries — what an encoder needs to write a packet                   */
/* ------------------------------------------------------------------ */

/** How many names are in this player's friend list. */
int
ToriRSServer_FriendsCount(int64_t name37);

/**
 * One row of the friend list, in insertion order.
 *
 * `*out_world` is the number the wire carries and the client draws: **0 when
 * the friend is offline OR when `isVisibleTo` says this viewer may not see
 * them**, non-zero otherwise. That conflation is the reference's
 * (`sendPlayerWorldUpdate`, FriendServer.ts:475) and is the whole of how
 * "Private chat: off" hides you from your own friends.
 *
 * Returns 0 for an out-of-range index, leaving the outputs untouched.
 */
int
ToriRSServer_FriendsGet(
    int64_t name37,
    int index,
    int64_t* out_name37,
    int* out_world);

int
ToriRSServer_FriendsIgnoreCount(int64_t name37);

int
ToriRSServer_FriendsIgnoreGet(
    int64_t name37,
    int index,
    int64_t* out_name37);

/** Is `other37` in `name37`'s friend / ignore list? */
int
ToriRSServer_FriendsIsFriend(
    int64_t name37,
    int64_t other37);

int
ToriRSServer_FriendsIsIgnored(
    int64_t name37,
    int64_t other37);

/**
 * May `viewer37` see `other37`'s online status?
 *
 * FriendServerRepository.ts:332-355, ported unchanged. Note the asymmetry: it
 * is `other`'s ignore list and `other`'s private mode that decide, and
 * `viewer`'s staff level that overrides.
 */
int
ToriRSServer_FriendsVisibleTo(
    int64_t viewer37,
    int64_t other37);

/**
 * Everyone who has `name37` in their friend list — the reference's
 * `getFollowers`, which is what a login, a logout or a chat-mode change has to
 * broadcast to.
 *
 * Writes up to `max` names and returns how many exist; a return greater than
 * `max` means the caller's buffer was too small.
 */
int
ToriRSServer_FriendsFollowers(
    int64_t name37,
    int64_t* out,
    int max);

/* ------------------------------------------------------------------ */
/* Private messages                                                    */
/* ------------------------------------------------------------------ */

/**
 * The next message id, which is **never 0**.
 *
 * The client dedupes private messages against a zero-filled ring
 * (`app->pm_message_ids`), so a 0 id is a message it silently drops — the
 * reference says so in as many words at `World.pmCount` ("can't be 0 as
 * clients will ignore the pm, their array is filled with 0 as default").
 *
 * The reference mixes a random byte in to keep ids apart across worlds and
 * restarts; there is one world here, and this tree keeps its randomness behind
 * one fixed seed on purpose, so this counts deterministically instead.
 */
int32_t
ToriRSServer_FriendsNextPmId(void);

/* ------------------------------------------------------------------ */
/* Caps — content's numbers, read by name                              */
/* ------------------------------------------------------------------ */

/*
 * `^friend_max`, `^ignore_max` and `^private_message_max_bytes` out of the
 * content tree's `.constant` files, the same seam `^lootdrop_duration` uses
 * (CONTENT_ARCHITECTURE.md §8.2(e)). They are not enum keys and not C
 * literals: the reference states them as engine literals
 * (FriendServerRepository.ts:231,268 and MessagePrivateHandler.ts:13), and a
 * cap is a config-shaped constant, which this tree's rules put in content.
 *
 * **Until content declares them** — this lane could not write the content tree
 * — they are absent, which is reported once to stderr and falls back to the
 * storage ceiling above. That is a deliberately visible degradation and not a
 * hidden default: a missing cap means "as many as the array holds", never a
 * number this file made up.
 *
 * `_bytes`, not `_chars`: the private-message cap counts the *packed* bytes on
 * the wire, which is what the reference tests (`input.length > 100`, on the raw
 * slice, before WordPack.unpack) and what this server tests. Roughly two typed
 * characters ride in each byte, so a cap named for characters would have been a
 * cap that lied by a factor of two.
 */
int
ToriRSServer_FriendsCapFriends(void);

int
ToriRSServer_FriendsCapIgnores(void);

int
ToriRSServer_FriendsCapPmBytes(void);

/* ------------------------------------------------------------------ */
/* Spam protection                                                     */
/* ------------------------------------------------------------------ */

/**
 * The reference's `player.socialProtect`: **one social packet per tick**, per
 * player, across the whole family (both list adds, both deletes, the private
 * message and public chat). Every one of the six handlers checks it first and
 * latches it (e.g. FriendListAddHandler.ts:9,14).
 *
 * Returns 1 and latches when the packet may be processed, 0 when this player
 * has already spent this tick's social packet. `phase_cleanup_player` clears
 * the latch, where the reference clears it in `resetEntity`.
 *
 * It matters more here than it did in 2004: the modern client can drive these
 * paths from CS2 far faster than the 2004 one could from its own UI.
 */
int
ToriRSServer_FriendsSocialGate(struct ToriRSServerPlayer* player);

#endif
