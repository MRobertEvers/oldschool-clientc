/*
 * The phase 5 gate: see torirspack_compare.h.
 */
#include "torirspack_compare.h"
#include "torirspack_server.h"

#include "cachepack.h"
#include "cp_fields.h"

#include "dat2disk.h"
#include "rscache_band.h"
#include "rscache_register.h"
#include "rscache_serverpack.h"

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
        olds->items = realloc(olds->items, (size_t)olds->capacity * sizeof(*olds->items));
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
        free(olds->items[i].body);
        free(olds->items[i].band);
    }
    free(olds->items);
    memset(olds, 0, sizeof(*olds));
}

static uint8_t*
copy_bytes(
    const uint8_t* data,
    uint32_t size)
{
    uint8_t* out = malloc((size_t)size + 1);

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
            free(owned);
            return -1;
        }
        while( (r = RSCache_ServerPackRecordsNext(&cursor, &id, &body, &body_size)) == 1 )
        {
            struct cmp_old* o = olds_add(olds, (uint32_t)id);

            o->has_body = 1;
            o->body = copy_bytes(body, body_size);
            o->body_size = body_size;
        }
        free(owned);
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
        free(owned);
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
    int verdict = 0;

    detail[0] = '\0';
    if( old && old->has_body )
    {
        if( size < old->body_size || memcmp(data, old->body, old->body_size) != 0 )
        {
            snprintf(detail, detail_size, "client section is not today's %u-byte body",
                     old->body_size);
            return 1;
        }
        client = old->body_size;
    }
    else
    {
        if( size < 1 || data[0] != 0 )
        {
            snprintf(detail, detail_size, "today has no client body; the new record does not "
                                          "start with the empty section");
            return 1;
        }
        client = 1;
        (*empty_for_absent)++;
    }

    RSCache_BandRecordReset(&was);
    RSCache_BandRecordReset(&now);
    if( old && old->has_band &&
        RSCache_BandDecode(reg, &was, old->band, (int)old->band_size) != (int)old->band_size )
    {
        snprintf(detail, detail_size, "today's band does not decode with the register");
        verdict = 3;
    }
    if( !verdict && size > client )
    {
        int used = TorirsPack_SectionDecode(reg, &now, data + client, size - client);

        if( used != (int)(size - client) )
        {
            snprintf(detail, detail_size, "the server section (%u bytes) %s", size - client,
                     used < 0 ? "does not decode" : "has bytes after its terminator");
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
        free(owned);
        return 0;
    }
    memset(&old, 0, sizeof(old));
    old.has_band = 1;
    old.band = (uint8_t*)(uintptr_t)payload;
    old.band_size = size;
    verdict = record_compare(reg, &old, files->data[at], files->sizes[at], &unused, detail,
                             sizeof(detail));
    fprintf(out, "    [default]: %s%s%s (%u-byte band today, %u-byte record)\n",
            verdict ? "DIFFERS" : "same", verdict ? ": " : "", detail, size, files->sizes[at]);
    free(owned);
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
            olds = malloc(((size_t)old_count + 1) * sizeof(*olds));
            assert(olds);
            RSCache_ServerPackIdsDecode(payload, size, olds, old_count);
        }
    }
    if( at >= 0 )
    {
        new_count = TorirsPack_IdsDecode(client_ids->data[at], client_ids->sizes[at], NULL, 0);
        if( new_count >= 0 )
        {
            news = malloc(((size_t)new_count + 1) * sizeof(*news));
            assert(news);
            TorirsPack_IdsDecode(client_ids->data[at], client_ids->sizes[at], news, new_count);
        }
    }
    free(owned);
    if( r != 1 || at < 0 || old_count < 0 || new_count < 0 )
    {
        fprintf(out, "    client ids: DIFFER: today's %s, the new cache's %s\n",
                r == 1 ? (old_count < 0 ? "malformed" : "present") : "absent",
                at >= 0 ? (new_count < 0 ? "malformed" : "present") : "absent");
        free(olds);
        free(news);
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
    free(olds);
    free(news);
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
        ids = malloc(65536 * sizeof(*ids));
        names = malloc(65536 * sizeof(*names));
        assert(ids);
        assert(names);
        count = RSCache_ServerPackNamesDecode(payload, size, ids, names, 65536);
    }
    if( !TorirsPack_FindNamedGroup(disk, name, &index, &new_group) ||
        !TorirsPack_GroupFilesLoad(disk, index, new_group, &files) )
    {
        fprintf(out, "  %-11s names: today %s, the new cache has no `%s` group\n", name,
                r == 1 ? "has a table" : "has none", name);
        free(owned);
        free(ids);
        free(names);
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
    free(owned);
    free(ids);
    free(names);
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
    struct RSCache_Register* reg = malloc(sizeof(*reg));
    struct TorirsPack_GroupFiles client_ids;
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
    if( !RSCache_ServerPackOpen(&pack, old_pack_dir) )
    {
        fprintf(stderr, "torirspack: %s is not a server pack\n", old_pack_dir);
        free(reg);
        return 0;
    }
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(new_cache_dir);
    if( !disk )
    {
        fprintf(stderr, "torirspack: %s is not a dat2 cache\n", new_cache_dir);
        RSCache_ServerPackClose(&pack);
        free(reg);
        return 0;
    }
    table = RSCache_Dat2DiskReferenceTable(disk, 2);
    memset(&client_ids, 0, sizeof(client_ids));
    have_client_ids = TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_CLIENT_IDS,
                                                &client_ids_index, &client_ids_group) &&
                      TorirsPack_GroupFilesLoad(disk, client_ids_index, client_ids_group,
                                                &client_ids);
    memset(&total, 0, sizeof(total));
    fprintf(out, "%s (today) against %s (new), registers from %s/fields\n", old_pack_dir,
            new_cache_dir, content);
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
        RSCache_RegisterLoad(reg, content, type->name);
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
                int verdict = record_compare(reg, &olds.items[i], files.data[j], files.sizes[j],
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
                "today, %d only new; %d record(s) with no body today start with the empty "
                "section\n",
                type->name, c.compared, c.client_differ + c.server_differ + c.unreadable,
                c.client_differ, c.server_differ, c.unreadable, c.only_old, c.only_new,
                c.empty_for_absent);
        type_ok = c.client_differ + c.server_differ + c.unreadable + c.only_old + c.only_new == 0;
        if( !default_compare(out, &pack, reg, type->name, kind, have_files ? &files : NULL) )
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
    RSCache_Dat2DiskFree(disk);
    RSCache_ServerPackClose(&pack);
    free(reg);
    return ok;
}
