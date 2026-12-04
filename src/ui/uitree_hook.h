#ifndef SRC_UI_UITREE_HOOK_H
#define SRC_UI_UITREE_HOOK_H

#include "ui/uitree_pool.h"
#include <stdint.h>

/*
 * A component's runtime script hooks — the "when X happens, run script N with
 * these arguments" bindings, whether the cache declared them or a CS2
 * `if_seton*` armed them at runtime.
 *
 * ------------------------------------------------------------------
 * Where they live: one run per node in the tree's arena
 * ------------------------------------------------------------------
 *
 * A hooked node used to own a block of thirty-three 40-byte slots (1,320
 * bytes) plus a heap tail per argument list and per string. An OSRS 243
 * teleport sweep held 1,745 of those blocks, 2.3 MB, and 3,450 argument
 * tails beside them, to describe about two hooks a node.
 *
 * Now a node holds a 16-bit handle (`hooks`, 0 for none) into its tree's run
 * arena (struct UITreeRuns, ui/uitree_pool.h -- the arena menu options and
 * op keys are runs in). A hooks run is:
 *
 *   u64  kind mask     bit k set = hook kind k is bound
 *   per set kind, in kind order:
 *     i32  script id   always > 0
 *     u8   argc        bits 0..6; bit 7 set = a str_mask follows
 *     u8   str_argc
 *     u64  str_mask    only when bit 7 of argc says so
 *     i32  the ints, argc of them
 *     the strings, str_argc of them, each NUL-terminated, back to back
 *
 * Nothing is aligned (the ints are read with memcpy) and the encoding is
 * canonical, so two equal hook sets are equal runs. A run moves when any run
 * of the same tree is written (the arena appends and compacts), so a read
 * hands back a VIEW -- `struct UITreeRuntimeScriptHook` pointing into the
 * arena -- that is valid until the next write to the tree's runs. A view is
 * for reading now or for handing straight to a dispatch, which copies what it
 * needs into its task. A caller that must hold a hook across code that can
 * write the tree takes a copy (UITree_HookInitCopy) and releases it with
 * UITree_HookClear. The accessors assert a view has not outlived its arena.
 *
 * Lookups walk only the set entries before the wanted kind, so a per-frame
 * read (the timer pass, the transmit pumps, the hover walk's mask test) is
 * O(hooks the node has), not O(kinds).
 */

/* Widest argument list a hook may carry. The widest `if_seton*` in
 * cache.osrs239 carries 44 arguments. */
#define UITREE_HOOK_ARG_MAX 64
/* Script 150's nine operation labels are the widest currently known hook;
 * keep headroom so valid signatures are not silently truncated. */
#define UITREE_HOOK_STR_ARG_MAX 16
/* Longest string argument a FIXED-WIDTH snapshot keeps (the transmit pumps'
 * task records), including the terminator. The run itself keeps a string
 * whole. */
#define UITREE_HOOK_STR_ARG_LEN 80

/*
 * The hook kinds, in the order a run stores them and the dump walks them.
 * Adding one here means adding its name to the table in uitree_hook.c; a
 * static assert there keeps the two the same length.
 */
enum UITreeHookKind
{
    UITREE_HOOK_NONE = -1,
    UITREE_HOOK_ON_CLICK = 0,
    UITREE_HOOK_ON_HOLD,
    UITREE_HOOK_ON_MOUSE_OVER,
    UITREE_HOOK_ON_MOUSE_LEAVE,
    UITREE_HOOK_ON_MOUSE_REPEAT,
    UITREE_HOOK_ON_CLICK_REPEAT,
    UITREE_HOOK_ON_RELEASE,
    /* BUTTON_TARGET selection lifecycle. Spellbook icons use these to swap
     * their outline when target mode is armed/cancelled. */
    UITREE_HOOK_ON_TARGET_ENTER,
    UITREE_HOOK_ON_TARGET_LEAVE,
    UITREE_HOOK_ON_DRAG,
    UITREE_HOOK_ON_DRAG_COMPLETE,
    UITREE_HOOK_ON_SCROLL_WHEEL,
    UITREE_HOOK_ON_KEY,
    /* Key-DOWN and key-UP, distinct from on_key (which is "key typed" and
     * carries a character as well as a code). CS2 opcodes 1430/2430 and
     * 1431/2431 — the vendor opcode table calls those SETONITEMONITEM and
     * SETONCLANSETTINGS, but the rev-239 client hands them the pressed and
     * released key lists (class415, fields 4154 and 4060), one dispatch per
     * key code, and script6007 registers them as exactly that: the pair that
     * rebuilds the inventory when shift goes down and comes back up. */
    UITREE_HOOK_ON_KEY_DOWN,
    UITREE_HOOK_ON_KEY_UP,
    UITREE_HOOK_ON_OP,
    UITREE_HOOK_ON_TIMER,
    UITREE_HOOK_ON_VAR_TRANSMIT,
    UITREE_HOOK_ON_INV_TRANSMIT,
    UITREE_HOOK_ON_MISC_TRANSMIT,
    /** CC/IF_SETONFRIENDTRANSMIT. Like on_misc_transmit it carries no trigger
     *  list: every registered hook re-runs when the friend store changes. */
    UITREE_HOOK_ON_FRIEND_TRANSMIT,
    /** CC/IF_SETONCHATTRANSMIT. No trigger list either: the reference bumps
     *  one chat stamp per message and every registered hook re-runs against
     *  it. The chatbox's own hook (`chat_onchattransmit`, registered by
     *  `[clientscript,chatbox_init]`) is what redraws the 500 line
     *  components -- the client writes none of them itself. */
    UITREE_HOOK_ON_CHAT_TRANSMIT,
    UITREE_HOOK_ON_DIALOG_ABORT,
    UITREE_HOOK_ON_RESIZE,
    UITREE_HOOK_ON_SUB_CHANGE,
    /* An IF3 text-entry field's three lifecycle events (CC/IF_INPUT_SETON*).
     * They belong to component type 12, the editable field CC_CREATE builds —
     * see `rs_text.input` in uitree.h. SUBMIT is Enter, UPDATE is every
     * accepted keystroke, and FOCUSCHANGED fires on both taking and losing the
     * caret. The hiscores search box registers submit and focuschanged and does
     * its lookup from the latter (`torirs_hiscores_from_text`, script 7527).
     *
     * `cc_input_setonabort` has no kind because nothing in cache.osrs239
     * registers one; it stays an unmodeled event in rs_cs2_host.c. */
    UITREE_HOOK_ON_INPUT_SUBMIT,
    UITREE_HOOK_ON_INPUT_UPDATE,
    UITREE_HOOK_ON_INPUT_FOCUS_CHANGED,
    /* The server-driven transmits with no trigger list (CC/IF_SETON*TRANSMIT
     * 1421, 1425, 1426, 1428, 1429): every registered hook re-runs when the
     * friends chat, the offer slots, the trading post, the clan settings or the
     * clan channel change. */
    UITREE_HOOK_ON_CLAN_TRANSMIT,
    UITREE_HOOK_ON_STOCK_TRANSMIT,
    UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT,
    UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT,
    UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT,
    UITREE_HOOK_KIND_COUNT
};

_Static_assert(UITREE_HOOK_KIND_COUNT <= 64, "a run's kind mask is 64 bits");

/** The kind-mask bit for `kind`. */
#define UITREE_HOOK_BIT(kind) (UINT64_C(1) << (kind))

/*
 * One hook, as read. A VIEW when it came from UITree_Hook (it points into the
 * tree's run arena and is valid until the next write to that tree's runs), a
 * COPY when it came from UITree_HookInitCopy (it owns its bytes until
 * UITree_HookClear). All zero is "no hook".
 */
struct UITreeRuntimeScriptHook
{
    /** The clientscript to run. <= 0 means "no hook here"; every other field is
     *  then zero. */
    int script_id;
    /** Number of int arguments. */
    int argc;
    /** Number of string arguments. */
    int str_argc;
    /** Bit i set = argument position i is a string; strings are in position
     *  order (k-th set bit -> string k). */
    uint64_t str_mask;

    /* Private -- go through the accessors below. `args`: argc native ints,
     * unaligned. `strs`: str_argc NUL-terminated strings back to back. */
    uint8_t const* args;
    char const* strs;
    /* A view's arena and its `moves` when the view was taken; NULL for a copy. */
    struct UITreeRuns const* runs;
    uint32_t runs_moves;
    /* A copy's block; NULL for a view. */
    void* owned;
};

/* ------------------------------------------------------------------ */
/* One hook                                                            */
/* ------------------------------------------------------------------ */

/** Is anything bound here? The one test callers should make before reading. */
int
UITree_HookIsSet(struct UITreeRuntimeScriptHook const* hook);

/** Argument `index`. Asserts `0 <= index < argc`. */
int
UITree_HookArg(
    struct UITreeRuntimeScriptHook const* hook,
    int index);

/** Copy the int arguments into `out[0..cap)`; returns how many were written
 *  (min(argc, cap)). The bulk read a dispatch wants. */
int
UITree_HookArgsCopy(
    struct UITreeRuntimeScriptHook const* hook,
    int* out,
    int cap);

/** String argument `index`. Asserts `0 <= index < str_argc`. Valid as long as
 *  the hook is. */
char const*
UITree_HookStr(
    struct UITreeRuntimeScriptHook const* hook,
    int index);

/** Fill `out[0..cap)` with the string arguments, "" past `str_argc`. The
 *  dispatch tasks take a fixed-width array of pointers; this is that shape. */
void
UITree_HookStrArgv(
    struct UITreeRuntimeScriptHook const* hook,
    char const** out,
    int cap);

/** Would binding `script_id` with these arguments leave the hook exactly as it
 *  already is? Applies the setter's clamps and NULL normalisations first, so a
 *  true answer means "identical", not "similar".
 *
 *  For skipping a re-registration: `if_seton*` is re-armed wholesale whenever a
 *  script rebuilds an interface, and the great majority of those calls re-state
 *  the binding already there. */
int
UITree_HookEquals(
    struct UITreeRuntimeScriptHook const* hook,
    int script_id,
    int const* argv,
    int argc,
    uint64_t str_mask,
    char const* const* strv,
    int str_argc);

/** Do two hooks bind the same script with the same arguments? */
int
UITree_HookSame(
    struct UITreeRuntimeScriptHook const* a,
    struct UITreeRuntimeScriptHook const* b);

/** A copy of `src` (a view or a copy) that owns its bytes, into an
 *  UNINITIALISED `dst`. Release it with UITree_HookClear. */
void
UITree_HookInitCopy(
    struct UITreeRuntimeScriptHook* dst,
    struct UITreeRuntimeScriptHook const* src);

/** Release a copy's bytes and zero the hook. On a view it only zeroes. */
void
UITree_HookClear(struct UITreeRuntimeScriptHook* hook);

/** The field name of `kind` ("on_click", …), for diagnostics. */
char const*
UITree_HookKindName(enum UITreeHookKind kind);

/* ------------------------------------------------------------------ */
/* A node's hooks (ui/uitree_hook.c; the node is `c` of `tree`)        */
/* ------------------------------------------------------------------ */

struct UITree;

/** The kinds bound on node `c` (UITREE_HOOK_BIT per kind); 0 for none. */
uint64_t
UITree_HookMask(
    struct UITree const* tree,
    int c);

/** Is `kind` bound on node `c`? */
int
UITree_HasHook(
    struct UITree const* tree,
    int c,
    enum UITreeHookKind kind);

/** Node `c`'s hook of `kind` as a view; all zero when it has none. Valid until
 *  the next write to the tree's runs. */
struct UITreeRuntimeScriptHook
UITree_Hook(
    struct UITree const* tree,
    int c,
    enum UITreeHookKind kind);

/**
 * Bind `kind` on node `c`, replacing what was there; a `script_id <= 0`
 * unbinds it. `argc`/`str_argc` are clamped to the caps above, a NULL `argv`
 * or `strv` means none, and a NULL string is "". The node's last hook going
 * releases its run.
 *
 * The raw write: it neither resyncs the tree's hook sets nor notes a
 * mutation. UITree_ApplyRuntimeHook is the script path (it does both);
 * UITree_HookSetAt is the write plus the set resync, for tests and tools.
 */
void
UITree_HookWriteAt(
    struct UITree* tree,
    int c,
    enum UITreeHookKind kind,
    int script_id,
    int const* argv,
    int argc,
    uint64_t str_mask,
    char const* const* strv,
    int str_argc);

/** UITree_HookWriteAt, then UITree_SyncHookMembership. */
void
UITree_HookSetAt(
    struct UITree* tree,
    int c,
    enum UITreeHookKind kind,
    int script_id,
    int const* argv,
    int argc,
    uint64_t str_mask,
    char const* const* strv,
    int str_argc);

/** Unbind every kind in `kinds` on node `c` (one rewrite of its run). Raw, like
 *  UITree_HookWriteAt. */
void
UITree_HooksClearKinds(
    struct UITree* tree,
    int c,
    uint64_t kinds);

/** Release node `c`'s run: every hook goes. Raw. */
void
UITree_HooksRelease(
    struct UITree* tree,
    int c);

/** Node `dst` (which has no hooks) gets a copy of node `src`'s. Raw. */
void
UITree_HooksCopy(
    struct UITree* tree,
    int dst,
    int src);

/** Do node `a` of `ta` and node `b` of `tb` carry the same hooks? On a
 *  difference `*kind_name` names the first kind that differs. */
int
UITree_HooksEqualAcross(
    struct UITree const* ta,
    int a,
    struct UITree const* tb,
    int b,
    char const** kind_name);

#endif
