#ifndef CFGSTORE_CFGSTORE_BUILD_H
#define CFGSTORE_CFGSTORE_BUILD_H

/*
 * Building a CfgStore from the cache's own group files.
 *
 * The input is the split files of each config group (as a Dat2Group's file
 * list holds them) plus the db index archive's groups. The records are
 * decoded with rscache's decoders -- the one place each revision's opcodes
 * are known -- and the fields script ops read are written into the store's
 * block (cfgstore.h). Nothing in the input is kept or modified.
 *
 * Two ways to run it, same bytes out:
 *  - CfgStore_Build: to completion.
 *  - CfgStore_BuilderNew, then CfgStore_BuilderStep until it returns 1, then
 *    CfgStore_BuilderFinish: at most `budget` records per step, so a boot
 *    frame under the loading bar can take a slice.
 * The input's bytes must stay alive and unchanged until the last Step, and
 * its ids and counts until Finish (which reads nothing else of it): a staged
 * build gives the decompressed groups back before Finish lays out the block.
 */

#include "cfgstore/cfgstore.h"

#include <stdint.h>

struct RSCache;

/* One group's files: file ids ascending, and the group's packed members
 * (filelist.h, RSCache_FileListPacked): file i is the bytes
 * [ends[i-1], ends[i]) of `data`, ends[-1] being 0. Read them through
 * CfgStore_GroupMember / CfgStore_GroupSize. */
struct CfgStore_Group
{
    int count;
    const int* ids;
    const char* data;
    const uint32_t* ends;
};

/* File `i`'s bytes. The decoders take `char*`; none writes it. */
static inline char*
CfgStore_GroupMember(
    const struct CfgStore_Group* g,
    int i)
{
    return (char*)(uintptr_t)(g->data + (i ? g->ends[i - 1] : 0u));
}

static inline int
CfgStore_GroupSize(
    const struct CfgStore_Group* g,
    int i)
{
    return (int)(g->ends[i] - (i ? g->ends[i - 1] : 0u));
}

struct CfgStore_Input
{
    const struct RSCache* profile; /* the revision the records are decoded as */

    struct CfgStore_Group obj;        /* config group 10 */
    struct CfgStore_Group npc;        /* 9 */
    struct CfgStore_Group loc;        /* 6 */
    struct CfgStore_Group enums;      /* 8 */
    struct CfgStore_Group structs;    /* 34 */
    struct CfgStore_Group params;     /* 11 */
    struct CfgStore_Group inv;        /* 5 */
    struct CfgStore_Group mapelement; /* 35 */
    struct CfgStore_Group dbrow;      /* 38 */
    struct CfgStore_Group dbtable;    /* 39 */

    /* Archive 21: one group per db table (ascending table ids), whose file
     * N is column N - 1's index and file 0 the table's row list. */
    int dbindex_count;
    const int* dbindex_tables;
    const struct CfgStore_Group* dbindex;
};

/* What a build measured (for the benchmark and the boot switch's line). */
struct CfgStore_BuildStats
{
    uint32_t bytes_total;
    uint32_t bytes_strings;
    uint32_t bytes_obj;
    uint32_t bytes_npc;
    uint32_t bytes_loc;
    uint32_t bytes_enum;
    uint32_t bytes_struct;
    uint32_t bytes_param;
    uint32_t bytes_runs;
    uint32_t bytes_inv;
    uint32_t bytes_mapelement;
    uint32_t bytes_db;
    uint32_t bytes_dbindex;

    uint32_t strings_seen;    /* string fields written before deduplication */
    uint32_t strings_unique;
    uint32_t strings_bytes_seen; /* their bytes before deduplication */
    uint32_t runs_seen;       /* param runs before deduplication */
    uint32_t runs_unique;
    uint32_t param_kind_mismatch; /* a record's value whose kind is not its ParamType's */
    uint32_t enums_direct;
    uint32_t enums_sorted;
    uint32_t enum_records_unique;
    uint32_t iopsets;
    uint32_t opsets;
    uint32_t db_type_mismatch;  /* a row column whose types are not its table's */
    uint32_t db_columns_fixed;
    uint32_t db_columns_blocks;
    /* Objs whose ground ops state conditional forms (opcodes 200-202: an op
     * text that depends on a varp or varbit, deob class445.java 200-296).
     * The store keeps only the base text; 0 in every cache it was built from
     * so far, and the boot says so when one is not. */
    uint32_t obj_cond_ops;

    uint64_t peak_staging_bytes; /* the builder's own transient high water */
    uint32_t steps;
};

struct CfgStore_Builder;

struct CfgStore_Builder*
CfgStore_BuilderNew(const struct CfgStore_Input* input);

/* Decode up to `budget` records (> 0). Returns 1 when every kind is done. */
int
CfgStore_BuilderStep(
    struct CfgStore_Builder* builder,
    int budget);

/* Assemble the block and free the builder. `stats` may be NULL. */
struct CfgStore*
CfgStore_BuilderFinish(
    struct CfgStore_Builder* builder,
    struct CfgStore_BuildStats* stats);

struct CfgStore*
CfgStore_Build(
    const struct CfgStore_Input* input,
    struct CfgStore_BuildStats* stats);

/* FNV-1a of a block with its digest field taken as zero. */
uint32_t
CfgStore_Digest(const struct CfgStore* store);

#endif
