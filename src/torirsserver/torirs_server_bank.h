#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_BANK_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_BANK_H

struct RSCache_ServerPack;

/*
 * The bank: a 1410-slot container, the settings the interface reads out of
 * varbits, and the deposit/withdraw arithmetic.
 *
 * Split out of torirs_server_world.c because almost none of it is world state. The
 * bank is a container plus a dozen packed player variables, and the only thing
 * it shares with the rest of the tick is "mark it dirty, phase 10 sends it".
 *
 * Two things here are read from the cache rather than written down:
 *
 *   - **Container sizes** come from config group 5 (inv). The bank is 1410
 *     slots at rev 230, the backpack 28 and the worn container 14 — and the
 *     bank's CS2 walks exactly `inv_size(bank)` slots, so a server that
 *     disagrees paints a short grid or walks off the end of one.
 *   - **Varbit bit ranges** come from config group 14. A bank setting is a bit
 *     range inside a shared varplayer, not a variable of its own: withdraw-as-
 *     note is varp 115 bit 0 and the current tab is varp 115 bits 4..7, so
 *     writing either as a whole varp silently destroys the other. Resolving
 *     them through the cache means the ranges cannot drift from the client's.
 *
 * See docs/archive/2026-07/torirs_server_bank.md.
 */

#include <stdint.h>

/* bankmain_init's children of the item grid after its 1,410 cells: nine rules, nine
 * "Tab N" headings, ten empty rows. */
enum
{
    TORIRSSERVER_BANK_GRID_TAB_HEADINGS = 1419,
    TORIRSSERVER_BANK_GRID_TAB_ROWS = 1428,
};


struct ToriRSServer;
struct ToriRSServerPlayer;
struct ToriRSServerItem;

/*
 * No interface, component, container or varbit id appears in this file.
 *
 * Every one of them is the cache's number rather than this server's, so they
 * are named in the content tree and resolved at boot — `torirs_server_ids.h` for the
 * interfaces, components and varbits, `interface_bank/osrs243/bank.constant`
 * for the quantity modes, `bank.enum` for the tab varbits. What is left below
 * is what content cannot state: how much memory a bank takes and what a pending
 * prompt is going to do with the number when it arrives.
 */
enum
{
    /** Slots the mock allocates. The cache's inv config decides how many are
     *  actually used (1410 at rev 239); this is the fallback when there is no
     *  cache to ask, and NOT a ceiling — it was applied as an upper clamp
     *  until 2026-08-02, which silently cost every bank 190 slots. The
     *  allocation is a calloc; there is nothing for a ceiling to protect.
     *  See docs/archive/2026-08/torirs_server_containers.md §5. */
    TORIRSSERVER_BANK_SLOTS = 1220,
    /** Highest tab number (1..9). Each tab's size is a varbit the `bank_tabs`
     *  enum names; a tab the enum does not list has size 0. */
    TORIRSSERVER_BANK_TABS = 9,

    /** What a pending "-X" prompt will do with the number when it arrives. This
     *  is the server's own bookkeeping and never reaches the wire. */
    TORIRSSERVER_BANK_PENDING_NONE = 0,
    TORIRSSERVER_BANK_PENDING_WITHDRAW = 1,
    TORIRSSERVER_BANK_PENDING_DEPOSIT = 2,
};

/**
 * Per-player bank state.
 *
 * The bank's *settings* are not here. They are varbits inside `scope=perm`
 * varps (interface_bank/osrs243/bank.varp), so the saved varps are their only
 * storage and every read goes back to them (ToriRSServer_BankGetVarbit).
 *
 * This struct used to keep a copy of each — tab sizes, insert mode, quantity
 * mode, the X amount, the current tab, the tab display — "because a varbit read
 * is a bit-range lookup". Nothing saved the copies and nothing loaded them back
 * out of the varps, so after a relog they were all zero while the varps held the
 * player's real values. The first tab bookkeeping of the session (a withdraw from
 * a tab, a deposit into one, a drag onto the strip) then wrote nine zeroed tab
 * sizes over the saved ones, and `::bank` wrote all six settings over theirs:
 * bank tabs did not survive a logout (2026-11-16). Do not bring a copy back.
 */
struct ToriRSServerBank
{
    struct ToriRSServerItem* slots;
    /** Slots the cache's inv config says this container has. */
    int size;

    int open;
    /** Withdraw as note rather than as item (varbit bank_withdrawnotes). The one
     *  copy left: every open resets it to 0 (as `~openbank` does), so there is
     *  no saved value for it to fall behind. */
    int note_mode;

    /*
     * A "-X" row that is waiting on the player's number.
     *
     * The prompt is the client's and the answer arrives one or more ticks
     * later, so which slot was clicked and which direction it was going have to
     * be held here — by the time RESUME_P_COUNTDIALOG lands, nothing else
     * remembers. Content that drives the bank through scripts does not use
     * this: a script simply blocks on p_countdialog and keeps its own locals.
     */
    int pending_kind;
    int pending_slot;

    /** Set by any mutation; drained by ToriRSServer_BankFlush in phase 10. A whole
     *  re-transmit rather than a delta: the bank changes in bursts (a deposit-
     *  all moves 28 slots) and 1410 slots is 11 KB, which is nothing once per
     *  interaction and never once per tick. */
    int dirty;
};

/* ------------------------------------------------------------------ */
/* Cache-derived tables                                                */
/* ------------------------------------------------------------------ */

/**
 * Decode config group 5 (inv) and group 14 (varbit).
 *
 * Returns the number of varbits indexed, or 0 when the cache is absent — in
 * which case container sizes fall back to the protocol defaults and every
 * varbit write is dropped with a warning. The bank still runs; the interface
 * simply cannot be told which settings are on.
 */
int
ToriRSServer_BankLoad(struct RSCache_ServerPack* pack);

void
ToriRSServer_BankFree(void);

/** Slot count for a container id, or 0 when the cache did not name one. */
int
ToriRSServer_BankInvSize(int inv_id);

/** Resolve a varbit to the varplayer and bit range holding it. Returns 0 when
 *  the cache has no such record, in which case nothing is written. */
int
ToriRSServer_BankVarbitResolve(
    int varbit_id,
    int* basevar,
    int* lsb,
    int* msb);

/* ------------------------------------------------------------------ */
/* Varbits                                                             */
/* ------------------------------------------------------------------ */

/** Insert `value` into the bit range the cache gives this varbit, and mark the
 *  varplayer holding it for this tick's flush. */
void
ToriRSServer_BankSetVarbit(
    struct ToriRSServer* srv,
    int varbit_id,
    int value);

int
ToriRSServer_BankGetVarbit(
    struct ToriRSServer* srv,
    int varbit_id);

/* ------------------------------------------------------------------ */
/* The bank                                                            */
/* ------------------------------------------------------------------ */

/** Allocate the container and put every setting at its default. Called from
 *  ToriRSServer_WorldPlayerInit — a bank belongs to a player, not to a world. */
void
ToriRSServer_BankInitPlayer(struct ToriRSServerPlayer* player);
void
ToriRSServer_BankShutdownPlayer(struct ToriRSServerPlayer* player);

/** Every player's, for a host tearing the world down. */
void
ToriRSServer_BankShutdown(struct ToriRSServer* srv);

/** Open both halves — main into the gameframe's mainmodal slot, side into its
 *  sidemodal — push every setting varbit, and transmit both containers. */
void
ToriRSServer_BankOpen(struct ToriRSServer* srv);

/** Close both halves and stop transmitting. Safe to call when not open. */
void
ToriRSServer_BankClose(struct ToriRSServer* srv);

/** Transmit the bank if anything changed. Called from phase 10. */
void
ToriRSServer_BankFlush(struct ToriRSServer* srv);

/**
 * Move `amount` of the obj in backpack slot `inv_slot` into the bank.
 *
 * Notes are un-noted on the way in, which is what makes a bank hold one stack
 * of an item rather than two. Returns the number actually moved.
 */
int
ToriRSServer_BankDeposit(
    struct ToriRSServer* srv,
    int inv_slot,
    int amount);

/** Same, from a worn equipment slot. */
int
ToriRSServer_BankDepositWorn(
    struct ToriRSServer* srv,
    int worn_slot,
    int amount);

/** Move `amount` out of bank slot `bank_slot`, as a note when note mode is on
 *  and the obj has a note form. Returns the number actually moved. */
int
ToriRSServer_BankWithdraw(
    struct ToriRSServer* srv,
    int bank_slot,
    int amount);

int
ToriRSServer_BankDepositAllInv(struct ToriRSServer* srv);
int
ToriRSServer_BankDepositAllWorn(struct ToriRSServer* srv);

/** Swap two bank slots, or shuffle one into the other's place when insert mode
 *  is on. */
void
ToriRSServer_BankMoveSlot(
    struct ToriRSServer* srv,
    int from,
    int to);

/**
 * Move the stack at `from_slot` into bank tab `dest_tab` (0 = main / unassigned,
 * 1..9 = a named tab). Rewrites the two tabs' size varbits (`bank_tabs` enum).
 */
void
ToriRSServer_BankMoveToTab(
    struct ToriRSServer* srv,
    int from_slot,
    int dest_tab);

/** Compact the main section towards the end of the tab prefix, preserving tab
 *  boundaries. The reference does this on open and on close. */
void
ToriRSServer_BankReorganize(struct ToriRSServer* srv);

/** How many of an obj the bank holds. */
/** The same, for a player who is not whoever's turn it is — which a test
 *  asserting on two players at once needs and the active-player form cannot
 *  express. */
int
ToriRSServer_BankCountPlayer(
    struct ToriRSServerPlayer* player,
    int obj_id);

int
ToriRSServer_BankCount(
    struct ToriRSServer* srv,
    int obj_id);

/**
 * Former click-router stub. Item withdraw/deposit and settings are content
 * (`[if_buttonN,bankmain:items]` / armed settings comps). Always returns 0.
 */
int
ToriRSServer_BankHandleButton(
    struct ToriRSServer* srv,
    int uid,
    int sub,
    int obj,
    int op);

/** No C pending-X path — content parks on p_countdialog. Always returns 0. */
int
ToriRSServer_BankResumeCountdialog(
    struct ToriRSServer* srv,
    int amount);

#endif
