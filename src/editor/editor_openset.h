#ifndef SRC_EDITOR_EDITOR_OPENSET_H
#define SRC_EDITOR_EDITOR_OPENSET_H

/*
 * The squares a window was asked to ADD while their documents are still on
 * their way (editor_panel.c hook_open_square, app_map_editor.c's open path).
 *
 * Opens do not wait for the editor server, so several adds can be asked
 * before the first has arrived -- a shift-click of four squares in the
 * picker, a 4x4 window dragged in one gesture. One pending slot kept only
 * the last of them (2026-12-13). The rule now:
 *
 *   - an add joins the pending set, in the order asked, once per square (a
 *     square asked again keeps its place; its storage is the newest asked);
 *   - a close of a square still pending takes it out of the set;
 *   - an Open that REPLACES what the window shows empties the set: the
 *     window is going somewhere else, so the adds asked before it lapse.
 *
 * The set's documents are asked for together (in parallel) and the window
 * opens them as one load once they are in.
 *
 * Header-only: the rule has no other state, and its unit test
 * (torirsmaped/test/maped_async_test.c) links nothing else.
 */

#include "editor_cmd.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/** Squares one window holds (APP_MAP_EDITOR_OPEN_MAX). */
#define EDITOR_OPENSET_MAX 16

struct Editor_OpenSetRef
{
    int map_x;
    int map_z;
    char storage[EDITOR_DOC_STORAGE_MAX];
};

struct Editor_OpenSet
{
    int count;
    struct Editor_OpenSetRef refs[EDITOR_OPENSET_MAX];
};

/** Add (map_x, map_z) from `storage` ("" = maps/). 1 when it is in the set
 *  (added, or already there); 0 when the set is full. */
static inline int
Editor_OpenSetAdd(
    struct Editor_OpenSet* set,
    int map_x,
    int map_z,
    const char* storage)
{
    assert(set);
    assert(storage);
    for( int i = 0; i < set->count; i++ )
        if( set->refs[i].map_x == map_x && set->refs[i].map_z == map_z )
        {
            snprintf(set->refs[i].storage, sizeof(set->refs[i].storage), "%s", storage);
            return 1;
        }
    if( set->count == EDITOR_OPENSET_MAX )
        return 0;
    set->refs[set->count].map_x = map_x;
    set->refs[set->count].map_z = map_z;
    snprintf(set->refs[set->count].storage, sizeof(set->refs[set->count].storage), "%s", storage);
    set->count++;
    return 1;
}

/** Take (map_x, map_z) out, keeping the others' order. 1 when it was in. */
static inline int
Editor_OpenSetRemove(
    struct Editor_OpenSet* set,
    int map_x,
    int map_z)
{
    assert(set);
    for( int i = 0; i < set->count; i++ )
        if( set->refs[i].map_x == map_x && set->refs[i].map_z == map_z )
        {
            memmove(&set->refs[i], &set->refs[i + 1], (size_t)(set->count - i - 1) * sizeof(set->refs[0]));
            set->count--;
            return 1;
        }
    return 0;
}

static inline void
Editor_OpenSetClear(struct Editor_OpenSet* set)
{
    assert(set);
    set->count = 0;
}

#endif
