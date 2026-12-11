#ifndef SRC_SERVERSCRIPT_SS_DBCOLUMN_H
#define SRC_SERVERSCRIPT_SS_DBCOLUMN_H
/*
 * A `table:column` reference, as the compiler writes it and the server reads
 * it.
 *
 * Jagex packs one into an int: `(table << 12) | (column << 4) | tuple`, the
 * table in the 20 bits above the column (the server has always read 16 of
 * them: torirs_server_ops_db.c). That form is the client's -- clientscripts and
 * config params carry it -- so every dbtable a client can see keeps it, and
 * every reference to one compiles to exactly the int it always did.
 *
 * A server-only dbtable (id `0x01000000 + n`, docs/PACK_REVCONFIG.md) cannot be
 * packed that way. Its columns get a SERVER HANDLE instead: bit 31 set, the
 * table's server-only index `n` in bits 12..30, the column and the tuple where
 * Jagex keeps them. Bit 31 is never set in a Jagex reference the server reads
 * (16-bit table, so bits 28..31 are clear), so the two forms cannot be confused,
 * and a handle never reaches a client: nothing but a server script carries one.
 *
 * The handle is a pure function of the table id and column, so it is the same
 * in every compile and every incremental build, and the server needs no table
 * from the compiler to read it.
 */
#include <assert.h>
#include <stdint.h>

/** The first server-only id; torirs_server_idslot.h's TORIRSSERVER_ID_SERVER_BASE. */
#define SS_DBCOLUMN_SERVER_BASE 0x01000000
/** Set on a server handle, clear on Jagex's packing. */
#define SS_DBCOLUMN_SERVER_FLAG 0x80000000u
/** Server-only dbtables a handle can name: 19 bits. */
#define SS_DBCOLUMN_SERVER_TABLES (1 << 19)
/** The tables Jagex's packing names on the server: 16 bits. */
#define SS_DBCOLUMN_CLIENT_TABLES (1 << 16)
/** Columns either form names: 7 bits. */
#define SS_DBCOLUMN_COLUMNS 128

/** 1 when `table_id` can be referenced at all. */
static inline int
SS_DbColumnTableFits(int32_t table_id)
{
    if( table_id < 0 )
        return 0;
    if( table_id < SS_DBCOLUMN_SERVER_BASE )
        return table_id < SS_DBCOLUMN_CLIENT_TABLES;
    return table_id - SS_DBCOLUMN_SERVER_BASE < SS_DBCOLUMN_SERVER_TABLES;
}

/** The reference to column `column` of table `table_id`, tuple bits clear. */
static inline int32_t
SS_DbColumnRef(
    int32_t table_id,
    int column)
{
    assert(SS_DbColumnTableFits(table_id));
    assert(column >= 0);
    assert(column < SS_DBCOLUMN_COLUMNS);
    if( table_id < SS_DBCOLUMN_SERVER_BASE )
        return (table_id << 12) | (column << 4);
    return (int32_t)(SS_DBCOLUMN_SERVER_FLAG |
                     ((uint32_t)(table_id - SS_DBCOLUMN_SERVER_BASE) << 12) |
                     ((uint32_t)column << 4));
}

/** The table id, column index and tuple field (the low 4 bits, 1-based, 0 for
 *  the whole tuple) a reference names, in either form. */
static inline void
SS_DbColumnUnpack(
    int32_t ref,
    int32_t* out_table,
    int* out_column,
    int* out_tuple_field)
{
    assert(out_table);
    assert(out_column);
    assert(out_tuple_field);
    if( (uint32_t)ref & SS_DBCOLUMN_SERVER_FLAG )
        *out_table = SS_DBCOLUMN_SERVER_BASE +
                     (int32_t)(((uint32_t)ref >> 12) & (SS_DBCOLUMN_SERVER_TABLES - 1));
    else
        *out_table = (ref >> 12) & 0xffff;
    *out_column = (ref >> 4) & 0x7f;
    *out_tuple_field = ref & 0xf;
}

#endif
