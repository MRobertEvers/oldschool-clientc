/*
 * The development store over a small synthetic cache, no tree and no real
 * cache: a generation read through the ordinary dat2 reader (untouched groups
 * read as the base's, changed ones as the generation's, removed ones absent,
 * reference tables likewise); materialize byte-identical to the same cache
 * written from nothing; a published generation never modified by a later one;
 * two sessions on one base; a crash mid-write (a leftover gen/<n>.tmp, a
 * generation published but never made current) leaving the previous
 * generation current and readable.
 *
 *   devstore_store_test <scratch dir>
 */
#include "devstore/devstore.h"
#include "devstore/devstore_write.h"

#include "archive.h"
#include "checksum.h"
#include "dat2disk.h"
#include "dat2overlay.h"
#include "reference_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0777)
#endif

static int g_checks;
static int g_failed;

#define CHECK(cond, what)                                                         \
    do                                                                            \
    {                                                                             \
        g_checks++;                                                               \
        if( !(cond) )                                                             \
        {                                                                         \
            g_failed++;                                                           \
            printf("FAIL %s (%s:%d)\n", what, __FILE__, __LINE__);                \
        }                                                                         \
    } while( 0 )

/* ---- a cache written from nothing ------------------------------------------ */

/* One synthetic group: index, id, payload text. */
struct grp
{
    int index;
    int id;
    const char* text;
};

/* The group's stored bytes: an uncompressed container of `text`, no trailer. */
static uint8_t*
container_of(
    const char* text,
    uint32_t* out_size)
{
    uint32_t n = (uint32_t)strlen(text);
    uint32_t bound = RSCache_ArchiveEncodeBound(n, RSCACHE_ARCHIVE_COMPRESSION_NONE);
    uint8_t* out = malloc(bound);

    *out_size = RSCache_ArchiveEncode(out, bound, (const uint8_t*)text, n,
                                      RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL);
    return out;
}

/* A reference table for the groups of `index` in `groups`, as a container. */
static uint8_t*
table_of(
    const struct grp* groups,
    int count,
    int index,
    uint32_t* out_size)
{
    struct RSCache_ReferenceTable* table = calloc(1, sizeof(*table));
    int highest = -1;
    int n = 0;
    uint8_t* raw;
    uint32_t raw_size;
    uint8_t* out;
    uint32_t bound;

    for( int i = 0; i < count; i++ )
        if( groups[i].index == index && groups[i].id > highest )
            highest = groups[i].id;
    table->format = 6;
    table->version = 1;
    table->ids = calloc((size_t)count + 1, sizeof(int));
    table->archive_count = highest + 1;
    table->archives = calloc((size_t)highest + 2, sizeof(*table->archives));
    for( int i = 0; i < count; i++ )
    {
        uint32_t size;
        uint8_t* c;

        if( groups[i].index != index )
            continue;
        c = container_of(groups[i].text, &size);
        RSCache_ReferenceTableSetHasArchive(table, groups[i].id, true);
        table->archives[groups[i].id].crc = (int)RSCache_Crc32Buffer(c, size);
        table->archives[groups[i].id].version = 3;
        /* A maps index group is a square's region group: terrain and locs,
         * files 0 and 1 (RSCache_MapDat2ArchiveId). */
        table->archives[groups[i].id].children.count = index == 5 ? 2 : 1;
        table->archives[groups[i].id].children.files =
            calloc(2, sizeof(*table->archives[groups[i].id].children.files));
        if( index == 5 )
            table->archives[groups[i].id].children.files[1].id = 1;
        table->ids[n++] = groups[i].id;
        free(c);
    }
    table->id_count = n;
    bound = RSCache_ReferenceTableEncodeBound(table);
    raw = malloc(bound + 1);
    raw_size = RSCache_ReferenceTableEncode(table, raw, bound);
    RSCache_ReferenceTableFree(table);
    bound = RSCache_ArchiveEncodeBound(raw_size, RSCACHE_ARCHIVE_COMPRESSION_NONE);
    out = malloc(bound);
    *out_size = RSCache_ArchiveEncode(out, bound, raw, raw_size, RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL);
    free(raw);
    return out;
}

/* Write `groups` (ascending by id within an index) as a packed cache into
 * `dir`, indexes in `order`, each followed by its reference table: the layout
 * a from-nothing build writes (RSCache_Dat2DiskWriteArchive's chain). */
static void
write_cache(
    const char* dir,
    const struct grp* groups,
    int count,
    const int* order,
    int order_count)
{
    MKDIR(dir);
    for( int k = 0; k < order_count; k++ )
    {
        uint32_t size;
        uint8_t* bytes;
        char path[1300];
        FILE* f;

        for( int i = 0; i < count; i++ )
        {
            if( groups[i].index != order[k] )
                continue;
            bytes = container_of(groups[i].text, &size);
            RSCache_Dat2DiskWriteArchive(dir, groups[i].index, groups[i].id, bytes, (int)size);
            free(bytes);
        }
        bytes = table_of(groups, count, order[k], &size);
        RSCache_Dat2DiskWriteArchive(dir, 255, order[k], bytes, (int)size);
        free(bytes);
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, order[k]);
        f = fopen(path, "ab");
        fclose(f);
    }
    RSCache_Dat2DiskWriteFlush();
}

/* ---- reading -------------------------------------------------------------- */

static int
read_text(
    struct RSCache_Dat2Disk* disk,
    int index,
    int id,
    char* out,
    size_t out_size)
{
    struct RSCache_Dat2DiskArchive* a = RSCache_Dat2DiskArchiveNewLoad(disk, index, id);
    int n;

    if( !a )
        return 0;
    n = a->data_size < (int)out_size - 1 ? a->data_size : (int)out_size - 1;
    memcpy(out, a->data, (size_t)n);
    out[n] = '\0';
    RSCache_Dat2DiskArchiveFree(a);
    return 1;
}

static uint8_t*
slurp(
    const char* path,
    size_t* out_size)
{
    FILE* f = fopen(path, "rb");
    uint8_t* data;
    long size;

    *out_size = 0;
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = malloc((size_t)size + 1);
    if( fread(data, 1, (size_t)size, f) != (size_t)size )
        size = 0;
    fclose(f);
    *out_size = (size_t)size;
    return data;
}

static int
same_file(
    const char* a,
    const char* b)
{
    size_t na = 0;
    size_t nb = 0;
    uint8_t* da = slurp(a, &na);
    uint8_t* db = slurp(b, &nb);
    int same = da && db && na == nb && memcmp(da, db, na) == 0;

    free(da);
    free(db);
    return same;
}

static void
put_text(
    struct DevStore_Writer* w,
    enum DevStore_Half half,
    int index,
    int id,
    const char* text,
    char expect_change,
    const char* what)
{
    uint32_t size;
    uint8_t* c = container_of(text, &size);
    char change = 'x';

    CHECK(DevStore_WriterPut(w, half, index, (uint32_t)id, c, size, &change), what);
    CHECK(change == expect_change, what);
    free(c);
}

static void
put_table(
    struct DevStore_Writer* w,
    const struct grp* groups,
    int count,
    int index)
{
    uint32_t size;
    uint8_t* c = table_of(groups, count, index, &size);
    char change;

    DevStore_WriterPut(w, DEVSTORE_HALF_SERVER, 255, (uint32_t)index, c, size, &change);
    free(c);
}

int
main(
    int argc,
    char** argv)
{
    char base[1200];
    char expect[1200];
    char session[1200];
    char session2[1200];
    char half[1300];
    char path[1400];
    char path2[1400];
    char text[128];
    char why[512];
    /* The base: two indexes, written 7 then 2 (a server's order, not
     * ascending). */
    static const struct grp base_groups[] = {
        { 2, 0, "npc records" }, { 2, 1, "obj records" }, { 2, 3, "loc records" },
        { 7, 0, "model zero" }, { 7, 5, "model five" },
    };
    static const int order[] = { 7, 2 };
    /* The world: obj changed, loc removed, a new group 2/4, a new index 9. */
    static const struct grp world_groups[] = {
        { 2, 0, "npc records" }, { 2, 1, "obj records, edited" }, { 2, 4, "a new type" },
        { 7, 0, "model zero" }, { 7, 5, "model five" }, { 9, 2, "a new index" },
    };
    static const int world_order[] = { 7, 2, 9 };
    struct DevStore_Writer* w;
    struct DevStore_Delta delta;
    struct RSCache_Dat2Disk* disk;
    uint32_t gen;

    if( argc < 2 )
    {
        printf("usage: devstore_store_test <scratch dir>\n");
        return 2;
    }
    MKDIR(argv[1]);
    snprintf(base, sizeof(base), "%s/base", argv[1]);
    snprintf(expect, sizeof(expect), "%s/expect", argv[1]);
    snprintf(session, sizeof(session), "%s/session", argv[1]);
    snprintf(session2, sizeof(session2), "%s/session2", argv[1]);
    write_cache(base, base_groups, 5, order, 2);
    write_cache(expect, world_groups, 6, world_order, 3);

    /* Generation 1 of the session: the world over the base. */
    w = DevStore_WriterBegin(session, DEVSTORE_GEN_NONE, "", base, why, sizeof(why));
    CHECK(w != NULL, "a writer begins over a base");
    if( !w )
    {
        printf("  %s\n", why);
        return 1;
    }
    CHECK(DevStore_WriterGeneration(w) == 1, "the first generation is 1");
    put_text(w, DEVSTORE_HALF_SERVER, 2, 0, "npc records", 0, "a put of the base's own bytes changes nothing");
    put_text(w, DEVSTORE_HALF_SERVER, 2, 1, "obj records, edited", DEVSTORE_CHANGED, "an edited group is changed");
    put_text(w, DEVSTORE_HALF_SERVER, 2, 4, "a new type", DEVSTORE_ADDED, "a new group is added");
    put_text(w, DEVSTORE_HALF_SERVER, 9, 2, "a new index", DEVSTORE_ADDED, "a group of a new index is added");
    {
        char change = 'x';

        CHECK(DevStore_WriterRemove(w, DEVSTORE_HALF_SERVER, 2, 3, &change) && change == DEVSTORE_REMOVED,
              "a base group removed");
        CHECK(DevStore_WriterRemove(w, DEVSTORE_HALF_SERVER, 2, 77, &change) && change == 0,
              "removing a group nobody has changes nothing");
    }
    put_table(w, world_groups, 6, 2);
    put_table(w, world_groups, 6, 9);
    {
        uint8_t o[3] = { 7, 2, 9 };

        DevStore_WriterSetOrder(w, DEVSTORE_HALF_SERVER, o, 3);
    }
    DevStore_WriterSideFile(w, DEVSTORE_HALF_SERVER, "pack.stamp", (const uint8_t*)"stamp 1\n", 8);
    memset(&delta, 0, sizeof(delta));
    CHECK(DevStore_WriterCommit(w, &delta, why, sizeof(why)), "generation 1 publishes");
    CHECK(DevStore_Current(session) == 1, "generation 1 is current");

    /* Read through the ordinary reader. */
    DevStore_HalfDir(session, 1, DEVSTORE_HALF_SERVER, half, sizeof(half));
    CHECK(DevStore_IsCacheDir(half), "a generation half is a cache folder");
    CHECK(DevStore_DirGeneration(half) == 1, "the half names its generation");
    CHECK(DevStore_HasTable(half, 9), "the new index is there");
    CHECK(DevStore_HasTable(half, 7), "the base's untouched index is there");
    CHECK(!DevStore_HasTable(half, 11), "an index neither has is not");
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(half);
    CHECK(disk != NULL, "the generation opens with the ordinary reader");
    if( disk )
    {
        struct RSCache_Dat2Disk* plain = RSCache_Dat2DiskNewReadOnlyFromDirectory(base);
        char base_text[128];

        CHECK(read_text(disk, 7, 5, text, sizeof(text)) && read_text(plain, 7, 5, base_text, sizeof(base_text)) &&
                  strcmp(text, base_text) == 0,
              "an untouched group reads as the base's");
        CHECK(read_text(disk, 2, 1, text, sizeof(text)) && strcmp(text, "obj records, edited") == 0,
              "an edited group reads as the generation's");
        CHECK(!read_text(disk, 2, 3, text, sizeof(text)), "a removed group is absent");
        CHECK(read_text(disk, 9, 2, text, sizeof(text)) && strcmp(text, "a new index") == 0,
              "a new index's group reads");
        CHECK(RSCache_Dat2DiskReferenceTable(disk, 9) != NULL, "the new index has its reference table");
        CHECK(RSCache_Dat2DiskReferenceTable(disk, 2) &&
                  !RSCache_ReferenceTableHasArchive(RSCache_Dat2DiskReferenceTable(disk, 2), 3),
              "the generation's table of index 2 lists no removed group");
        CHECK(RSCache_Dat2DiskWriteArchiveTo(disk, 2, 1, (const uint8_t*)"x", 1) != 0,
              "a generation refuses a write");
        RSCache_Dat2DiskFree(plain);
        RSCache_Dat2DiskFree(disk);
    }

    /* Materialize == the world written from nothing. */
    snprintf(path, sizeof(path), "%s/mat1", argv[1]);
    MKDIR(path);
    CHECK(DevStore_Materialize(half, path, why, sizeof(why)), "generation 1 materializes");
    {
        static const char* files[] = { "main_file_cache.dat2", "main_file_cache.idx2", "main_file_cache.idx7",
                                       "main_file_cache.idx9", "main_file_cache.idx255" };

        for( int i = 0; i < 5; i++ )
        {
            char a[1500];
            char b[1500];

            snprintf(a, sizeof(a), "%s/%s", path, files[i]);
            snprintf(b, sizeof(b), "%s/%s", expect, files[i]);
            CHECK(same_file(a, b), files[i]);
        }
        snprintf(path2, sizeof(path2), "%s/pack.stamp", path);
        CHECK(same_file(path2, path2) && slurp(path2, &(size_t){ 0 }) != NULL, "the side file is materialized");
    }

    /* Generation 2 on 1: one more edit; generation 1's files and its share
     * of the blobs are as they were. */
    {
        size_t ov1_size = 0;
        size_t blobs1_size = 0;
        uint8_t* ov1;
        uint8_t* blobs1;
        char ov_path[1500];
        char blobs_path[1500];

        snprintf(ov_path, sizeof(ov_path), "%s/%s", half, DEVSTORE_OVERLAY_FILE);
        snprintf(blobs_path, sizeof(blobs_path), "%s/%s/%s", session, DEVSTORE_DIR, DEVSTORE_BLOBS_FILE);
        ov1 = slurp(ov_path, &ov1_size);
        blobs1 = slurp(blobs_path, &blobs1_size);
        w = DevStore_WriterBegin(session, 1, "", base, why, sizeof(why));
        CHECK(w && DevStore_WriterGeneration(w) == 2, "generation 2 begins on 1");
        put_text(w, DEVSTORE_HALF_SERVER, 2, 1, "obj records, edited", 0, "the parent's bytes again change nothing");
        put_text(w, DEVSTORE_HALF_SERVER, 2, 1, "obj records, edited twice", DEVSTORE_CHANGED, "a second edit");
        put_text(w, DEVSTORE_HALF_SERVER, 7, 5, "model five", 0, "the base's bytes change nothing");
        memset(&delta, 0, sizeof(delta));
        CHECK(DevStore_WriterCommit(w, &delta, why, sizeof(why)), "generation 2 publishes");
        CHECK(delta.generation == 2 && delta.parent == 1, "the delta names 2 on 1");
        {
            size_t now_size = 0;
            uint8_t* now = slurp(ov_path, &now_size);
            uint8_t* blobs_now;
            size_t blobs_now_size = 0;

            CHECK(now && now_size == ov1_size && memcmp(now, ov1, ov1_size) == 0,
                  "generation 1's overlay is not modified by generation 2");
            blobs_now = slurp(blobs_path, &blobs_now_size);
            CHECK(blobs_now && blobs_now_size >= blobs1_size && memcmp(blobs_now, blobs1, blobs1_size) == 0,
                  "the blobs generation 1 reads are not modified, only appended to");
            free(now);
            free(blobs_now);
        }
        free(ov1);
        free(blobs1);
        disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(half);
        CHECK(disk && read_text(disk, 2, 1, text, sizeof(text)) && strcmp(text, "obj records, edited") == 0,
              "generation 1 still reads its own bytes");
        RSCache_Dat2DiskFree(disk);
        DevStore_HalfDir(session, 2, DEVSTORE_HALF_SERVER, path, sizeof(path));
        disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(path);
        CHECK(disk && read_text(disk, 2, 1, text, sizeof(text)) && strcmp(text, "obj records, edited twice") == 0,
              "generation 2 reads the new bytes");
        CHECK(disk && read_text(disk, 9, 2, text, sizeof(text)), "generation 2 inherits generation 1's new index");
        CHECK(disk && !read_text(disk, 2, 3, text, sizeof(text)), "generation 2 inherits the removal");
        RSCache_Dat2DiskFree(disk);
        snprintf(path2, sizeof(path2), "%s/pack.stamp", path);
        CHECK(slurp(path2, &(size_t){ 0 }) != NULL, "generation 2 carries the parent's side file");
    }

    /* A second session on the same base: no copy of it. */
    w = DevStore_WriterBegin(session2, DEVSTORE_GEN_NONE, "", base, why, sizeof(why));
    CHECK(w != NULL, "a second session begins over the same base");
    put_text(w, DEVSTORE_HALF_SERVER, 7, 0, "model zero, session two", DEVSTORE_CHANGED, "its own edit");
    memset(&delta, 0, sizeof(delta));
    CHECK(DevStore_WriterCommit(w, &delta, why, sizeof(why)), "the second session publishes");
    DevStore_HalfDir(session2, 1, DEVSTORE_HALF_SERVER, path, sizeof(path));
    {
        struct RSCache_Dat2Overlay* ov = RSCache_Dat2OverlayLoad(path, why, sizeof(why));

        CHECK(ov && ov->entry_count == 1, "the second session's generation holds its one change, not the base");
        CHECK(ov && strlen(ov->base_dir) >= strlen(base) &&
                  strcmp(ov->base_dir + strlen(ov->base_dir) - strlen(base), base) == 0,
              "it reads the shared base in place");
        RSCache_Dat2OverlayFree(ov);
    }
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(path);
    CHECK(disk && read_text(disk, 2, 3, text, sizeof(text)) && strcmp(text, "loc records") == 0,
          "the second session reads the base's group the first removed");
    RSCache_Dat2DiskFree(disk);

    /* A crash mid-write: a generation folder never renamed, and one renamed
     * but never made current. Generation 2 stays current and whole, and the
     * next writer clears both. */
    snprintf(path, sizeof(path), "%s/%s/%s/3.tmp", session, DEVSTORE_DIR, DEVSTORE_GEN_DIR);
    MKDIR(path);
    snprintf(path2, sizeof(path2), "%s/half-written", path);
    fclose(fopen(path2, "wb"));
    CHECK(DevStore_Current(session) == 2, "a crash before the rename leaves generation 2 current");
    DevStore_HalfDir(session, 2, DEVSTORE_HALF_SERVER, path, sizeof(path));
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(path);
    CHECK(disk && read_text(disk, 2, 1, text, sizeof(text)), "and readable");
    RSCache_Dat2DiskFree(disk);
    snprintf(path, sizeof(path), "%s/%s/%s/3", session, DEVSTORE_DIR, DEVSTORE_GEN_DIR);
    MKDIR(path);
    gen = DevStore_Current(session);
    CHECK(gen == 2, "a generation renamed but not made current is not current");
    w = DevStore_WriterBegin(session, 2, "", base, why, sizeof(why));
    CHECK(w && DevStore_WriterGeneration(w) == 3, "the next writer takes the number over");
    snprintf(path2, sizeof(path2), "%s/%s/%s/3.tmp", session, DEVSTORE_DIR, DEVSTORE_GEN_DIR);
    {
        struct stat info;

        CHECK(stat(path2, &info) != 0, "and clears what the crash left");
    }
    DevStore_WriterAbort(w);
    CHECK(DevStore_Current(session) == 2, "an aborted writer publishes nothing");
    w = DevStore_WriterBegin(session, 1, "", base, why, sizeof(why));
    CHECK(w == NULL, "a writer on a generation that is not current is refused");

    /* A square's group in client_groups always has its square line. */
    {
        char sq_base[1300];
        char sq_pair[1300];
        char sq_client[1400];
        char sq_session[1300];
        static const struct grp sq_before[] = { { 5, 12850, "m50_50 and l50_50" }, { 5, 12851, "m50_51" } };
        static const struct grp sq_after[] = { { 5, 12850, "m50_50 and l50_50, a loc placed" },
                                               { 5, 12851, "m50_51" }, { 5, 13107, "a new square 51 51" } };
        static const int sq_order[] = { 5 };
        struct DevStore_Writer* sw;
        struct DevStore_Delta sd;
        int has_50 = 0;
        int has_51 = 0;

        snprintf(sq_base, sizeof(sq_base), "%s/sq_base", argv[1]);
        snprintf(sq_pair, sizeof(sq_pair), "%s/sq_pair", argv[1]);
        snprintf(sq_client, sizeof(sq_client), "%s/client", sq_pair);
        snprintf(sq_session, sizeof(sq_session), "%s/sq_session", argv[1]);
        write_cache(sq_base, sq_before, 2, sq_order, 1);
        MKDIR(sq_pair);
        write_cache(sq_client, sq_after, 3, sq_order, 1);
        sw = DevStore_WriterBegin(sq_session, DEVSTORE_GEN_NONE, sq_base, "", why, sizeof(why));
        memset(&sd, 0, sizeof(sd));
        CHECK(sw && DevStore_WriterTakeHalf(sw, DEVSTORE_HALF_CLIENT, sq_client, 0, &sd, why, sizeof(why)),
              "a maps index half is taken");
        for( int i = 0; i < sd.square_count; i++ )
        {
            has_50 |= sd.squares[i].x == 50 && sd.squares[i].z == 50;
            has_51 |= sd.squares[i].x == 51 && sd.squares[i].z == 51;
        }
        CHECK(sd.client_group_count == 2, "two maps groups moved (one changed, one added)");
        CHECK(has_50, "the changed square's group has its square line");
        CHECK(has_51, "the added square's group has its square line");
        CHECK(sd.square_count == 2, "and no other square");
        for( int i = 0; i < sd.client_group_count; i++ )
        {
            int found = 0;

            for( int k = 0; k < sd.square_count; k++ )
                found |= sd.client_groups[i].index == 5 && sd.squares[k].x == (sd.client_groups[i].group >> 8) &&
                         sd.squares[k].z == (sd.client_groups[i].group & 0xFF);
            CHECK(found, "every maps group in client_groups has its square line");
        }
        DevStore_DeltaFree(&sd);
        DevStore_WriterAbort(sw);
    }

    printf("devstore store: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
