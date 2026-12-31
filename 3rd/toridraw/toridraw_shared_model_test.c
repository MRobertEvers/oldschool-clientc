/*
 * Half-shared placements: the loan must not cover what the world build writes.
 *
 * ToriDraw_SharedFacesStoreBorrow hands every placement of one loc the SAME
 * face arrays, which is most of a built model's bytes. One pass writes a face
 * array afterwards: World.shareLight hides the seam faces where two placements
 * of a sharelight loc meet, by setting face_infos to 2. Lending face_infos hid
 * the seam at every placement of the loc -- a run of identical wall segments
 * losing the faces of the one segment that happened to butt against a
 * neighbour, which reads on screen as a wall you can see straight through from
 * one side and not the other.
 *
 * Both reference clients draw the line in the same place -- `Model(sharelight,
 * 0, proto, hillskew)` in the deob, `Model.hillSkewCopy(model, hillskew,
 * sharelight)` in Client-TS -- so this pins that ours does too: twelve arrays
 * lent, face_infos always the placement's own.
 */
#include "toridraw_alloc.h"
#include "toridraw_model.h"
#include "toridraw_shared_model.h"
#include "toridraw_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            g_fail = 1;                                                                            \
        }                                                                                          \
    } while( 0 )

#define TEST_FACE_COUNT 2

/* One placement's freshly built model: the same geometry every time, which is
 * what the store's key promises about two placements of one loc. */
static struct ToriDraw_Model*
make_placement(void)
{
    struct ToriDraw_Model* m = ToriDraw_ModelNew(4, TEST_FACE_COUNT, 0);

    CHECK(m);
    m->vertices_x = calloc(4, sizeof(*m->vertices_x));
    m->vertices_y = calloc(4, sizeof(*m->vertices_y));
    m->vertices_z = calloc(4, sizeof(*m->vertices_z));
    m->face_indices_a = calloc(TEST_FACE_COUNT, sizeof(*m->face_indices_a));
    m->face_indices_b = calloc(TEST_FACE_COUNT, sizeof(*m->face_indices_b));
    m->face_indices_c = calloc(TEST_FACE_COUNT, sizeof(*m->face_indices_c));
    m->face_colors = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors));
    CHECK(m->vertices_x && m->face_indices_a);

    for( int v = 0; v < 4; v++ )
        m->vertices_x[v] = (vertexint_t)(v * 64);
    for( int f = 0; f < TEST_FACE_COUNT; f++ )
    {
        m->face_indices_a[f] = (faceint_t)f;
        m->face_indices_b[f] = (faceint_t)(f + 1);
        m->face_indices_c[f] = (faceint_t)(f + 2);
        m->face_colors[f] = (hsl16_t)(0x4B40 + f);
    }
    return m;
}

/*
 * A sharelight loc: two placements of one wall, and the seam hide the
 * neighbour merge performs on exactly one of them.
 */
static void
test_seam_hide_does_not_reach_the_sibling(void)
{
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_ModelHandle h1;
    struct ToriDraw_ModelHandle h2;
    struct ToriDraw_Model* p1;
    struct ToriDraw_Model* p2;
    int64_t const key = 1234;

    CHECK(store);
    /* Borrow CONSUMES what it is given: a model that owns everything goes in,
     * a placement that borrows its faces comes out, and the caller's pointer is
     * spent. That is the type change, and it is why these are handles. */
    h1 = ToriDraw_SharedFacesStoreBorrow(store, key, ToriDraw_ModelHandleOwned(make_placement()));
    h2 = ToriDraw_SharedFacesStoreBorrow(store, key, ToriDraw_ModelHandleOwned(make_placement()));

    CHECK(h1.kind == TORIDRAWMK_MODEL_LENT_FACES);
    CHECK(h2.kind == TORIDRAWMK_MODEL_LENT_FACES);
    CHECK(h1.u.lent->faces == h2.u.lent->faces);
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 1);

    /* The private half is reachable only through the accessor that names it. */
    p1 = ToriDraw_ModelLentFacesPrivate(h1);
    p2 = ToriDraw_ModelLentFacesPrivate(h2);

    /* Twelve arrays on loan, vertices and face_infos each placement's own. */
    CHECK(p1->face_indices_a == p2->face_indices_a);
    CHECK(p1->face_colors == p2->face_colors);
    CHECK(p1->vertices_x != p2->vertices_x);

    /* What the seam hide does. */
    ToriDraw_ModelFaceInfosMakeOwn(p2);
    ToriDraw_FaceInfosSet(&p2->face_infos, 0, 2);
    CHECK(ToriDraw_FaceInfosTypeAt(p2->face_infos, 0) == 2);
    CHECK(ToriDraw_FaceInfosTypeAt(p1->face_infos, 0) == 0);
    CHECK(p1->face_infos.words != p2->face_infos.words);

    ToriDraw_ModelHandleFree(h2);
    /* h1 is still a lender; the set goes only with the last one. */
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 1);
    ToriDraw_ModelHandleFree(h1);
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 0);
    ToriDraw_SharedFacesStoreFree(store);
}

/* The lone lender: releasing it takes the set with it, and its own face_infos
 * was never in the loan to be freed twice. */
static void
test_single_lender_owns_its_face_infos(void)
{
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_ModelHandle h;
    struct ToriDraw_Model* priv;

    CHECK(store);
    h = ToriDraw_SharedFacesStoreBorrow(store, 77, ToriDraw_ModelHandleOwned(make_placement()));
    CHECK(h.kind == TORIDRAWMK_MODEL_LENT_FACES);
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 1);

    priv = ToriDraw_ModelLentFacesPrivate(h);
    ToriDraw_ModelFaceInfosMakeOwn(priv);
    ToriDraw_FaceInfosSet(&priv->face_infos, 1, 2);
    CHECK(ToriDraw_FaceInfosTypeAt(priv->face_infos, 1) == 2);
    CHECK(ToriDraw_FaceInfosAnyHidden(priv->face_infos));
    CHECK(priv->face_colors[1] == (hsl16_t)(0x4B40 + 1));

    ToriDraw_ModelHandleFree(h);
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 0);
    ToriDraw_SharedFacesStoreFree(store);
}

/* The whole-model store: what comes back is a ToriDraw_SharedModel, and the
 * handle is what says so. There is no moment at which a writable
 * ToriDraw_Model* to this geometry exists -- Publish consumed the one the
 * caller built. */
static void
test_acquire_hands_back_a_shared_handle(void)
{
    struct ToriDraw_SharedModelStore* store = ToriDraw_SharedModelStoreNew();
    struct ToriDraw_ModelHandle miss;
    struct ToriDraw_ModelHandle published;
    struct ToriDraw_ModelHandle acquired;

    CHECK(store);

    miss = ToriDraw_SharedModelStoreAcquire(store, 900);
    CHECK(miss.kind == TORIDRAWMK_NONE);

    published = ToriDraw_SharedModelStorePublish(store, 900, ToriDraw_ModelHandleOwned(make_placement()));
    CHECK(published.kind == TORIDRAWMK_MODEL_SHARED);

    acquired = ToriDraw_SharedModelStoreAcquire(store, 900);
    CHECK(acquired.kind == TORIDRAWMK_MODEL_SHARED);
    CHECK(acquired.u.shared == published.u.shared);
    CHECK(ToriDraw_ModelRead(acquired) == &published.u.shared->base);
    CHECK(ToriDraw_SharedModelStoreCount(store) == 1);

    /* Two holders: the publisher and the acquirer. */
    ToriDraw_ModelHandleFree(acquired);
    CHECK(ToriDraw_SharedModelStoreCount(store) == 1);
    ToriDraw_ModelHandleFree(published);
    CHECK(ToriDraw_SharedModelStoreCount(store) == 0);
    ToriDraw_SharedModelStoreFree(store);
}

/*
 * A clone's private half is one block, and the armv7 projection kernel loads
 * its vertex arrays with an 8-byte alignment hint. Five vertices and three
 * faces: with face_infos first (as the block once had it) vertices_x sat at
 * byte 12 and the y and z arrays at 22 and 32 -- a SIGBUS on the phone, and
 * nothing at all anywhere else.
 */
static void
test_clone_vertex_arrays_are_aligned(void)
{
    int const vc = 5;
    int const fc = 3;
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_Model* m = ToriDraw_ModelNew(vc, fc, 0);
    struct ToriDraw_ModelHandle lender;
    struct ToriDraw_ModelHandle clone;
    struct ToriDraw_Model* c;
    int types[3];
    int64_t const key = 77;

    CHECK(store);
    CHECK(m);
    m->vertices_x = calloc((size_t)vc, sizeof(*m->vertices_x));
    m->vertices_y = calloc((size_t)vc, sizeof(*m->vertices_y));
    m->vertices_z = calloc((size_t)vc, sizeof(*m->vertices_z));
    m->face_indices_a = calloc((size_t)fc, sizeof(*m->face_indices_a));
    m->face_indices_b = calloc((size_t)fc, sizeof(*m->face_indices_b));
    m->face_indices_c = calloc((size_t)fc, sizeof(*m->face_indices_c));
    m->face_colors_a = calloc((size_t)fc, sizeof(*m->face_colors_a));
    m->face_colors_b = calloc((size_t)fc, sizeof(*m->face_colors_b));
    m->face_colors_c = calloc((size_t)fc, sizeof(*m->face_colors_c));
    CHECK(m->vertices_x);
    CHECK(m->face_colors_c);
    for( int v = 0; v < vc; v++ )
    {
        m->vertices_x[v] = (vertexint_t)(v * 64);
        m->vertices_y[v] = (vertexint_t)(-v);
        m->vertices_z[v] = (vertexint_t)(v * 3);
    }
    for( int f = 0; f < fc; f++ )
    {
        m->face_indices_a[f] = (faceint_t)f;
        m->face_indices_b[f] = (faceint_t)(f + 1);
        m->face_indices_c[f] = (faceint_t)(f + 2);
        m->face_colors_a[f] = (hsl16_t)(0x100 + f);
        m->face_colors_b[f] = (hsl16_t)(0x200 + f);
        m->face_colors_c[f] = (hsl16_t)(0x300 + f);
        types[f] = f;
    }
    /* Anything past 3 is packed as 2, the way every kernel treated it. */
    m->face_infos = ToriDraw_FaceInfosPackInts(types, fc);

    lender = ToriDraw_SharedFacesStoreBorrow(store, key, ToriDraw_ModelHandleOwned(m));
    /* A contoured placement: its own vertices, inside its one allocation. */
    clone = ToriDraw_SharedFacesStoreClone(store, key, true);
    CHECK(clone.kind == TORIDRAWMK_MODEL_LENT_FACES);
    c = ToriDraw_ModelLentFacesPrivate(clone);
    CHECK(clone.u.lent->record);
    CHECK((unsigned char*)c->vertices_x > (unsigned char*)clone.u.lent);

    CHECK(TORIDRAW_VERTEX_ARRAY_ALIGNED(c->vertices_x));
    CHECK(TORIDRAW_VERTEX_ARRAY_ALIGNED(c->vertices_y));
    CHECK(TORIDRAW_VERTEX_ARRAY_ALIGNED(c->vertices_z));
    CHECK(((uintptr_t)c->face_infos.words & (sizeof(uint32_t) - 1u)) == 0);
    CHECK(((uintptr_t)c->face_colors_a & (sizeof(hsl16_t) - 1u)) == 0);

    /* And still the template's bytes. */
    CHECK(c->vertices_x[4] == 256);
    CHECK(c->vertices_y[4] == -4);
    CHECK(c->vertices_z[4] == 12);
    CHECK(ToriDraw_FaceInfosTypeAt(c->face_infos, 2) == 2);
    CHECK(ToriDraw_FaceInfosTypeAt(c->face_infos, 1) == 1);
    CHECK(c->face_colors_a[2] == 0x102);
    CHECK(c->face_colors_c[2] == 0x302);

    ToriDraw_ModelHandleFree(clone);
    ToriDraw_ModelHandleFree(lender);
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 0);
    ToriDraw_SharedFacesStoreFree(store);
}

/*
 * A clone points at its template's face types and owns none, until the seam
 * hide writes one: then it gets its own words, and neither the template nor
 * a sibling clone sees the write.
 */
static void
test_clone_shares_face_infos_until_written(void)
{
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_Model* m = make_placement();
    struct ToriDraw_ModelHandle lender;
    struct ToriDraw_ModelHandle h1;
    struct ToriDraw_ModelHandle h2;
    struct ToriDraw_Model* c1;
    struct ToriDraw_Model* c2;
    int types[TEST_FACE_COUNT] = { 0 };
    int64_t const key = 4321;

    CHECK(store);
    m->face_colors_a = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_a));
    m->face_colors_b = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_b));
    m->face_colors_c = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_c));
    types[1] = 1;
    m->face_infos = ToriDraw_FaceInfosPackInts(types, TEST_FACE_COUNT);
    CHECK(m->face_infos.words);
    CHECK(!ToriDraw_FaceInfosAnyHidden(m->face_infos));

    lender = ToriDraw_SharedFacesStoreBorrow(store, key, ToriDraw_ModelHandleOwned(m));
    h1 = ToriDraw_SharedFacesStoreClone(store, key, false);
    h2 = ToriDraw_SharedFacesStoreClone(store, key, false);
    CHECK(h1.kind == TORIDRAWMK_MODEL_LENT_FACES);
    CHECK(h2.kind == TORIDRAWMK_MODEL_LENT_FACES);
    c1 = ToriDraw_ModelLentFacesPrivate(h1);
    c2 = ToriDraw_ModelLentFacesPrivate(h2);

    /* Never contoured: both draw the template's vertices. */
    CHECK(c1->vertices_x == c2->vertices_x);
    CHECK(TORIDRAW_VERTEX_ARRAY_ALIGNED(c1->vertices_x));
    CHECK(TORIDRAW_VERTEX_ARRAY_ALIGNED(c1->vertices_z));

    /* Shared: the same words, owned by neither. */
    CHECK(c1->face_infos.words == c2->face_infos.words);
    CHECK(!ToriDraw_FaceInfosOwned(c1->face_infos));
    CHECK(ToriDraw_FaceInfosOwnedBytes(c1->face_infos) == 0);
    CHECK(ToriDraw_FaceInfosTypeAt(c1->face_infos, 1) == 1);

    /* The seam hide on one clone. */
    ToriDraw_ModelFaceInfosMakeOwn(c1);
    ToriDraw_FaceInfosSet(&c1->face_infos, 0, 2);
    CHECK(ToriDraw_FaceInfosOwned(c1->face_infos));
    CHECK(c1->face_infos.words != c2->face_infos.words);
    CHECK(ToriDraw_FaceInfosTypeAt(c1->face_infos, 0) == 2);
    CHECK(ToriDraw_FaceInfosTypeAt(c1->face_infos, 1) == 1);
    CHECK(ToriDraw_FaceInfosHiddenWords(c1->face_infos) != NULL);
    CHECK(ToriDraw_FaceInfosTypeAt(c2->face_infos, 0) == 0);
    CHECK(ToriDraw_FaceInfosHiddenWords(c2->face_infos) == NULL);
    CHECK(ToriDraw_FaceInfosTypeAt(ToriDraw_ModelLentFacesPrivate(lender)->face_infos, 0) == 0);

    ToriDraw_ModelHandleFree(h1);
    ToriDraw_ModelHandleFree(h2);
    ToriDraw_ModelHandleFree(lender);
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 0);
    ToriDraw_SharedFacesStoreFree(store);
}

/*
 * Lit colours are shared by content: placements lit to the same bytes end up
 * on one block, a placement lit differently keeps its own, a lender's arrays
 * become a block too, and a block goes with its last holder.
 */
static void
test_lit_colours_interned_by_content(void)
{
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_LitColoursStore* colours = ToriDraw_LitColoursStoreNew();
    struct ToriDraw_Model* m = make_placement();
    struct ToriDraw_ModelHandle lender;
    struct ToriDraw_ModelHandle h1;
    struct ToriDraw_ModelHandle h2;
    struct ToriDraw_ModelHandle h3;
    int64_t const key = 99;

    CHECK(store);
    CHECK(colours);
    m->face_colors_a = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_a));
    m->face_colors_b = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_b));
    m->face_colors_c = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_c));
    lender = ToriDraw_SharedFacesStoreBorrow(store, key, ToriDraw_ModelHandleOwned(m));
    h1 = ToriDraw_SharedFacesStoreClone(store, key, false);
    h2 = ToriDraw_SharedFacesStoreClone(store, key, false);
    h3 = ToriDraw_SharedFacesStoreClone(store, key, false);

    /* Before lighting, every clone reads its template's block. */
    CHECK(h1.u.lent->base.face_colors_a == h2.u.lent->base.face_colors_a);
    CHECK(!ToriDraw_LitColoursIsInterned(h1));

    /* "Lighting", each into the scratch: h1 and h2 the same, h3 differently,
     * and the lender in place. */
    {
        hsl16_t scratch[3 * TEST_FACE_COUNT];
        struct ToriDraw_ModelHandle const lit[3] = { h1, h2, h3 };

        for( int i = 0; i < 3; i++ )
        {
            ToriDraw_LitColoursBeginWrite(lit[i], scratch, TEST_FACE_COUNT);
            CHECK(lit[i].u.lent->base.face_colors_a == scratch);
            for( int f = 0; f < TEST_FACE_COUNT; f++ )
                lit[i].u.lent->base.face_colors_a[f] = (hsl16_t)((i == 2 ? 200 : 100) + f);
            CHECK(ToriDraw_LitColoursIntern(colours, lit[i], 7));
            CHECK(lit[i].u.lent->base.face_colors_a != scratch);
        }
    }
    for( int f = 0; f < TEST_FACE_COUNT; f++ )
        ToriDraw_ModelLentFacesPrivate(lender)->face_colors_a[f] = (hsl16_t)(100 + f);
    CHECK(ToriDraw_LitColoursIntern(colours, lender, 7));
    CHECK(ToriDraw_LitColoursIsInterned(h1));
    CHECK(h1.u.lent->base.face_colors_a == h2.u.lent->base.face_colors_a);
    CHECK(h1.u.lent->base.face_colors_c == h2.u.lent->base.face_colors_c);
    CHECK(h1.u.lent->base.face_colors_a == lender.u.lent->base.face_colors_a);
    CHECK(h3.u.lent->base.face_colors_a != h1.u.lent->base.face_colors_a);
    CHECK(h3.u.lent->base.face_colors_a[1] == 201);
    CHECK(ToriDraw_LitColoursStoreCount(colours) == 2);

    ToriDraw_ModelHandleFree(h1);
    CHECK(h2.u.lent->base.face_colors_a[1] == 101);
    ToriDraw_ModelHandleFree(h2);
    ToriDraw_ModelHandleFree(lender);
    CHECK(ToriDraw_LitColoursStoreCount(colours) == 1);
    ToriDraw_ModelHandleFree(h3);
    CHECK(ToriDraw_LitColoursStoreCount(colours) == 0);
    CHECK(ToriDraw_SharedFacesStoreCount(store) == 0);
    ToriDraw_LitColoursStoreFree(colours);
    ToriDraw_SharedFacesStoreFree(store);
}

/*
 * A long session of runtime loc changes: placements of one loc made, lit and
 * removed thousands of times. Face sets and lit-colour blocks are records of
 * their own, counted by their holders: while placements live, identical
 * colours are one block and a set is one per key; when the last one goes,
 * both stores are empty again -- nothing a removed placement held stays.
 */
static void
test_lit_colours_churn(void)
{
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_LitColoursStore* colours = ToriDraw_LitColoursStoreNew();
    int bounded = 1;
    int emptied = 1;

    CHECK(store);
    CHECK(colours);
    for( int cycle = 0; cycle < 3000; cycle++ )
    {
        struct ToriDraw_Model* m = make_placement();
        struct ToriDraw_ModelHandle lender;
        struct ToriDraw_ModelHandle clones[4];
        hsl16_t scratch[3 * TEST_FACE_COUNT];
        int64_t const key = 1000 + cycle % 5;

        m->face_colors_a = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_a));
        m->face_colors_b = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_b));
        m->face_colors_c = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_c));
        lender = ToriDraw_SharedFacesStoreBorrow(store, key, ToriDraw_ModelHandleOwned(m));
        for( int i = 0; i < 4; i++ )
        {
            clones[i] = ToriDraw_SharedFacesStoreClone(store, key, (i & 1) != 0);
            CHECK(clones[i].kind == TORIDRAWMK_MODEL_LENT_FACES);
            ToriDraw_LitColoursBeginWrite(clones[i], scratch, TEST_FACE_COUNT);
            /* Two placements lit alike, two each their own way. */
            for( int f = 0; f < TEST_FACE_COUNT; f++ )
                clones[i].u.lent->base.face_colors_a[f] = (hsl16_t)((i < 2 ? 100 : 200 + i) + f + cycle % 3);
            CHECK(ToriDraw_LitColoursIntern(colours, clones[i], 7));
        }
        if( ToriDraw_LitColoursStoreCount(colours) != 3 || ToriDraw_SharedFacesStoreCount(store) != 1 )
            bounded = 0;
        /* Removed in another order than they were made. */
        ToriDraw_ModelHandleFree(clones[2]);
        ToriDraw_ModelHandleFree(lender);
        ToriDraw_ModelHandleFree(clones[0]);
        ToriDraw_ModelHandleFree(clones[3]);
        ToriDraw_ModelHandleFree(clones[1]);
        if( ToriDraw_LitColoursStoreCount(colours) != 0 || ToriDraw_SharedFacesStoreCount(store) != 0 )
            emptied = 0;
    }
    CHECK(bounded);
    CHECK(emptied);
    ToriDraw_LitColoursStoreFree(colours);
    ToriDraw_SharedFacesStoreFree(store);
}

/* Packing clamps, and the word mask names exactly the hidden faces. */
static void
test_face_infos_pack_and_hidden_mask(void)
{
    uint8_t bytes[20] = { 0 };
    struct ToriDraw_FaceInfos fi;
    uint32_t mask;

    CHECK(ToriDraw_FaceInfosPack(bytes, 20).words == NULL);
    bytes[0] = 1;
    bytes[3] = 2;
    bytes[5] = 3;
    bytes[15] = 200; /* outside 0..3: dropped like a 2 */
    bytes[17] = 2;
    fi = ToriDraw_FaceInfosPack(bytes, 20);
    CHECK(fi.words);
    CHECK(fi.count == 20);
    CHECK(fi.flags & TORIDRAW_FACEINFOS_ANY_FLAT);
    CHECK(fi.flags & TORIDRAW_FACEINFOS_ANY_HIDDEN);
    CHECK(fi.flags & TORIDRAW_FACEINFOS_ANY_TYPE3);
    CHECK(ToriDraw_FaceInfosType(fi, 0) == 1);
    CHECK(ToriDraw_FaceInfosType(fi, 5) == 3);
    CHECK(ToriDraw_FaceInfosType(fi, 15) == 2);
    CHECK(ToriDraw_FaceInfosType(fi, 19) == 0);
    mask = TORIDRAW_FACEINFOS_HIDDEN_MASK(ToriDraw_FaceInfosWord(fi, 0));
    CHECK(mask == ((1u << (3 * 2 + 1)) | (1u << (15 * 2 + 1))));
    mask = TORIDRAW_FACEINFOS_HIDDEN_MASK(ToriDraw_FaceInfosWord(fi, 1));
    CHECK(mask == (1u << (1 * 2 + 1)));
    CHECK(ToriDraw_FaceInfosWordsHidden(fi.words, 17));
    CHECK(!ToriDraw_FaceInfosWordsHidden(fi.words, 5));
    ToriDraw_FaceInfosFree(&fi);
    CHECK(fi.words == NULL);
}

static int g_allocs;
static struct ToriDraw_Allocator g_plain;

static void*
counted_malloc(
    size_t size,
    void* user)
{
    g_allocs++;
    return g_plain.malloc_fn(size, user);
}

static void*
counted_calloc(
    size_t count,
    size_t size,
    void* user)
{
    g_allocs++;
    return g_plain.calloc_fn(count, size, user);
}

/* A set read off the wire: its placements are the ones of the set it was written from,
 * its arrays are one block, and a set the store has already is only stepped over. */
static void
test_set_off_the_wire(void)
{
    struct ToriDraw_SharedFacesStore* store = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_SharedFacesStore* other = ToriDraw_SharedFacesStoreNew();
    struct ToriDraw_Model* m = make_placement();
    struct ToriDraw_Allocator counted;
    struct ToriDraw_WireOut out = { 0 };
    struct ToriDraw_WireIn in;
    struct ToriDraw_ModelHandle lender;
    struct ToriDraw_ModelHandle here;
    struct ToriDraw_ModelHandle there;
    struct ToriDraw_Model* a;
    struct ToriDraw_Model* b;
    int types[TEST_FACE_COUNT] = { 0, 1 };
    int64_t const key = 77;
    size_t one;

    m->face_colors_a = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_a));
    m->face_colors_b = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_b));
    m->face_colors_c = calloc(TEST_FACE_COUNT, sizeof(*m->face_colors_c));
    m->face_colors_b[1] = 9;
    m->face_infos = ToriDraw_FaceInfosPackInts(types, TEST_FACE_COUNT);
    lender = ToriDraw_SharedFacesStoreBorrow(store, key, ToriDraw_ModelHandleOwned(m));
    here = ToriDraw_SharedFacesStoreClone(store, key, false);

    ToriDraw_WireOutGrow(&out, 64);
    ToriDraw_WireSharedFacesPut(&out, here.u.lent);
    one = out.at;
    ToriDraw_WireSharedFacesPut(&out, here.u.lent);

    g_plain = g_toridraw_allocator;
    counted = g_plain;
    counted.malloc_fn = counted_malloc;
    counted.calloc_fn = counted_calloc;
    ToriDraw_SetAllocator(&counted);
    ToriDraw_WireIn(&in, out.base, out.at);
    ToriDraw_WireSharedFacesGet(&in, other, key);
    CHECK(in.at == one);
    CHECK(g_allocs == 2);
    there = ToriDraw_SharedFacesStoreClone(other, key, false);
    ToriDraw_WireSharedFacesGet(&in, other, key);
    CHECK(in.at == out.at);
    CHECK(ToriDraw_SharedFacesStoreCount(other) == 1);
    ToriDraw_SetAllocator(&g_plain);

    CHECK(there.kind == TORIDRAWMK_MODEL_LENT_FACES);
    a = ToriDraw_ModelLentFacesPrivate(here);
    b = ToriDraw_ModelLentFacesPrivate(there);
    CHECK(b->vertex_count == a->vertex_count && b->face_count == a->face_count);
    CHECK(
        TORIDRAW_VERTEX_ARRAY_ALIGNED(b->vertices_x) &&
        TORIDRAW_VERTEX_ARRAY_ALIGNED(b->vertices_z));
    CHECK(memcmp(a->vertices_x, b->vertices_x, 4 * sizeof(*a->vertices_x)) == 0);
    CHECK(
        memcmp(
            a->face_indices_c, b->face_indices_c, TEST_FACE_COUNT * sizeof(*a->face_indices_c)) ==
        0);
    CHECK(memcmp(a->face_colors, b->face_colors, TEST_FACE_COUNT * sizeof(*a->face_colors)) == 0);
    CHECK(
        memcmp(a->face_colors_b, b->face_colors_b, TEST_FACE_COUNT * sizeof(*a->face_colors_b)) ==
        0);
    CHECK(!b->face_textures);
    CHECK(ToriDraw_FaceInfosTypeAt(b->face_infos, 1) == 1);
    CHECK(!ToriDraw_FaceInfosOwned(b->face_infos));

    ToriDraw_ModelHandleFree(there);
    CHECK(ToriDraw_SharedFacesStoreCount(other) == 0);
    ToriDraw_ModelHandleFree(here);
    ToriDraw_ModelHandleFree(lender);
    ToriDraw_WireOutFree(&out);
    ToriDraw_SharedFacesStoreFree(other);
    ToriDraw_SharedFacesStoreFree(store);
}

int
main(void)
{
    test_seam_hide_does_not_reach_the_sibling();
    test_single_lender_owns_its_face_infos();
    test_acquire_hands_back_a_shared_handle();
    test_clone_vertex_arrays_are_aligned();
    test_clone_shares_face_infos_until_written();
    test_set_off_the_wire();
    test_lit_colours_interned_by_content();
    test_lit_colours_churn();
    test_face_infos_pack_and_hidden_mask();

    if( g_fail )
    {
        fprintf(stderr, "shared_model_test: FAILED\n");
        return 1;
    }
    printf("shared_model_test: PASS\n");
    return 0;
}
