/*
 * The stepped unpacker (src/unpack.h): however its work is cut up, the bytes are
 * those of one call, and what one call refuses is refused.
 *
 *   test_unpack                        containers made here, whole and broken
 *   test_unpack <cache> <part> <parts> every group of a cache, one part in
 *                                      `parts` of them: `make -C src test-unpack`
 *                                      runs the parts side by side
 *
 * Over a cache it also prints the longest step, in thread CPU, of each
 * compression. That is a machine's number, so it is not checked.
 */

#include "rscache_test.h"

#include <rscache.h>

#include <stdlib.h>
#include <time.h>

static uint32_t g_seed = 1;

static uint32_t
rnd(void)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}

static uint64_t
cpu_ns(void)
{
#if defined(_WIN32)
    return (uint64_t)clock() * (1000000000u / CLOCKS_PER_SEC);
#else
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
#endif
}

struct result
{
    bool ok;
    uint8_t* bytes;
    int size;
    int revision;
    int steps;
    uint64_t longest_ns;
};

/* `work`: every step's. 0: a step's is anything up to a millisecond. */
static struct result
unpack(
    struct RSCache_Unpack* unpack,
    uint64_t work)
{
    struct result result = { .revision = -1 };
    enum RSCache_UnpackStatus status;

    do
    {
        uint64_t const begun = cpu_ns();
        uint64_t took;

        status = RSCache_UnpackStep(unpack, work ? work : rnd() % 1000000u);
        took = cpu_ns() - begun;
        if( took > result.longest_ns )
            result.longest_ns = took;
        result.steps++;
    } while( status == RSCACHE_UNPACK_MORE );
    /* It says the same when asked again. */
    RSCACHE_CHECK(RSCache_UnpackStep(unpack, work) == status);
    result.ok = status == RSCACHE_UNPACK_DONE;
    if( result.ok )
    {
        (void)RSCache_UnpackRevision(unpack, &result.revision);
        result.bytes = RSCache_UnpackTake(unpack, &result.size);
    }
    RSCache_UnpackFree(unpack);
    return result;
}

static bool
same(
    const struct result* a,
    const struct result* b)
{
    return a->ok == b->ok && a->size == b->size && a->revision == b->revision &&
           (!a->ok || memcmp(a->bytes, b->bytes, (size_t)a->size) == 0);
}

/* The one call against steps of several sizes. */
static void
check_steps(
    const uint8_t* container,
    size_t size,
    const uint32_t* key,
    const uint8_t* expected,
    int expected_size)
{
    static const uint64_t works[] = { 1, 5000, 60000, 0 };
    struct result const whole = unpack(RSCache_UnpackBegin(container, size, key), RSCACHE_UNPACK_ALL);

    RSCACHE_CHECK(whole.ok == (expected != NULL));
    if( whole.ok && expected )
    {
        RSCACHE_CHECK_EQ(whole.size, expected_size);
        RSCACHE_CHECK(whole.size == expected_size && memcmp(whole.bytes, expected, (size_t)whole.size) == 0);
        RSCACHE_CHECK_EQ(whole.steps, 1);
        RSCACHE_CHECK(RSCache_UnpackWork(container, size, key) > 0);
    }
    for( size_t i = 0; i < sizeof(works) / sizeof(works[0]); i++ )
    {
        struct result const stepped = unpack(RSCache_UnpackBegin(container, size, key), works[i]);
        RSCACHE_CHECK(same(&whole, &stepped));
        RSCACHE_FREE(stepped.bytes);
    }
    RSCACHE_FREE(whole.bytes);
}

/* What the first run length coding, the block's end and the output's end are
 * each hit by: runs of 3, 4, 5, 255 and more, noise, and text. */
static uint8_t*
new_payload(int size)
{
    uint8_t* const bytes = malloc((size_t)size + 1u);
    int at = 0;

    while( at < size )
    {
        uint32_t const sort = rnd() % 4u;
        int count = (int)(sort == 0 ? 1 + rnd() % 8u : sort == 1 ? 250 + rnd() % 300u : rnd() % 2000u);
        uint8_t const byte = (uint8_t)(sort == 3 ? rnd() : rnd() % 3u);
        for( ; count > 0 && at < size; count-- )
            bytes[at++] = sort == 2 ? (uint8_t)("the quick brown fox"[rnd() % 19u]) : sort == 3 ? (uint8_t)rnd() : byte;
    }
    return bytes;
}

static void
test_containers(void)
{
    static const int sizes[] = { 1, 4, 5, 259, 4096, 99990, 100000, 250001 };
    static const int compressions[] = { RSCACHE_ARCHIVE_COMPRESSION_NONE, RSCACHE_ARCHIVE_COMPRESSION_BZIP2,
        RSCACHE_ARCHIVE_COMPRESSION_GZIP };
    uint32_t key[4] = { 0xDEADBEEFu, 0x12345678u, 0xCAFEBABEu, 0x0BADF00Du };

    RSCACHE_TEST_GROUP("steps make what one call makes");
    for( size_t c = 0; c < 3; c++ )
        for( size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++ )
            for( int is_keyed = 0; is_keyed < 2; is_keyed++ )
            {
                uint8_t* const payload = new_payload(sizes[s]);
                uint32_t const bound = RSCache_ArchiveEncodeBound((uint32_t)sizes[s], compressions[c]);
                uint8_t* const container = malloc(bound + 4u);
                uint32_t const size = RSCache_ArchiveEncode(
                    container, bound, payload, (uint32_t)sizes[s], compressions[c], is_keyed ? key : NULL);

                RSCACHE_CHECK(size > 0);
                check_steps(container, size, is_keyed ? key : NULL, payload, sizes[s]);
                if( is_keyed && compressions[c] != RSCACHE_ARCHIVE_COMPRESSION_NONE )
                {
                    key[0]++;
                    check_steps(container, size, key, NULL, 0);
                    key[0]--;
                }
                free(container);
                free(payload);
            }
}

static void
test_broken(void)
{
    enum
    {
        SIZE = 130000
    };
    uint8_t* const payload = new_payload(SIZE);

    RSCACHE_TEST_GROUP("a broken container is refused, or read the same, at every step");
    for( int compression = 1; compression <= 2; compression++ )
    {
        uint32_t const bound = RSCache_ArchiveEncodeBound(SIZE, compression);
        uint8_t* const good = malloc(bound);
        uint32_t const size = RSCache_ArchiveEncode(good, bound, payload, SIZE, compression, NULL);

        check_steps(good, size - 1u, NULL, NULL, 0);
        check_steps(good, 7, NULL, NULL, 0);
        check_steps(good, 0, NULL, NULL, 0);
        for( int i = 0; i < 60; i++ )
        {
            /* An own block of the exact size: a sanitizer sees a read past it. */
            uint8_t* const bad = malloc(size);
            struct result a;
            struct result b;

            memcpy(bad, good, size);
            if( i < 4 )
                bad[5 + i] ^= 1;
            else
                bad[9u + rnd() % (size - 9u)] ^= (uint8_t)(1u << rnd() % 8u);
            a = unpack(RSCache_UnpackBegin(bad, size, NULL), RSCACHE_UNPACK_ALL);
            b = unpack(RSCache_UnpackBegin(bad, size, NULL), 0);
            RSCACHE_CHECK(same(&a, &b));
            RSCACHE_FREE(a.bytes);
            RSCACHE_FREE(b.bytes);
            free(bad);
        }
        free(good);
    }
    free(payload);
}

static void
test_shorter_than_it_says(void)
{
    uint8_t* const payload = new_payload(5000);

    RSCACHE_TEST_GROUP("a stream shorter than its container says leaves zeros");
    for( int compression = 1; compression <= 2; compression++ )
    {
        uint32_t const bound = RSCache_ArchiveEncodeBound(5000, compression);
        uint8_t* const container = malloc(bound);
        uint8_t* const expected = calloc(1, 6000);
        uint32_t const size = RSCache_ArchiveEncode(container, bound, payload, 5000, compression, NULL);

        memcpy(expected, payload, 5000);
        container[7] = 6000 >> 8;
        container[8] = 6000 & 255;
        check_steps(container, size, NULL, expected, 6000);
        /* One byte longer than it says is refused. */
        container[7] = 4999 >> 8;
        container[8] = 4999 & 255;
        check_steps(container, size, NULL, NULL, 0);
        free(expected);
        free(container);
    }
    free(payload);
}

static void
test_dat(void)
{
    static const int sizes[] = { 1, 65536, 65537, 400000 };

    RSCACHE_TEST_GROUP("a dat1 file, with a true size at its end and with a false one");
    for( size_t s = 0; s < 4; s++ )
        for( int is_false = 0; is_false < 2; is_false++ )
        {
            uint8_t* const payload = new_payload(sizes[s]);
            uint32_t const bound = RSCache_CompressionGzipCompressBound(sizes[s]);
            uint8_t* const file = malloc(bound);
            uint32_t const size = RSCache_CompressionGzipCompress(file, (int)bound, payload, sizes[s]);
            struct result whole;
            struct result stepped;

            if( is_false )
                memcpy(file + size - 4, "\0\0\0\1", 4);
            whole = unpack(RSCache_UnpackBeginDat(file, size), RSCACHE_UNPACK_ALL);
            stepped = unpack(RSCache_UnpackBeginDat(file, size), 1);
            RSCACHE_CHECK(whole.ok);
            RSCACHE_CHECK_EQ(whole.size, sizes[s]);
            RSCACHE_CHECK(whole.size == sizes[s] && memcmp(whole.bytes, payload, (size_t)sizes[s]) == 0);
            RSCACHE_CHECK(same(&whole, &stepped));
            RSCACHE_FREE(whole.bytes);
            RSCACHE_FREE(stepped.bytes);
            free(file);
            free(payload);
        }
}

/* ---- a cache ---------------------------------------------------------------- */

static int
test_cache(
    const char* directory,
    int part,
    int parts)
{
    struct RSCache_Dat2Disk* const disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(directory);
    uint64_t longest[6] = { 0 };
    int groups = 0;
    int refused = 0;
    int seen = 0;

    RSCACHE_TEST_GROUP(directory);
    RSCACHE_CHECK(disk != NULL);
    if( !disk )
        return 1;
    for( int table = 0; table < 256; table++ )
    {
        char path[1024];
        FILE* index;
        long count;

        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", directory, table);
        index = fopen(path, "rb");
        if( !index )
            continue;
        fseek(index, 0, SEEK_END);
        count = ftell(index) / 6;
        fclose(index);
        for( int id = 0; id < count; id++ )
        {
            struct RSCache_Dat2DiskArchive* raw;
            const uint8_t* container;
            struct result whole;
            struct result stepped;
            struct result random;

            if( seen++ % parts != part )
                continue;
            raw = RSCache_Dat2DiskArchiveNewLoadRaw(disk, table, id);
            if( !raw )
                continue;
            container = (const uint8_t*)raw->data;
            whole = unpack(RSCache_UnpackBegin(container, (size_t)raw->data_size, NULL), RSCACHE_UNPACK_ALL);
            /* A quarter of a millisecond a step, and any. */
            stepped = unpack(RSCache_UnpackBegin(container, (size_t)raw->data_size, NULL), 250000u);
            random = unpack(RSCache_UnpackBegin(container, (size_t)raw->data_size, NULL), 0);
            if( !same(&whole, &stepped) || !same(&whole, &random) )
                printf("   table %d group %d\n", table, id);
            RSCACHE_CHECK(same(&whole, &stepped));
            RSCACHE_CHECK(same(&whole, &random));
            groups++;
            refused += !whole.ok;
            if( whole.ok && container[0] < 6 && stepped.longest_ns > longest[container[0]] )
                longest[container[0]] = stepped.longest_ns;
            RSCACHE_FREE(whole.bytes);
            RSCACHE_FREE(stepped.bytes);
            RSCACHE_FREE(random.bytes);
            RSCache_Dat2DiskArchiveFree(raw);
        }
    }
    RSCache_Dat2DiskFree(disk);
    printf("   part %d of %d: %d groups, %d refused; longest step of 250000: stored %.2f bzip2 %.2f gzip %.2f ms\n",
           part, parts, groups, refused, (double)longest[0] / 1e6, (double)longest[1] / 1e6, (double)longest[2] / 1e6);
    RSCACHE_CHECK(groups > 0);
    return 0;
}

int
main(
    int argc,
    char** argv)
{
    if( argc == 4 )
    {
        int const parts = atoi(argv[3]);
        (void)test_cache(argv[1], atoi(argv[2]), parts > 0 ? parts : 1);
    }
    else
    {
        test_containers();
        test_broken();
        test_shorter_than_it_says();
        test_dat();
    }
    printf("%d checks, %d failures\n", rscache_test_checks, rscache_test_failures);
    return rscache_test_failures != 0;
}
