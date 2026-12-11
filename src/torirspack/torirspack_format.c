/*
 * The server cache's formats: see torirspack_format.h. Moved here from
 * torirspack_server.c so the game server reads with the code the packer
 * writes with.
 */
#include "torirspack_format.h"

#include "archive.h"
#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"
#include "rscache_presence.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- big-endian ------------------------------------------------------------ */

static void
put32(
    uint8_t* out,
    uint32_t v)
{
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

static uint32_t
get32(const uint8_t* in)
{
    return (uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3];
}

/* ---- the server section ---------------------------------------------------- */

uint32_t
TorirsPack_SectionBound(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record)
{
    uint32_t bound = 4;

    assert(reg);
    assert(record);
    for( int i = 0; i < reg->band_count; i++ )
    {
        const struct RSCache_BandList* list = record->lists[i];

        if( !RSCache_PresenceHas(&record->present, i) )
            continue;
        bound += 8;
        if( record->strings[i] )
            bound += (uint32_t)strlen(record->strings[i]) + 1;
        if( list )
        {
            for( int k = 0; k < list->count * list->arity; k++ )
                bound += 4 + (list->items[k].s ? (uint32_t)strlen(list->items[k].s) + 1 : 0);
        }
    }
    return bound;
}

static uint32_t
put_text(
    uint8_t* out,
    const char* s)
{
    size_t n = strlen(s);

    memcpy(out, s, n);
    out[n] = 0;
    return (uint32_t)n + 1;
}

uint32_t
TorirsPack_SectionEncode(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record,
    uint8_t* out,
    uint32_t out_capacity)
{
    uint32_t at = 0;
    int stated = 0;

    assert(reg);
    assert(record);
    assert(out);
    assert(out_capacity >= TorirsPack_SectionBound(reg, record));
    (void)out_capacity; /* read by the assert alone */
    /* `entries[0, band_count)` ascend by opcode, so the section does too. */
    for( int i = 0; i < reg->band_count; i++ )
    {
        const struct RSCache_RegisterField* field = &reg->entries[i];

        if( !RSCache_PresenceHas(&record->present, i) )
            continue;
        stated++;
        put32(out + at, (uint32_t)field->opcode);
        at += 4;
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING )
        {
            assert(record->strings[i]);
            at += put_text(out + at, record->strings[i]);
        }
        else if( field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            const struct RSCache_BandList* list = record->lists[i];

            assert(list);
            assert(list->count == 0 || list->arity == field->type_count);
            put32(out + at, (uint32_t)list->count);
            at += 4;
            for( int t = 0; t < list->count; t++ )
            {
                for( int e = 0; e < field->type_count; e++ )
                {
                    const struct RSCache_BandValue* v = &list->items[t * list->arity + e];

                    if( RSCache_BandElementIsString(reg, i, e) )
                    {
                        assert(v->s);
                        at += put_text(out + at, v->s);
                    }
                    else
                    {
                        put32(out + at, (uint32_t)v->i);
                        at += 4;
                    }
                }
            }
        }
        else
        {
            assert(field->wire == RSCACHE_REGISTER_WIRE_U1 || field->wire == RSCACHE_REGISTER_WIRE_U2 ||
                   field->wire == RSCACHE_REGISTER_WIRE_U4);
            put32(out + at, (uint32_t)record->values[i]);
            at += 4;
        }
    }
    if( stated == 0 )
        return 0;
    put32(out + at, 0);
    at += 4;
    assert(at <= out_capacity);
    return at;
}

/* A NUL-terminated string at `*at`, copied; NULL when the data ends first. */
static char*
get_text(
    const uint8_t* data,
    uint32_t size,
    uint32_t* at)
{
    uint32_t end = *at;
    char* out;

    while( end < size && data[end] != 0 )
        end++;
    if( end >= size )
        return NULL;
    out = malloc((size_t)(end - *at) + 1);
    assert(out);
    memcpy(out, data + *at, (size_t)(end - *at));
    out[end - *at] = '\0';
    *at = end + 1;
    return out;
}

static int
band_index_of(
    const struct RSCache_Register* reg,
    uint32_t opcode)
{
    for( int i = 0; i < reg->band_count; i++ )
    {
        if( (uint32_t)reg->entries[i].opcode == opcode )
            return i;
    }
    return -1;
}

int
TorirsPack_SectionDecode(
    const struct RSCache_Register* reg,
    struct RSCache_BandRecord* record,
    const uint8_t* data,
    uint32_t size)
{
    uint32_t at = 0;
    uint32_t last = 0;

    assert(reg);
    assert(record);
    assert(data || size == 0);
    RSCache_BandRecordReset(record);
    for( ;; )
    {
        uint32_t opcode;
        int index;
        const struct RSCache_RegisterField* field;

        if( size - at < 4 )
            return -1;
        opcode = get32(data + at);
        at += 4;
        if( opcode == 0 )
            return (int)at;
        if( opcode <= last )
            return -1;
        last = opcode;
        index = band_index_of(reg, opcode);
        if( index < 0 )
            return -1;
        field = &reg->entries[index];
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING )
        {
            char* text = get_text(data, size, &at);

            if( !text )
                return -1;
            RSCache_BandRecordSetString(record, index, text);
            free(text);
            continue;
        }
        if( field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            uint32_t count;

            if( size - at < 4 )
                return -1;
            count = get32(data + at);
            at += 4;
            RSCache_BandRecordAppendTuple(record, index, NULL, 0);
            for( uint32_t t = 0; t < count; t++ )
            {
                struct RSCache_BandValue tuple[RSCACHE_REGISTER_TYPES_MAX];
                int ok = 1;

                memset(tuple, 0, sizeof(tuple));
                for( int e = 0; e < field->type_count && ok; e++ )
                {
                    if( RSCache_BandElementIsString(reg, index, e) )
                    {
                        tuple[e].s = get_text(data, size, &at);
                        ok = tuple[e].s != NULL;
                    }
                    else if( size - at < 4 )
                        ok = 0;
                    else
                    {
                        tuple[e].i = (int32_t)get32(data + at);
                        at += 4;
                    }
                }
                if( ok )
                    RSCache_BandRecordAppendTuple(record, index, tuple, field->type_count);
                for( int e = 0; e < field->type_count; e++ )
                    free(tuple[e].s);
                if( !ok )
                    return -1;
            }
            continue;
        }
        if( size - at < 4 )
            return -1;
        RSCache_BandRecordSet(record, index, (int32_t)get32(data + at));
        at += 4;
    }
}

int
TorirsPack_BandRecordDiff(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* a,
    const struct RSCache_BandRecord* b)
{
    assert(reg);
    assert(a);
    assert(b);
    for( int i = 0; i < reg->band_count; i++ )
    {
        int has_a = RSCache_PresenceHas(&a->present, i);
        const struct RSCache_RegisterField* field = &reg->entries[i];

        if( has_a != (int)RSCache_PresenceHas(&b->present, i) )
            return i;
        if( !has_a )
            continue;
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING )
        {
            if( !a->strings[i] || !b->strings[i] || strcmp(a->strings[i], b->strings[i]) != 0 )
                return i;
        }
        else if( field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            const struct RSCache_BandList* x = a->lists[i];
            const struct RSCache_BandList* y = b->lists[i];

            if( !x || !y || x->count != y->count )
                return i;
            for( int t = 0; t < x->count; t++ )
            {
                for( int e = 0; e < field->type_count; e++ )
                {
                    const struct RSCache_BandValue* u = &x->items[t * x->arity + e];
                    const struct RSCache_BandValue* v = &y->items[t * y->arity + e];

                    if( RSCache_BandElementIsString(reg, i, e) )
                    {
                        if( !u->s || !v->s || strcmp(u->s, v->s) != 0 )
                            return i;
                    }
                    else if( u->i != v->i )
                        return i;
                }
            }
        }
        else if( a->values[i] != b->values[i] )
            return i;
    }
    return -1;
}

uint8_t*
TorirsPack_RecordJoin(
    const uint8_t* client,
    uint32_t client_size,
    const uint8_t* section,
    uint32_t section_size,
    uint32_t* out_size)
{
    uint8_t* out;
    uint32_t size;

    assert(out_size);
    assert(section || section_size == 0);
    /* No client-format body is no client section at all (client_length 0),
     * not the 1-byte body `0`: that is a record whose every client field is
     * its default (most varps), and a reader must be able to tell the two
     * apart -- the server holds a client record for the one and not for the
     * other. */
    if( client )
    {
        assert(client_size > 0);
        assert(client[client_size - 1] == 0);
    }
    else
        assert(client_size == 0);
    size = client_size + section_size + TORIRSPACK_RECORD_TRAILER;
    out = malloc(size);
    assert(out);
    if( client_size )
        memcpy(out, client, client_size);
    if( section_size )
        memcpy(out + client_size, section, section_size);
    put32(out + client_size + section_size, client_size);
    *out_size = size;
    return out;
}

int
TorirsPack_RecordSplit(
    const uint8_t* data,
    uint32_t size,
    uint32_t* out_client_size,
    uint32_t* out_section_size)
{
    uint32_t client;

    assert(data || size == 0);
    assert(out_client_size);
    assert(out_section_size);
    if( size < TORIRSPACK_RECORD_TRAILER )
        return 0;
    client = get32(data + size - TORIRSPACK_RECORD_TRAILER);
    if( client > size - TORIRSPACK_RECORD_TRAILER || (client > 0 && data[client - 1] != 0) )
        return 0;
    *out_client_size = client;
    *out_section_size = size - TORIRSPACK_RECORD_TRAILER - client;
    return 1;
}

/* ---- id lists -------------------------------------------------------------- */

uint32_t
TorirsPack_IdsEncode(
    const uint32_t* ids,
    int count,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(count >= 0);
    assert(ids || count == 0);
    assert(out);
    assert(out_capacity >= 4 + 4 * (uint32_t)count);
    (void)out_capacity; /* read by the assert alone */
    put32(out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        assert(i == 0 || ids[i] > ids[i - 1]);
        put32(out + 4 + 4 * i, ids[i]);
    }
    return 4 + 4 * (uint32_t)count;
}

int
TorirsPack_IdsDecode(
    const uint8_t* data,
    uint32_t size,
    uint32_t* out,
    int max)
{
    uint32_t count;

    assert(data || size == 0);
    if( size < 4 )
        return -1;
    count = get32(data);
    if( count > (size - 4) / 4 || size != 4 + 4 * count )
        return -1;
    for( uint32_t i = 0; i < count; i++ )
    {
        uint32_t id = get32(data + 4 + 4 * i);

        if( i > 0 && id <= get32(data + 4 * i) )
            return -1;
        if( out && (int)i < max )
            out[i] = id;
    }
    return (int)count;
}


int
TorirsPack_RegisterSame(
    const struct RSCache_Register* a,
    const struct RSCache_Register* b)
{
    struct RSCache_Register* x;
    struct RSCache_Register* y;
    int same;

    assert(a);
    assert(b);
    x = malloc(sizeof(*x));
    y = malloc(sizeof(*y));
    assert(x);
    assert(y);
    memcpy(x, a, sizeof(*x));
    memcpy(y, b, sizeof(*y));
    /* Where the text came from is not part of what it says. */
    x->from_file = 0;
    y->from_file = 0;
    same = memcmp(x, y, sizeof(*x)) == 0;
    free(x);
    free(y);
    return same;
}

/* ---- lanes ------------------------------------------------------------------- */

int
TorirsPack_LaneListParse(
    const char* words,
    struct TorirsPack_LaneList* out)
{
    assert(words);
    assert(out);
    memset(out, 0, sizeof(*out));
    while( *words )
    {
        size_t length = 0;

        while( *words == ' ' || *words == '\t' )
            words++;
        if( !*words )
            break;
        while( words[length] && words[length] != ' ' && words[length] != '\t' )
            length++;
        if( !(length == 1 && words[0] == '-') )
        {
            if( out->count == TORIRSPACK_LANE_LIST_MAX || length >= TORIRSPACK_LANE_NAME_MAX )
                return 0;
            memcpy(out->names[out->count], words, length);
            out->names[out->count][length] = '\0';
            out->count++;
        }
        words += length;
    }
    return 1;
}

static int
lane_listed(
    const struct TorirsPack_LaneList* list,
    const char* name)
{
    for( int l = 0; l < list->count; l++ )
    {
        if( strcmp(list->names[l], name) == 0 )
            return 1;
    }
    return 0;
}

int
TorirsPack_LaneListSameSet(
    const struct TorirsPack_LaneList* a,
    const struct TorirsPack_LaneList* b)
{
    assert(a);
    assert(b);
    for( int l = 0; l < a->count; l++ )
    {
        if( !lane_listed(b, a->names[l]) )
            return 0;
    }
    for( int l = 0; l < b->count; l++ )
    {
        if( !lane_listed(a, b->names[l]) )
            return 0;
    }
    return 1;
}

int
TorirsPack_LaneListSame(
    const struct TorirsPack_LaneList* a,
    const struct TorirsPack_LaneList* b)
{
    assert(a);
    assert(b);
    if( a->count != b->count )
        return 0;
    for( int l = 0; l < a->count; l++ )
    {
        if( strcmp(a->names[l], b->names[l]) != 0 )
            return 0;
    }
    return 1;
}

void
TorirsPack_LaneListText(
    const struct TorirsPack_LaneList* list,
    char* out,
    size_t out_size)
{
    size_t at = 0;

    assert(list);
    assert(out);
    assert(out_size > 0);
    snprintf(out, out_size, "%s", "none");
    for( int l = 0; l < list->count && at + 4 < out_size; l++ )
        at += (size_t)snprintf(out + at, out_size - at, "%s`%s`", l ? ", " : "", list->names[l]);
}

static size_t
lane_line(
    char* out,
    size_t cap,
    const char* key,
    const struct TorirsPack_LaneList* list)
{
    size_t at = (size_t)snprintf(out, cap, "%s", key);

    for( int l = 0; l < list->count; l++ )
        at += (size_t)snprintf(out + at, cap - at, " %s", list->names[l]);
    at += (size_t)snprintf(out + at, cap - at, "%s\n", list->count ? "" : " -");
    return at;
}

uint8_t*
TorirsPack_LanesEncode(
    const struct TorirsPack_Lanes* lanes,
    uint32_t* out_size)
{
    size_t cap = 64 + 2 * TORIRSPACK_LANE_LIST_MAX * (TORIRSPACK_LANE_NAME_MAX + 1) + 32 +
                 sizeof(lanes->names_rev) + 8;
    char* text = malloc(cap);
    size_t at;

    assert(lanes);
    assert(out_size);
    assert(text);
    at = (size_t)snprintf(text, cap, "%s\n", TORIRSPACK_LANES_HEADER);
    at += lane_line(text + at, cap - at, "records", &lanes->records);
    if( lanes->has_scripts )
        at += lane_line(text + at, cap - at, "scripts", &lanes->scripts);
    if( lanes->names_rev[0] )
        at += (size_t)snprintf(text + at, cap - at, "names %s\n", lanes->names_rev);
    assert(at < cap);
    *out_size = (uint32_t)at;
    return (uint8_t*)text;
}

int
TorirsPack_LanesDecode(
    const uint8_t* data,
    uint32_t size,
    struct TorirsPack_Lanes* out,
    char* why,
    size_t why_size)
{
    char* text;
    char* line;
    char* next;
    int line_number = 0;
    int have_records = 0;
    int ok = 1;

    assert(data);
    assert(out);
    assert(why);
    memset(out, 0, sizeof(*out));
    why[0] = '\0';
    text = malloc((size_t)size + 1);
    assert(text);
    memcpy(text, data, size);
    text[size] = '\0';
    for( line = text; ok && line && *line; line = next )
    {
        next = strchr(line, '\n');
        if( next )
            *next++ = '\0';
        line_number++;
        if( line_number == 1 )
        {
            if( strcmp(line, TORIRSPACK_LANES_HEADER) != 0 )
            {
                snprintf(why, why_size, "the first line is not `%s`", TORIRSPACK_LANES_HEADER);
                ok = 0;
            }
            continue;
        }
        if( strncmp(line, "records ", 8) == 0 && !have_records )
        {
            have_records = 1;
            if( !TorirsPack_LaneListParse(line + 8, &out->records) )
            {
                snprintf(why, why_size, "line %d: more than %d lanes, or a name too long",
                         line_number, TORIRSPACK_LANE_LIST_MAX);
                ok = 0;
            }
            continue;
        }
        if( strncmp(line, "scripts ", 8) == 0 && !out->has_scripts )
        {
            out->has_scripts = 1;
            if( !TorirsPack_LaneListParse(line + 8, &out->scripts) )
            {
                snprintf(why, why_size, "line %d: more than %d lanes, or a name too long",
                         line_number, TORIRSPACK_LANE_LIST_MAX);
                ok = 0;
            }
            continue;
        }
        if( strncmp(line, "names ", 6) == 0 && !out->names_rev[0] && line[6] &&
            strlen(line + 6) < sizeof(out->names_rev) && !strchr(line + 6, ' ') )
        {
            snprintf(out->names_rev, sizeof(out->names_rev), "%s", line + 6);
            continue;
        }
        snprintf(why, why_size, "line %d is not one `records`, `scripts` or `names` line",
                 line_number);
        ok = 0;
    }
    if( ok && !have_records )
    {
        snprintf(why, why_size, "%s", line_number ? "no `records` line" : "empty");
        ok = 0;
    }
    free(text);
    return ok;
}

/* ---- reading a dat2 cache --------------------------------------------------- */

int
TorirsPack_FindNamedGroup(
    struct RSCache_Dat2Disk* disk,
    const char* name,
    int* out_index,
    int* out_group)
{
    int32_t hash;

    assert(disk);
    assert(name);
    assert(out_index);
    assert(out_group);
    hash = (int32_t)RSCache_ArchiveNameHashDat2((char*)(uintptr_t)name);
    for( int t = 0; t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        struct RSCache_ReferenceTable* table = RSCache_Dat2DiskReferenceTable(disk, t);

        if( !table || !(table->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS) )
            continue;
        for( int g = 0; g < table->archive_count; g++ )
        {
            if( RSCache_ReferenceTableHasArchive(table, g) &&
                RSCache_ReferenceTableIdentifier(table, g) == hash )
            {
                *out_index = t;
                *out_group = g;
                return 1;
            }
        }
    }
    return 0;
}

int
TorirsPack_GroupFilesLoad(
    struct RSCache_Dat2Disk* disk,
    int index,
    int group,
    struct TorirsPack_GroupFiles* out)
{
    struct RSCache_ReferenceTable* table;
    struct RSCache_Dat2DiskArchive* archive;
    int count;

    assert(disk);
    assert(out);
    memset(out, 0, sizeof(*out));
    table = RSCache_Dat2DiskReferenceTable(disk, index);
    if( !table || !RSCache_ReferenceTableHasArchive(table, group) )
        return 0;
    archive = RSCache_Dat2DiskArchiveNewLoad(disk, index, group);
    if( !archive )
        return 0;
    count = RSCache_ReferenceTableChildCount(table, group);
    out->count = count;
    out->ids = malloc((size_t)(count + 1) * sizeof(*out->ids));
    out->data = calloc((size_t)count + 1, sizeof(*out->data));
    out->sizes = malloc((size_t)(count + 1) * sizeof(*out->sizes));
    assert(out->ids);
    assert(out->data);
    assert(out->sizes);
    for( int f = 0; f < count; f++ )
        out->ids[f] = (uint32_t)RSCache_ReferenceTableChildId(table, group, f);
    if( count == 1 )
    {
        out->data[0] = malloc((size_t)archive->data_size + 1);
        assert(out->data[0]);
        memcpy(out->data[0], archive->data, (size_t)archive->data_size);
        out->sizes[0] = (uint32_t)archive->data_size;
    }
    else
    {
        struct RSCache_FileList* files =
            RSCache_FileListNewFromDecode(archive->data, archive->data_size, count);

        if( !files )
        {
            RSCache_Dat2DiskArchiveFree(archive);
            TorirsPack_GroupFilesFree(out);
            return 0;
        }
        for( int f = 0; f < count; f++ )
        {
            out->data[f] = malloc((size_t)files->file_sizes[f] + 1);
            assert(out->data[f]);
            memcpy(out->data[f], files->files[f], (size_t)files->file_sizes[f]);
            out->sizes[f] = (uint32_t)files->file_sizes[f];
        }
        RSCache_FileListFree(files);
    }
    RSCache_Dat2DiskArchiveFree(archive);
    return 1;
}

void
TorirsPack_GroupFilesFree(struct TorirsPack_GroupFiles* files)
{
    if( !files )
        return;
    for( int f = 0; f < files->count && files->data; f++ )
        free(files->data[f]);
    free(files->ids);
    free(files->data);
    free(files->sizes);
    memset(files, 0, sizeof(*files));
}

int
TorirsPack_GroupFilesFind(
    const struct TorirsPack_GroupFiles* files,
    uint32_t id)
{
    int lo = 0;
    int hi;

    assert(files);
    hi = files->count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;

        if( files->ids[mid] == id )
            return mid;
        if( files->ids[mid] < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

/* ---- the stamp ------------------------------------------------------------- */

int
TorirsPack_StampLoadClient(
    const char* client_dir,
    struct RSCache_PackStamp* stamp,
    uint32_t* actual_crc,
    char* err,
    size_t err_size)
{
    char path[1200];
    char text[RSCACHE_PACKSTAMP_TAG_MAX * 2 + 512];
    size_t length;
    FILE* in;
    struct RSCache_Dat2Disk* disk;
    uint8_t* master;
    size_t master_size = 0;
    char why[512] = "";

    assert(client_dir);
    assert(stamp);
    assert(actual_crc);
    assert(err);
    snprintf(path, sizeof(path), "%s/%s", client_dir, TORIRSPACK_STAMP_FILE);
    in = fopen(path, "rb");
    if( !in )
    {
        snprintf(err, err_size, "%s: no stamp (%s)", path, strerror(errno));
        return 0;
    }
    length = fread(text, 1, sizeof(text), in);
    fclose(in);
    if( length == sizeof(text) )
    {
        snprintf(err, err_size, "%s is not a stamp", path);
        return 0;
    }
    {
        int parsed = RSCache_PackStampParse(text, length, stamp);

        if( parsed == RSCACHE_PACKSTAMP_OLD )
        {
            snprintf(err, err_size, "%s is an older build's stamp (it names no pack revconfig): "
                                    "rebuild the caches with `torirspack build`", path);
            return 0;
        }
        if( parsed != RSCACHE_PACKSTAMP_OK )
        {
            snprintf(err, err_size, "%s is not a stamp", path);
            return 0;
        }
    }
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(client_dir);
    if( !disk )
    {
        snprintf(err, err_size, "%s is not a dat2 cache", client_dir);
        return 0;
    }
    master = RSCache_MasterIndexBuild(disk, &master_size, actual_crc, why, sizeof(why));
    RSCache_MasterIndexFree(master);
    RSCache_Dat2DiskFree(disk);
    if( !master )
    {
        snprintf(err, err_size, "%s: no master index: %s", client_dir, why);
        return 0;
    }
    return 1;
}

int
TorirsPack_StampLoadServer(
    const char* server_dir,
    struct RSCache_PackStamp* stamp,
    char* err,
    size_t err_size)
{
    struct RSCache_Dat2Disk* disk;
    struct TorirsPack_GroupFiles files;
    int index = 0;
    int group = 0;
    int ok = 0;

    assert(server_dir);
    assert(stamp);
    assert(err);
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(server_dir);
    if( !disk )
    {
        snprintf(err, err_size, "%s is not a dat2 cache", server_dir);
        return 0;
    }
    if( !TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_STAMP, &index, &group) )
        snprintf(err, err_size, "%s has no `%s` group", server_dir, TORIRSPACK_GROUP_STAMP);
    else if( !TorirsPack_GroupFilesLoad(disk, index, group, &files) )
        snprintf(err, err_size, "%s: index %d group %d does not load", server_dir, index, group);
    else
    {
        int parsed = files.count == 1 && files.ids[0] == 0
                         ? RSCache_PackStampParse((const char*)files.data[0], files.sizes[0], stamp)
                         : RSCACHE_PACKSTAMP_BAD;

        ok = parsed == RSCACHE_PACKSTAMP_OK;
        if( parsed == RSCACHE_PACKSTAMP_OLD )
            snprintf(err, err_size, "%s: an older build's stamp (it names no pack revconfig): "
                                    "rebuild the caches with `torirspack build`", server_dir);
        else if( !ok )
            snprintf(err, err_size, "%s: index %d group %d is not a stamp", server_dir, index,
                     group);
        TorirsPack_GroupFilesFree(&files);
    }
    RSCache_Dat2DiskFree(disk);
    return ok;
}
