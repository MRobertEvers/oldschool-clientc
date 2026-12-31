/*
 * The phase 5 gate: see torirspack_compare.h.
 */
#include "mem/torirs_mem.h"
#include "rscache_alloc.h"
#include "torirspack_compare.h"
#include "torirspack_server.h"

#include "cachepack.h"
#include "cp_fields.h"

#include "dat2disk.h"
#include "rscache_band.h"
#include "rscache_register.h"
#include "rscache_serverpack.h"

#include "archive.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* One record of today's pack: its body and/or its band. */
struct cmp_old
{
    uint32_t id;
    uint8_t* body;
    uint32_t body_size;
    uint8_t* band;
    uint32_t band_size;
    int has_body;
    int has_band;
};

struct cmp_olds
{
    int count;
    int capacity;
    struct cmp_old* items;
};

static struct cmp_old*
olds_add(
    struct cmp_olds* olds,
    uint32_t id)
{
    if( olds->count == olds->capacity )
    {
        olds->capacity = olds->capacity ? olds->capacity * 2 : 1024;
        olds->items = ToriMem_Realloc(
            ToriMem_ServerContent(), olds->items, (size_t)olds->capacity * sizeof(*olds->items));
        assert(olds->items);
    }
    memset(&olds->items[olds->count], 0, sizeof(olds->items[0]));
    olds->items[olds->count].id = id;
    return &olds->items[olds->count++];
}

static int
old_order(
    const void* a,
    const void* b)
{
    const struct cmp_old* x = a;
    const struct cmp_old* y = b;

    if( x->id != y->id )
        return x->id < y->id ? -1 : 1;
    /* bodies before bands for one id, so the merge below finds both */
    return y->has_body - x->has_body;
}

static void
olds_free(struct cmp_olds* olds)
{
    for( int i = 0; i < olds->count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), olds->items[i].body);
        ToriMem_Free(ToriMem_ServerContent(), olds->items[i].band);
    }
    ToriMem_Free(ToriMem_ServerContent(), olds->items);
    memset(olds, 0, sizeof(*olds));
}

static uint8_t*
copy_bytes(
    const uint8_t* data,
    uint32_t size)
{
    uint8_t* out = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);

    assert(out);
    if( size )
        memcpy(out, data, size);
    return out;
}

/* Today's records of one type: bodies from `kind + 64`, bands from `kind`;
 * one entry per id. -1 when the pack does not read. */
static int
olds_load(
    struct RSCache_ServerPack* pack,
    int kind,
    struct cmp_olds* olds)
{
    int group = RSCache_ServerPackRecordsGroup(kind);
    int entries = RSCache_ServerPackEntryCount(pack, group);
    int merged = 0;

    for( int a = 0; a < entries; a++ )
    {
        void* owned = NULL;
        const uint8_t* payload = NULL;
        uint32_t size = 0;
        int r = RSCache_ServerPackRead(pack, group, a, RSCACHE_SERVERPACK_KIND_RECORDS, &owned,
                                       &payload, &size);
        struct RSCache_ServerPackRecords cursor;
        int id;
        const uint8_t* body;
        uint32_t body_size;

        if( r == RSCACHE_SERVERPACK_ABSENT )
            continue;
        if( r < 0 || !RSCache_ServerPackRecordsBegin(&cursor, payload, size) )
        {
            RSCACHE_FREE(owned);
            return -1;
        }
        while( (r = RSCache_ServerPackRecordsNext(&cursor, &id, &body, &body_size)) == 1 )
        {
            struct cmp_old* o = olds_add(olds, (uint32_t)id);

            o->has_body = 1;
            o->body = copy_bytes(body, body_size);
            o->body_size = body_size;
        }
        RSCACHE_FREE(owned);
        if( r < 0 )
            return -1;
    }
    entries = RSCache_ServerPackEntryCount(pack, kind);
    for( int a = 0; a < entries; a++ )
    {
        void* owned = NULL;
        const uint8_t* payload = NULL;
        uint32_t size = 0;
        int r = RSCache_ServerPackRead(pack, kind, a, RSCACHE_SERVERPACK_KIND_BAND, &owned,
                                       &payload, &size);
        struct cmp_old* o;

        if( r == RSCACHE_SERVERPACK_ABSENT )
            continue;
        if( r < 0 )
            return -1;
        o = olds_add(olds, (uint32_t)a);
        o->has_band = 1;
        o->band = copy_bytes(payload, size);
        o->band_size = size;
        RSCACHE_FREE(owned);
    }
    /* Fold each id's body and band into one entry. */
    if( olds->count > 1 )
        qsort(olds->items, (size_t)olds->count, sizeof(olds->items[0]), old_order);
    for( int i = 0; i < olds->count; i++ )
    {
        struct cmp_old* o = &olds->items[i];

        if( merged > 0 && olds->items[merged - 1].id == o->id && !olds->items[merged - 1].has_band &&
            o->has_band && !o->has_body )
        {
            olds->items[merged - 1].has_band = 1;
            olds->items[merged - 1].band = o->band;
            olds->items[merged - 1].band_size = o->band_size;
            continue;
        }
        olds->items[merged++] = *o;
    }
    olds->count = merged;
    return 0;
}

/* Per type and over all. */
struct cmp_counts
{
    int compared;
    int client_differ;
    int server_differ;
    int unreadable;
    int only_old;
    int only_new;
    int empty_for_absent;
};

static void
example(
    FILE* out,
    int* shown,
    const char* type,
    const char* what,
    uint32_t id,
    const char* detail)
{
    if( *shown )
        return;
    *shown = 1;
    fprintf(out, "    example: %s %u: %s%s%s\n", type, id, what, detail[0] ? ": " : "", detail);
}

/* The new record against today's: 0 same, 1 client differs, 2 server differs,
 * 3 unreadable. `detail` says how. */
static int
record_compare(
    const struct RSCache_Register* old_reg,
    const struct RSCache_Register* reg,
    const struct cmp_old* old,
    const uint8_t* data,
    uint32_t size,
    int* empty_for_absent,
    char* detail,
    size_t detail_size)
{
    struct RSCache_BandRecord was;
    struct RSCache_BandRecord now;
    uint32_t client;
    uint32_t section;
    int verdict = 0;

    detail[0] = '\0';
    /* Split by the trailer alone: no decoder. The gate checks the boundary it
     * names against today's body length. */
    if( !TorirsPack_RecordSplit(data, size, &client, &section) )
    {
        snprintf(detail, detail_size, "the %u-byte record does not split by its trailer", size);
        return 3;
    }
    if( old && old->has_body )
    {
        if( client != old->body_size )
        {
            snprintf(detail, detail_size, "the trailer says a %u-byte client section, today's "
                                          "body is %u bytes",
                     client, old->body_size);
            return 1;
        }
        if( memcmp(data, old->body, old->body_size) != 0 )
        {
            snprintf(detail, detail_size, "client section is not today's %u-byte body",
                     old->body_size);
            return 1;
        }
    }
    else
    {
        if( client != 0 )
        {
            snprintf(detail, detail_size, "today has no client body; the new record has a "
                                          "%u-byte client section, not none",
                     client);
            return 1;
        }
        (*empty_for_absent)++;
    }

    RSCache_BandRecordReset(&was);
    RSCache_BandRecordReset(&now);
    if( old && old->has_band &&
        RSCache_BandDecode(old_reg, &was, old->band, (int)old->band_size) != (int)old->band_size )
    {
        snprintf(detail, detail_size, "today's band does not decode with the register");
        verdict = 3;
    }
    if( !verdict && section > 0 )
    {
        int used = TorirsPack_SectionDecode(reg, &now, data + client, section);

        if( used != (int)section )
        {
            snprintf(detail, detail_size, "the server section (%u bytes) %s", section,
                     used < 0 ? "does not decode" : "ends before the trailer");
            verdict = 3;
        }
    }
    if( !verdict )
    {
        int field = TorirsPack_BandRecordDiff(reg, &was, &now);

        if( field >= 0 )
        {
            snprintf(detail, detail_size, "field %s (opcode %d) differs", reg->entries[field].name,
                     reg->entries[field].opcode);
            verdict = 2;
        }
    }
    RSCache_BandRecordFree(&was);
    RSCache_BandRecordFree(&now);
    return verdict;
}

static int
find_file(
    const struct TorirsPack_GroupFiles* files,
    uint32_t id)
{
    int lo = 0;
    int hi = files->count - 1;

    while( lo <= hi )
    {
        int mid = (lo + hi) / 2;

        if( files->ids[mid] == id )
            return mid;
        if( files->ids[mid] < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

/* (c) the `[default]`; returns 1 when it agrees. */
static int
default_compare(
    FILE* out,
    struct RSCache_ServerPack* pack,
    const struct RSCache_Register* old_reg,
    const struct RSCache_Register* reg,
    const char* type,
    int kind,
    const struct TorirsPack_GroupFiles* files)
{
    void* owned = NULL;
    const uint8_t* payload = NULL;
    uint32_t size = 0;
    int r = RSCache_ServerPackRead(pack, RSCACHE_SERVERPACK_DEFAULTS_GROUP, kind,
                                   RSCACHE_SERVERPACK_KIND_BAND, &owned, &payload, &size);
    int at = files ? find_file(files, TORIRSPACK_DEFAULT_RECORD) : -1;
    struct cmp_old old;
    char detail[256];
    int unused = 0;
    int verdict;

    if( r == RSCACHE_SERVERPACK_ABSENT && at < 0 )
    {
        fprintf(out, "    [default]: neither has one\n");
        return 1;
    }
    if( r < 0 || r == RSCACHE_SERVERPACK_ABSENT || at < 0 )
    {
        fprintf(out, "    [default]: %s\n",
                r < 0 ? "today's does not read"
                      : (at < 0 ? "today has one, the new cache none" : "only the new cache has one"));
        RSCACHE_FREE(owned);
        return 0;
    }
    memset(&old, 0, sizeof(old));
    old.has_band = 1;
    old.band = (uint8_t*)(uintptr_t)payload;
    old.band_size = size;
    verdict = record_compare(old_reg, reg, &old, files->data[at], files->sizes[at], &unused, detail,
                             sizeof(detail));
    fprintf(out, "    [default]: %s%s%s (%u-byte band today, %u-byte record)\n",
            verdict ? "DIFFERS" : "same", verdict ? ": " : "", detail, size, files->sizes[at]);
    RSCACHE_FREE(owned);
    (void)type;
    return verdict == 0;
}

/* (d) the client-id set; returns 1 when it agrees. */
static int
client_ids_compare(
    FILE* out,
    struct RSCache_ServerPack* pack,
    int kind,
    const struct TorirsPack_GroupFiles* client_ids)
{
    void* owned = NULL;
    const uint8_t* payload = NULL;
    uint32_t size = 0;
    int r = RSCache_ServerPackRead(pack, RSCACHE_SERVERPACK_CLIENT_IDS_GROUP, kind,
                                   RSCACHE_SERVERPACK_KIND_IDS, &owned, &payload, &size);
    int at = client_ids ? find_file(client_ids, (uint32_t)kind) : -1;
    int old_count = 0;
    int new_count = 0;
    int* olds = NULL;
    uint32_t* news = NULL;
    int only_old = 0;
    int only_new = 0;
    long first_old = -1;
    long first_new = -1;
    int i = 0;
    int j = 0;

    if( r == RSCACHE_SERVERPACK_ABSENT && at < 0 )
    {
        fprintf(out, "    client ids: neither has a set\n");
        return 1;
    }
    if( r == 1 )
    {
        old_count = RSCache_ServerPackIdsDecode(payload, size, NULL, 0);
        if( old_count >= 0 )
        {
            olds = ToriMem_Alloc(ToriMem_ServerContent(), ((size_t)old_count + 1) * sizeof(*olds));
            assert(olds);
            RSCache_ServerPackIdsDecode(payload, size, olds, old_count);
        }
    }
    if( at >= 0 )
    {
        new_count = TorirsPack_IdsDecode(client_ids->data[at], client_ids->sizes[at], NULL, 0);
        if( new_count >= 0 )
        {
            news = ToriMem_Alloc(ToriMem_ServerContent(), ((size_t)new_count + 1) * sizeof(*news));
            assert(news);
            TorirsPack_IdsDecode(client_ids->data[at], client_ids->sizes[at], news, new_count);
        }
    }
    RSCACHE_FREE(owned);
    if( r != 1 || at < 0 || old_count < 0 || new_count < 0 )
    {
        fprintf(out, "    client ids: DIFFER: today's %s, the new cache's %s\n",
                r == 1 ? (old_count < 0 ? "malformed" : "present") : "absent",
                at >= 0 ? (new_count < 0 ? "malformed" : "present") : "absent");
        ToriMem_Free(ToriMem_ServerContent(), olds);
        ToriMem_Free(ToriMem_ServerContent(), news);
        return 0;
    }
    while( i < old_count || j < new_count )
    {
        if( j >= new_count || (i < old_count && (uint32_t)olds[i] < news[j]) )
        {
            if( first_old < 0 )
                first_old = olds[i];
            only_old++;
            i++;
        }
        else if( i >= old_count || news[j] < (uint32_t)olds[i] )
        {
            if( first_new < 0 )
                first_new = (long)news[j];
            only_new++;
            j++;
        }
        else
        {
            i++;
            j++;
        }
    }
    fprintf(out, "    client ids: %d today, %d new; %d only today%s, %d only new%s\n", old_count,
            new_count, only_old, only_old ? " (e.g. above)" : "", only_new,
            only_new ? " (e.g. above)" : "");
    if( only_old )
        fprintf(out, "      e.g. %ld is client-visible today and not in the new set\n", first_old);
    if( only_new )
        fprintf(out, "      e.g. %ld is in the new set and not client-visible today\n", first_new);
    ToriMem_Free(ToriMem_ServerContent(), olds);
    ToriMem_Free(ToriMem_ServerContent(), news);
    return only_old == 0 && only_new == 0;
}

/* (e) one name table; returns 1 when it agrees. */
static int
names_compare(
    FILE* out,
    struct RSCache_ServerPack* pack,
    struct RSCache_Dat2Disk* disk,
    const char* name,
    int group)
{
    void* owned = NULL;
    const uint8_t* payload = NULL;
    uint32_t size = 0;
    int r = RSCache_ServerPackRead(pack, group, 0, RSCACHE_SERVERPACK_KIND_NAMES, &owned,
                                   &payload, &size);
    int index = 0;
    int new_group = 0;
    struct TorirsPack_GroupFiles files;
    int* ids = NULL;
    const char** names = NULL;
    int count = 0;
    int differ = 0;
    int ok;

    memset(&files, 0, sizeof(files));
    if( r == 1 )
    {
        ids = ToriMem_Alloc(ToriMem_ServerContent(), 65536 * sizeof(*ids));
        names = ToriMem_Alloc(ToriMem_ServerContent(), 65536 * sizeof(*names));
        assert(ids);
        assert(names);
        count = RSCache_ServerPackNamesDecode(payload, size, ids, names, 65536);
    }
    if( !TorirsPack_FindNamedGroup(disk, name, &index, &new_group) ||
        !TorirsPack_GroupFilesLoad(disk, index, new_group, &files) )
    {
        fprintf(out, "  %-11s names: today %s, the new cache has no `%s` group\n", name,
                r == 1 ? "has a table" : "has none", name);
        RSCACHE_FREE(owned);
        ToriMem_Free(ToriMem_ServerContent(), ids);
        ToriMem_Free(ToriMem_ServerContent(), names);
        return r != 1;
    }
    if( r != 1 || count < 0 )
    {
        fprintf(out, "  %-11s names: today's table %s\n", name, r == 1 ? "is malformed" : "is absent");
        ok = 0;
    }
    else
    {
        for( int i = 0; i < count; i++ )
        {
            int at = find_file(&files, (uint32_t)ids[i]);

            if( at < 0 || files.sizes[at] != strlen(names[i]) ||
                memcmp(files.data[at], names[i], files.sizes[at]) != 0 )
            {
                if( !differ )
                    fprintf(out, "    example: %s %d: today `%s`, new %s\n", name, ids[i],
                            names[i], at < 0 ? "absent" : "another name");
                differ++;
            }
        }
        if( files.count != count )
            differ += files.count > count ? files.count - count : 0;
        fprintf(out, "  %-11s names: %d today, %d new (index %d group %d), %d differ\n", name,
                count, files.count, index, new_group, differ);
        ok = differ == 0;
    }
    TorirsPack_GroupFilesFree(&files);
    RSCACHE_FREE(owned);
    ToriMem_Free(ToriMem_ServerContent(), ids);
    ToriMem_Free(ToriMem_ServerContent(), names);
    return ok;
}

int
TorirsPack_CompareServer(
    const char* old_pack_dir,
    const char* new_cache_dir,
    const char* content,
    FILE* out)
{
    struct RSCache_ServerPack pack;
    struct RSCache_Dat2Disk* disk;
    struct RSCache_ReferenceTable* table;
    struct RSCache_Register* reg = ToriMem_Alloc(ToriMem_ServerContent(), sizeof(*reg));
    struct RSCache_Register* old_reg = ToriMem_Alloc(ToriMem_ServerContent(), sizeof(*old_reg));
    struct TorirsPack_GroupFiles client_ids;
    struct TorirsPack_GroupFiles registers;
    int registers_index = 0;
    int registers_group = 0;
    int have_registers;
    struct cmp_counts total;
    int client_ids_index = 0;
    int client_ids_group = 0;
    int have_client_ids;
    int ok = 1;
    int group_count = 0;
    const struct CP_ServerGroup* groups;

    assert(old_pack_dir);
    assert(new_cache_dir);
    assert(content);
    assert(out);
    assert(reg);
    assert(old_reg);
    if( !RSCache_ServerPackOpen(&pack, old_pack_dir) )
    {
        fprintf(stderr, "torirspack: %s is not a server pack\n", old_pack_dir);
        ToriMem_Free(ToriMem_ServerContent(), reg);
        ToriMem_Free(ToriMem_ServerContent(), old_reg);
        return 0;
    }
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(new_cache_dir);
    if( !disk )
    {
        fprintf(stderr, "torirspack: %s is not a dat2 cache\n", new_cache_dir);
        RSCache_ServerPackClose(&pack);
        ToriMem_Free(ToriMem_ServerContent(), reg);
        ToriMem_Free(ToriMem_ServerContent(), old_reg);
        return 0;
    }
    table = RSCache_Dat2DiskReferenceTable(disk, 2);
    memset(&client_ids, 0, sizeof(client_ids));
    have_client_ids = TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_CLIENT_IDS,
                                                &client_ids_index, &client_ids_group) &&
                      TorirsPack_GroupFilesLoad(disk, client_ids_index, client_ids_group,
                                                &client_ids);
    memset(&registers, 0, sizeof(registers));
    have_registers = TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_FIELDS, &registers_index,
                                               &registers_group) &&
                     TorirsPack_GroupFilesLoad(disk, registers_index, registers_group,
                                               &registers);
    memset(&total, 0, sizeof(total));
    fprintf(out,
            "%s (today, read with %s/fields) against %s (new, read with its own `%s` group)\n",
            old_pack_dir, content, new_cache_dir, TORIRSPACK_GROUP_FIELDS);
    if( !have_registers )
    {
        fprintf(out, "the new cache has no `%s` group\n", TORIRSPACK_GROUP_FIELDS);
        ok = 0;
    }
    if( !have_client_ids )
        fprintf(out, "the new cache has no `%s` group\n", TORIRSPACK_GROUP_CLIENT_IDS);

    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        const struct CP_Type* type = cp_type((enum CP_TypeId)t);
        int kind = type->config_kind;
        struct cmp_olds olds;
        struct TorirsPack_GroupFiles files;
        int have_files;
        struct cmp_counts c;
        int shown[4] = { 0, 0, 0, 0 };
        int shown_only[2] = { 0, 0 };
        int i = 0;
        int j = 0;
        int type_ok = 1;

        if( kind < 0 )
            continue;
        memset(&olds, 0, sizeof(olds));
        memset(&c, 0, sizeof(c));
        RSCache_RegisterLoad(old_reg, content, type->name);
        {
            /* The new side is read with the register the cache carries; a type
             * with none there has an empty register. It must say what the
             * tree's says, or the two sides are not read alike. */
            int at = have_registers ? find_file(&registers, (uint32_t)kind) : -1;

            if( at >= 0 )
                RSCache_RegisterParse(reg, type->name, (const char*)registers.data[at],
                                      registers.sizes[at]);
            else
                RSCache_RegisterParse(reg, type->name, "", 0);
            if( !TorirsPack_RegisterSame(old_reg, reg) )
            {
                fprintf(out, "  %-11s the cache's register (%s) is not %s/fields/%s.ini's\n",
                        type->name, at >= 0 ? "present" : "absent", content, type->name);
                ok = 0;
            }
        }
        if( olds_load(&pack, kind, &olds) < 0 )
        {
            fprintf(out, "  %-11s today's pack does not read\n", type->name);
            ok = 0;
            olds_free(&olds);
            continue;
        }
        have_files = table && RSCache_ReferenceTableHasArchive(table, kind) &&
                     TorirsPack_GroupFilesLoad(disk, 2, kind, &files);
        if( !have_files )
            memset(&files, 0, sizeof(files));
        if( olds.count == 0 && !have_files )
        {
            olds_free(&olds);
            continue;
        }
        while( i < olds.count || j < files.count )
        {
            uint32_t new_id = j < files.count ? files.ids[j] : 0;

            if( j < files.count && new_id == TORIRSPACK_DEFAULT_RECORD )
            {
                j++;
                continue;
            }
            if( j >= files.count || (i < olds.count && olds.items[i].id < new_id) )
            {
                char detail[64];

                snprintf(detail, sizeof(detail), "%s%s", olds.items[i].has_body ? "body" : "",
                         olds.items[i].has_band ? (olds.items[i].has_body ? " and band" : "band")
                                                : "");
                example(out, &shown_only[0], type->name, "only today", olds.items[i].id, detail);
                c.only_old++;
                i++;
            }
            else if( i >= olds.count || new_id < olds.items[i].id )
            {
                example(out, &shown_only[1], type->name, "only in the new cache", new_id, "");
                c.only_new++;
                j++;
            }
            else
            {
                char detail[256];
                int verdict = record_compare(old_reg, reg, &olds.items[i], files.data[j], files.sizes[j],
                                             &c.empty_for_absent, detail, sizeof(detail));

                c.compared++;
                if( verdict == 1 )
                    c.client_differ++;
                else if( verdict == 2 )
                    c.server_differ++;
                else if( verdict == 3 )
                    c.unreadable++;
                if( verdict )
                    example(out, &shown[verdict], type->name,
                            verdict == 1 ? "client section differs"
                                         : (verdict == 2 ? "server section differs" : "unreadable"),
                            olds.items[i].id, detail);
                i++;
                j++;
            }
        }
        fprintf(out,
                "  %-11s %6d compared, %d differ (client %d, server %d, unreadable %d), %d only "
                "today, %d only new; %d record(s) with no body today have no client section "
                "either\n",
                type->name, c.compared, c.client_differ + c.server_differ + c.unreadable,
                c.client_differ, c.server_differ, c.unreadable, c.only_old, c.only_new,
                c.empty_for_absent);
        type_ok = c.client_differ + c.server_differ + c.unreadable + c.only_old + c.only_new == 0;
        if( !default_compare(out, &pack, old_reg, reg, type->name, kind, have_files ? &files : NULL) )
            type_ok = 0;
        if( !client_ids_compare(out, &pack, kind, have_client_ids ? &client_ids : NULL) )
            type_ok = 0;
        total.compared += c.compared;
        total.client_differ += c.client_differ;
        total.server_differ += c.server_differ;
        total.unreadable += c.unreadable;
        total.only_old += c.only_old;
        total.only_new += c.only_new;
        total.empty_for_absent += c.empty_for_absent;
        if( !type_ok )
            ok = 0;
        if( have_files )
            TorirsPack_GroupFilesFree(&files);
        olds_free(&olds);
    }

    groups = cp_server_groups(&group_count);
    for( int g = 0; g < group_count; g++ )
    {
        if( !names_compare(out, &pack, disk, groups[g].name, groups[g].group) )
            ok = 0;
    }
    fprintf(out,
            "total: %d records compared, %d differ (client %d, server %d, unreadable %d), %d only "
            "today, %d only new, %d with no body today; %s\n",
            total.compared, total.client_differ + total.server_differ + total.unreadable,
            total.client_differ, total.server_differ, total.unreadable, total.only_old,
            total.only_new, total.empty_for_absent, ok ? "SAME" : "DIFFERENT");
    TorirsPack_GroupFilesFree(&client_ids);
    TorirsPack_GroupFilesFree(&registers);
    RSCache_Dat2DiskFree(disk);
    RSCache_ServerPackClose(&pack);
    ToriMem_Free(ToriMem_ServerContent(), reg);
    ToriMem_Free(ToriMem_ServerContent(), old_reg);
    return ok;
}

/* ---- the scripts gate ------------------------------------------------------ */

static uint32_t
cmp_get32(const uint8_t* in)
{
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) | ((uint32_t)in[2] << 8) | in[3];
}

/* `path` whole; NULL when it does not read. */
static uint8_t*
cmp_read_file(
    const char* path,
    uint32_t* out_size)
{
    FILE* file = fopen(path, "rb");
    uint8_t* data;
    long size;

    *out_size = 0;
    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return NULL;
    }
    data = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
    assert(data);
    if( size > 0 && fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        fclose(file);
        ToriMem_Free(ToriMem_ServerContent(), data);
        return NULL;
    }
    fclose(file);
    *out_size = (uint32_t)size;
    return data;
}

int
TorirsPack_CompareScripts(
    const char* script_dir,
    const char* cache_dir,
    FILE* out)
{
    char path[1200];
    uint8_t* dat;
    uint8_t* idx;
    uint8_t* dbg;
    uint32_t dat_size = 0;
    uint32_t idx_size = 0;
    uint32_t dbg_size = 0;
    uint32_t* offsets = NULL;
    int32_t count;
    int32_t version;
    uint64_t at;
    struct RSCache_Dat2Disk* disk = NULL;
    struct RSCache_ReferenceTable* table;
    struct TorirsPack_GroupFiles info;
    int info_index = 0;
    int info_group = 0;
    int new_count;
    int new_version;
    int scripts_index;
    int compared = 0;
    int differ = 0;
    int bad_name = 0;
    int only_old = 0;
    int only_new = 0;
    int scripts = 0;
    int shown[4] = { 0, 0, 0, 0 };
    int ok = 1;
    int limit;

    assert(script_dir);
    assert(cache_dir);
    assert(out);
    memset(&info, 0, sizeof(info));
    snprintf(path, sizeof(path), "%s/script.dat", script_dir);
    dat = cmp_read_file(path, &dat_size);
    snprintf(path, sizeof(path), "%s/script.idx", script_dir);
    idx = cmp_read_file(path, &idx_size);
    snprintf(path, sizeof(path), "%s/script.dbg", script_dir);
    dbg = cmp_read_file(path, &dbg_size);
    if( !dat || !idx || dat_size < 8 || idx_size < 4 )
    {
        fprintf(stderr, "torirspack: %s holds no script.dat and script.idx\n", script_dir);
        ToriMem_Free(ToriMem_ServerContent(), dat);
        ToriMem_Free(ToriMem_ServerContent(), idx);
        ToriMem_Free(ToriMem_ServerContent(), dbg);
        return 0;
    }
    count = (int32_t)cmp_get32(idx);
    version = (int32_t)cmp_get32(dat + 4);
    if( count < 0 || (int32_t)cmp_get32(dat) != count || idx_size != 4 + 4 * (uint32_t)count )
    {
        fprintf(stderr, "torirspack: %s: script.dat and script.idx disagree on the count\n",
                script_dir);
        ToriMem_Free(ToriMem_ServerContent(), dat);
        ToriMem_Free(ToriMem_ServerContent(), idx);
        ToriMem_Free(ToriMem_ServerContent(), dbg);
        return 0;
    }
    offsets = ToriMem_Alloc(ToriMem_ServerContent(), ((size_t)count + 1) * sizeof(*offsets));
    assert(offsets);
    at = 8;
    for( int32_t i = 0; i < count; i++ )
    {
        offsets[i] = (uint32_t)at;
        at += cmp_get32(idx + 4 + 4 * i);
    }
    offsets[count] = (uint32_t)at;
    if( at != dat_size )
    {
        fprintf(stderr, "torirspack: %s: script.idx's sizes end at %llu, script.dat is %u bytes\n",
                script_dir, (unsigned long long)at, dat_size);
        ok = 0;
        goto done;
    }

    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(cache_dir);
    if( !disk || !TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_SCRIPTS, &info_index,
                                            &info_group) ||
        !TorirsPack_GroupFilesLoad(disk, info_index, info_group, &info) )
    {
        fprintf(stderr, "torirspack: %s has no `%s` group\n", cache_dir, TORIRSPACK_GROUP_SCRIPTS);
        ok = 0;
        goto done;
    }
    {
        int i_info = -1;
        int i_index = -1;
        int i_dbg = -1;

        for( int f = 0; f < info.count; f++ )
        {
            if( info.ids[f] == TORIRSPACK_SCRIPTS_FILE_INFO )
                i_info = f;
            else if( info.ids[f] == TORIRSPACK_SCRIPTS_FILE_INDEX )
                i_index = f;
            else if( info.ids[f] == TORIRSPACK_SCRIPTS_FILE_DBG )
                i_dbg = f;
        }
        if( i_info < 0 || i_index < 0 || info.sizes[i_info] != TORIRSPACK_SCRIPTS_INFO_SIZE ||
            info.sizes[i_index] != 4 )
        {
            fprintf(stderr, "torirspack: %s: the `%s` group lacks its count or its index\n",
                    cache_dir, TORIRSPACK_GROUP_SCRIPTS);
            ok = 0;
            goto done;
        }
        new_count = (int32_t)cmp_get32(info.data[i_info]);
        new_version = (int32_t)cmp_get32(info.data[i_info] + 4);
        scripts_index = (int)cmp_get32(info.data[i_index]);
        fprintf(out, "%s (sscompile) against %s (index %d, named by its `%s` group)\n",
                script_dir, cache_dir, scripts_index, TORIRSPACK_GROUP_SCRIPTS);
        fprintf(out, "  ids: %d in script.idx, %d in the cache%s\n", count, new_count,
                count == new_count ? "" : "  DIFFER");
        fprintf(out, "  compiler version: %d in script.dat, %d in the cache%s\n", version,
                new_version, version == new_version ? "" : "  DIFFER");
        if( count != new_count || version != new_version )
            ok = 0;
        if( (dbg != NULL) != (i_dbg >= 0) ||
            (dbg && (info.sizes[i_dbg] != dbg_size || memcmp(info.data[i_dbg], dbg, dbg_size) != 0)) )
        {
            fprintf(out, "  script.dbg: DIFFERS (%s %u bytes, the cache %s)\n",
                    dbg ? "on disk" : "none on disk", dbg_size, i_dbg >= 0 ? "has one" : "none");
            ok = 0;
        }
        else
            fprintf(out, "  script.dbg: %s\n", dbg ? "same" : "neither has one");
    }

    table = RSCache_Dat2DiskReferenceTable(disk, scripts_index);
    if( !table )
    {
        fprintf(stderr, "torirspack: %s has no index %d\n", cache_dir, scripts_index);
        ok = 0;
        goto done;
    }
    limit = table->archive_count > count ? table->archive_count : count;
    for( int id = 0; id < limit; id++ )
    {
        int has_old = id < count && offsets[id + 1] > offsets[id];
        int has_new = id < table->archive_count && RSCache_ReferenceTableHasArchive(table, id);
        struct TorirsPack_GroupFiles files;
        const uint8_t* body;
        uint32_t size;

        if( has_old )
            scripts++;
        if( !has_old && !has_new )
            continue;
        if( has_old != has_new )
        {
            if( has_old )
                only_old++;
            else
                only_new++;
            if( !shown[has_old ? 0 : 1] )
            {
                shown[has_old ? 0 : 1] = 1;
                fprintf(out, "    example: script %d is only %s\n", id,
                        has_old ? "in script.dat" : "in the cache");
            }
            continue;
        }
        compared++;
        body = dat + offsets[id];
        size = offsets[id + 1] - offsets[id];
        if( !TorirsPack_GroupFilesLoad(disk, scripts_index, id, &files) || files.count != 1 ||
            files.ids[0] != 0 || files.sizes[0] != size || memcmp(files.data[0], body, size) != 0 )
        {
            differ++;
            if( !shown[2] )
            {
                shown[2] = 1;
                fprintf(out, "    example: script %d `%.80s`: the cache's group is not its %u-byte "
                             "body\n",
                        id, (const char*)body, size);
            }
        }
        else
        {
            /* The group is stored under the hash of the name the body begins
             * with: the pack file's spelling reached the cache intact. */
            size_t name_length = strnlen((const char*)body, size);

            if( name_length == size ||
                RSCache_ReferenceTableIdentifier(table, id) !=
                    (int32_t)RSCache_ArchiveNameHashDat2((char*)(uintptr_t)body) )
            {
                bad_name++;
                if( !shown[3] )
                {
                    shown[3] = 1;
                    fprintf(out, "    example: script %d `%.80s`: its group's name hash is not "
                                 "its name's\n",
                            id, (const char*)body);
                }
            }
        }
        TorirsPack_GroupFilesFree(&files);
    }
    fprintf(out,
            "  scripts: %d in script.dat; %d compared, %d differ, %d with a name hash that is "
            "not their name's, %d only in script.dat, %d only in the cache\n",
            scripts, compared, differ, bad_name, only_old, only_new);
    if( differ || bad_name || only_old || only_new )
        ok = 0;
    fprintf(out, "total: %s\n", ok ? "SAME" : "DIFFERENT");

done:
    TorirsPack_GroupFilesFree(&info);
    RSCache_Dat2DiskFree(disk);
    ToriMem_Free(ToriMem_ServerContent(), offsets);
    ToriMem_Free(ToriMem_ServerContent(), dat);
    ToriMem_Free(ToriMem_ServerContent(), idx);
    ToriMem_Free(ToriMem_ServerContent(), dbg);
    return ok;
}
