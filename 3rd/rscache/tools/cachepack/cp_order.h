#ifndef CP_ORDER_H
#define CP_ORDER_H

/*
 * Each config record's opcode order, as the cache it was unpacked from wrote it.
 *
 * `pack` writes a record's opcodes in the form's row order. Jagex's packer wrote
 * them in the order its source text had them, which differs from record to
 * record, and some records state a field twice (the decoder keeps one; the other
 * is still in the bytes). Neither is a value the record's text can carry, so
 * unpack writes them with the revision's records, in
 * `configs/<rev>/all.<type>.order`, and states each in the world's revconfig
 * (`all.<type>.order = ../../configs/<rev>/all.<type>.order`); a pack reads the
 * one its revconfig states (cp_order_path):
 *
 *     <id>=<token> <token> ...
 *
 * one line for every record whose stored bytes are not what pack writes from
 * its text, and none for the others; for loc, npc and obj one line for EVERY
 * record (cp_order_full_rows), so the line also says which opcodes the cache
 * stated. The tokens name the record's opcodes in stored order:
 *
 *     N         the next of pack's opcodes with code N
 *     N@K       pack's K-th (from 0) opcode with code N
 *     N<M       the next of pack's opcodes with code M, written as code N
 *               (an alias: a code the decoder reads as M)
 *     N<M@K     the same, pack's K-th opcode with code M
 *     N:HEX     opcode N with payload HEX, stated by the order alone: a field the
 *               record states twice, whose other statement is the one decoded
 *     249[K,K]  (a full row only) the params opcode, with the param ids the
 *               cache stored in it, in stored order
 *
 * Pack writes the record, then rearranges its opcodes in that order; an opcode
 * the line does not name (a field added since) follows the named ones, and a
 * name with no opcode (a field removed since) is passed over. The result must
 * decode to what the text says: if it does not, the order is not used and the
 * record is written in pack's own order, with a message.
 */

#include "cachepack.h"

#include <stdint.h>
#include <stdio.h>

/** True when `type_id`'s records are opcode streams this file can order. */
int
cp_order_type_has(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id);

/** Per-type counts of an unpack, for the report. */
struct CP_OrderStats
{
    int records;   /* records the order file names */
    int aliases;   /* N<M tokens */
    int raw;       /* N:HEX tokens */
    int raw_records;
    int failed;    /* records whose stored bytes no order line reproduces */
};

/**
 * Unpack: the order line for one record, written to `out` when `stored` is not
 * `packed` (what pack writes from the record's text). Returns 0 when no line
 * reproduces `stored` (counted in `stats->failed`, and reported).
 */
int
cp_order_unpack_record(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const uint8_t* stored,
    int stored_size,
    const uint8_t* packed,
    int packed_size,
    FILE* out,
    struct CP_OrderStats* stats);

/**
 * Pack: rearrange `buffer` (the `size` bytes pack wrote for record `id`) in the
 * order `configs/<rev>/all.<type>.order` gives it. Returns the new size (unchanged
 * when the file names no order for `id`, or names pack's own order).
 *
 * `stated_only` 1: `id` is a labelled revision's record on its own build, whose
 * client is Jagex's: an opcode the row does not name is refused (the caller
 * says the key first, cp_order_unnamed). A type with full rows
 * (cp_order_full_rows) only; for another type the flag does nothing. Returns 0
 * (reported) when the record has no row or the row does not apply.
 */
uint32_t
cp_order_apply(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    uint8_t* buffer,
    uint32_t size,
    uint32_t capacity,
    int stated_only);

/**
 * The types whose order file has a row for EVERY record (loc, npc, obj): the
 * row then also says which opcodes the cache stated. These are the types whose
 * register lets a server state a client key the cache leaves unstated
 * (`server_section = adds|own`), so a block's key the row does not name is the
 * server's alone (docs/PACK_REVCONFIG.md, "The live world is its own pack revconfig").
 */
int
cp_order_full_rows(enum CP_TypeId type_id);

/** cp_order_full_rows by the type's name (`loc`). */
int
cp_order_full_rows_named(const char* type);

/**
 * The param ids record `id`'s cache record stored (its full row's `249[...]`),
 * up to `max` into `out`. Returns how many (0: the cache stated no params), or
 * -1 when the type has no full rows or the record no row.
 */
int
cp_order_params(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    int* out,
    int max);

/** 1 when record `id`'s full row names opcode `code` (the cache stated it), 0
 *  when it does not, -1 when the type keeps no full rows or the record none. */
int
cp_order_row_has(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    int code);

/** The opcodes of an encoded record its full row does not name, once each, up
 *  to `max` into `codes`. Returns how many (0 with no full row), or -1 when
 *  `size` is 0 or the bytes do not parse. */
int
cp_order_unnamed(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const uint8_t* buffer,
    uint32_t size,
    int* codes,
    int max);

/** Release what cp_order_apply loaded. */
void
cp_order_release(void);

/** A type's stored orders. A command given a revconfig: the file its
 *  `[statements]` line `all.<type>.order` names, "" when none (no record has
 *  an order of its own). An unpack: `<src>/configs/<rev>/all.<type>.order`,
 *  the file it writes, stated in its world's revconfig once written. */
void
cp_order_path(
    const struct CP_Ctx* ctx,
    const char* type,
    char* out,
    size_t cap);

#endif
