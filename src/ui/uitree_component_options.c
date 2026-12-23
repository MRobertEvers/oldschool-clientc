#include "ui/uitree_component_options.h"
#include "mem/torirs_mem.h"

#include "ui/uitree.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* The arena (ui/uitree_pool.h)                                        */
/* ------------------------------------------------------------------ */

#define UITREE_RUNS_MAX_HANDLES 0x10000u

/* Move every live run to the front of a buffer of `cap` bytes, in handle
 * order, and forget the dead bytes. */
static void
runs_compact(
    struct UITreeRuns* runs,
    uint32_t cap)
{
    uint8_t* bytes = ToriMem_Alloc(ToriMem_Ui(), cap);
    uint32_t at = 0;

    assert(bytes);
    for( uint32_t h = 1; h < runs->handles; h++ )
    {
        if( runs->len[h] == 0 )
            continue;
        memcpy(bytes + at, runs->bytes + runs->off[h], runs->len[h]);
        runs->off[h] = at;
        at += runs->len[h];
    }
    assert(at + runs->dead == runs->used);
    ToriMem_Free(ToriMem_Ui(), runs->bytes);
    runs->bytes = bytes;
    runs->moves++;
    runs->cap = cap;
    runs->used = at;
    runs->dead = 0;
}

/* Room for `len` more bytes at the end: compacted when the dead bytes are at
 * least half of what is used, grown otherwise. */
static void
runs_reserve(
    struct UITreeRuns* runs,
    size_t len)
{
    uint32_t cap;

    if( runs->used + len <= runs->cap )
        return;
    if( runs->dead >= runs->used / 2 && runs->used - runs->dead + len <= runs->cap )
    {
        runs_compact(runs, runs->cap);
        return;
    }
    cap = runs->cap ? runs->cap : 1024u;
    while( cap < runs->used - runs->dead + len + len )
        cap *= 2;
    runs_compact(runs, cap);
}

static uint16_t
runs_handle_new(struct UITreeRuns* runs)
{
    uint32_t h;

    if( runs->free_head )
    {
        h = runs->free_head;
        runs->free_head = runs->off[h];
        return (uint16_t)h;
    }
    if( runs->handles == 0 )
        runs->handles = 1; /* handle 0 is "none" */
    if( runs->handles >= runs->handle_cap )
    {
        uint32_t const cap = runs->handle_cap ? runs->handle_cap * 2 : 256u;
        assert(cap <= UITREE_RUNS_MAX_HANDLES);
        runs->off = ToriMem_Realloc(ToriMem_Ui(), runs->off, cap * sizeof(*runs->off));
        runs->len = ToriMem_Realloc(ToriMem_Ui(), runs->len, cap * sizeof(*runs->len));
        assert(runs->off);
        assert(runs->len);
        runs->handle_cap = cap;
    }
    h = runs->handles++;
    runs->len[h] = 0;
    return (uint16_t)h;
}

uint16_t
UITreeRuns_Put(
    struct UITreeRuns* runs,
    void const* data,
    size_t len)
{
    uint16_t h;

    assert(runs);
    assert(data);
    assert(len > 0);
    assert(len <= 0xFFFFu);
    h = runs_handle_new(runs);
    runs_reserve(runs, len);
    memcpy(runs->bytes + runs->used, data, len);
    runs->off[h] = runs->used;
    runs->len[h] = (uint16_t)len;
    runs->used += (uint32_t)len;
    return h;
}

void
UITreeRuns_Replace(
    struct UITreeRuns* runs,
    uint16_t handle,
    void const* data,
    size_t len)
{
    assert(runs);
    assert(data);
    assert(handle != 0);
    assert(handle < runs->handles);
    assert(runs->len[handle] != 0);
    assert(len > 0);
    assert(len <= 0xFFFFu);
    runs->moves++;
    if( len <= runs->len[handle] )
    {
        memmove(runs->bytes + runs->off[handle], data, len);
        runs->dead += runs->len[handle] - (uint32_t)len;
        runs->len[handle] = (uint16_t)len;
        return;
    }
    /* `data` may not point into the arena: reserving can move it. */
    assert(
        (uint8_t const*)data + len <= runs->bytes || (uint8_t const*)data >= runs->bytes + runs->cap);
    runs->dead += runs->len[handle];
    /* Marked free while the arena may compact, so its old bytes are not kept. */
    runs->len[handle] = 0;
    runs_reserve(runs, len);
    memcpy(runs->bytes + runs->used, data, len);
    runs->off[handle] = runs->used;
    runs->len[handle] = (uint16_t)len;
    runs->used += (uint32_t)len;
}

uint16_t
UITreeRuns_Dup(
    struct UITreeRuns* runs,
    uint16_t handle)
{
    uint16_t h;
    size_t len;

    assert(runs);
    assert(handle != 0);
    assert(handle < runs->handles);
    len = runs->len[handle];
    assert(len != 0);
    h = runs_handle_new(runs);
    runs_reserve(runs, len);
    /* After the reserve: it may have moved the source. */
    memcpy(runs->bytes + runs->used, runs->bytes + runs->off[handle], len);
    runs->off[h] = runs->used;
    runs->len[h] = (uint16_t)len;
    runs->used += (uint32_t)len;
    return h;
}

void
UITreeRuns_Drop(
    struct UITreeRuns* runs,
    uint16_t handle)
{
    assert(runs);
    assert(handle != 0);
    assert(handle < runs->handles);
    assert(runs->len[handle] != 0);
    runs->moves++;
    runs->dead += runs->len[handle];
    runs->len[handle] = 0;
    runs->off[handle] = runs->free_head;
    runs->free_head = handle;
}

void
UITreeRuns_Release(struct UITreeRuns* runs)
{
    if( !runs )
        return;
    uint32_t const moves = runs->moves + 1u;
    ToriMem_Free(ToriMem_Ui(), runs->bytes);
    ToriMem_Free(ToriMem_Ui(), runs->off);
    ToriMem_Free(ToriMem_Ui(), runs->len);
    memset(runs, 0, sizeof(*runs));
    runs->moves = moves;
}

void
UITreeRuns_CopyFrom(
    struct UITreeRuns* dst,
    struct UITreeRuns const* src)
{
    assert(dst);
    assert(src);
    *dst = *src;
    dst->bytes = NULL;
    dst->off = NULL;
    dst->len = NULL;
    if( src->cap )
    {
        dst->bytes = ToriMem_Alloc(ToriMem_Ui(), src->cap);
        assert(dst->bytes);
        memcpy(dst->bytes, src->bytes, src->used);
    }
    if( src->handle_cap )
    {
        dst->off = ToriMem_Alloc(ToriMem_Ui(), src->handle_cap * sizeof(*dst->off));
        dst->len = ToriMem_Alloc(ToriMem_Ui(), src->handle_cap * sizeof(*dst->len));
        assert(dst->off);
        assert(dst->len);
        memcpy(dst->off, src->off, src->handles * sizeof(*dst->off));
        memcpy(dst->len, src->len, src->handles * sizeof(*dst->len));
    }
}

size_t
UITreeRuns_Bytes(struct UITreeRuns const* runs)
{
    assert(runs);
    return runs->cap + (size_t)runs->handle_cap * (sizeof(*runs->off) + sizeof(*runs->len));
}

/* ------------------------------------------------------------------ */
/* Menu options                                                        */
/* ------------------------------------------------------------------ */

/*
 * An options run:
 *
 *   u16  text mask    bit 0 option, 1..10 ops[0..9], 11 target verb, 12 base
 *   u16  action mask  bit 0 option_action, 1..10 op_actions[0..9]
 *   i32  one per action bit, in bit order (unaligned)
 *   per text bit, in bit order: u8 length, the bytes, NUL
 */
#define MENU_TEXT_OPTION 0
#define MENU_TEXT_OP0 1
#define MENU_TEXT_VERB (1 + UITREE_MENU_OPTION_SLOTS)
#define MENU_TEXT_BASE (2 + UITREE_MENU_OPTION_SLOTS)
#define MENU_TEXT_COUNT (3 + UITREE_MENU_OPTION_SLOTS)
#define MENU_ACTION_COUNT (1 + UITREE_MENU_OPTION_SLOTS)
#define MENU_RUN_MAX (4 + 4 * MENU_ACTION_COUNT + MENU_TEXT_COUNT * (UITREE_STRING_CAP + 2))

static struct UITree_String const*
menu_text_field(
    struct UITreeMenuOptions const* m,
    int bit)
{
    if( bit == MENU_TEXT_OPTION )
        return &m->option;
    if( bit == MENU_TEXT_VERB )
        return &m->target_verb;
    if( bit == MENU_TEXT_BASE )
        return &m->target_base;
    return &m->ops[bit - MENU_TEXT_OP0];
}

static int
menu_action_field(
    struct UITreeMenuOptions const* m,
    int bit)
{
    return bit == 0 ? m->option_action : m->op_actions[bit - 1];
}

/* `m` encoded into `out` (MENU_RUN_MAX bytes); its length, 0 when empty. */
static size_t
menu_encode(
    struct UITreeMenuOptions const* m,
    uint8_t* out)
{
    uint16_t text_mask = 0;
    uint16_t action_mask = 0;
    size_t at = 4;

    for( int bit = 0; bit < MENU_ACTION_COUNT; bit++ )
    {
        int32_t const action = menu_action_field(m, bit);
        if( action == 0 )
            continue;
        action_mask |= (uint16_t)(1u << bit);
        memcpy(out + at, &action, 4);
        at += 4;
    }
    for( int bit = 0; bit < MENU_TEXT_COUNT; bit++ )
    {
        struct UITree_String const* s = menu_text_field(m, bit);
        if( s->len == 0 )
            continue;
        text_mask |= (uint16_t)(1u << bit);
        out[at++] = s->len;
        memcpy(out + at, s->text, s->len);
        at += s->len;
        out[at++] = '\0';
    }
    if( !text_mask && !action_mask )
        return 0;
    memcpy(out, &text_mask, 2);
    memcpy(out + 2, &action_mask, 2);
    assert(at <= MENU_RUN_MAX);
    return at;
}

/* The run of `component`, or NULL (len 0) when it has none. */
static uint8_t const*
menu_run(
    struct UITree const* tree,
    int component,
    size_t* len)
{
    assert(tree);
    assert(component >= 0);
    *len = 0;
    if( !UITree_CompMenuOptions(tree, component) )
        return NULL;
    return UITreeRuns_At(&tree->runs, UITree_CompMenuOptions(tree, component), len);
}

static struct UITreeMenuText const k_menu_text_none = { "", 0 };

void
UITree_MenuViewCheck(
    struct UITree const* tree,
    struct UITreeMenuView const* view)
{
    assert(tree);
    assert(view);
    assert(view->runs_moves == tree->runs.moves);
    (void)tree;
    (void)view;
}

void
UITree_MenuOptionsView(
    struct UITree const* tree,
    int component,
    struct UITreeMenuView* out)
{
    uint8_t const* run;
    uint16_t text_mask;
    uint16_t action_mask;
    size_t len;
    size_t at = 4;

    assert(out);
    memset(out, 0, sizeof(*out));
    out->runs_moves = tree->runs.moves;
    out->option = k_menu_text_none;
    out->target_verb = k_menu_text_none;
    out->target_base = k_menu_text_none;
    for( int i = 0; i < UITREE_MENU_OPTION_SLOTS; i++ )
        out->ops[i] = k_menu_text_none;
    run = menu_run(tree, component, &len);
    if( !run )
        return;
    memcpy(&text_mask, run, 2);
    memcpy(&action_mask, run + 2, 2);
    for( int bit = 0; bit < MENU_ACTION_COUNT; bit++ )
    {
        int32_t action;
        if( !(action_mask & (1u << bit)) )
            continue;
        memcpy(&action, run + at, 4);
        at += 4;
        if( bit == 0 )
            out->option_action = action;
        else
            out->op_actions[bit - 1] = action;
    }
    for( int bit = 0; bit < MENU_TEXT_COUNT; bit++ )
    {
        struct UITreeMenuText t;
        if( !(text_mask & (1u << bit)) )
            continue;
        t.len = run[at];
        t.text = (char const*)run + at + 1;
        at += 2u + t.len;
        if( bit == MENU_TEXT_OPTION )
            out->option = t;
        else if( bit == MENU_TEXT_VERB )
            out->target_verb = t;
        else if( bit == MENU_TEXT_BASE )
            out->target_base = t;
        else
            out->ops[bit - MENU_TEXT_OP0] = t;
    }
    assert(at == len);
}

/* Text `want` (a MENU_TEXT_* bit) of the node, without decoding the rest. */
static struct UITreeMenuText
menu_text_at(
    struct UITree const* tree,
    int component,
    int want)
{
    uint8_t const* run;
    uint16_t text_mask;
    uint16_t action_mask;
    size_t len;
    size_t at = 4;

    run = menu_run(tree, component, &len);
    if( !run )
        return k_menu_text_none;
    memcpy(&text_mask, run, 2);
    if( !(text_mask & (1u << want)) )
        return k_menu_text_none;
    memcpy(&action_mask, run + 2, 2);
    for( int bit = 0; bit < MENU_ACTION_COUNT; bit++ )
        if( action_mask & (1u << bit) )
            at += 4;
    for( int bit = 0; bit < want; bit++ )
        if( text_mask & (1u << bit) )
            at += 2u + run[at];
    {
        struct UITreeMenuText t;
        t.len = run[at];
        t.text = (char const*)run + at + 1;
        return t;
    }
}

struct UITreeMenuText
UITree_MenuOp(
    struct UITree const* tree,
    int component,
    int index)
{
    assert(index >= 0);
    assert(index < UITREE_MENU_OPTION_SLOTS);
    return menu_text_at(tree, component, MENU_TEXT_OP0 + index);
}

struct UITreeMenuText
UITree_MenuOption(
    struct UITree const* tree,
    int component)
{
    return menu_text_at(tree, component, MENU_TEXT_OPTION);
}

struct UITreeMenuText
UITree_MenuTargetVerb(
    struct UITree const* tree,
    int component)
{
    return menu_text_at(tree, component, MENU_TEXT_VERB);
}

struct UITreeMenuText
UITree_MenuTargetBase(
    struct UITree const* tree,
    int component)
{
    return menu_text_at(tree, component, MENU_TEXT_BASE);
}

bool
UITree_MenuHasOpText(
    struct UITree const* tree,
    int component)
{
    uint32_t const op_bits = ((1u << MENU_TEXT_VERB) - 1u) & ~(1u << MENU_TEXT_OPTION);
    uint8_t const* run;
    uint16_t text_mask;
    uint16_t action_mask;
    size_t len;

    run = menu_run(tree, component, &len);
    if( !run )
        return false;
    memcpy(&text_mask, run, 2);
    if( text_mask & op_bits )
        return true;
    if( !(text_mask & (1u << MENU_TEXT_OPTION)) )
        return false;
    if( !UITree_CompIf3(tree, component) )
        return true;
    memcpy(&action_mask, run + 2, 2);
    return (text_mask & (1u << MENU_TEXT_VERB)) != 0 || (action_mask & 1u) != 0;
}

int
UITree_HasMenuOptions(struct UITree const* tree, int component)
{
    assert(component >= 0);
    return UITree_CompMenuOptions(tree, component) != 0;
}

void
UITree_MenuOptionsGet(
    struct UITree const* tree,
    int component,
    struct UITreeMenuOptions* out)
{
    struct UITreeMenuView view;

    assert(out);
    UITree_MenuOptionsView(tree, component, &view);
    UITree_MenuViewCheck(tree, &view);
    UITree_StringSet(&out->option, view.option.text, view.option.len);
    UITree_StringSet(&out->target_verb, view.target_verb.text, view.target_verb.len);
    UITree_StringSet(&out->target_base, view.target_base.text, view.target_base.len);
    for( int i = 0; i < UITREE_MENU_OPTION_SLOTS; i++ )
    {
        UITree_StringSet(&out->ops[i], view.ops[i].text, view.ops[i].len);
        out->op_actions[i] = view.op_actions[i];
    }
    out->option_action = view.option_action;
}

void
UITree_MenuOptionsSet(
    struct UITree* tree,
    int component,
    struct UITreeMenuOptions const* src)
{
    uint8_t run[MENU_RUN_MAX];
    size_t len;

    assert(tree);
    assert(component >= 0);
    len = src ? menu_encode(src, run) : 0;
    if( len == 0 )
    {
        UITree_MenuOptionsRelease(tree, component);
        return;
    }
    if( UITree_CompMenuOptions(tree, component) )
        UITreeRuns_Replace(&tree->runs, UITree_CompMenuOptions(tree, component), run, len);
    else
        UITree_CompSetMenuOptions(tree, component, UITreeRuns_Put(&tree->runs, run, len));
}

void
UITree_MenuOptionsCopy(
    struct UITree* tree,
    int dst,
    int src)
{
    assert(tree);
    assert(dst >= 0);
    assert(src >= 0);
    /* Releasing dst first would release the source's run with it. */
    assert(dst != src);
    UITree_MenuOptionsRelease(tree, dst);
    if( UITree_CompMenuOptions(tree, src) )
        UITree_CompSetMenuOptions(tree, dst, UITreeRuns_Dup(&tree->runs, UITree_CompMenuOptions(tree, src)));
}

void
UITree_MenuOptionsRelease(
    struct UITree* tree,
    int component)
{
    assert(tree);
    assert(component >= 0);
    if( !UITree_CompMenuOptions(tree, component) )
        return;
    UITreeRuns_Drop(&tree->runs, UITree_CompMenuOptions(tree, component));
    UITree_CompSetMenuOptions(tree, component, 0);
}

/* ------------------------------------------------------------------ */
/* Submenus                                                            */
/* ------------------------------------------------------------------ */

char const*
UITree_MenuSubmenuEntry(
    struct UITree const* tree,
    int component,
    int op_index,
    int entry_index)
{
    assert(component >= 0);
    if( !UITree_CompMenuSubmenus(tree, component) )
        return "";
    if( op_index < 1 || op_index > UITREE_SUBMENU_OP_SLOTS )
        return "";
    if( entry_index < 1 || entry_index > UITREE_SUBMENU_ENTRY_SLOTS )
        return "";
    return UITree_StringText(&UITree_CompMenuSubmenus(tree, component)->ops[op_index - 1][entry_index - 1]);
}

bool
UITree_MenuSubmenuSetEntry(
    struct UITree* tree,
    int component,
    int op_index,
    int entry_index,
    char const* text,
    size_t len)
{
    assert(component >= 0);
    if( op_index < 1 || op_index > UITREE_SUBMENU_OP_SLOTS )
        return false;
    if( entry_index < 1 || entry_index > UITREE_SUBMENU_ENTRY_SLOTS )
        return false;
    if( !UITree_CompMenuSubmenus(tree, component) )
    {
        UITree_CompSetMenuSubmenus(tree, component, ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(struct UITreeMenuSubmenuOptions)));
        assert(UITree_CompMenuSubmenus(tree, component));
    }
    UITree_StringSet(&UITree_CompMenuSubmenus(tree, component)->ops[op_index - 1][entry_index - 1], text, len);
    return true;
}

void
UITree_MenuSubmenuClear(
    struct UITree* tree,
    int component,
    int op_index)
{
    assert(component >= 0);
    if( !UITree_CompMenuSubmenus(tree, component) )
        return;
    if( op_index <= 0 )
    {
        /* Every op cleared = no submenus at all; drop the block. */
        UITree_MenuSubmenuFree(tree, component);
        return;
    }
    if( op_index > UITREE_SUBMENU_OP_SLOTS )
        return;
    for( int i = 0; i < UITREE_SUBMENU_ENTRY_SLOTS; i++ )
        UITree_StringClear(&UITree_CompMenuSubmenus(tree, component)->ops[op_index - 1][i]);
}

void
UITree_MenuSubmenuFree(struct UITree* tree, int component)
{
    assert(component >= 0);
    ToriMem_Free(ToriMem_Ui(), UITree_CompMenuSubmenus(tree, component));
    UITree_CompSetMenuSubmenus(tree, component, NULL);
}

/* ------------------------------------------------------------------ */
/* Op keys                                                             */
/* ------------------------------------------------------------------ */

/*
 * A bindings run: u16 mask of the slots that say anything (bound, or a rate
 * or ignore-held set ahead of the binding), then each such slot's struct
 * UITreeOpKeyBinding, in slot order (unaligned).
 */
#define OPKEY_RUN_MAX (2 + UITREE_OPKEY_SLOTS * sizeof(struct UITreeOpKeyBinding))

int
UITree_HasOpKeys(struct UITree const* tree, int component)
{
    assert(component >= 0);
    return UITree_CompOpKeys(tree, component) != 0;
}

bool
UITree_OpKeySlot(
    struct UITree const* tree,
    int component,
    int slot,
    struct UITreeOpKeyBinding* out)
{
    uint8_t const* run;
    uint16_t mask;
    size_t len;
    size_t at = 2;

    assert(tree);
    assert(component >= 0);
    assert(out);
    assert(slot >= 0);
    assert(slot < UITREE_OPKEY_SLOTS);
    memset(out, 0, sizeof(*out));
    if( !UITree_CompOpKeys(tree, component) )
        return false;
    run = UITreeRuns_At(&tree->runs, UITree_CompOpKeys(tree, component), &len);
    memcpy(&mask, run, 2);
    if( !(mask & (1u << slot)) )
        return false;
    for( int i = 0; i < slot; i++ )
        if( mask & (1u << i) )
            at += sizeof(*out);
    memcpy(out, run + at, sizeof(*out));
    return true;
}

bool
UITree_OpKeysBound(
    struct UITree const* tree,
    int component)
{
    struct UITreeOpKeyBinding b;
    for( int i = 0; i < UITREE_OPKEY_SLOTS; i++ )
        if( UITree_OpKeySlot(tree, component, i, &b) && b.bound )
            return true;
    return false;
}

void
UITree_OpKeysGet(
    struct UITree const* tree,
    int component,
    struct UITreeOpKeys* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
    for( int i = 0; i < UITREE_OPKEY_SLOTS; i++ )
        if( UITree_OpKeySlot(tree, component, i, &out->slots[i]) && out->slots[i].bound )
            out->has_bindings = 1;
}

void
UITree_OpKeysSet(
    struct UITree* tree,
    int component,
    struct UITreeOpKeys const* src)
{
    uint8_t run[OPKEY_RUN_MAX];
    uint16_t mask = 0;
    size_t at = 2;

    assert(tree);
    assert(component >= 0);
    for( int i = 0; src && i < UITREE_OPKEY_SLOTS; i++ )
    {
        static struct UITreeOpKeyBinding const k_unset;
        if( memcmp(&src->slots[i], &k_unset, sizeof(k_unset)) == 0 )
            continue;
        mask |= (uint16_t)(1u << i);
        memcpy(run + at, &src->slots[i], sizeof(src->slots[i]));
        at += sizeof(src->slots[i]);
    }
    if( !mask )
    {
        UITree_OpKeysRelease(tree, component);
        return;
    }
    memcpy(run, &mask, 2);
    if( UITree_CompOpKeys(tree, component) )
        UITreeRuns_Replace(&tree->runs, UITree_CompOpKeys(tree, component), run, at);
    else
        UITree_CompSetOpKeys(tree, component, UITreeRuns_Put(&tree->runs, run, at));
}

void
UITree_OpKeysCopy(
    struct UITree* tree,
    int dst,
    int src)
{
    assert(tree);
    assert(dst >= 0);
    assert(src >= 0);
    /* Releasing dst first would release the source's run with it. */
    assert(dst != src);
    UITree_OpKeysRelease(tree, dst);
    if( UITree_CompOpKeys(tree, src) )
        UITree_CompSetOpKeys(tree, dst, UITreeRuns_Dup(&tree->runs, UITree_CompOpKeys(tree, src)));
}

void
UITree_OpKeysRelease(
    struct UITree* tree,
    int component)
{
    assert(tree);
    assert(component >= 0);
    if( !UITree_CompOpKeys(tree, component) )
        return;
    UITreeRuns_Drop(&tree->runs, UITree_CompOpKeys(tree, component));
    UITree_CompSetOpKeys(tree, component, 0);
}
