/*
 * A wide build against a narrow one (docs/PACK_REVCONFIG.md, "Wide ids on the
 * client"): two client caches torirspack built from one content tree, the
 * second with `[ids] wide = loc npc obj` and records above 65,535.
 *
 *   cache_wide_compare <narrow client cache> <wide client cache> [<id>...]
 *
 *   - Each cache's wide set is read the way the client reads it: from its
 *     pack.stamp (CacheWide_ReadDir); the narrow one must be the empty set,
 *     the wide one loc npc obj. The profile each is decoded with is then the
 *     client's: osrs243, widened by that set.
 *   - Every group of every index carries the same CRC in both caches except
 *     the loc, npc and obj config groups: nothing but the wide types moved.
 *   - Every loc, npc and obj record of the narrow cache decodes from the wide
 *     cache to the same record (both re-encoded with the narrow form and
 *     compared byte for byte); the count whose bytes changed is reported
 *     (base records that hold a widened field, written again wide).
 *   - Each `<id>` named is present in the wide cache's loc, npc and obj groups
 *     and decodes; its id references are printed, so a record whose ids are
 *     above 65,535 can be seen to carry them.
 *
 * Exit 0 when every check holds.
 */
#include "cache/cache_wide_ids.h"

#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define FAIL(...)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        g_failures++;                                                                              \
        printf("cache_wide_compare: FAILED: " __VA_ARGS__);                                       \
        printf("\n");                                                                              \
    } while( 0 )

struct Group
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* files;
};

static int
group_open(
    struct RSCache_Dat2Disk* disk,
    int kind,
    struct Group* out)
{
    int table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_CONFIGS);

    memset(out, 0, sizeof(*out));
    out->archive = RSCache_Dat2DiskArchiveNewLoad(disk, table, kind);
    if( !out->archive )
        return 0;
    RSCache_Dat2DiskArchiveInitMetadata(disk, out->archive);
    out->files = RSCache_FileListNewFromDecode(out->archive->data, out->archive->data_size,
                                               out->archive->file_count);
    return out->files != NULL;
}

static int
group_find(
    const struct Group* g,
    int id,
    const uint8_t** data,
    int* size)
{
    for( int i = 0; i < g->files->file_count; i++ )
    {
        int at = g->archive->file_ids ? g->archive->file_ids[i] : i;

        if( at == id )
        {
            *data = (const uint8_t*)g->files->files[i];
            *size = g->files->file_sizes[i];
            return 1;
        }
    }
    return 0;
}

/* Decode with `from`, encode with `to`: what a record reads as, in one form's
 * bytes. Returns the length (0: did not encode). */
static uint32_t
recode(
    int kind,
    const struct RSCache* from,
    const struct RSCache* to,
    const uint8_t* data,
    int size,
    uint8_t* out,
    uint32_t cap)
{
    uint32_t n = 0;

    if( kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
    {
        struct RSCache_Dat2ConfigLoc* r = RSCache_Dat2ConfigLocNewDecodeProfile(from, (char*)data, size);
        assert(r);
        if( r->_consumed == size && RSCache_Dat2ConfigLocEncodeBound(r) <= cap )
            n = RSCache_Dat2ConfigLocEncode(to, r, out, cap);
        RSCache_Dat2ConfigLocFree(r);
    }
    else if( kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
    {
        struct RSCache_Dat2ConfigNpc* r = RSCache_Dat2ConfigNpcNewDecodeProfile(from, (char*)data, size);
        assert(r);
        if( RSCache_Dat2ConfigNpcEncodeBound(r) <= cap )
            n = RSCache_Dat2ConfigNpcEncodeProfile(to, r, out, cap);
        RSCache_Dat2ConfigNpcFree(r);
    }
    else
    {
        struct RSCache_Dat2ConfigObj* r = RSCache_Dat2ConfigObjNewDecodeProfile(from, (char*)data, size);
        assert(r);
        if( RSCache_Dat2ConfigObjEncodeBound(r) <= cap )
            n = RSCache_Dat2ConfigObjEncodeProfile(to, r, out, cap);
        RSCache_Dat2ConfigObjFree(r);
    }
    return n;
}

static void
print_refs(
    int kind,
    const struct RSCache* wide,
    int id,
    const uint8_t* data,
    int size)
{
    if( kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
    {
        struct RSCache_Dat2ConfigLoc* r = RSCache_Dat2ConfigLocNewDecodeProfile(wide, (char*)data, size);
        printf("cache_wide_compare: loc %d: name=%s multiloc", id, r->name ? r->name : "");
        for( int i = 0; i < r->transform_count; i++ )
            printf(" %d", r->transforms[i]);
        printf("\n");
        RSCache_Dat2ConfigLocFree(r);
    }
    else if( kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
    {
        struct RSCache_Dat2ConfigNpc* r = RSCache_Dat2ConfigNpcNewDecodeProfile(wide, (char*)data, size);
        printf("cache_wide_compare: npc %d: name=%s multinpc", id, r->name ? r->name : "");
        for( int i = 0; i < r->configs_count; i++ )
            printf(" %d", r->configs[i]);
        printf("\n");
        RSCache_Dat2ConfigNpcFree(r);
    }
    else
    {
        struct RSCache_Dat2ConfigObj* r = RSCache_Dat2ConfigObjNewDecodeProfile(wide, (char*)data, size);
        printf("cache_wide_compare: obj %d: name=%s certlink=%d countobj1=%d\n", id,
               r->name ? r->name : "", r->noted_id, r->count_obj[0]);
        RSCache_Dat2ConfigObjFree(r);
    }
}

static struct RSCache
profile_for(
    const char* dir,
    uint32_t want)
{
    struct RSCache p;
    struct RSCache_PackStamp stamp;
    uint32_t mask = 99;
    enum CacheWideStamp read = CacheWide_ReadDir(dir, &stamp, &mask);

    if( !RSCache_ProfileByName("osrs243", &p) )
        abort();
    if( read == CACHE_WIDE_STAMP_BAD || read == CACHE_WIDE_STAMP_OLD )
        FAIL("%s: the pack.stamp does not read", dir);
    if( mask != want )
        FAIL("%s: pack.stamp says wide set %u, want %u", dir, mask, want);
    if( !RSCache_ProfileWiden(&p, mask) )
        FAIL("%s: osrs243 does not widen to %u", dir, mask);
    return p;
}

int
main(
    int argc,
    char** argv)
{
    static uint8_t a[1 << 16];
    static uint8_t b[1 << 16];
    const int kinds[3] = { RSCACHE_DAT2_CONFIG_KIND_LOCS, RSCACHE_DAT2_CONFIG_KIND_NPC,
                           RSCACHE_DAT2_CONFIG_KIND_OBJECT };
    const char* names[3] = { "loc", "npc", "obj" };
    struct RSCache_Dat2Disk* narrow_disk;
    struct RSCache_Dat2Disk* wide_disk;
    struct RSCache narrow;
    struct RSCache wide;
    int groups_same = 0;
    int groups_differ = 0;
    int names_differ = 0;

    if( argc < 3 )
    {
        fprintf(stderr, "usage: cache_wide_compare <narrow cache> <wide cache> [<id>...]\n");
        return 2;
    }
    narrow = profile_for(argv[1], 0);
    wide = profile_for(argv[2], RSCACHE_WIDE_ALL);
    narrow_disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(argv[1]);
    wide_disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(argv[2]);
    if( !narrow_disk || !wide_disk )
    {
        printf("cache_wide_compare: a cache does not open\n");
        return 1;
    }
    RSCache_Dat2DiskSetProfile(narrow_disk, &narrow);
    RSCache_Dat2DiskSetProfile(wide_disk, &wide);

    /* Only the wide types' groups moved. */
    for( int t = 0; t < RSCACHE_DAT2_DISK_TABLE_CAPACITY && t < 255; t++ )
    {
        struct RSCache_ReferenceTable* rn = RSCache_Dat2DiskReferenceTable(narrow_disk, t);
        struct RSCache_ReferenceTable* rw = RSCache_Dat2DiskReferenceTable(wide_disk, t);
        int configs = t == RSCache_Dat2DiskTableId(narrow_disk, RSCACHE_DAT2_TABLE_CONFIGS);

        if( !rn && !rw )
            continue;
        if( !rn || !rw )
        {
            FAIL("index %d is in one cache only", t);
            continue;
        }
        for( int i = 0; i < rn->id_count; i++ )
        {
            int id = rn->ids[i];
            int moved = configs && (id == kinds[0] || id == kinds[1] || id == kinds[2]);
            /* The gamevals name the records the wide build added. */
            int names_table = t == RSCache_Dat2DiskTableId(narrow_disk, RSCACHE_DAT2_TABLE_GAMEVALS);

            if( !RSCache_ReferenceTableHasArchive(rw, id) )
            {
                FAIL("index %d group %d is missing from the wide cache", t, id);
                continue;
            }
            if( RSCache_ReferenceTableCrc(rn, id) == RSCache_ReferenceTableCrc(rw, id) )
                groups_same++;
            else if( moved )
                groups_differ++;
            else if( names_table )
                names_differ++;
            else
                FAIL("index %d group %d differs, and is no wide type's", t, id);
        }
    }
    printf("cache_wide_compare: %d group(s) identical, %d wide-type group(s) rewritten, %d "
           "gameval name group(s) changed\n",
           groups_same, groups_differ, names_differ);

    for( int k = 0; k < 3; k++ )
    {
        struct Group gn;
        struct Group gw;
        int same_bytes = 0;
        int rewritten = 0;
        int differ = 0;

        if( !group_open(narrow_disk, kinds[k], &gn) || !group_open(wide_disk, kinds[k], &gw) )
        {
            FAIL("%s group does not open", names[k]);
            continue;
        }
        for( int i = 0; i < gn.files->file_count; i++ )
        {
            int id = gn.archive->file_ids ? gn.archive->file_ids[i] : i;
            const uint8_t* wd;
            int ws;
            uint32_t na;
            uint32_t wb;

            if( !group_find(&gw, id, &wd, &ws) )
            {
                FAIL("%s %d is missing from the wide cache", names[k], id);
                continue;
            }
            if( ws == gn.files->file_sizes[i] && memcmp(wd, gn.files->files[i], (size_t)ws) == 0 )
                same_bytes++;
            else
                rewritten++;
            na = recode(kinds[k], &narrow, &narrow, (const uint8_t*)gn.files->files[i],
                        gn.files->file_sizes[i], a, sizeof(a));
            wb = recode(kinds[k], &wide, &narrow, wd, ws, b, sizeof(b));
            if( na == 0 || na != wb || memcmp(a, b, na) != 0 )
            {
                if( differ++ < 5 )
                    FAIL("%s %d decodes differently from the wide cache", names[k], id);
            }
        }
        printf("cache_wide_compare: %s: %d record(s): %d same bytes, %d written again wide, %d "
               "differ\n",
               names[k], gn.files->file_count, same_bytes, rewritten, differ);
        for( int n = 3; n < argc; n++ )
        {
            int id = atoi(argv[n]);
            const uint8_t* wd;
            int ws;

            if( !group_find(&gw, id, &wd, &ws) )
            {
                FAIL("%s %d is not in the wide cache", names[k], id);
                continue;
            }
            print_refs(kinds[k], &wide, id, wd, ws);
        }
    }
    printf("cache_wide_compare: %s\n", g_failures ? "FAILED" : "ok");
    return g_failures ? 1 : 0;
}
