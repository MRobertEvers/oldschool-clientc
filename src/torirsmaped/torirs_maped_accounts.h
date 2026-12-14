#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_ACCOUNTS_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_ACCOUNTS_H

/*
 * Accounts: the session's player saves, managed from the editor
 * (docs/MAPED_STATUS.md "Accounts"; owner `accounts`).
 *
 * The session's game server keeps its players under `<live_dir>/saves/`
 * (torirs_maped_live.c sets TORIRSSERVER_SAVES there): one `<name>.ini` per
 * account (torirs_server_save.c's format), the password records under
 * `saves/accounts/`, the quest harness's checkpoints under
 * `saves/checkpoints/`. Only the editor server knows the live dir, so every
 * account operation is a request here; windows never touch the files.
 *
 * Two ways an edit is applied, chosen HERE from the server's player list
 * (CTL_FACT_PLAYERS, torirs_maped_live.c):
 *
 *   online   the account is logged in on the attached session: the edit is a
 *            cheat through the control link (CTL_CHEAT: setlevel, setvar,
 *            item, wield, tele, complete, questmark, maxstats, ...), and a
 *            REFRESH asks the server for `::checkpoint <leg>`, whose file
 *            (`saves/checkpoints/<leg>.ini`, every non-zero varp) is read
 *            back as the account's SNAPSHOT -- what the view shows while the
 *            account is online (flag TORIRSMAPED_ACCT_SNAPSHOT).
 *   offline  the save file is edited in place with a line-preserving codec
 *            (comments and keys this build does not know kept; the server
 *            skips unknown keys). Quest completion has no offline form: those
 *            cheats are QUEUED per account in `<live_dir>/accounts.ini` and
 *            flushed a few seconds after the account logs in.
 *
 * `<live_dir>/accounts.ini` (this module's, the same codec): [session]
 * play_user / play_pass -- the account RUN and Play log in as, surviving a
 * daemon restart; [passwords] <name> = <password> for accounts made here (a
 * dev session: plain text, as the session's default password is in the code);
 * [queue] <name>.<n> = <cheat line>.
 *
 * Wire (protocol v2; strings `u32 len, bytes`; requests 65..80 and facts
 * 191..200 are this owner's, torirs_maped.h):
 *
 *   ACCOUNTS_LIST   (empty)
 *       -> FACT_ACCOUNTS  u32 status (UNSUPPORTED: no session), string live_dir,
 *                         string play_account, u32 link_attached, u32 count,
 *                         count * (string name, u32 flags, i32 x, i32 z,
 *                         i32 level, u32 queued)
 *       Broadcast to every v2 connection whenever the set, an online state
 *       or the play account changes.
 *   ACCOUNT_VIEW    string name
 *       -> FACT_ACCOUNT   u32 status, string name, u32 flags, string status
 *                         ("online at 3222,3218 level 0 ..." / "offline: edits
 *                         write the save"), string display_name, i32 x,
 *                         i32 z, i32 level, u32 stat_count, stat_count *
 *                         (i32 boosted, i32 xp_tenths), u32 varp_count,
 *                         varp_count * (u32 id, i32 value, string name),
 *                         u32 inv_count, inv_count * (u32 slot, i32 obj,
 *                         i32 count), u32 worn_count, ..., u32 bank_count,
 *                         ..., u32 queue_count, queue_count * string,
 *                         u32 quest_count, quest_count * (string dbrow,
 *                         u32 state (TORIRSMAPED_QUEST_*), i32 value),
 *                         then the LOOK and the other containers:
 *                         u32 gender, u32 12, 12 * i32 kit (the save's
 *                         `kit<wearpos>`, else the content default
 *                         `player/configs/appearance.enum`, else -1 -- what
 *                         the game server draws), u32 5, 5 * i32 colour,
 *                         u32 container_count, container_count * (u32 inv,
 *                         string inv name, u32 size, u32 item_count,
 *                         item_count * (u32 slot, i32 obj, i32 count)) --
 *                         every `[container.<inv>]` of the save, the inv's
 *                         size from configs/osrs243/all.inv (0 when unknown)
 *       Broadcast (every window shows the same account the same way); a
 *       status NOT_FOUND names a missing save.
 *   ACCOUNT_CREATE  string name, string password, string fixture ("" = the
 *                   session's play fixture)            -> FACT_ACCOUNT_STATUS,
 *                   then FACT_ACCOUNTS + FACT_ACCOUNT broadcast
 *   ACCOUNT_DELETE  string name                     -> FACT_ACCOUNT_STATUS,
 *                   FACT_ACCOUNTS (refused while online)
 *   ACCOUNT_DUPLICATE string name, string new_name, string password
 *                                                   -> as CREATE
 *   ACCOUNT_USE     string name                     -> FACT_ACCOUNT_STATUS,
 *                   FACT_ACCOUNTS, FACT_LIVE_PLAY (the play account changed)
 *   ACCOUNT_SET     string name, string key, string value
 *                                                   -> FACT_ACCOUNT_STATUS
 *                   (its message names the path: "online: ::setlevel 7 50"
 *                   or "offline: wrote saves/x.ini"; after the message
 *                   `u32 obj, u32 count`: the item an item edit resolved to,
 *                   0xFFFFFFFF 0 for every other edit, so the panel checks
 *                   the view it gets next against what it asked), then
 *                   FACT_ACCOUNT
 *       keys (one vocabulary for the panel and `torirsmapedctl account-set`):
 *         player.x | player.z | player.level  <n>
 *         player.pos                           <x> <z> <level>
 *         stats.<id|name>                      <level 1..99>
 *         stats.<id|name>.xp                   <xp>   (online: grows only)
 *         stats.all                            max | reset
 *         varps.<id|name>  varbits.<id|name>   <value>
 *         vars.<name>                          <value> (varbit first, then varp)
 *         inv.<slot> | worn.<slot> | bank.<slot>  <obj> [count] | -
 *             <obj> is `#<id>` (an id, nothing else is tried), a bare number
 *             (an id), the exact pack name, or a display name exactly one obj
 *             carries (several -> refused, the candidates listed). worn.<slot>
 *             refuses an obj whose wearpos is not that slot (or has none).
 *         inv.clear | worn.clear | bank.clear   (online: inv.clear only, ::clearinv)
 *         container.<inv id|name>.<slot>       <obj> [count] | -   (offline only)
 *         container.<inv id|name>.clear        (offline only)
 *         loadout                              <loadout name> (the loadout's worn
 *                                              and backpack replace the account's;
 *                                              online: ::clearinv, ::item + ::wield
 *                                              per worn item, ::clearinv, ::item per
 *                                              backpack item -- a worn slot the
 *                                              loadout leaves empty keeps its item)
 *         quests.<dbrow>                       complete | mark | reset (reset: the
 *                                              quest's var to 0; not for a proc arm)
 *         quests.all                           mark
 *         cheat                                <line> (online: sent; offline: queued)
 *         refresh                              (online: a checkpoint)
 *   ACCOUNT_PLACE   string name, i32 x, i32 z, i32 level
 *                                                   -> as SET player.pos
 *   LOADOUTS_LIST   (empty)
 *       -> FACT_LOADOUTS  u32 status (UNSUPPORTED: no session), u32 count,
 *                         count * (string name, u32 item_count, item_count *
 *                         (u32 section (0 backpack, 1 worn), u32 slot, i32 obj,
 *                         i32 count))
 *       Loadouts are the session's, in `<live_dir>/accounts.ini` sections
 *       `[loadout.<name>]` (`worn.<slot>` / `inv.<slot>` = `<obj> <count>`);
 *       names are 1..32 of [a-z0-9_] (spaces and '-' become '_'). Broadcast
 *       whenever one is saved or deleted.
 *   LOADOUT_SAVE    string loadout, string account   -> FACT_ACCOUNT_STATUS,
 *                   FACT_LOADOUTS broadcast: the account's worn items and
 *                   backpack (as its view shows them) become the loadout,
 *                   replacing one of the same name
 *   LOADOUT_DELETE  string loadout                   -> FACT_ACCOUNT_STATUS,
 *                   FACT_LOADOUTS broadcast
 *   ACCOUNTS_INVS   (empty)
 *       -> FACT_INVS      u32 count, count * (u32 inv, string name, u32 size)
 *                         -- every inv of configs/osrs243/all.inv: the containers an
 *                         account may hold
 *   ACCOUNTS_QUESTS (empty)
 *       -> FACT_QUESTS    u32 count, count * (string dbrow, string display,
 *                         string var ("varp 29", "varbit 5078", "proc"),
 *                         i32 complete_value)
 *       The quest rows of the content's `quest` dbtable (configs/osrs243/all.dbrow)
 *       with the state each one's `::complete` arm writes
 *       (quests/scripts/quest_cheat.rs2 + the `^constant`s). A quest whose
 *       arm goes through a proc has var "proc": its state cannot be read
 *       from a save.
 *
 *   FACT_ACCOUNT_STATUS  u32 request, u32 status (enum EditorHost_Status),
 *                        string account, string message. To the requester;
 *                        a queue flush broadcasts one with request 0.
 *
 * Varcs are client-side: no server op or cheat writes one for a logged-in
 * player, and a save holds none, so they are not here (the status doc says
 * so).
 *
 * The pure pieces (stat and level tables, name rules, the save codec) are
 * torirs_maped_acctsave.h/.c, compiled into torirs_maped.c just before this
 * file and linked alone by io_server's player editor.
 *
 * BUILD NOTE: torirs_maped_accounts.c is compiled INTO torirs_maped.c after
 * torirs_maped_live.c (it reads the jobs' player list and sends on the
 * control link). Never link it on its own.
 */

#include "torirs_maped.h"
#include "torirs_maped_acctsave.h"

#include <stddef.h>
#include <stdint.h>

enum
{
    TORIRSMAPED_REQ_ACCOUNTS_LIST = 65,
    TORIRSMAPED_REQ_ACCOUNT_VIEW = 66,
    TORIRSMAPED_REQ_ACCOUNT_CREATE = 67,
    TORIRSMAPED_REQ_ACCOUNT_DELETE = 68,
    TORIRSMAPED_REQ_ACCOUNT_DUPLICATE = 69,
    TORIRSMAPED_REQ_ACCOUNT_USE = 70,
    TORIRSMAPED_REQ_ACCOUNT_SET = 71,
    TORIRSMAPED_REQ_ACCOUNT_PLACE = 72,
    TORIRSMAPED_REQ_ACCOUNTS_QUESTS = 73,
    TORIRSMAPED_REQ_LOADOUTS_LIST = 74,
    TORIRSMAPED_REQ_LOADOUT_SAVE = 75,
    TORIRSMAPED_REQ_LOADOUT_DELETE = 76,
    TORIRSMAPED_REQ_ACCOUNTS_INVS = 77,
    TORIRSMAPED_REQ_ACCOUNTS_RANGE_FIRST = 65,
    TORIRSMAPED_REQ_ACCOUNTS_RANGE_LAST = 80,

    TORIRSMAPED_FACT_ACCOUNTS = 191,
    TORIRSMAPED_FACT_ACCOUNT = 192,
    TORIRSMAPED_FACT_ACCOUNT_STATUS = 193,
    TORIRSMAPED_FACT_QUESTS = 194,
    TORIRSMAPED_FACT_LOADOUTS = 195,
    TORIRSMAPED_FACT_INVS = 196,
    TORIRSMAPED_FACT_ACCOUNTS_RANGE_FIRST = 191,
    TORIRSMAPED_FACT_ACCOUNTS_RANGE_LAST = 200,
};

/** FACT_ACCOUNTS / FACT_ACCOUNT flags. */
enum
{
    /** The attached session lists the account among its players. */
    TORIRSMAPED_ACCT_ONLINE = 1,
    /** The session's play account (RUN and Play log in as it). */
    TORIRSMAPED_ACCT_PLAY = 2,
    /** The editor knows its password (made here, or the session's default). */
    TORIRSMAPED_ACCT_PASSWORD = 4,
    /** The view's values are a server checkpoint, not the save. */
    TORIRSMAPED_ACCT_SNAPSHOT = 8,
    /** A checkpoint was asked for and has not landed yet. */
    TORIRSMAPED_ACCT_REFRESHING = 16,
    /** The save file exists (an account may be known only by its queue). */
    TORIRSMAPED_ACCT_SAVE = 32,
};

/** FACT_ACCOUNT quest states. */
enum
{
    /** Its arm goes through a proc, or the var could not be read. */
    TORIRSMAPED_QUEST_UNKNOWN = 0,
    TORIRSMAPED_QUEST_NOT_COMPLETE = 1,
    TORIRSMAPED_QUEST_COMPLETE = 2,
};

/* ---- the quest index -------------------------------------------------------- */

struct ToriRSMapEdAcctQuest
{
    char dbrow[64];
    char display[64];
    /** 0 none (a proc arm), 1 varp, 2 varbit: the kind its name spells. */
    int var_kind;
    /** The var's full name as the arm spells it (`varp_cookquest`). */
    char var[96];
    /** Its id, from the catalog; -1 until the catalog has answered. A name
     *  carries no id (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"). */
    int var_id;
    /** The constant's name and value its arm writes; value -1 unresolved. */
    char constant[64];
    int complete_value;
};

/** Parse the `::complete` arms of quest_cheat.rs2's text: one row per
 *  `if ($row = <dbrow>) {` with the first `%var >= ^constant` (or
 *  `~proc >= ^constant`) test inside it. Returns the count (at most `max`). */
int
ToriRSMapEd_AcctQuestArms(
    const char* text,
    size_t length,
    struct ToriRSMapEdAcctQuest* out,
    int max);

/** The dbrow blocks of `table=quest` in an all.dbrow text: dbrow name and
 *  `data=displayname,<text>`. Returns the count. */
int
ToriRSMapEd_AcctQuestRows(
    const char* text,
    size_t length,
    struct ToriRSMapEdAcctQuest* out,
    int max);

/** `^name = <value>` in a .constant text: 1 and the value when found. */
int
ToriRSMapEd_AcctConstantFind(
    const char* text,
    size_t length,
    const char* name,
    int* out_value);

/* ---- the server hooks (torirs_maped.c) --------------------------------------- */

/** The accounts module's service pass: the registry restored once, logins
 *  noticed (queued cheats flushed), checkpoint refreshes read. Called from
 *  the session pump and the daemon's idle loop; never blocks. */
void
ToriRSMapEd_AccountsService(struct ToriRSMapEd* maped);

#endif
