/*
 * The scripts manifest of a generation: its groups written (for the build
 * service's publish), read one unit at a time (the debugger's "does this file
 * match the build") or whole (materialize, a debugger's first load). See
 * devstore_scripts.h for the layout; links rscache.
 */
#include "mem/torirs_mem.h"
#include "devstore_scripts.h"

#include "archive.h"
#include "dat2disk.h"
#include "reference_table.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- the groups ---------------------------------------------------------- */

int32_t
DevStore_ScriptsGroupNameHash(const char* name)
{
    assert(name);
    /* Every named group's hash; it reads the name and writes nothing. */
    return (int32_t)RSCache_ArchiveNameHashDat2((char*)name);
}

uint8_t*
DevStore_ScriptsGroupEncode(
    const char* text,
    size_t length,
    int version,
    size_t* out_size)
{
    uint32_t bound;
    uint8_t* out;
    uint32_t written;

    assert(text);
    assert(out_size);
    assert(length < 0x7fffffffu);
    bound = RSCache_ArchiveEncodeBound((uint32_t)length, RSCACHE_ARCHIVE_COMPRESSION_NONE);
    out = (uint8_t*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)bound + 2);
    assert(out);
    written = RSCache_ArchiveEncode(out, bound, (const uint8_t*)text, (uint32_t)length,
                                    RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL);
    assert(written > 0);
    /* Every group carries its version's low half after the container. */
    out[written] = (uint8_t)((uint32_t)version >> 8);
    out[written + 1] = (uint8_t)version;
    *out_size = (size_t)written + 2;
    return out;
}

int
DevStore_ScriptsManifestPublish(
    const char* head,
    size_t head_length,
    const struct DevStore_ScriptsUnit* units,
    int unit_count,
    int version,
    DevStore_ScriptsPutGroup put,
    DevStore_ScriptsRemoveGroup remove,
    void* context)
{
    int32_t* hashes;
    int ok = 1;

    assert(put);
    assert(remove);
    assert(unit_count >= 0);
    assert(unit_count == 0 || units);
    hashes = (int32_t*)ToriMem_Alloc(ToriMem_ServerContent(), ((size_t)unit_count + 1) * sizeof(int32_t));
    assert(hashes);
    /* A name hash is the group's identity: two units on one hash, or a unit
     * on the head's, would overwrite each other's rows. */
    for( int i = 0; i < unit_count && ok; i++ )
    {
        assert(units[i].path);
        hashes[i] = DevStore_ScriptsGroupNameHash(units[i].path);
        ok = hashes[i] != 0;
        for( int j = 0; j < i && ok; j++ )
            ok = hashes[j] != hashes[i] || strcmp(units[j].path, units[i].path) == 0;
    }
    if( ok && head )
    {
        size_t size;
        uint8_t* bytes = DevStore_ScriptsGroupEncode(head, head_length, version, &size);

        ok = put(context, 0, bytes, size);
        ToriMem_Free(ToriMem_ServerContent(), bytes);
    }
    for( int i = 0; i < unit_count && ok; i++ )
    {
        if( !units[i].text )
        {
            ok = remove(context, hashes[i]);
            continue;
        }
        {
            size_t size;
            uint8_t* bytes = DevStore_ScriptsGroupEncode(units[i].text, units[i].length, version, &size);

            ok = put(context, hashes[i], bytes, size);
            ToriMem_Free(ToriMem_ServerContent(), bytes);
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), hashes);
    return ok;
}

/* ---- joining ------------------------------------------------------------- */

struct Row
{
    const char* text;
    size_t length; /* the `\n` included */
    long long key; /* an id row's id; a unit row's index in `units` */
    const char* path; /* a unit row's path (borrowed from its text) */
    size_t path_length;
};

static int
row_by_key(const void* a, const void* b)
{
    const struct Row* x = (const struct Row*)a;
    const struct Row* y = (const struct Row*)b;

    return x->key < y->key ? -1 : x->key > y->key ? 1 : 0;
}

static int
row_by_path(const void* a, const void* b)
{
    const struct Row* x = (const struct Row*)a;
    const struct Row* y = (const struct Row*)b;
    size_t n = x->path_length < y->path_length ? x->path_length : y->path_length;
    int order = memcmp(x->path, y->path, n);

    if( order )
        return order;
    return x->path_length < y->path_length ? -1 : x->path_length > y->path_length ? 1 : 0;
}

struct RowList
{
    struct Row* rows;
    int count;
    int capacity;
};

static void
rows_add(
    struct RowList* list,
    const char* text,
    size_t length)
{
    if( list->count == list->capacity )
    {
        list->capacity = list->capacity ? list->capacity * 2 : 1024;
        list->rows = (struct Row*)ToriMem_Realloc(
            ToriMem_ServerContent(), list->rows, (size_t)list->capacity * sizeof(struct Row));
        assert(list->rows);
    }
    memset(&list->rows[list->count], 0, sizeof(struct Row));
    list->rows[list->count].text = text;
    list->rows[list->count].length = length;
    list->count++;
}

/* `script <id> ...` / `retired <id> ...`: the id. */
static long long
row_id(const struct Row* row)
{
    const char* space = memchr(row->text, ' ', row->length);

    return space ? strtoll(space + 1, NULL, 10) : -1;
}

char*
DevStore_ScriptsManifestJoin(
    const char* head,
    size_t head_length,
    const struct DevStore_ScriptsUnit* units,
    int unit_count,
    size_t* out_length)
{
    struct RowList heads;
    struct RowList unit_rows;
    struct RowList ids;
    size_t total = 0;
    char* out;
    size_t at = 0;

    assert(head);
    assert(out_length);
    assert(unit_count == 0 || units);
    memset(&heads, 0, sizeof(heads));
    memset(&unit_rows, 0, sizeof(unit_rows));
    memset(&ids, 0, sizeof(ids));
    for( int u = -1; u < unit_count; u++ )
    {
        const char* text = u < 0 ? head : units[u].text;
        size_t length = u < 0 ? head_length : units[u].length;
        size_t pos = 0;
        int first = 1;

        if( !text )
            continue;
        while( pos < length )
        {
            const char* line = text + pos;
            const char* end = memchr(line, '\n', length - pos);
            size_t line_length = end ? (size_t)(end - line) + 1 : length - pos;

            pos += line_length;
            total += line_length;
            if( u < 0 )
            {
                if( line_length > 8 && memcmp(line, "retired ", 8) == 0 )
                    rows_add(&ids, line, line_length);
                else
                    rows_add(&heads, line, line_length);
            }
            else if( first )
            {
                /* `unit <size> <mtime> <hash> <rev> <path>`: the path is the rest. */
                struct Row* row;
                const char* path = line;
                int spaces = 0;

                rows_add(&unit_rows, line, line_length);
                row = &unit_rows.rows[unit_rows.count - 1];
                while( path < line + line_length && spaces < 5 )
                    spaces += *path++ == ' ';
                row->path = path;
                row->path_length = (size_t)(line + line_length - path) - (line[line_length - 1] == '\n');
            }
            else
                rows_add(&ids, line, line_length);
            first = 0;
        }
    }
    for( int i = 0; i < ids.count; i++ )
        ids.rows[i].key = row_id(&ids.rows[i]);
    if( unit_rows.count > 1 )
        qsort(unit_rows.rows, (size_t)unit_rows.count, sizeof(struct Row), row_by_path);
    if( ids.count > 1 )
        qsort(ids.rows, (size_t)ids.count, sizeof(struct Row), row_by_key);
    out = (char*)ToriMem_Alloc(ToriMem_ServerContent(), total + 1);
    assert(out);
    for( int list = 0; list < 3; list++ )
    {
        const struct RowList* rows = list == 0 ? &heads : list == 1 ? &unit_rows : &ids;

        for( int i = 0; i < rows->count; i++ )
        {
            memcpy(out + at, rows->rows[i].text, rows->rows[i].length);
            at += rows->rows[i].length;
        }
    }
    out[at] = '\0';
    ToriMem_Free(ToriMem_ServerContent(), heads.rows);
    ToriMem_Free(ToriMem_ServerContent(), unit_rows.rows);
    ToriMem_Free(ToriMem_ServerContent(), ids.rows);
    *out_length = at;
    return out;
}

/* ---- reading ------------------------------------------------------------- */

/* Group `id` of the manifest index, as text (malloc'd, terminated). */
static char*
read_group(
    struct RSCache_Dat2Disk* disk,
    int id,
    size_t* out_size)
{
    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(disk, DEVSTORE_SCRIPTS_MANIFEST_INDEX, id);
    char* text;

    if( !archive )
        return NULL;
    text = (char*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)archive->data_size + 1);
    assert(text);
    memcpy(text, archive->data, (size_t)archive->data_size);
    text[archive->data_size] = '\0';
    *out_size = (size_t)archive->data_size;
    RSCache_Dat2DiskArchiveFree(archive);
    return text;
}

/* Is `text` (a unit group) the rows of `unit_path`? Its unit row says. */
static int
group_is_unit(
    const char* text,
    size_t size,
    const char* unit_path)
{
    const char* end = memchr(text, '\n', size);
    const char* path = text;
    size_t line_length = end ? (size_t)(end - text) : size;
    int spaces = 0;

    if( line_length < 5 || memcmp(text, "unit ", 5) != 0 )
        return 0;
    while( path < text + line_length && spaces < 5 )
        spaces += *path++ == ' ';
    return (size_t)(text + line_length - path) == strlen(unit_path) &&
           memcmp(path, unit_path, strlen(unit_path)) == 0;
}

int
DevStore_ScriptsManifestUnit(
    const char* server_dir,
    const char* unit_path,
    char** out_text,
    size_t* out_size)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache_ReferenceTable* table;
    int32_t hash;
    int found = 0;

    assert(server_dir);
    assert(unit_path);
    assert(out_text);
    assert(out_size);
    *out_text = NULL;
    *out_size = 0;
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(server_dir);
    if( !disk )
        return -1;
    table = RSCache_Dat2DiskReferenceTable(disk, DEVSTORE_SCRIPTS_MANIFEST_INDEX);
    if( !table )
    {
        RSCache_Dat2DiskFree(disk);
        return -1;
    }
    hash = DevStore_ScriptsGroupNameHash(unit_path);
    for( int i = 0; i < table->id_count && !found; i++ )
    {
        size_t size;
        char* text;

        if( RSCache_ReferenceTableIdentifier(table, table->ids[i]) != hash )
            continue;
        text = read_group(disk, table->ids[i], &size);
        if( !text )
        {
            RSCache_Dat2DiskFree(disk);
            return -1;
        }
        if( group_is_unit(text, size, unit_path) )
        {
            *out_text = text;
            *out_size = size;
            found = 1;
        }
        else
            ToriMem_Free(ToriMem_ServerContent(), text);
    }
    RSCache_Dat2DiskFree(disk);
    return found;
}

int
DevStore_ScriptsManifestText(
    const char* server_dir,
    char** out_text,
    size_t* out_size)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache_ReferenceTable* table;
    struct DevStore_ScriptsUnit* units;
    char* head = NULL;
    size_t head_size = 0;
    int unit_count = 0;
    int ok = 1;

    assert(server_dir);
    assert(out_text);
    assert(out_size);
    *out_text = NULL;
    *out_size = 0;
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(server_dir);
    if( !disk )
        return 0;
    table = RSCache_Dat2DiskReferenceTable(disk, DEVSTORE_SCRIPTS_MANIFEST_INDEX);
    if( !table )
    {
        RSCache_Dat2DiskFree(disk);
        return 0;
    }
    units = (struct DevStore_ScriptsUnit*)ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)table->id_count + 1, sizeof(*units));
    assert(units);
    for( int i = 0; i < table->id_count && ok; i++ )
    {
        size_t size = 0;
        char* text = read_group(disk, table->ids[i], &size);

        if( !text )
        {
            ok = 0;
            break;
        }
        if( RSCache_ReferenceTableIdentifier(table, table->ids[i]) == 0 )
        {
            /* Two head groups is not a manifest. */
            ok = head == NULL;
            ToriMem_Free(ToriMem_ServerContent(), head);
            head = text;
            head_size = size;
            continue;
        }
        units[unit_count].path = "";
        units[unit_count].text = text;
        units[unit_count].length = size;
        unit_count++;
    }
    if( ok && head )
        *out_text = DevStore_ScriptsManifestJoin(head, head_size, units, unit_count, out_size);
    for( int i = 0; i < unit_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), (char*)units[i].text);
    ToriMem_Free(ToriMem_ServerContent(), units);
    ToriMem_Free(ToriMem_ServerContent(), head);
    RSCache_Dat2DiskFree(disk);
    return *out_text != NULL;
}
