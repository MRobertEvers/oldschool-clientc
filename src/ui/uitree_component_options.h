#ifndef SRC_UI_UITREE_COMPONENT_OPTIONS_H
#define SRC_UI_UITREE_COMPONENT_OPTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct UITree;
struct UITreeMenuOptions;
struct UITreeMenuView;
struct UITreeOpKeys;
struct UITreeOpKeyBinding;

/*
 * What a component only sometimes carries: its right-click menu options, its
 * op-key bindings, and its CC/IF_SETOPSUBMENU rows.
 *
 * The options and the bindings are RUNS in the tree's arena (UITreeRuns,
 * ui/uitree_pool.h), held by a 16-bit handle on the component, 0 for none.
 * An options run is two masks -- which texts and which actions the node has
 * -- then those actions and those texts, each a length byte, the bytes and a
 * NUL; a bindings run is a mask of the bound slots and those slots. A node
 * with one op word costs a few bytes for it, where the fixed blocks cost 896
 * (thirteen 64-byte texts) and 484 (ten bindings) for any node that had any.
 *
 * READING goes through a view (UITree_MenuOptionsView, or one text through
 * UITree_MenuOp and friends): pointers into the arena, valid until the next
 * write to the same tree's runs, so take the view, read it, and drop it.
 * EDITING decodes the whole run into a struct UITreeMenuOptions on the
 * caller's stack (UITree_MenuOptionsGet), changes it, and writes it back
 * (UITree_MenuOptionsSet); an empty one releases the run.
 *
 * The submenu rows stay a block of their own on the component
 * (menu_submenus), as rare as they are large.
 */

/** One menu text in a view: NUL-terminated `text` of `len` bytes, "" with 0
 *  when the node has none. */
struct UITreeMenuText
{
    char const* text;
    uint8_t len;
};

/**
 * The node's options, decoded into `out` (texts point into the arena). A node
 * with none reads as all-empty.
 *
 * A view is good until the next write to the tree's runs: any
 * UITree_MenuOptionsSet / Copy / Release or op-key write, on ANY node, can
 * compact the arena and move every text. Copy what you need out of it before
 * the next such call (UITree_MenuOptionsGet does); a caller that holds one
 * longer asserts it with UITree_MenuViewCheck before reading it.
 */
void
UITree_MenuOptionsView(
    struct UITree const* tree,
    int component,
    struct UITreeMenuView* out);

/** Asserts that no write to the tree's runs has happened since `view` was
 *  taken, so its texts still point at what they did. */
void
UITree_MenuViewCheck(
    struct UITree const* tree,
    struct UITreeMenuView const* view);

/** Op text `index` (0-based, < UITREE_MENU_OPTION_SLOTS). */
struct UITreeMenuText
UITree_MenuOp(
    struct UITree const* tree,
    int component,
    int index);

/** The op-base `option` text. */
struct UITreeMenuText
UITree_MenuOption(
    struct UITree const* tree,
    int component);

/** The target verb (BUTTON_TARGET spells, "Cast"). */
struct UITreeMenuText
UITree_MenuTargetVerb(
    struct UITree const* tree,
    int component);

/** The target base ("Wind Strike"). */
struct UITreeMenuText
UITree_MenuTargetBase(
    struct UITree const* tree,
    int component);

/**
 * Does the node carry the text of a menu row: an op, or an `option` that makes
 * one? Reads only the run's masks.
 *
 * `option` is two different fields. On an IF1 component it is the button's
 * label, a row by itself. On an IF3 one it is the opbase, which only names the
 * TARGET of an op row or of the target verb's: alone it makes no row (osclient
 * 239 Statics.method5229). Jagex's buff bar relies on that. Its listeners are
 * unseen texts the size of the canvas, each keeping its uses left in its
 * opbase ("1", "<col=ff0000>0</col>") for a script to read back. An `option`
 * with an option_action is a revconfig's own row on either kind.
 */
bool
UITree_MenuHasOpText(
    struct UITree const* tree,
    int component);

/** Does this component carry a menu-options run at all? */
int
UITree_HasMenuOptions(struct UITree const* tree, int component);

/** The node's options, whole, into `out` (an editable copy). */
void
UITree_MenuOptionsGet(
    struct UITree const* tree,
    int component,
    struct UITreeMenuOptions* out);

/** Write `src` as the node's options; an empty `src` (or NULL) releases them. */
void
UITree_MenuOptionsSet(
    struct UITree* tree,
    int component,
    struct UITreeMenuOptions const* src);

/** The node `dst` gets a copy of `src`'s options (both of `tree`). */
void
UITree_MenuOptionsCopy(
    struct UITree* tree,
    int dst,
    int src);

/** Release the node's options run (not its submenus). */
void
UITree_MenuOptionsRelease(
    struct UITree* tree,
    int component);

/** Submenu label for op_index (1-based) / entry_index (1-based), "" when unset. */
char const*
UITree_MenuSubmenuEntry(
    struct UITree const* tree,
    int component,
    int op_index,
    int entry_index);

/** Set one submenu label (`len` bytes of `text`), allocating the block on
 *  first use. False if the indices are out of range. */
bool
UITree_MenuSubmenuSetEntry(
    struct UITree* tree,
    int component,
    int op_index,
    int entry_index,
    char const* text,
    size_t len);

/** Clear the labels of one op (1-based), or of every op when op_index <= 0. */
void
UITree_MenuSubmenuClear(
    struct UITree* tree,
    int component,
    int op_index);

/** Release the submenu block. */
void
UITree_MenuSubmenuFree(struct UITree* tree, int component);

/** Does this component carry an op-key run at all (a bound slot, or a rate
 *  set ahead of one)? The match pass runs it per node, so it is the handle
 *  test and nothing more. */
int
UITree_HasOpKeys(struct UITree const* tree, int component);

/** Does any slot hold a key (not just a rate)? What has_bindings was. */
bool
UITree_OpKeysBound(
    struct UITree const* tree,
    int component);

/** Binding `slot` (0-based, < UITREE_OPKEY_SLOTS) into `out`; false (and `out`
 *  zeroed) when the run holds nothing for it. A slot can hold a rate set
 *  ahead of its key: test `out->bound` for a binding. */
bool
UITree_OpKeySlot(
    struct UITree const* tree,
    int component,
    int slot,
    struct UITreeOpKeyBinding* out);

/** Every binding, into `out` (an editable copy; `has_bindings` set). */
void
UITree_OpKeysGet(
    struct UITree const* tree,
    int component,
    struct UITreeOpKeys* out);

/** Write `src` as the node's bindings; one that binds nothing (or NULL)
 *  releases them. */
void
UITree_OpKeysSet(
    struct UITree* tree,
    int component,
    struct UITreeOpKeys const* src);

/** The node `dst` gets a copy of `src`'s bindings (both of `tree`). */
void
UITree_OpKeysCopy(
    struct UITree* tree,
    int dst,
    int src);

/** Release the bindings. */
void
UITree_OpKeysRelease(
    struct UITree* tree,
    int component);

#endif
