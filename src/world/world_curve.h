#ifndef WORLD_WORLD_CURVE_H
#define WORLD_WORLD_CURVE_H

/*
 * A scripted projectile's curves, precomputed.
 *
 * A scripted projectile (SCRIPTEDPROJ_ADD) flies along three curve
 * clientscripts -- side offset, arc offset, progress along the line -- each a
 * function of the flight's progress, 0..65536 (deob class56.method1470 runs
 * the script every cycle). A curve script reads nothing but its argument: it
 * is arithmetic and GOSUBs to more arithmetic. So the App runs it once for
 * every progress value when the script loads and hands World the 65,537
 * answers; World looks them up and never runs a script. (The App proves the
 * purity as it fills: any host request but a GOSUB asserts, and the VM's own
 * random ops are refused before the run.)
 *
 * One store serves every World of a client -- a deck's projectiles fly the
 * same scripts as the root's -- so World holds a pointer to it.
 *
 * About 256 KB a script, and 3-6 ms to fill one on a desktop (measured
 * 2026-12-03 with a 30-op script through the same VM calls).
 */

#include <stdbool.h>

#define WORLD_CURVE_PROGRESS_MAX 65536

struct World_CurveTables
{
    struct World_CurveTable
    {
        int script_id;
        /* WORLD_CURVE_PROGRESS_MAX + 1 answers, 65536 = 1.0. */
        int* values;
    }* tables;
    int count;
    int cap;
};

/** Free every table; the struct itself is the caller's. NULL is a no-op. */
void
World_CurveTablesFree(struct World_CurveTables* tables);

/** Whether `script_id`'s table is filled. */
bool
World_CurveTablesHas(
    struct World_CurveTables const* tables,
    int script_id);

/** A new table for `script_id` (not already present): fill all
 *  WORLD_CURVE_PROGRESS_MAX + 1 entries before anything reads it. */
int*
World_CurveTablesAdd(
    struct World_CurveTables* tables,
    int script_id);

/** `script_id`'s answer at `progress` (0..WORLD_CURVE_PROGRESS_MAX), as the
 *  script returns it: 65536 = 1.0. Asserts the table is there. */
int
World_CurveAt(
    struct World_CurveTables const* tables,
    int script_id,
    int progress);

#endif
