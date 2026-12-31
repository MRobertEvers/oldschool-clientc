/*
 * Read a world rebuild's parts (as task_world_test writes them with
 * WRW_PARTS, concatenated) and print a hash of the scene they
 * describe that does not depend on where the parts were cut: per element its
 * record, its animation flag, its model kind's class and its model's bytes
 * (a shared model's or a lent face set's bytes resolved by key, wherever the
 * first part to name it wrote them); then the scene half's bytes. Two runs
 * whose parts differ only in their cuts print the same line.
 *
 *   scene_canon <parts file> [elements out]
 *
 * `elements out`: one line per element (its order, index, model class, tile
 * and its own hash), to name the elements two builds disagree on.
 */
#include "engine/world_builder/test/scene_bytes_element.h"
#include "toridraw.h"
#include "toridraw_model.h"
#include "toridraw_shared_model.h"
#include "toridraw_types.h"
#include "toridraw_wire.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    K_NONE = 0,
    K_OWNED,
    K_SHARED,
    K_SHARED_FIRST,
    K_LENT,
    K_LENT_FIRST,
};

struct Span
{
    int64_t key;
    size_t at;
    size_t n;
    int used;
};

static struct Span g_spans[1 << 20];

static struct Span*
span_slot(int64_t key)
{
    uint64_t h = (uint64_t)key * 0x9E3779B97F4A7C15ULL;
    size_t at = (size_t)(h >> 44);

    while( g_spans[at].used && g_spans[at].key != key )
        at = (at + 1) & ((1u << 20) - 1);
    return &g_spans[at];
}

static uint64_t g_h = 1469598103934665603ULL;
/* The current element's own hash, beside the scene's. */
static uint64_t g_e;

static void
mix(void const* bytes,
    size_t n)
{
    uint8_t const* p = bytes;

    for( size_t i = 0; i < n; i++ )
    {
        g_h ^= p[i];
        g_h *= 1099511628211ULL;
        g_e ^= p[i];
        g_e *= 1099511628211ULL;
    }
}

int
main(
    int argc,
    char** argv)
{
    FILE* fp;
    FILE* out = NULL;
    uint8_t* buf;
    long size;
    struct ToriDraw_WireIn in;
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    int elements = 0;
    int parts = 0;
    int counts[6] = { 0 };
    uint64_t scene_hash = 0;
    size_t scene_bytes = 0;

    assert(argc == 2 || argc == 3);
    if( argc == 3 )
    {
        out = fopen(argv[2], "w");
        assert(out);
    }
    fp = fopen(argv[1], "rb");
    assert(fp);
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    buf = malloc((size_t)size);
    assert(buf);
    assert(fread(buf, 1, (size_t)size, fp) == (size_t)size);
    fclose(fp);
    ToriDraw_WireIn(&in, buf, (size_t)size);
    while( in.at < in.size )
    {
        int32_t const type = ToriDraw_WireGetI32(&in);

        parts++;
        if( type == 2 )
        {
            uint64_t const saved = g_h;

            g_h = 1469598103934665603ULL;
            scene_bytes = in.size - in.at;
            mix(in.base + in.at, scene_bytes);
            scene_hash = g_h;
            g_h = saved;
            in.at = in.size;
            break;
        }
        assert(type == 1);
        {
            int32_t const count = ToriDraw_WireGetI32(&in);

            for( int e = 0; e < count; e++ )
            {
                int32_t anim;
                int32_t kind;
                int32_t cls;
                struct SceneBytesElement rec;

                g_e = 1469598103934665603ULL;
                memcpy(&rec, ToriDraw_WireTake(&in, sizeof(rec)), sizeof(rec));
                mix(&rec, sizeof(rec));
                anim = ToriDraw_WireGetI32(&in);
                kind = ToriDraw_WireGetI32(&in);
                assert(kind >= K_NONE);
                assert(kind <= K_LENT_FIRST);
                counts[kind]++;
                cls = kind == K_SHARED_FIRST ? K_SHARED : kind == K_LENT_FIRST ? K_LENT : kind;
                mix(&anim, sizeof(anim));
                mix(&cls, sizeof(cls));
                if( kind == K_OWNED )
                {
                    size_t const at = in.at;

                    ToriDraw_ModelFree(ToriDraw_WireModelGet(&in));
                    mix(in.base + at, in.at - at);
                }
                else if( kind == K_SHARED || kind == K_SHARED_FIRST )
                {
                    int64_t const key = ToriDraw_WireGetI64(&in);
                    struct Span* s = span_slot(key);

                    if( kind == K_SHARED_FIRST )
                    {
                        size_t const at = in.at;

                        ToriDraw_ModelFree(ToriDraw_WireModelGet(&in));
                        if( s->used )
                            assert(
                                s->n == in.at - at &&
                                memcmp(in.base + s->at, in.base + at, s->n) == 0);
                        s->used = 1;
                        s->key = key;
                        s->at = at;
                        s->n = in.at - at;
                    }
                    assert(s->used && "a shared reference before its model");
                    mix(in.base + s->at, s->n);
                }
                else if( kind == K_LENT || kind == K_LENT_FIRST )
                {
                    int64_t const key = ToriDraw_WireGetI64(&in);
                    int64_t const skey = key ^ (int64_t)0x4c454e5400000000LL ^ (int64_t)0x7a7a;
                    struct Span* s = span_slot(skey);

                    if( kind == K_LENT_FIRST )
                    {
                        size_t const at = in.at;

                        ToriDraw_WireSharedFacesGet(&in, store, key);
                        if( s->used )
                            assert(
                                s->n == in.at - at &&
                                memcmp(in.base + s->at, in.base + at, s->n) == 0);
                        s->used = 1;
                        s->key = skey;
                        s->at = at;
                        s->n = in.at - at;
                    }
                    assert(s->used && "a lent reference before its faces");
                    mix(in.base + s->at, s->n);
                    {
                        size_t const at = in.at;

                        ToriDraw_ModelFree(ToriDraw_WireModelGetPrivate(&in));
                        mix(in.base + at, in.at - at);
                    }
                }
                if( out )
                    fprintf(
                        out,
                        "%d id=%d cls=%d tile=%d,%d y=%d %016llx\n",
                        elements,
                        rec.scene_id,
                        cls,
                        rec.place.x >> 7,
                        rec.place.z >> 7,
                        rec.place.y,
                        (unsigned long long)g_e);
                elements++;
            }
        }
    }
    printf(
        "canon parts=%d bytes=%ld elements=%d (owned %d shared %d lent %d) elements_hash=%016llx "
        "scene_half=%zu "
        "hash=%016llx\n",
        parts,
        size,
        elements,
        counts[K_OWNED],
        counts[K_SHARED_FIRST] + counts[K_SHARED],
        counts[K_LENT_FIRST] + counts[K_LENT],
        (unsigned long long)g_h,
        scene_bytes,
        (unsigned long long)scene_hash);
    if( out )
        fclose(out);
    /* The face sets read into `store` have no placement holding them: the store
     * is left to the process's end, which asserts nothing about it. */
    free(buf);
    return 0;
}
