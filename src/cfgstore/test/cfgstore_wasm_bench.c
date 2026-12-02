/*
 * The CfgStore build and lookups timed in WebAssembly (and natively, the
 * same code on the same bytes, for the ratio).
 *
 *   native:  cfgstore_wasm_bench write <dat2 dir> <bundle> [<cfgprobe trace>]
 *            cfgstore_wasm_bench run <bundle>
 *   web:     make -C src wasm-bench-cfgstore CFGSTORE_BUNDLE=<bundle> writes
 *            cfgstore_wasm_bench.{html,js,wasm} (the bundle preloaded); open
 *            the page in a browser, the results are its console lines.
 *
 * The bundle is the store's input as the web boot would hold it: each
 * config group's and db index group's container exactly as stored, its file
 * ids, and the lookup streams of a recorded session (enum, struct, obj param,
 * db field), so the browser times the decompress, the build and the lookups
 * on the same bytes the native run does.
 */
#include "cfgstore/cfgstore.h"
#include "cfgstore/cfgstore_build.h"
#include "cfgstore/cfgstore_disk.h"
#include "mem/torirs_mem.h"

#include <rscache.h>
#include "dat2disk.h"
#include "revisions/revisions.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
static double
now_ms(void)
{
    return emscripten_get_now();
}
#else
static double
now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}
#endif

#define BUNDLE_MAGIC 0x31534643u
#define STREAMS 5

static const char* k_stream_names[STREAMS] = { "enum int", "struct param", "obj param", "obj name", "db getfield" };

static void
put32(
    FILE* f,
    int32_t v)
{
    fwrite(&v, 4, 1, f);
}

static int32_t
get32(const uint8_t** p)
{
    int32_t v;
    memcpy(&v, *p, 4);
    *p += 4;
    return v;
}

static int
write_bundle(
    const char* dir,
    const char* out,
    const char* trace)
{
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewFromDirectory(dir);
    struct RSCache profile = RSCache_ProfileDat2Osrs242();
    struct CfgStore_Containers c;
    FILE* f;
    int32_t* streams[STREAMS] = { 0 };
    int32_t ns[STREAMS] = { 0 }, caps[STREAMS] = { 0 };
    if( !disk )
        return 1;
    RSCache_Dat2DiskSetProfile(disk, &profile);
    CfgStore_ContainersRead(&c, disk);
    if( trace )
    {
        FILE* t = fopen(trace, "r");
        char line[512], kind[64];
        unsigned long seq;
        unsigned th;
        int a, b, cc;
        assert(t);
        while( fgets(line, sizeof(line), t) )
        {
            int n = sscanf(line, "%lu %x %63s %d %d %d", &seq, &th, kind, &a, &b, &cc), k = -1;
            if( n < 5 && strcmp(kind, "OC_NAME") )
                continue;
            if( !strcmp(kind, "ENUM") )
                k = 0;
            else if( !strcmp(kind, "STRUCT_PARAM") )
                k = 1;
            else if( !strcmp(kind, "OC_PARAM") )
                k = 2;
            else if( !strcmp(kind, "OC_NAME") )
                k = 3, b = 0;
            else if( !strcmp(kind, "DB_GETFIELD") )
                k = 4;
            if( k < 0 )
                continue;
            if( ns[k] == caps[k] )
            {
                caps[k] = caps[k] ? caps[k] * 2 : 4096;
                streams[k] = realloc(streams[k], (size_t)caps[k] * 8);
            }
            streams[k][2 * ns[k]] = a;
            streams[k][2 * ns[k] + 1] = b;
            ns[k]++;
        }
        fclose(t);
    }
    f = fopen(out, "wb");
    assert(f);
    put32(f, (int32_t)BUNDLE_MAGIC);
    put32(f, c.count);
    for( int i = 0; i < c.count; i++ )
    {
        put32(f, c.items[i].table);
        put32(f, c.items[i].archive);
        put32(f, c.items[i].size);
        put32(f, c.items[i].file_count);
        fwrite(c.items[i].file_ids, 4, (size_t)c.items[i].file_count, f);
        fwrite(c.items[i].bytes, 1, (size_t)c.items[i].size, f);
    }
    for( int k = 0; k < STREAMS; k++ )
    {
        put32(f, ns[k]);
        if( ns[k] )
            fwrite(streams[k], 8, (size_t)ns[k], f);
        free(streams[k]);
    }
    fclose(f);
    printf("cfgstore-wasm-bench: wrote %s: %d containers\n", out, c.count);
    CfgStore_ContainersFree(&c);
    RSCache_Dat2DiskFree(disk);
    return 0;
}

static int
cmp_double(
    const void* a,
    const void* b)
{
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

static volatile uint64_t g_sink;

static int
run_bundle(const char* path)
{
    FILE* f = fopen(path, "rb");
    long size;
    uint8_t* data;
    const uint8_t* p;
    struct CfgStore_Containers c;
    struct CfgStore_DiskInput in;
    struct CfgStore_BuildStats st;
    struct CfgStore* store = NULL;
    struct RSCache profile = RSCache_ProfileDat2Osrs242();
    int32_t* streams[STREAMS];
    int32_t ns[STREAMS];
    double dec[5], bld[5];
    if( !f )
    {
        printf("cfgstore-wasm-bench: no bundle at %s\n", path);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = malloc((size_t)size);
    assert(data);
    if( fread(data, 1, (size_t)size, f) != (size_t)size )
        return 1;
    fclose(f);
    p = data;
    {
        uint32_t magic = (uint32_t)get32(&p);
        assert(magic == BUNDLE_MAGIC);
        (void)magic;
    }
    memset(&c, 0, sizeof(c));
    c.count = get32(&p);
    c.items = calloc((size_t)c.count, sizeof(*c.items));
    for( int i = 0; i < c.count; i++ )
    {
        c.items[i].table = get32(&p);
        c.items[i].archive = get32(&p);
        c.items[i].size = get32(&p);
        c.items[i].file_count = get32(&p);
        c.items[i].file_ids = (const int*)p;
        p += 4 * c.items[i].file_count;
        c.items[i].bytes = p;
        p += c.items[i].size;
    }
    for( int k = 0; k < STREAMS; k++ )
    {
        ns[k] = get32(&p);
        streams[k] = (int32_t*)p;
        p += 8 * ns[k];
    }
    for( int r = 0; r < 5; r++ )
    {
        double t0 = now_ms(), t1, t2;
        if( store )
        {
            CfgStore_Free(store);
            CfgStore_DiskInputFree(&in);
        }
        CfgStore_DiskInputFromContainers(&in, &c, &profile);
        t1 = now_ms();
        store = CfgStore_Build(&in.input, &st);
        t2 = now_ms();
        dec[r] = t1 - t0;
        bld[r] = t2 - t1;
    }
    qsort(dec, 5, sizeof(double), cmp_double);
    qsort(bld, 5, sizeof(double), cmp_double);
    printf("cfgstore-wasm-bench: %u bytes, digest %08x; decompress+split median %.1f ms [min %.1f], build median %.1f ms "
           "[min %.1f]; staging peak %.2f MB\n",
        st.bytes_total, store->digest, dec[2], dec[0], bld[2], bld[0], (double)st.peak_staging_bytes / 1048576.0);
    {
        struct CfgStore_Builder* b = CfgStore_BuilderNew(&in.input);
        double worst = 0;
        int steps = 0, done = 0;
        while( !done )
        {
            double t0 = now_ms();
            done = CfgStore_BuilderStep(b, 2000);
            t0 = now_ms() - t0;
            if( t0 > worst )
                worst = t0;
            steps++;
        }
        CfgStore_Free(CfgStore_BuilderFinish(b, NULL));
        printf("cfgstore-wasm-bench: sliced at 2000 records: %d steps, longest %.2f ms\n", steps, worst);
    }
    for( int k = 0; k < STREAMS; k++ )
    {
        const int32_t* a = streams[k];
        uint32_t n = (uint32_t)ns[k], reps = 0;
        uint64_t acc = 0;
        double t0 = now_ms(), t1;
        if( !n )
            continue;
        do
        {
            for( uint32_t q = 0; q < n; q++ )
            {
                int32_t x = a[2 * q], y = a[2 * q + 1];
                struct CfgStore_DbField fld;
                if( k == 0 )
                    acc += (uint32_t)CfgStore_EnumInt(store, x, y);
                else if( k == 1 )
                    acc += CfgStore_ParamType(store, y)->base == CFGSTORE_PARAM_STRING
                               ? (uint64_t)(uintptr_t)CfgStore_StructParamString(store, x, y)
                               : (uint32_t)CfgStore_StructParamInt(store, x, y);
                else if( k == 2 )
                    acc += CfgStore_ParamType(store, y)->base == CFGSTORE_PARAM_STRING
                               ? (uint64_t)(uintptr_t)CfgStore_ObjParamString(store, x, y)
                               : (uint32_t)CfgStore_ObjParamInt(store, x, y);
                else if( k == 3 )
                    acc += (uint64_t)(uintptr_t)CfgStore_ObjName(store, x);
                else if( CfgStore_DbFieldOf(store, x, y, &fld) && fld.tuple_count )
                    acc += fld.values[0];
            }
            reps++;
            t1 = now_ms();
        } while( t1 - t0 < 100.0 );
        g_sink += acc;
        printf("cfgstore-wasm-bench: %-14s %8u lookups  %.2f ns each\n", k_stream_names[k], n,
            (t1 - t0) * 1e6 / ((double)reps * n));
    }
    CfgStore_Free(store);
    CfgStore_DiskInputFree(&in);
    free(c.items);
    free(data);
    printf("cfgstore-wasm-bench: done (sink %llu)\n", (unsigned long long)g_sink);
    return 0;
}

int
main(
    int argc,
    char** argv)
{
    ToriMem_Init();
#if defined(__EMSCRIPTEN__)
    (void)argc;
    (void)argv;
    return run_bundle("/cfgstore.bundle");
#else
    if( argc >= 4 && !strcmp(argv[1], "write") )
        return write_bundle(argv[2], argv[3], argc > 4 ? argv[4] : NULL);
    if( argc >= 3 && !strcmp(argv[1], "run") )
        return run_bundle(argv[2]);
    printf("usage: cfgstore_wasm_bench write <dat2 dir> <bundle> [<trace>] | run <bundle>\n");
    return 2;
#endif
}
