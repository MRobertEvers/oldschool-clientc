/*
 * The DB_* host commands — RuneScript's view of the server's db tables.
 *
 * First of the per-domain opcode files that docs/archive/2026-07/osrs230_mockserver.md §6.1
 * step 2 left undone. `ToriRSServer_ScriptCommand` in torirs_server_scripts.c offers each
 * domain the opcode in turn and each returns 1 when it handled it, which is the
 * same contract the VM already uses for the host callback as a whole — so the
 * split composes rather than needing a dispatch table of its own.
 *
 * ------------------------------------------------------------------
 * The packed column reference
 * ------------------------------------------------------------------
 *
 * `combat_style_table:damagestyle` compiles to one int:
 *
 *     (table << 12) | (column << 4) | tuple_index
 *
 * `ssc_symbols.c` emits it and `DbOps.ts` unpacks it, and until now nothing in
 * this repo had read the second half — docs/archive/2026-07/serverscript.md recorded the packing
 * as *unverified*. It is verified now, against the reference's own unpack:
 * table is `>> 12 & 0xffff`, column `>> 4 & 0x7f`, tuple index `& 0xf`.
 *
 * That is the form for a client-range table. A server-only dbtable
 * (`0x01000000 + n`) has no room in it, so its columns compile to the server's
 * column handle instead: bit 31 set, `n` in bits 12..30 (ss_dbcolumn.h).
 *
 * The tuple index is **1-based, with 0 meaning "the whole tuple"**. That is the
 * one part no naming makes obvious: `db_getfield(row, tbl:col, i)` normally
 * pushes every value in tuple `i`, but a reference written `tbl:col(2)` pushes
 * only the second. Reading 0 as "element zero" would push one value where content
 * expects two, and everything the script reads afterwards comes off the wrong
 * stack — the failure is a wrong *shape*, not a wrong number, so it surfaces far
 * from here.
 *
 * ------------------------------------------------------------------
 * The query iterator
 * ------------------------------------------------------------------
 *
 * `db_find` selects rows and `db_findnext` walks them, so there is per-script
 * iteration state. It lives on the SCRIPT STATE (`state->db`), as the reference
 * keeps it on ScriptState. It used to live on the server's active player, which
 * an npc's script does not have (timers run with no player bound): a Nylocas
 * support's wave read dereferenced a null player on scriptrun and would have
 * read a stale one live. A parked script keeps its state, so a walk across a
 * suspend keeps its query.
 */

#include "torirs_server.h"
#include "torirs_server_db.h"

#include "ss_opcode.h"
#include "ss_dbcolumn.h"
#include "ssvm.h"

#include <assert.h>
#include <stdio.h>

/** table id, column index and tuple index out of a column reference: Jagex's
 *  packing for a client-range table, the server's column handle for a
 *  server-only one (ss_dbcolumn.h). */
static void
unpack_column(
    int32_t packed,
    int* out_table,
    int* out_column,
    int* out_tuple)
{
    int32_t table;
    int tuple_field;

    SS_DbColumnUnpack(packed, &table, out_column, &tuple_field);
    *out_table = table;
    /* 1-based on the wire, so -1 here means "the whole tuple". */
    *out_tuple = tuple_field - 1;
}

/** The table and column a packed reference names, aborting the script when
 *  either is absent. Returns NULL having aborted. */
static const struct ToriRSServerDbColumn*
resolve_column(
    struct SSVM_State* state,
    int32_t packed,
    const struct ToriRSServerDbTable** out_table,
    int* out_index,
    int* out_tuple)
{
    int table_id;
    int column_index;
    const struct ToriRSServerDbTable* table;

    unpack_column(packed, &table_id, &column_index, out_tuple);
    table = ToriRSServer_DbTable(table_id);
    if( !table )
    {
        SSVM_Abort(state, "db table %d is not defined by any .dbtable config", table_id);
        return NULL;
    }
    if( column_index < 0 || column_index >= table->column_count )
    {
        SSVM_Abort(state, "db table `%s` has no column %d (it has %d)", table->symbol,
                   column_index, table->column_count);
        return NULL;
    }
    if( table->columns[column_index].type_count <= 0 )
    {
        SSVM_Abort(state, "db table `%s` column %d is not defined", table->symbol,
                   column_index);
        return NULL;
    }
    *out_table = table;
    *out_index = column_index;
    return &table->columns[column_index];
}

/*
 * What one tuple position answers when the row states no value for it.
 *
 * A dbrow states one to three of its table's columns and simply omits every
 * other one, yet `db_getfield` still has to push one value per declared type —
 * the stack *shape* is what the script declared, and getting it wrong corrupts
 * everything read afterwards. The only question is which value, and RuneScript
 * already spells the answer: `null`.
 *
 * `null` compiles to -1 (ssc_compile.c) and -1 is exactly what `row_value` in
 * torirs_server_db.c stores when a `data=` line writes `null` into a symbol
 * position. So an omitted symbol position and a written `null` now read alike,
 * which is the whole point of this: `if ($ingredient2 ! null)` in
 * brew_potion.rs2 asks "does this row name a third ingredient?", and a pushed 0
 * answered yes for all 103 brew rows that name none — Mort'ton's serum 207 among
 * them, which is how a herb-mixing quest step became unreachable.
 *
 * Only a position that NAMES something gets null, and the test for that is
 * `kind[position] != TORIRSSERVER_PACK_COUNT`, the same one `row_value` uses to
 * decide a written value is a symbol to resolve. A literal `int` or `coord`
 * keeps its zero, because in this pack zero IS the absent reading content
 * relies on: `magic_spell_table:experience` is omitted by four spell rows and
 * flows straight into `stat_advance(magic, ...)`, `mining_table:rock_exp` by two
 * rock rows, `hunter_box_trap:success_low` by three trap rows — -1 there would
 * grant negative experience and skew a chance roll rather than repair a guard.
 * A string position keeps "", which is what `string_length(...) < 1` already
 * reads as absent all over skill_cooking.
 */
static void
push_absent(
    struct SSVM_State* state,
    const struct ToriRSServerDbColumn* column,
    int position)
{
    assert(state);
    assert(column);
    assert(position >= 0);
    assert(position < column->type_count);

    if( column->is_string[position] )
        SSVM_PushStr(state, "");
    else if( column->kind[position] != TORIRSSERVER_PACK_COUNT )
        SSVM_PushInt(state, -1);
    else
        SSVM_PushInt(state, 0);
}

/** Does this row's `column` hold `value` at any tuple position? */
static int
row_holds(
    const struct ToriRSServerDbRow* row,
    const struct ToriRSServerDbColumn* definition,
    int column,
    int tuple_position,
    int value)
{
    const struct ToriRSServerDbRowColumn* store = ToriRSServer_DbRowColumn(row, column);
    const struct ToriRSServerDbValue* values = store ? store->values : NULL;
    int count = store ? store->count : 0;

    if( count == 0 )
    {
        values = definition->defaults;
        count = definition->default_count;
    }

    for( int i = 0; i < count; i++ )
    {
        if( tuple_position >= 0 && definition->type_count > 0 &&
            i % definition->type_count != tuple_position )
            continue;
        if( values[i].value == value )
            return 1;
    }
    return 0;
}

/*
 * The `index`-th row the current query selects, or NULL past the end.
 *
 * One function for both queries: `db_listall` is a query with no predicate
 * (column -1) and `db_find` is the same walk with one. Keeping them together is
 * what stops `db_findnext` needing to know which one selected it — the cursor is
 * an index into the *matches*, not into the table, in both cases.
 */
static const struct ToriRSServerDbRow*
query_row(
    const struct SSVM_State* state,
    int index)
{
    int seen = 0;
    const struct ToriRSServerDbTable* table;

    if( index < 0 )
        return NULL;
    /* `db_listall` is the positional cursor, so it walks the order the cache
     * documents and the client uses. `db_find` below keeps the storage-order
     * scan — see ToriRSServer_DbRowInTableOrdered for why the two differ. */
    assert(state->db.selected);
    if( state->db.column < 0 )
        return ToriRSServer_DbRowInTableOrdered(state->db.table, index);
    table = ToriRSServer_DbTable(state->db.table);
    if( !table || state->db.column >= table->column_count )
        return NULL;

    for( int i = 0;; i++ )
    {
        const struct ToriRSServerDbRow* row = ToriRSServer_DbRowInTable(state->db.table, i);

        if( !row )
            return NULL;
        if( !row_holds(row, &table->columns[state->db.column],
                       state->db.column, state->db.tuple,
                       state->db.value) )
            continue;
        if( seen == index )
            return row;
        seen++;
    }
}

int
ToriRSServer_OpsDb(
    struct SSVM_State* state,
    int opcode,
    int dot)
{
    (void)dot;

    switch( opcode )
    {
    /*
     * `db_getfield(row, table:column, listindex)` — one push per type in the
     * tuple, which is what lets `$a, $b = db_getfield(...)` receive two values.
     *
     * A row belonging to a *different* table than the reference names is not an
     * error in the reference: it yields the column's defaults. This tree has no
     * `default=` on a dbtable column yet, so substituting one would be inventing
     * the value rather than reading it — that case, an omitted column and a read
     * past the end all answer `push_absent` below, which is `null` for a
     * position that names something and zero for a literal.
     */
    case SS_OP_DB_GETFIELD:
    {
        int32_t values[3];
        const struct ToriRSServerDbTable* table = NULL;
        const struct ToriRSServerDbColumn* column;
        const struct ToriRSServerDbRow* row;
        const struct ToriRSServerDbRowColumn* store;
        int column_index = 0;
        int tuple_index = 0;
        int first;
        int last;

        for( int i = 2; i >= 0; i-- )
        {
            if( !SSVM_PopInt(state, &values[i]) )
                return 1;
        }
        column = resolve_column(state, values[1], &table, &column_index, &tuple_index);
        if( !column )
            return 1;
        row = ToriRSServer_DbRow(values[0]);
        if( !row )
        {
            SSVM_Abort(state, "db row %d is not defined by any .dbrow config", values[0]);
            return 1;
        }

        first = 0;
        last = column->type_count;
        if( tuple_index >= 0 )
        {
            if( tuple_index >= column->type_count )
            {
                SSVM_Abort(state, "tuple index %d out of range for `%s:%s` (width %d)",
                           tuple_index, table->symbol, column->name,
                           column->type_count);
                return 1;
            }
            first = tuple_index;
            last = tuple_index + 1;
        }

        store = ToriRSServer_DbRowColumn(row, column_index);
        for( int i = first; i < last; i++ )
        {
            int offset = (values[2] * column->type_count) + i;
            const struct ToriRSServerDbValue* source = store ? store->values : NULL;
            int source_count = store ? store->count : 0;

            if( source_count == 0 )
            {
                source = column->defaults;
                source_count = column->default_count;
            }

            if( row->table_id != table->table_id || offset < 0 || offset >= source_count )
            {
                /*
                 * Nothing is stated here: the row omits the column, the read is
                 * past the end of the tuples it does state, or the row belongs to
                 * another table. One branch for all three deliberately — no
                 * caller can tell them apart, and a `db_getfield` that answered
                 * `null` for an omitted column but 0 for a read one tuple past
                 * the end would make `magic_spell_search_convertobj`'s own
                 * off-by-one loop (`while ($i <= db_getfieldcount(...))`) read a
                 * different absence from the one every other site reads.
                 */
                push_absent(state, column, i);
                continue;
            }
            if( column->is_string[i] )
                SSVM_PushStr(state, source[offset].text
                                        ? source[offset].text
                                        : "");
            else
                SSVM_PushInt(state, source[offset].value);
        }
        return 1;
    }

    /*
     * How many *tuples* the column holds for this row.
     *
     * `count` is a value count, so this is a division. Returning the value count
     * would make every `while ($i < db_getfieldcount(...))` loop run twice as
     * long as it should and read past the end — which the getfield above would
     * then answer with zeros rather than a diagnostic.
     */
    case SS_OP_DB_GETFIELDCOUNT:
    {
        int32_t values[2];
        const struct ToriRSServerDbTable* table = NULL;
        const struct ToriRSServerDbColumn* column;
        const struct ToriRSServerDbRow* row;
        int column_index = 0;
        int tuple_index = 0;

        for( int i = 1; i >= 0; i-- )
        {
            if( !SSVM_PopInt(state, &values[i]) )
                return 1;
        }
        column = resolve_column(state, values[1], &table, &column_index, &tuple_index);
        if( !column )
            return 1;
        row = ToriRSServer_DbRow(values[0]);
        if( !row )
        {
            SSVM_Abort(state, "db row %d is not defined by any .dbrow config", values[0]);
            return 1;
        }
        if( row->table_id != table->table_id )
        {
            SSVM_PushInt(state, 0);
            return 1;
        }
        {
            const struct ToriRSServerDbRowColumn* store =
                ToriRSServer_DbRowColumn(row, column_index);
            int count = store ? store->count : 0;
            if( count == 0 )
                count = column->default_count;
            SSVM_PushInt(state, count / column->type_count);
        }
        return 1;
    }

    /** Which table a row belongs to. */
    case SS_OP_DB_GETROWTABLE:
    {
        int32_t row_id;
        const struct ToriRSServerDbRow* row;

        if( !SSVM_PopInt(state, &row_id) )
            return 1;
        row = ToriRSServer_DbRow(row_id);
        if( !row )
        {
            SSVM_Abort(state, "db row %d is not defined by any .dbrow config", row_id);
            return 1;
        }
        SSVM_PushInt(state, row->table_id);
        return 1;
    }

    /*
     * `db_listall(table)` — select every row of a table, then walk with
     * db_findnext. The `_with_count` form also pushes how many it found.
     *
     * The reference keeps the matched ids in a list; this keeps the query and
     * re-tests it as the walk goes, which is the same rows in the same order
     * without the allocation. See `query_row` above.
     */
    case SS_OP_DB_LISTALL:
    case SS_OP_DB_LISTALL_WITH_COUNT:
    {
        int32_t table_id;

        if( !SSVM_PopInt(state, &table_id) )
            return 1;
        if( !ToriRSServer_DbTable(table_id) )
        {
            SSVM_Abort(state, "db_listall on table %d, which is not defined", table_id);
            return 1;
        }
        state->db.selected = 1;
        state->db.table = table_id;
        state->db.index = -1;
        state->db.column = -1;
        state->db.tuple = -1;
        if( opcode == SS_OP_DB_LISTALL_WITH_COUNT )
            SSVM_PushInt(state, ToriRSServer_DbRowCount(table_id));
        return 1;
    }

    /*
     * `db_find(table:column, value)` — the rows whose column holds `value`,
     * then walk with db_findnext. The `_with_count` form also pushes how many
     * matched.
     *
     * This is the query the reference means by an INDEXED column, and the index
     * is the part that is not ported: 29 rows are scanned rather than hashed.
     * The behaviour is what content sees, and content sees the same rows in the
     * same order either way.
     *
     * A tuple index in the reference (`tbl:col(2)`) narrows which position of
     * the tuple is compared; without one, any position matching is a match,
     * which is what makes `db_find` on a LIST column mean "contains".
     */
    case SS_OP_DB_FIND:
    case SS_OP_DB_FIND_WITH_COUNT:
    {
        int32_t packed;
        int32_t value;
        const struct ToriRSServerDbTable* table = NULL;
        const struct ToriRSServerDbColumn* column;
        int column_index = 0;
        int tuple_index = 0;

        if( !SSVM_PopInt(state, &value) )
            return 1;
        if( !SSVM_PopInt(state, &packed) )
            return 1;
        column = resolve_column(state, packed, &table, &column_index, &tuple_index);
        if( !column )
            return 1;
        state->db.selected = 1;
        state->db.table = table->table_id;
        state->db.index = -1;
        state->db.column = column_index;
        state->db.tuple = tuple_index;
        state->db.value = value;
        if( opcode == SS_OP_DB_FIND_WITH_COUNT )
        {
            int matched = 0;

            while( query_row(state, matched) )
                matched++;
            SSVM_PushInt(state, matched);
        }
        return 1;
    }

    /** The next row of the current query, or -1 when exhausted. */
    case SS_OP_DB_FINDNEXT:
    {
        const struct ToriRSServerDbRow* row;

        if( !state->db.selected )
        {
            SSVM_Abort(state, "db_findnext with no query selected");
            return 1;
        }
        row = query_row(state, state->db.index + 1);
        if( !row )
        {
            SSVM_PushInt(state, -1);
            return 1;
        }
        state->db.index++;
        SSVM_PushInt(state, row->row_id);
        return 1;
    }

    /** The `index`-th row of the current query without moving the cursor. */
    case SS_OP_DB_FINDBYINDEX:
    {
        int32_t index;
        const struct ToriRSServerDbRow* row;

        if( !SSVM_PopInt(state, &index) )
            return 1;
        if( !state->db.selected )
        {
            SSVM_Abort(state, "db_findbyindex with no query selected");
            return 1;
        }
        row = query_row(state, index);
        SSVM_PushInt(state, row ? row->row_id : -1);
        return 1;
    }

    default:
        return 0;
    }
}
