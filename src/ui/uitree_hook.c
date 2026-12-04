#include "ui/uitree_hook.h"
#include "mem/torirs_mem.h"

#include "ui/uitree.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * Kind names, positionally. Must match `enum UITreeHookKind` entry for entry —
 * the static assert below only catches a length mismatch, which is the failure
 * that has actually happened (four hooks added and not named, silently
 * relabelling everything past on_mouse_repeat, so an on_target_enter read back
 * as "on_scroll_wheel" and the spellbook looked wired when it was not).
 */
static char const* const k_kind_names[] = {
    "on_click",           "on_hold",
    "on_mouse_over",      "on_mouse_leave",
    "on_mouse_repeat",    "on_click_repeat",
    "on_release",         "on_target_enter",
    "on_target_leave",    "on_drag",
    "on_drag_complete",   "on_scroll_wheel",
    "on_key",             "on_key_down",
    "on_key_up",          "on_op",
    "on_timer",           "on_var_transmit",
    "on_inv_transmit",    "on_misc_transmit",
    "on_friend_transmit", "on_chat_transmit",
    "on_dialog_abort",    "on_resize",
    "on_sub_change",      "on_input_submit",
    "on_input_update",    "on_input_focus_changed",
    "on_clan_transmit",   "on_stock_transmit",
    "on_active_offers_transmit", "on_clan_settings_transmit",
    "on_clan_channel_transmit",
};

_Static_assert(
    sizeof(k_kind_names) / sizeof(k_kind_names[0]) == UITREE_HOOK_KIND_COUNT,
    "the kind-name table must name every UITreeHookKind, in order");

/* The run's byte layout (ui/uitree_hook.h). */
#define HOOK_RUN_MASK_BYTES 8u
#define HOOK_ENTRY_HEADER 6u
#define HOOK_ARGC_HAS_MASK 0x80u
#define HOOK_ARGC_BITS 0x7Fu
_Static_assert(UITREE_HOOK_ARG_MAX <= HOOK_ARGC_BITS, "argc fits its 7 bits");
_Static_assert(UITREE_HOOK_STR_ARG_MAX <= 0xFF, "str_argc fits its byte");

/* Encode a run in a stack buffer up to this long; a longer one (long tooltip
 * strings) is built in a temporary allocation. */
#define HOOK_RUN_STACK 512u

/* ------------------------------------------------------------------ */
/* One hook                                                            */
/* ------------------------------------------------------------------ */

/* A view must not be read after a write to its tree's runs: the bytes may have
 * moved under it. */
static void
hook_check(struct UITreeRuntimeScriptHook const* hook)
{
    assert(hook);
    assert((!hook->runs || hook->runs->moves == hook->runs_moves) &&
           "hook view read after a write to the tree's runs; take a copy (UITree_HookInitCopy)");
    (void)hook;
}

/* Bytes of the `count` NUL-terminated strings starting at `strs`. */
static size_t
hook_strs_bytes(
    char const* strs,
    int count)
{
    char const* at = strs;

    for( int i = 0; i < count; i++ )
        at += strlen(at) + 1u;
    return (size_t)(at - strs);
}

int
UITree_HookIsSet(struct UITreeRuntimeScriptHook const* hook)
{
    assert(hook);
    return hook->script_id > 0;
}

int
UITree_HookArg(
    struct UITreeRuntimeScriptHook const* hook,
    int index)
{
    int value;

    hook_check(hook);
    assert(index >= 0);
    assert(index < hook->argc && "hook argument index out of range");
    assert(hook->args);
    memcpy(&value, hook->args + (size_t)index * sizeof(int), sizeof(int));
    return value;
}

int
UITree_HookArgsCopy(
    struct UITreeRuntimeScriptHook const* hook,
    int* out,
    int cap)
{
    int n;

    hook_check(hook);
    assert(out);
    n = hook->argc < cap ? hook->argc : cap;
    if( n > 0 )
        memcpy(out, hook->args, (size_t)n * sizeof(int));
    return n > 0 ? n : 0;
}

char const*
UITree_HookStr(
    struct UITreeRuntimeScriptHook const* hook,
    int index)
{
    char const* at;

    hook_check(hook);
    assert(index >= 0);
    assert(index < hook->str_argc && "hook string index out of range");
    assert(hook->strs);
    at = hook->strs;
    for( int i = 0; i < index; i++ )
        at += strlen(at) + 1u;
    return at;
}

void
UITree_HookStrArgv(
    struct UITreeRuntimeScriptHook const* hook,
    char const** out,
    int cap)
{
    char const* at;

    hook_check(hook);
    assert(out);
    at = hook->strs;
    for( int i = 0; i < cap; i++ )
    {
        if( i < hook->str_argc )
        {
            out[i] = at;
            at += strlen(at) + 1u;
        }
        else
            out[i] = "";
    }
}

/* The setter's clamps, shared by the write and the equality test: the question
 * Equals answers is "would setting it change the hook", and only post-clamp
 * values decide that. An argument list of 70 and one of 64 land on the same
 * hook, and so do a NULL `strv` and a str_argc of 0. */
static void
hook_clamp(
    int const* argv,
    int* argc,
    char const* const* strv,
    int* str_argc)
{
    if( *argc > UITREE_HOOK_ARG_MAX )
        *argc = UITREE_HOOK_ARG_MAX;
    if( *argc < 0 || !argv )
        *argc = 0;
    if( *str_argc > UITREE_HOOK_STR_ARG_MAX )
        *str_argc = UITREE_HOOK_STR_ARG_MAX;
    if( *str_argc < 0 || !strv )
        *str_argc = 0;
}

int
UITree_HookEquals(
    struct UITreeRuntimeScriptHook const* hook,
    int script_id,
    int const* argv,
    int argc,
    uint64_t str_mask,
    char const* const* strv,
    int str_argc)
{
    char const* at;

    hook_check(hook);

    if( script_id <= 0 )
        return hook->script_id <= 0;

    hook_clamp(argv, &argc, strv, &str_argc);

    if( hook->script_id != script_id )
        return 0;
    if( hook->str_mask != str_mask )
        return 0;
    if( hook->argc != argc )
        return 0;
    if( hook->str_argc != str_argc )
        return 0;
    if( argc > 0 && memcmp(hook->args, argv, (size_t)argc * sizeof(int)) != 0 )
        return 0;
    /* The write turns a NULL into "", so compare against what it would store. */
    at = hook->strs;
    for( int i = 0; i < str_argc; i++ )
    {
        if( strcmp(at, strv[i] ? strv[i] : "") != 0 )
            return 0;
        at += strlen(at) + 1u;
    }
    return 1;
}

int
UITree_HookSame(
    struct UITreeRuntimeScriptHook const* a,
    struct UITreeRuntimeScriptHook const* b)
{
    size_t la;

    hook_check(a);
    hook_check(b);
    if( a->script_id != b->script_id || a->argc != b->argc || a->str_argc != b->str_argc ||
        a->str_mask != b->str_mask )
        return 0;
    if( a->argc > 0 && memcmp(a->args, b->args, (size_t)a->argc * sizeof(int)) != 0 )
        return 0;
    if( a->str_argc == 0 )
        return 1;
    la = hook_strs_bytes(a->strs, a->str_argc);
    return la == hook_strs_bytes(b->strs, b->str_argc) && memcmp(a->strs, b->strs, la) == 0;
}

void
UITree_HookInitCopy(
    struct UITreeRuntimeScriptHook* dst,
    struct UITreeRuntimeScriptHook const* src)
{
    size_t args_bytes;
    size_t strs_bytes;
    uint8_t* block;

    assert(dst);
    hook_check(src);
    assert(dst != src);
    memset(dst, 0, sizeof(*dst));
    if( src->script_id <= 0 )
        return;
    args_bytes = (size_t)src->argc * sizeof(int);
    strs_bytes = src->str_argc > 0 ? hook_strs_bytes(src->strs, src->str_argc) : 0u;
    dst->script_id = src->script_id;
    dst->argc = src->argc;
    dst->str_argc = src->str_argc;
    dst->str_mask = src->str_mask;
    if( args_bytes + strs_bytes == 0 )
        return;
    block = (uint8_t*)ToriMem_Alloc(ToriMem_Ui(), args_bytes + strs_bytes);
    assert(block);
    if( args_bytes )
        memcpy(block, src->args, args_bytes);
    if( strs_bytes )
        memcpy(block + args_bytes, src->strs, strs_bytes);
    dst->args = block;
    dst->strs = (char const*)(block + args_bytes);
    dst->owned = block;
}

void
UITree_HookClear(struct UITreeRuntimeScriptHook* hook)
{
    if( !hook )
        return;
    ToriMem_Free(ToriMem_Ui(), hook->owned);
    memset(hook, 0, sizeof(*hook));
}

char const*
UITree_HookKindName(enum UITreeHookKind kind)
{
    assert(kind >= 0);
    assert(kind < UITREE_HOOK_KIND_COUNT && "hook kind out of range");
    return k_kind_names[kind];
}

/* ------------------------------------------------------------------ */
/* A node's run                                                        */
/* ------------------------------------------------------------------ */

/* One decoded entry of a run. */
struct HookEntry
{
    int script_id;
    int argc;
    int str_argc;
    uint64_t str_mask;
    uint8_t const* args;
    char const* strs;
    /* The entry's bytes, header included. */
    uint8_t const* bytes;
    size_t len;
};

static size_t
hook_entry_parse(
    uint8_t const* p,
    uint8_t const* end,
    struct HookEntry* out)
{
    uint8_t const* at = p;
    int32_t script_id;
    uint8_t argc_byte;

    (void)end; /* read by the asserts only */
    assert(p + HOOK_ENTRY_HEADER <= end);
    memcpy(&script_id, at, sizeof(script_id));
    at += sizeof(script_id);
    argc_byte = *at++;
    out->script_id = script_id;
    out->argc = (int)(argc_byte & HOOK_ARGC_BITS);
    out->str_argc = (int)*at++;
    out->str_mask = 0;
    if( argc_byte & HOOK_ARGC_HAS_MASK )
    {
        memcpy(&out->str_mask, at, sizeof(out->str_mask));
        at += sizeof(out->str_mask);
    }
    out->args = at;
    at += (size_t)out->argc * sizeof(int);
    out->strs = (char const*)at;
    if( out->str_argc > 0 )
        at += hook_strs_bytes((char const*)at, out->str_argc);
    assert(at <= end && "hook run entry runs past its run");
    assert(out->script_id > 0);
    out->bytes = p;
    out->len = (size_t)(at - p);
    return out->len;
}

/* Node `c`'s run, or NULL when it has no hooks. */
static uint8_t const*
hooks_run(
    struct UITree const* tree,
    int c,
    size_t* len)
{
    uint16_t handle;

    assert(tree);
    assert(c >= 0);
    assert((uint32_t)c < tree->component_count);
    handle = UITree_CompHooks(tree, c);
    if( handle == 0 )
        return NULL;
    return UITreeRuns_At(&tree->runs, handle, len);
}

static uint64_t
run_mask(uint8_t const* run)
{
    uint64_t mask;
    memcpy(&mask, run, sizeof(mask));
    return mask;
}

uint64_t
UITree_HookMask(
    struct UITree const* tree,
    int c)
{
    size_t len;
    uint8_t const* run = hooks_run(tree, c, &len);
    return run ? run_mask(run) : 0;
}

int
UITree_HasHook(
    struct UITree const* tree,
    int c,
    enum UITreeHookKind kind)
{
    assert(kind >= 0);
    assert(kind < UITREE_HOOK_KIND_COUNT);
    return (UITree_HookMask(tree, c) & UITREE_HOOK_BIT(kind)) != 0;
}

struct UITreeRuntimeScriptHook
UITree_Hook(
    struct UITree const* tree,
    int c,
    enum UITreeHookKind kind)
{
    struct UITreeRuntimeScriptHook view;
    struct HookEntry e;
    size_t len;
    uint8_t const* run;
    uint8_t const* at;
    uint8_t const* end;
    uint64_t mask;
    uint64_t before;

    assert(kind >= 0);
    assert(kind < UITREE_HOOK_KIND_COUNT);
    memset(&view, 0, sizeof(view));
    run = hooks_run(tree, c, &len);
    if( !run )
        return view;
    mask = run_mask(run);
    if( !(mask & UITREE_HOOK_BIT(kind)) )
        return view;
    end = run + len;
    at = run + HOOK_RUN_MASK_BYTES;
    /* Skip the entries of the set kinds before this one. */
    for( before = mask & (UITREE_HOOK_BIT(kind) - 1u); before; before &= before - 1u )
        at += hook_entry_parse(at, end, &e);
    hook_entry_parse(at, end, &e);
    view.script_id = e.script_id;
    view.argc = e.argc;
    view.str_argc = e.str_argc;
    view.str_mask = e.str_mask;
    view.args = e.args;
    view.strs = e.strs;
    view.runs = &tree->runs;
    view.runs_moves = tree->runs.moves;
    return view;
}

/* A new binding, post-clamp. */
struct HookNew
{
    int script_id;
    int argc;
    int str_argc;
    uint64_t str_mask;
    int const* argv;
    char const* const* strv;
};

static size_t
hook_new_bytes(struct HookNew const* nw)
{
    size_t bytes = HOOK_ENTRY_HEADER + (nw->str_mask ? sizeof(uint64_t) : 0u) +
                   (size_t)nw->argc * sizeof(int);
    for( int i = 0; i < nw->str_argc; i++ )
        bytes += strlen(nw->strv[i] ? nw->strv[i] : "") + 1u;
    return bytes;
}

static uint8_t*
hook_new_write(
    uint8_t* at,
    struct HookNew const* nw)
{
    int32_t const script_id = nw->script_id;

    memcpy(at, &script_id, sizeof(script_id));
    at += sizeof(script_id);
    *at++ = (uint8_t)((unsigned)nw->argc | (nw->str_mask ? HOOK_ARGC_HAS_MASK : 0u));
    *at++ = (uint8_t)nw->str_argc;
    if( nw->str_mask )
    {
        memcpy(at, &nw->str_mask, sizeof(nw->str_mask));
        at += sizeof(nw->str_mask);
    }
    if( nw->argc > 0 )
    {
        memcpy(at, nw->argv, (size_t)nw->argc * sizeof(int));
        at += (size_t)nw->argc * sizeof(int);
    }
    for( int i = 0; i < nw->str_argc; i++ )
    {
        char const* s = nw->strv[i] ? nw->strv[i] : "";
        size_t const n = strlen(s) + 1u;
        memcpy(at, s, n);
        at += n;
    }
    return at;
}

/*
 * Rewrite node `c`'s run: the kinds in `drop` go, and `kind` (when it is not
 * UITREE_HOOK_NONE) becomes `nw`, or goes when `nw` is NULL. The whole run is
 * re-encoded in kind order -- the encoding is canonical -- into a buffer of its
 * own, because the old entries are read out of the arena the write can move.
 */
static void
hooks_rewrite(
    struct UITree* tree,
    int c,
    uint64_t drop,
    int kind,
    struct HookNew const* nw)
{
    struct HookEntry old[UITREE_HOOK_KIND_COUNT];
    uint8_t stack_buf[HOOK_RUN_STACK];
    uint8_t* buf;
    uint8_t* at;
    size_t old_len = 0;
    size_t len;
    uint8_t const* run;
    uint64_t old_mask = 0;
    uint64_t new_mask;
    uint16_t handle;

    assert(tree);
    run = hooks_run(tree, c, &old_len);
    handle = UITree_CompHooks(tree, c);
    if( run )
    {
        uint8_t const* p = run + HOOK_RUN_MASK_BYTES;
        uint8_t const* const end = run + old_len;

        old_mask = run_mask(run);
        for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
            if( old_mask & UITREE_HOOK_BIT(k) )
                p += hook_entry_parse(p, end, &old[k]);
        assert(p == end && "hook run has trailing bytes");
    }

    new_mask = old_mask & ~drop;
    if( kind != UITREE_HOOK_NONE )
    {
        new_mask &= ~UITREE_HOOK_BIT(kind);
        if( nw )
            new_mask |= UITREE_HOOK_BIT(kind);
    }
    if( new_mask == old_mask && !nw )
        return;
    if( new_mask == 0 )
    {
        if( handle )
        {
            UITreeRuns_Drop(&tree->runs, handle);
            UITree_CompSetHooks(tree, c, 0);
        }
        return;
    }

    len = HOOK_RUN_MASK_BYTES;
    for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
    {
        if( !(new_mask & UITREE_HOOK_BIT(k)) )
            continue;
        len += (k == kind) ? hook_new_bytes(nw) : old[k].len;
    }
    assert(len <= 0xFFFFu && "a node's hooks outgrew one run");

    buf = len <= sizeof(stack_buf) ? stack_buf : (uint8_t*)ToriMem_Alloc(ToriMem_Ui(), len);
    assert(buf);
    memcpy(buf, &new_mask, sizeof(new_mask));
    at = buf + HOOK_RUN_MASK_BYTES;
    for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
    {
        if( !(new_mask & UITREE_HOOK_BIT(k)) )
            continue;
        if( k == kind )
            at = hook_new_write(at, nw);
        else
        {
            memcpy(at, old[k].bytes, old[k].len);
            at += old[k].len;
        }
    }
    assert((size_t)(at - buf) == len);

    if( handle )
        UITreeRuns_Replace(&tree->runs, handle, buf, len);
    else
        UITree_CompSetHooks(tree, c, UITreeRuns_Put(&tree->runs, buf, len));
    if( buf != stack_buf )
        ToriMem_Free(ToriMem_Ui(), buf);
}

/* Positional, so the tail does not go missing — it arrives as "". See the same
 * warning in task_cs2_run.c for what that looks like from the outside
 * (clientscript 149's fifth op label silently stopped existing). Once per
 * script id: a grid's repaint hook is re-registered per cell per transmit. */
static void
hook_warn_str_truncation(
    int script_id,
    char const* const* strv,
    int str_argc)
{
    static int warned_script[16];
    static int warned_count = 0;
    int seen = 0;
    int lost = 0;

    /* Only when something is actually lost — a fixed-arity signature whose
     * unused tail is "" drops nothing. */
    for( int i = UITREE_HOOK_STR_ARG_MAX; i < str_argc; i++ )
        if( strv && strv[i] && strv[i][0] != '\0' )
            lost = 1;
    for( int i = 0; i < warned_count; i++ )
        if( warned_script[i] == script_id )
            seen = 1;
    if( lost && !seen )
    {
        if( warned_count < (int)(sizeof(warned_script) / sizeof(warned_script[0])) )
            warned_script[warned_count++] = script_id;
        TORIRS_LOG("uitree: hook clientscript %d passed %d string arguments; only the first "
            "%d are kept and the rest arrive as \"\" (UITREE_HOOK_STR_ARG_MAX)\n",
            script_id,
            str_argc,
            UITREE_HOOK_STR_ARG_MAX);
    }
}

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
    int str_argc)
{
    struct HookNew nw;

    assert(tree);
    assert(kind >= 0);
    assert(kind < UITREE_HOOK_KIND_COUNT);
    if( script_id <= 0 )
    {
        hooks_rewrite(tree, c, 0, kind, NULL);
        return;
    }
    if( str_argc > UITREE_HOOK_STR_ARG_MAX )
        hook_warn_str_truncation(script_id, strv, str_argc);
    hook_clamp(argv, &argc, strv, &str_argc);
    nw.script_id = script_id;
    nw.argc = argc;
    nw.str_argc = str_argc;
    nw.str_mask = str_mask;
    nw.argv = argv;
    nw.strv = strv;
    hooks_rewrite(tree, c, 0, kind, &nw);
}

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
    int str_argc)
{
    UITree_HookWriteAt(tree, c, kind, script_id, argv, argc, str_mask, strv, str_argc);
    UITree_SyncHookMembership(tree, c);
}

void
UITree_HooksClearKinds(
    struct UITree* tree,
    int c,
    uint64_t kinds)
{
    hooks_rewrite(tree, c, kinds, UITREE_HOOK_NONE, NULL);
}

void
UITree_HooksRelease(
    struct UITree* tree,
    int c)
{
    uint16_t handle;

    assert(tree);
    assert(c >= 0);
    handle = UITree_CompHooks(tree, c);
    if( handle == 0 )
        return;
    UITreeRuns_Drop(&tree->runs, handle);
    UITree_CompSetHooks(tree, c, 0);
}

void
UITree_HooksCopy(
    struct UITree* tree,
    int dst,
    int src)
{
    uint16_t handle;

    assert(tree);
    assert(dst >= 0);
    assert(src >= 0);
    assert(UITree_CompHooks(tree, dst) == 0 && "copying hooks over a node that has some");
    handle = UITree_CompHooks(tree, src);
    if( handle == 0 )
        return;
    UITree_CompSetHooks(tree, dst, UITreeRuns_Dup(&tree->runs, handle));
}

int
UITree_HooksEqualAcross(
    struct UITree const* ta,
    int a,
    struct UITree const* tb,
    int b,
    char const** kind_name)
{
    assert(kind_name);
    for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
    {
        struct UITreeRuntimeScriptHook const ha = UITree_Hook(ta, a, (enum UITreeHookKind)k);
        struct UITreeRuntimeScriptHook const hb = UITree_Hook(tb, b, (enum UITreeHookKind)k);

        *kind_name = k_kind_names[k];
        if( ha.script_id != hb.script_id )
            return 0;
        if( ha.script_id > 0 && !UITree_HookSame(&ha, &hb) )
            return 0;
    }
    return 1;
}
