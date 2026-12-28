#include "toridraw_shared_model.h"
#include "toridraw_alloc.h"

#include "toridraw_model.h"
#include "toridraw_wire.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/*
 * Chained buckets, fixed width. A scene settles at a few hundred distinct loc
 * prototypes against tens of thousands of placements, so the table is under
 * load 1 and the chains are a link long; a wider or growable table would buy
 * nothing measurable and this one costs 4 KB. Chains lengthen rather than
 * break if a future scene carries more, which is a quality question and not a
 * correctness one.
 */
#define TORIDRAW_SHARED_MODEL_BUCKETS 1024

struct ToriDraw_SharedModelStore
{
    struct ToriDraw_SharedModel* buckets[TORIDRAW_SHARED_MODEL_BUCKETS];
    int count;
};

static size_t
shared_model_bucket(int64_t key)
{
    /* Splitmix64's finaliser. The keys are packed bitfields (loc id, shape,
     * rotation), so the low bits alone would pile every rotation of one loc
     * into four adjacent buckets. */
    uint64_t x = (uint64_t)key;

    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return (size_t)(x % TORIDRAW_SHARED_MODEL_BUCKETS);
}

struct ToriDraw_SharedModelStore*
ToriDraw_SharedModelStoreNew(void)
{
    struct ToriDraw_SharedModelStore* store = TORIDRAW_CALLOC(1, sizeof(*store));

    assert(store);
    return store;
}

void
ToriDraw_SharedModelStoreFree(struct ToriDraw_SharedModelStore* store)
{
    if( !store )
        return;
    /* Entries are removed by their last holder, so an occupied store here means
     * a placement outlived the scene that placed it. */
    assert(store->count == 0);
    TORIDRAW_FREE(store);
}

int
ToriDraw_SharedModelStoreCount(const struct ToriDraw_SharedModelStore* store)
{
    assert(store);
    return store->count;
}

struct ToriDraw_ModelHandle
ToriDraw_SharedModelStoreAcquire(
    struct ToriDraw_SharedModelStore* store,
    int64_t key)
{
    struct ToriDraw_ModelHandle hnd = { 0 };
    struct ToriDraw_SharedModel* entry;

    assert(store);

    for( entry = store->buckets[shared_model_bucket(key)]; entry; entry = entry->next )
    {
        if( entry->key != key )
            continue;
        entry->holders++;
        return ToriDraw_ModelHandleShared(entry);
    }
    /* TORIDRAWMK_NONE: no such key. */
    return hnd;
}

bool
ToriDraw_SharedModelStoreHas(
    const struct ToriDraw_SharedModelStore* store,
    int64_t key)
{
    struct ToriDraw_SharedModel const* entry;

    assert(store);
    for( entry = store->buckets[shared_model_bucket(key)]; entry; entry = entry->next )
        if( entry->key == key )
            return true;
    return false;
}

struct ToriDraw_ModelHandle
ToriDraw_SharedModelStorePublish(
    struct ToriDraw_SharedModelStore* store,
    int64_t key,
    struct ToriDraw_ModelHandle owned)
{
    /* Only a handle that owns its geometry can hand it over, and the accessor
     * is what says so -- there is no way to reach this with a shared one. */
    struct ToriDraw_Model* model = ToriDraw_ModelWrite(owned);
    struct ToriDraw_SharedModel* entry;
    size_t bucket;

    assert(store);
    assert(model);

    bucket = shared_model_bucket(key);
    for( entry = store->buckets[bucket]; entry; entry = entry->next )
        assert(entry->key != key && "key already published");

    /* The shared model IS the entry: `base` by value at offset zero, so the
     * arrays move across with the shell and the caller's ToriDraw_Model is
     * spent. Taking ownership is the whole transaction -- there is no moment
     * afterwards at which a plain ToriDraw_Model* to this geometry exists. */
    entry = TORIDRAW_CALLOC(1, sizeof(*entry));
    assert(entry);
    entry->base = *model;
    TORIDRAW_FREE(model);
    /* Finished and read-only from here: its arrays become one block. */
    ToriDraw_ModelPackArrays(&entry->base);
    entry->store = store;
    entry->key = key;
    entry->holders = 1;
    entry->next = store->buckets[bucket];
    store->buckets[bucket] = entry;
    store->count++;

    return ToriDraw_ModelHandleShared(entry);
}

void
ToriDraw_SharedModelRelease(struct ToriDraw_SharedModel* shared)
{
    struct ToriDraw_SharedModelStore* store;
    struct ToriDraw_SharedModel** link;

    assert(shared);
    assert(shared->holders > 0);

    if( --shared->holders > 0 )
        return;

    store = shared->store;
    link = &store->buckets[shared_model_bucket(shared->key)];
    while( *link && *link != shared )
        link = &(*link)->next;
    assert(*link == shared);
    *link = shared->next;
    store->count--;

    /* The base is embedded, so its arrays go here and the shell goes with it.
     * ToriDraw_ModelFree is not the right call: it would free a shell this
     * struct does not have. */
    ToriDraw_ModelFree_arrays(&shared->base);
    TORIDRAW_FREE(shared->projector_faces);
    TORIDRAW_FREE(shared);
}

/*
 * The lendable face buffers and the store that indexes them.
 *
 * Deliberately a separate store from the whole-model one rather than a second
 * key space inside it: two things with different types and different lifetimes
 * were being told apart by a tag bit in the key that both callers had to
 * remember to set. Two stores cannot collide.
 */
struct ToriDraw_SharedFaces
{
    faceint_t* face_indices_a;
    faceint_t* face_indices_b;
    faceint_t* face_indices_c;
    hsl16_t* face_colors;
    faceint_t* face_textures;
    alphaint_t* face_alphas;
    uint8_t* face_priorities;
    int8_t* face_z_offsets;
    faceint_t* textured_p_coordinate;
    faceint_t* textured_m_coordinate;
    faceint_t* textured_n_coordinate;
    uint8_t* texture_render_types;
    faceint_t* face_texture_coords;

    /* What the arrays above are dimensioned by. A lender whose counts differ
     * is not a placement of the same loc, whatever its key says. */
    int face_count;
    int textured_face_count;

    /*
     * The first lender's PRIVATE half, kept so later placements can be cloned
     * instead of rebuilt.
     *
     * The loan above saves memory and nothing else: every placement still ran
     * the whole build -- convert each source model, merge, recolour, retexture,
     * mirror, resize -- and then freed the thirteen arrays it had just produced
     * in favour of these. The build was redundant by construction, because the
     * key IS the config and the rotation, so everything the build decides is
     * the same at every placement of it.
     *
     * What differs per placement is the half the loan does not cover: the
     * vertices (contouring deforms them), the per-corner colours (lighting
     * writes them) and face_infos (the neighbour merge writes it). Snapshotting
     * those three here, from the model as BUILT -- before contouring, before
     * lighting, which is the state every later placement starts from -- lets
     * ToriDraw_SharedFacesStoreClone produce a byte-identical placement with
     * seven array copies and no build at all.
     *
     * `template_model` carries the scalars (counts, priority, bounds); its
     * pointers are not owned and are never read -- its `cold` is always NULL.
     * The lender's placement record, when it has one, is `template_cold`: a
     * copy of its cold block holding nothing else, since `has_template` is
     * false for a first lender carrying anything this snapshot does not cover
     * -- bones, an animaya skin, a captured bind pose, normals -- so those locs
     * keep rebuilding per placement rather than being cloned wrongly.
     */
    struct ToriDraw_Model template_model;
    struct ToriDraw_ModelCold* template_cold;
    vertexint_t* template_vertices_x;
    vertexint_t* template_vertices_y;
    vertexint_t* template_vertices_z;
    hsl16_t* template_face_colors_a;
    hsl16_t* template_face_colors_b;
    hsl16_t* template_face_colors_c;
    /* Owned by the set. Clones point at these words
     * (TORIDRAW_FACEINFOS_SHARED) until a seam hide makes their own. */
    struct ToriDraw_FaceInfos template_face_infos;
    bool has_template;

    /*
     * One block for the thirteen face arrays above, and one for the template
     * arrays (its face_infos words included, flagged SHARED so only the block
     * frees them), when the set was cut from a lender on this side
     * (shared_faces_pack_*). A set read off the wire has all of them in
     * face_block. NULL: there are none.
     */
    void* face_block;
    void* template_block;
    /*
     * The template's lit colours as a block every clone holds a reference to
     * until its own lighting interns a result (ToriDraw_LitColoursIntern):
     * a clone allocates no colours of its own unless they come out unique.
     * The set holds one reference. Made with the template, or by the first
     * Clone of a set read off the wire.
     */
    struct ToriDraw_LitColours* template_colours;

    /* Bookkeeping. The store this set belongs to, so a release can unlink
     * itself without every call site passing a store it has no other reason to
     * know about; and the lenders, which the store is not one of. */
    struct ToriDraw_SharedFacesStore* store;
    struct ToriDraw_SharedFaces* next;
    int64_t key;
    int lenders;
};

/* The member list above is spelled out because each one needs its own type, so
 * this is what stops it drifting from TORIDRAW_SHARED_FACE_FIELDS: add a field
 * to the macro and forget the member and this fails to compile, rather than
 * leaving one array still aliasing a freed set. */
enum
{
    TORIDRAW_SHARED_FACE_FIELD_COUNT = 0
#define TORIDRAW_SHARED_FACES_COUNT_ONE(field) +1
    TORIDRAW_SHARED_FACE_FIELDS(TORIDRAW_SHARED_FACES_COUNT_ONE)
#undef TORIDRAW_SHARED_FACES_COUNT_ONE
};
typedef char toridraw_shared_faces_has_a_member_per_field
    [TORIDRAW_SHARED_FACE_FIELD_COUNT == 13 ? 1 : -1];

struct ToriDraw_SharedFacesStore
{
    struct ToriDraw_SharedFaces* buckets[TORIDRAW_SHARED_MODEL_BUCKETS];
    int count;
};

struct ToriDraw_SharedFacesStore*
ToriDraw_SharedFacesStoreNew(void)
{
    struct ToriDraw_SharedFacesStore* store = TORIDRAW_CALLOC(1, sizeof(*store));

    assert(store);
    return store;
}

void
ToriDraw_SharedFacesStoreFree(struct ToriDraw_SharedFacesStore* store)
{
    if( !store )
        return;
    /* Sets are removed by their last lender, so an occupied store here means a
     * placement outlived the scene that placed it. */
    assert(store->count == 0);
    TORIDRAW_FREE(store);
}

int
ToriDraw_SharedFacesStoreCount(const struct ToriDraw_SharedFacesStore* store)
{
    assert(store);
    return store->count;
}

static struct ToriDraw_SharedFaces*
shared_faces_find(struct ToriDraw_SharedFacesStore* store, int64_t key)
{
    struct ToriDraw_SharedFaces* faces;

    for( faces = store->buckets[shared_model_bucket(key)]; faces; faces = faces->next )
    {
        if( faces->key == key )
            return faces;
    }
    return NULL;
}

bool
ToriDraw_SharedFacesStoreHasTemplate(
    struct ToriDraw_SharedFacesStore* store,
    int64_t key)
{
    struct ToriDraw_SharedFaces const* faces;

    assert(store);
    faces = shared_faces_find(store, key);
    return faces && faces->has_template;
}

/* ---- lit colours ---------------------------------------------------------- */

/*
 * A placement's three per-corner colour arrays in one block, shared by every
 * placement whose lighting produced the same bytes.
 *
 * Two placements of one loc at one rotation, lit with the same ambient and
 * contrast from normals no neighbour merged into, light to identical colours;
 * so do most walls whose neighbours merge the same way. Lighting writes the
 * block while it is the placement's alone (refs == 1, not in the store);
 * ToriDraw_LitColoursIntern then hashes it and either adopts an identical
 * block already in the store or enters this one. Nothing writes colours after
 * a placement's lighting, so an interned block is read-only for good.
 */
struct ToriDraw_LitColours
{
    /* NULL until interned. */
    struct ToriDraw_LitColoursStore* store;
    struct ToriDraw_LitColours* next;
    /* The world the block's memory belongs to (World_ArenaKey's namespace):
     * a block is only shared within it. */
    int64_t salt;
    uint64_t hash;
    int face_count;
    int refs;
    /* a[face_count], b[face_count], c[face_count] */
    hsl16_t colours[];
};

#define TORIDRAW_LIT_COLOURS_BUCKETS 1024

struct ToriDraw_LitColoursStore
{
    struct ToriDraw_LitColours* buckets[TORIDRAW_LIT_COLOURS_BUCKETS];
    int count;
};

static hsl16_t*
lit_colours_a(struct ToriDraw_LitColours* lc)
{
    return lc->colours;
}

static hsl16_t*
lit_colours_b(struct ToriDraw_LitColours* lc)
{
    return lc->colours + lc->face_count;
}

static hsl16_t*
lit_colours_c(struct ToriDraw_LitColours* lc)
{
    return lc->colours + 2 * lc->face_count;
}

/* A placement's own block (refs 1, not in a store), copied from a, b, c. */
static struct ToriDraw_LitColours*
lit_colours_new(
    int face_count,
    void const* a,
    void const* b,
    void const* c)
{
    size_t const n = (size_t)face_count;
    struct ToriDraw_LitColours* lc =
        TORIDRAW_MALLOC(sizeof(*lc) + 3u * n * sizeof(hsl16_t));

    assert(lc);
    assert(face_count > 0);
    assert(a);
    assert(b);
    assert(c);
    lc->store = NULL;
    lc->next = NULL;
    lc->salt = 0;
    lc->hash = 0;
    lc->face_count = face_count;
    lc->refs = 1;
    memcpy(lit_colours_a(lc), a, n * sizeof(hsl16_t));
    memcpy(lit_colours_b(lc), b, n * sizeof(hsl16_t));
    memcpy(lit_colours_c(lc), c, n * sizeof(hsl16_t));
    return lc;
}

/* The face count and the three arrays, eight bytes at a time: every lit
 * placement of a build is hashed once, a few hundred bytes each. A bucket and
 * a first test only -- lit_colours_same decides. */
static uint64_t
lit_colours_hash_part(
    uint64_t h,
    hsl16_t const* a,
    int face_count)
{
    unsigned char const* p = (unsigned char const*)a;
    size_t const n = (size_t)face_count * sizeof(hsl16_t);
    size_t i;
    uint64_t w;

    for( i = 0; i + sizeof(w) <= n; i += sizeof(w) )
    {
        memcpy(&w, p + i, sizeof(w));
        h = (h ^ w) * 0x9e3779b97f4a7c15ull;
        h ^= h >> 32;
    }
    if( i < n )
    {
        w = 0;
        memcpy(&w, p + i, n - i);
        h = (h ^ w) * 0x9e3779b97f4a7c15ull;
        h ^= h >> 32;
    }
    return h;
}

static uint64_t
lit_colours_hash(
    hsl16_t const* a,
    hsl16_t const* b,
    hsl16_t const* c,
    int face_count)
{
    uint64_t h = 0xcbf29ce484222325ull ^ (uint64_t)(uint32_t)face_count;

    h = lit_colours_hash_part(h, a, face_count);
    h = lit_colours_hash_part(h, b, face_count);
    h = lit_colours_hash_part(h, c, face_count);
    /* 0 names none (ToriDraw_ModelLentColoursName). */
    return h ? h : 1u;
}

static bool
lit_colours_same(
    struct ToriDraw_LitColours* lc,
    void const* a,
    void const* b,
    void const* c,
    int face_count)
{
    size_t const n = (size_t)face_count * sizeof(hsl16_t);

    return lc->face_count == face_count && memcmp(lit_colours_a(lc), a, n) == 0 &&
           memcmp(lit_colours_b(lc), b, n) == 0 && memcmp(lit_colours_c(lc), c, n) == 0;
}

void
ToriDraw_LitColoursBeginWrite(
    struct ToriDraw_ModelHandle hnd,
    hsl16_t* scratch,
    int scratch_faces)
{
    struct ToriDraw_ModelLentFaces* lent;
    int fc;

    if( hnd.kind != TORIDRAWMK_MODEL_LENT_FACES )
        return;
    lent = hnd.u.lent;
    assert(lent);
    /* A lender's colours are its own arrays: lighting writes them in place. */
    if( !lent->colours )
        return;
    assert(!lent->colours_in_scratch);
    assert(!lent->colours->store && "an interned block is lit once and never written");
    fc = lent->base.face_count;
    assert(scratch);
    assert(scratch_faces >= fc);
    /* Seeded with the current colours: a pass may leave a corner it does
     * not light (a flat face's b) as it was, exactly as it did in place. */
    memcpy(scratch, lit_colours_a(lent->colours), (size_t)fc * sizeof(hsl16_t));
    memcpy(scratch + fc, lit_colours_b(lent->colours), (size_t)fc * sizeof(hsl16_t));
    memcpy(scratch + 2 * fc, lit_colours_c(lent->colours), (size_t)fc * sizeof(hsl16_t));
    lent->base.face_colors_a = scratch;
    lent->base.face_colors_b = scratch + fc;
    lent->base.face_colors_c = scratch + 2 * fc;
    lent->colours_in_scratch = true;
}

struct ToriDraw_LitColoursStore*
ToriDraw_LitColoursStoreNew(void)
{
    struct ToriDraw_LitColoursStore* store = TORIDRAW_CALLOC(1, sizeof(*store));

    assert(store);
    return store;
}

void
ToriDraw_LitColoursStoreFree(struct ToriDraw_LitColoursStore* store)
{
    if( !store )
        return;
    /* Blocks leave with their last placement. */
    assert(store->count == 0);
    TORIDRAW_FREE(store);
}

int
ToriDraw_LitColoursStoreCount(const struct ToriDraw_LitColoursStore* store)
{
    assert(store);
    return store->count;
}

void
ToriDraw_LitColoursRelease(struct ToriDraw_LitColours* lc)
{
    assert(lc);
    assert(lc->refs > 0);
    if( --lc->refs > 0 )
        return;
    if( lc->store )
    {
        struct ToriDraw_LitColours** link =
            &lc->store->buckets[lc->hash % TORIDRAW_LIT_COLOURS_BUCKETS];

        while( *link && *link != lc )
            link = &(*link)->next;
        assert(*link == lc);
        *link = lc->next;
        lc->store->count--;
    }
    TORIDRAW_FREE(lc);
}

bool
ToriDraw_LitColoursIsInterned(struct ToriDraw_ModelHandle hnd)
{
    if( hnd.kind != TORIDRAWMK_MODEL_LENT_FACES )
        return false;
    assert(hnd.u.lent);
    return hnd.u.lent->colours && hnd.u.lent->colours->store;
}

static void
lit_colours_enter(
    struct ToriDraw_LitColoursStore* store,
    struct ToriDraw_LitColours* lc,
    uint64_t hash,
    int64_t salt)
{
    size_t const bucket = hash % TORIDRAW_LIT_COLOURS_BUCKETS;

    lc->salt = salt;
    lc->hash = hash;
    lc->store = store;
    lc->next = store->buckets[bucket];
    store->buckets[bucket] = lc;
    store->count++;
}

bool
ToriDraw_LitColoursIntern(
    struct ToriDraw_LitColoursStore* store,
    struct ToriDraw_ModelHandle hnd,
    int64_t salt)
{
    struct ToriDraw_ModelLentFaces* lent;
    struct ToriDraw_LitColours* hit;
    struct ToriDraw_LitColours* previous;
    hsl16_t const* a;
    hsl16_t const* b;
    hsl16_t const* c;
    uint64_t hash;
    size_t bucket;
    int fc;

    assert(store);
    assert(hnd.kind == TORIDRAWMK_MODEL_LENT_FACES);
    lent = hnd.u.lent;
    assert(lent);
    fc = lent->base.face_count;

    previous = lent->colours;
    if( previous && !lent->colours_in_scratch )
    {
        /* Interned already, or never lit (still the template's). */
        return previous->store != NULL;
    }
    if( !previous )
    {
        /* A lender's own arrays, unless they are slices of a carved block
         * (which frees as one). */
        if( lent->base.arrays_block || fc <= 0 || !lent->base.face_colors_a ||
            !lent->base.face_colors_b || !lent->base.face_colors_c )
            return false;
    }
    a = lent->base.face_colors_a;
    b = lent->base.face_colors_b;
    c = lent->base.face_colors_c;
    assert(a);
    assert(b);
    assert(c);

    hash = lit_colours_hash(a, b, c, fc);
    bucket = hash % TORIDRAW_LIT_COLOURS_BUCKETS;
    for( hit = store->buckets[bucket]; hit; hit = hit->next )
    {
        if( hit->hash == hash && hit->salt == salt && lit_colours_same(hit, a, b, c, fc) )
            break;
    }
    if( hit )
        hit->refs++;
    else
    {
        /* Unique: the one allocation, from the calling scope. */
        hit = lit_colours_new(fc, a, b, c);
        lit_colours_enter(store, hit, hash, salt);
    }

    if( previous )
        ToriDraw_LitColoursRelease(previous);
    else
    {
        TORIDRAW_FREE(lent->base.face_colors_a);
        TORIDRAW_FREE(lent->base.face_colors_b);
        TORIDRAW_FREE(lent->base.face_colors_c);
    }
    lent->colours = hit;
    lent->colours_in_scratch = false;
    lent->base.face_colors_a = lit_colours_a(hit);
    lent->base.face_colors_b = lit_colours_b(hit);
    lent->base.face_colors_c = lit_colours_c(hit);
    return true;
}

/* A slice of a packed block: its bytes rounded up to the vertex alignment, so
 * every slice after it starts on that boundary too. */
static size_t
shared_faces_slice(size_t bytes)
{
    return (bytes + (TORIDRAW_VERTEX_ARRAY_ALIGN - 1u)) &
           ~(size_t)(TORIDRAW_VERTEX_ARRAY_ALIGN - 1u);
}

/* The bytes of one shared face field, by its name (defined below). */
static int
shared_faces_field_count(
    int face_count,
    int textured_face_count,
    char const* name);

#define SHARED_FACES_FIELD_BYTES(f, field)                                                         \
    ((size_t)shared_faces_field_count((f)->face_count, (f)->textured_face_count, #field) *          \
     sizeof(*(f)->field))

/*
 * Move the set's thirteen face arrays (just taken from its first lender) into
 * one block the set owns, and point the lender's aliases at the new home.
 */
static void
shared_faces_pack_faces(
    struct ToriDraw_SharedFaces* faces,
    struct ToriDraw_Model* lender)
{
    size_t total = 0;
    unsigned char* block;
    unsigned char* at;

#define SHARED_FACES_PACK_SIZE(field)                                                              \
    if( faces->field && SHARED_FACES_FIELD_BYTES(faces, field) > 0 )                               \
        total += shared_faces_slice(SHARED_FACES_FIELD_BYTES(faces, field));
    TORIDRAW_SHARED_FACE_FIELDS(SHARED_FACES_PACK_SIZE)
#undef SHARED_FACES_PACK_SIZE
    if( total == 0 )
        return;
    block = TORIDRAW_MALLOC(total);
    assert(block);
    at = block;
#define SHARED_FACES_PACK_MOVE(field)                                                              \
    if( faces->field && SHARED_FACES_FIELD_BYTES(faces, field) > 0 )                               \
    {                                                                                              \
        memcpy(at, faces->field, SHARED_FACES_FIELD_BYTES(faces, field));                          \
        TORIDRAW_FREE(faces->field);                                                               \
        faces->field = (void*)at;                                                                  \
        at += shared_faces_slice(SHARED_FACES_FIELD_BYTES(faces, field));                          \
    }                                                                                              \
    else if( faces->field )                                                                        \
    {                                                                                              \
        TORIDRAW_FREE(faces->field);                                                               \
        faces->field = NULL;                                                                       \
    }                                                                                              \
    lender->field = faces->field;
    TORIDRAW_SHARED_FACE_FIELDS(SHARED_FACES_PACK_MOVE)
#undef SHARED_FACES_PACK_MOVE
    assert(at == block + total);
    faces->face_block = block;
}

/*
 * The template's private half -- vertices, per-corner colours, face types --
 * copied from the first lender into ONE block the set owns. The words are
 * flagged SHARED: the block frees them, and every clone points at them.
 */
static void
shared_faces_pack_template(
    struct ToriDraw_SharedFaces* faces,
    struct ToriDraw_Model const* lender)
{
    int const vc = lender->vertex_count;
    int const fc = lender->face_count;
    size_t const vb = (size_t)vc * sizeof(vertexint_t);
    size_t const cb = (size_t)fc * sizeof(hsl16_t);
    size_t const wb = lender->face_infos.words
                          ? (size_t)ToriDraw_FaceInfosWordCount((uint32_t)fc) * sizeof(uint32_t)
                          : 0;
    size_t total = 0;
    unsigned char* block;
    unsigned char* at;

    assert(vc > 0);
    assert(fc > 0);
    if( lender->vertices_x )
        total += shared_faces_slice(vb);
    if( lender->vertices_y )
        total += shared_faces_slice(vb);
    if( lender->vertices_z )
        total += shared_faces_slice(vb);
    total += shared_faces_slice(wb);
    block = TORIDRAW_MALLOC(total > 0 ? total : 8u);
    assert(block);
    assert(TORIDRAW_VERTEX_ARRAY_ALIGNED(block));
    at = block;
#define SHARED_FACES_TEMPLATE_CARVE(dst, src, bytes)                                               \
    if( (src) )                                                                                    \
    {                                                                                              \
        memcpy(at, (src), (bytes));                                                                \
        (dst) = (void*)at;                                                                         \
        at += shared_faces_slice(bytes);                                                           \
    }
    SHARED_FACES_TEMPLATE_CARVE(faces->template_vertices_x, lender->vertices_x, vb)
    SHARED_FACES_TEMPLATE_CARVE(faces->template_vertices_y, lender->vertices_y, vb)
    SHARED_FACES_TEMPLATE_CARVE(faces->template_vertices_z, lender->vertices_z, vb)
#undef SHARED_FACES_TEMPLATE_CARVE
    /* The colours are a block every clone references until it is lit. */
    (void)cb;
    if( lender->face_colors_a && lender->face_colors_b && lender->face_colors_c )
    {
        faces->template_colours =
            lit_colours_new(fc, lender->face_colors_a, lender->face_colors_b, lender->face_colors_c);
        faces->template_face_colors_a = lit_colours_a(faces->template_colours);
        faces->template_face_colors_b = lit_colours_b(faces->template_colours);
        faces->template_face_colors_c = lit_colours_c(faces->template_colours);
    }
    faces->template_face_infos = ToriDraw_FaceInfosZero(fc);
    if( wb > 0 )
    {
        memcpy(at, lender->face_infos.words, wb);
        faces->template_face_infos.words = (uint32_t const*)(void const*)at;
        faces->template_face_infos.flags =
            (lender->face_infos.flags & TORIDRAW_FACEINFOS_ANY_MASK) | TORIDRAW_FACEINFOS_SHARED;
        at += shared_faces_slice(wb);
    }
    assert(at <= block + (total > 0 ? total : 8u));
    faces->template_block = block;
}

struct ToriDraw_ModelHandle
ToriDraw_SharedFacesStoreBorrow(
    struct ToriDraw_SharedFacesStore* store,
    int64_t key,
    struct ToriDraw_ModelHandle owned)
{
    struct ToriDraw_Model* model = ToriDraw_ModelWrite(owned);
    struct ToriDraw_ModelLentFaces* lent;
    struct ToriDraw_SharedFaces* faces;
    size_t bucket;

    assert(store);
    assert(model);

    /* The placement changes type here: what the caller built owns everything,
     * and what comes back owns its vertices and borrows its faces. `base` is at
     * offset zero and copied by value, so the arrays move with the shell and
     * the caller's ToriDraw_Model is spent -- there is no moment afterwards at
     * which a plain, writable pointer to this geometry exists. */
    lent = TORIDRAW_CALLOC(1, sizeof(*lent));
    assert(lent);
    lent->base = *model;
    TORIDRAW_FREE(model);

    faces = shared_faces_find(store, key);
    if( faces )
    {
        /*
         * The set was cut from a model built from the same loc config at the
         * same rotation, so it describes the faces this build just produced.
         * A disagreement here means the key does not identify the topology,
         * and every placement past this one would draw the wrong faces.
         */
        assert(faces->face_count == lent->base.face_count);
        assert(faces->textured_face_count == lent->base.textured_face_count);

#define TORIDRAW_SHARED_FACES_ADOPT(field)                                                             TORIDRAW_FREE(lent->base.field);                                                                            lent->base.field = faces->field;
        TORIDRAW_SHARED_FACE_FIELDS(TORIDRAW_SHARED_FACES_ADOPT)
#undef TORIDRAW_SHARED_FACES_ADOPT

        faces->lenders++;
        lent->faces = faces;
        return ToriDraw_ModelHandleLentFaces(lent);
    }

    /* First placement of this topology: its arrays move into the set, and it
     * keeps aliases to them like every later lender. */
    faces = TORIDRAW_CALLOC(1, sizeof(*faces));
    assert(faces);
    faces->face_count = lent->base.face_count;
    faces->textured_face_count = lent->base.textured_face_count;
#define TORIDRAW_SHARED_FACES_TAKE(field) faces->field = lent->base.field;
    TORIDRAW_SHARED_FACE_FIELDS(TORIDRAW_SHARED_FACES_TAKE)
#undef TORIDRAW_SHARED_FACES_TAKE
    /* Thirteen allocations become one, for as long as the set lives. */
    if( !lent->base.arrays_block )
        shared_faces_pack_faces(faces, &lent->base);

    /*
     * Snapshot the private half for the clone path, unless this model carries
     * something the snapshot does not describe. Refusing is always safe: the
     * placement falls back to the build it would have done anyway.
     */
    const struct ToriDraw_ModelCold* lender_cold = ToriDraw_ModelColdRead(&lent->base);
    if( !lender_cold->original_vertices_x && !lender_cold->original_vertices_y &&
        !lender_cold->original_vertices_z && !lender_cold->original_face_alphas &&
        !lender_cold->normals && !lender_cold->merged_normals && !lender_cold->vertex_bones &&
        !lender_cold->face_bones && lender_cold->animaya_vertex_count == 0 &&
        lent->base.vertex_count > 0 && lent->base.face_count > 0 )
    {
        faces->template_model = lent->base;
        faces->template_model.cold = NULL;
        /* What is left in a block that passed the test above is the
         * placement record: kept as a block of its own, with no pointer in it
         * (the lender's skin arrays, if a zero-count skin left any, are the
         * lender's). */
        if( lender_cold->post_transform || lender_cold->post_resize ||
            lender_cold->post_resize_x != 0 || lender_cold->post_resize_z != 0 ||
            lender_cold->post_resize_height != 0 || lender_cold->post_orient != 0 ||
            lender_cold->post_offset_x != 0 || lender_cold->post_offset_y != 0 ||
            lender_cold->post_offset_z != 0 )
        {
            struct ToriDraw_ModelCold* record = TORIDRAW_CALLOC(1, sizeof(*record));

            assert(record);
            record->post_transform = lender_cold->post_transform;
            record->post_resize = lender_cold->post_resize;
            record->post_resize_x = lender_cold->post_resize_x;
            record->post_resize_z = lender_cold->post_resize_z;
            record->post_resize_height = lender_cold->post_resize_height;
            record->post_orient = lender_cold->post_orient;
            record->post_offset_x = lender_cold->post_offset_x;
            record->post_offset_y = lender_cold->post_offset_y;
            record->post_offset_z = lender_cold->post_offset_z;
            faces->template_cold = record;
        }
        shared_faces_pack_template(faces, &lent->base);
        /* Every array the clone must produce has to be present, or a clone
         * would hand out a model with a hole a fresh build would have filled. */
        faces->has_template = faces->template_vertices_x && faces->template_vertices_y &&
                              faces->template_vertices_z && faces->template_face_colors_a &&
                              faces->template_face_colors_b && faces->template_face_colors_c;
    }

    bucket = shared_model_bucket(key);
    faces->store = store;
    faces->key = key;
    faces->lenders = 1;
    faces->next = store->buckets[bucket];
    store->buckets[bucket] = faces;
    store->count++;

    lent->faces = faces;
    return ToriDraw_ModelHandleLentFaces(lent);
}

struct ToriDraw_ModelHandle
ToriDraw_SharedFacesStoreClone(
    struct ToriDraw_SharedFacesStore* store,
    int64_t key,
    bool own_vertices)
{
    struct ToriDraw_SharedFaces* faces;
    struct ToriDraw_ModelLentFaces* lent;
    struct ToriDraw_ModelHandle none = { 0 };

    assert(store);

    faces = shared_faces_find(store, key);
    if( !faces || !faces->has_template )
        return none;

    /*
     * The placement is ONE allocation: this struct, then -- only for a
     * placement that will be contoured, the one writer of a clone's vertices
     * -- its own vertex arrays, each on TORIDRAW_VERTEX_ARRAY_ALIGN (the
     * armv7 projection kernel loads them with an 8-byte alignment hint and
     * faults on less). A placement that is never contoured draws the
     * template's vertices, which are identical to the copy it used to make.
     *
     * Its lit colours are a ToriDraw_LitColours block of their own, because
     * identical ones are shared after lighting (ToriDraw_LitColoursIntern),
     * and its face types are the template's words until a seam hide writes
     * them (ToriDraw_ModelFaceInfosMakeOwn).
     */
    {
        int const vc = faces->template_model.vertex_count;
        int const fc = faces->template_model.face_count;
        size_t const head = shared_faces_slice(sizeof(*lent));
        size_t const vb = shared_faces_slice((size_t)vc * sizeof(vertexint_t));
        size_t const bytes = head + (own_vertices ? 3u * vb : 0u);
        unsigned char* record = TORIDRAW_MALLOC(bytes);

        assert(record);
        assert(TORIDRAW_VERTEX_ARRAY_ALIGNED(record));
        memset(record, 0, head);
        lent = (struct ToriDraw_ModelLentFaces*)(void*)record;

        /* Scalars first, then every pointer is replaced: the template's own
         * pointers belong to the first lender and must not survive this copy. */
        lent->base = faces->template_model;
        lent->base.arrays_block = NULL;
        lent->base.cold = NULL;
        lent->record = true;
        if( own_vertices )
        {
            unsigned char* at = record + head;

            lent->base.vertices_x = (vertexint_t*)(void*)at;
            memcpy(at, faces->template_vertices_x, (size_t)vc * sizeof(vertexint_t));
            at += vb;
            lent->base.vertices_y = (vertexint_t*)(void*)at;
            memcpy(at, faces->template_vertices_y, (size_t)vc * sizeof(vertexint_t));
            at += vb;
            lent->base.vertices_z = (vertexint_t*)(void*)at;
            memcpy(at, faces->template_vertices_z, (size_t)vc * sizeof(vertexint_t));
            at += vb;
            assert(at == record + bytes);
        }
        else
        {
            lent->base.vertices_x = faces->template_vertices_x;
            lent->base.vertices_y = faces->template_vertices_y;
            lent->base.vertices_z = faces->template_vertices_z;
        }
        assert(TORIDRAW_VERTEX_ARRAY_ALIGNED(lent->base.vertices_x));
        assert(TORIDRAW_VERTEX_ARRAY_ALIGNED(lent->base.vertices_y));
        assert(TORIDRAW_VERTEX_ARRAY_ALIGNED(lent->base.vertices_z));

        /* A set read off the wire has plain template arrays: its first clone
         * makes the block the rest reference. */
        if( !faces->template_colours )
            faces->template_colours = lit_colours_new(
                fc,
                faces->template_face_colors_a,
                faces->template_face_colors_b,
                faces->template_face_colors_c);
        lent->colours = faces->template_colours;
        lent->colours->refs++;
        lent->base.face_colors_a = lit_colours_a(lent->colours);
        lent->base.face_colors_b = lit_colours_b(lent->colours);
        lent->base.face_colors_c = lit_colours_c(lent->colours);

        lent->base.face_infos = ToriDraw_FaceInfosShare(faces->template_face_infos);
        lent->base.face_infos.count = (uint32_t)fc;
    }

    /* The template's placement record, its own copy, or none. */
    if( faces->template_cold )
        *ToriDraw_ModelColdWrite(&lent->base) = *faces->template_cold;

    /* The lent half: aliases, exactly as an adopting Borrow leaves them. */
#define TORIDRAW_SHARED_FACES_ALIAS(field) lent->base.field = faces->field;
    TORIDRAW_SHARED_FACE_FIELDS(TORIDRAW_SHARED_FACES_ALIAS)
#undef TORIDRAW_SHARED_FACES_ALIAS

    faces->lenders++;
    lent->faces = faces;
    return ToriDraw_ModelHandleLentFaces(lent);
}

/**
 * Release a lent-faces placement: its own arrays, then its share of the loan.
 *
 * The private half and the borrowed half are freed by different rules, and the
 * type is what says which is which -- there is no flag to read and no way to
 * ask a plain model the question, because a plain model is never in this state.
 */
void
ToriDraw_ModelLentFacesFree(struct ToriDraw_ModelLentFaces* lent)
{
    if( !lent )
        return;

    /* The thirteen lent arrays are the set's; drop the alias without freeing. */
#define TORIDRAW_SHARED_FACES_DISOWN(field) lent->base.field = NULL;
    TORIDRAW_SHARED_FACE_FIELDS(TORIDRAW_SHARED_FACES_DISOWN)
#undef TORIDRAW_SHARED_FACES_DISOWN

    /* A clone's vertices are in this allocation, or the template's. */
    if( lent->record )
    {
        lent->base.vertices_x = NULL;
        lent->base.vertices_y = NULL;
        lent->base.vertices_z = NULL;
    }
    /* Colours in a block: one holder fewer, not a free. */
    if( lent->colours )
    {
        lent->base.face_colors_a = NULL;
        lent->base.face_colors_b = NULL;
        lent->base.face_colors_c = NULL;
        ToriDraw_LitColoursRelease(lent->colours);
        lent->colours = NULL;
    }

    ToriDraw_ModelFree_arrays(&lent->base);
    ToriDraw_SharedFacesRelease(lent->faces);
    TORIDRAW_FREE(lent);
}

void
ToriDraw_SharedFacesRelease(struct ToriDraw_SharedFaces* faces)
{
    struct ToriDraw_SharedFacesStore* store;
    struct ToriDraw_SharedFaces** link;

    assert(faces);
    assert(faces->lenders > 0);

    if( --faces->lenders > 0 )
        return;

    store = faces->store;
    link = &store->buckets[shared_model_bucket(faces->key)];
    while( *link && *link != faces )
        link = &(*link)->next;
    assert(*link == faces);
    *link = faces->next;
    store->count--;

    TORIDRAW_FREE(faces->template_block);
    if( faces->template_colours )
        ToriDraw_LitColoursRelease(faces->template_colours);
    TORIDRAW_FREE(faces->template_cold);
    TORIDRAW_FREE(faces->face_block);
    TORIDRAW_FREE(faces);
}

/* ---- scene parts (toridraw_wire.h) ------------------------------------------ */

void
ToriDraw_ModelLentFacesTemplate(
    struct ToriDraw_ModelLentFaces const* lent,
    struct ToriDraw_Model* view)
{
    struct ToriDraw_SharedFaces const* faces;

    assert(lent);
    assert(lent->faces);
    assert(view);
    faces = lent->faces;
    if( faces->has_template )
        *view = faces->template_model;
    else
        memset(view, 0, sizeof(*view));
    view->arrays_block = NULL;
    view->cold = NULL;
    view->face_count = faces->face_count;
    view->textured_face_count = faces->textured_face_count;
    view->vertices_x = faces->template_vertices_x;
    view->vertices_y = faces->template_vertices_y;
    view->vertices_z = faces->template_vertices_z;
    view->face_infos = faces->template_face_infos;
    view->face_colors_a = NULL;
    view->face_colors_b = NULL;
    view->face_colors_c = NULL;
#define TORIDRAW_SHARED_FACES_VIEW(field) view->field = faces->field;
    TORIDRAW_SHARED_FACE_FIELDS(TORIDRAW_SHARED_FACES_VIEW)
#undef TORIDRAW_SHARED_FACES_VIEW
}

int64_t
ToriDraw_ModelLentFacesKey(struct ToriDraw_ModelLentFaces const* lent)
{
    assert(lent);
    assert(lent->faces);
    return lent->faces->key;
}

static int
shared_faces_field_count(
    int face_count,
    int textured_face_count,
    char const* name)
{
    /* The textured-face arrays run over the textured faces, the priorities
     * two to a byte, every other face field one per face. */
    if( strcmp(name, "textured_p_coordinate") == 0 || strcmp(name, "textured_m_coordinate") == 0 ||
        strcmp(name, "textured_n_coordinate") == 0 || strcmp(name, "texture_render_types") == 0 )
        return textured_face_count;
    if( strcmp(name, "face_priorities") == 0 )
        return (int)ToriDraw_FacePrioritiesByteCount(face_count);
    return face_count;
}

void
ToriDraw_WireSharedFacesPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_ModelLentFaces const* lent)
{
    struct ToriDraw_SharedFaces const* faces;

    assert(out);
    assert(lent);
    faces = lent->faces;
    assert(faces);
    ToriDraw_WirePutI32(out, faces->face_count);
    ToriDraw_WirePutI32(out, faces->textured_face_count);
#define SHARED_FACES_WIRE_PUT(field) ToriDraw_WirePutArray(out, faces->field, SHARED_FACES_FIELD_BYTES(faces, field));
    TORIDRAW_SHARED_FACE_FIELDS(SHARED_FACES_WIRE_PUT)
#undef SHARED_FACES_WIRE_PUT
    ToriDraw_WirePutI32(out, faces->has_template ? 1 : 0);
    if( !faces->has_template )
        return;
    {
        /* Its counts and flags; every array it names travels below or is the
         * lender's (a clone sets them all). No address goes in a part. */
        struct ToriDraw_Model head;

        memcpy(&head, &faces->template_model, sizeof(head));
        head.vertices_x = head.vertices_y = head.vertices_z = NULL;
        head.face_colors_a = head.face_colors_b = head.face_colors_c = NULL;
        head.face_infos = ToriDraw_FaceInfosZero(0);
        head.cold = NULL;
        head.arrays_block = NULL;
#define SHARED_FACES_HEAD_CLEAR(field) head.field = NULL;
        TORIDRAW_SHARED_FACE_FIELDS(SHARED_FACES_HEAD_CLEAR)
#undef SHARED_FACES_HEAD_CLEAR
        ToriDraw_WirePut(out, &head, sizeof(head));
    }
    {
        int const vc = faces->template_model.vertex_count;
        int const fc = faces->template_model.face_count;

        ToriDraw_WirePutArray(out, faces->template_vertices_x, (size_t)vc * sizeof(vertexint_t));
        ToriDraw_WirePutArray(out, faces->template_vertices_y, (size_t)vc * sizeof(vertexint_t));
        ToriDraw_WirePutArray(out, faces->template_vertices_z, (size_t)vc * sizeof(vertexint_t));
        ToriDraw_WirePutArray(out, faces->template_face_colors_a, (size_t)fc * sizeof(hsl16_t));
        ToriDraw_WirePutArray(out, faces->template_face_colors_b, (size_t)fc * sizeof(hsl16_t));
        ToriDraw_WirePutArray(out, faces->template_face_colors_c, (size_t)fc * sizeof(hsl16_t));
        ToriDraw_WireFaceInfosPut(out, faces->template_face_infos);
        (void)fc;
    }
    /* The placement record, or none: every pointer in it is NULL already. */
    ToriDraw_WirePutI32(out, faces->template_cold ? 1 : 0);
    if( faces->template_cold )
        ToriDraw_WirePut(out, faces->template_cold, sizeof(*faces->template_cold));
}

/* An array as ToriDraw_WirePutArray wrote it, into `block` at `*at`, and `*at` past it;
 * NULL, there is none. Without a block it is only measured. */
static void*
shared_faces_wire_array(
    struct ToriDraw_WireIn* in,
    size_t bytes,
    unsigned char* block,
    size_t* at)
{
    unsigned char* dst = NULL;
    void const* src;

    if( !ToriDraw_WireGetI32(in) || bytes == 0 )
        return NULL;
    src = ToriDraw_WireTake(in, bytes);
    if( block )
    {
        dst = block + *at;
        memcpy(dst, src, bytes);
    }
    *at += shared_faces_slice(bytes);
    return dst;
}

/* A set off the wire into `faces`, its arrays into `block`; the bytes they take. */
static size_t
shared_faces_wire_read(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_SharedFaces* faces,
    unsigned char* block)
{
    size_t at = 0;
    size_t vb;
    size_t cb;

    faces->face_count = ToriDraw_WireGetI32(in);
    faces->textured_face_count = ToriDraw_WireGetI32(in);
#define SHARED_FACES_WIRE_GET(field)                                                               \
    faces->field = shared_faces_wire_array(in, SHARED_FACES_FIELD_BYTES(faces, field), block, &at);
    TORIDRAW_SHARED_FACE_FIELDS(SHARED_FACES_WIRE_GET)
#undef SHARED_FACES_WIRE_GET
    faces->has_template = ToriDraw_WireGetI32(in) != 0;
    if( !faces->has_template )
        return at;
    ToriDraw_WireGet(in, &faces->template_model, sizeof(faces->template_model));
    vb = (size_t)faces->template_model.vertex_count * sizeof(vertexint_t);
    cb = (size_t)faces->template_model.face_count * sizeof(hsl16_t);
    faces->template_vertices_x = shared_faces_wire_array(in, vb, block, &at);
    faces->template_vertices_y = shared_faces_wire_array(in, vb, block, &at);
    faces->template_vertices_z = shared_faces_wire_array(in, vb, block, &at);
    faces->template_face_colors_a = shared_faces_wire_array(in, cb, block, &at);
    faces->template_face_colors_b = shared_faces_wire_array(in, cb, block, &at);
    faces->template_face_colors_c = shared_faces_wire_array(in, cb, block, &at);
    {
        struct ToriDraw_FaceInfos* const fi = &faces->template_face_infos;

        fi->count = (uint32_t)ToriDraw_WireGetI32(in);
        fi->flags = (uint32_t)ToriDraw_WireGetI32(in);
        assert(fi->count == (uint32_t)faces->template_model.face_count);
        fi->words = shared_faces_wire_array(
            in, (size_t)ToriDraw_FaceInfosWordCount(fi->count) * sizeof(uint32_t), block, &at);
        fi->flags = fi->words ? fi->flags | TORIDRAW_FACEINFOS_SHARED : 0u;
    }
    if( ToriDraw_WireGetI32(in) )
    {
        void const* const cold = ToriDraw_WireTake(in, sizeof(*faces->template_cold));

        if( block )
        {
            faces->template_cold = TORIDRAW_MALLOC(sizeof(*faces->template_cold));
            assert(faces->template_cold);
            memcpy(faces->template_cold, cold, sizeof(*faces->template_cold));
        }
    }
    return at;
}

void
ToriDraw_WireSharedFacesGet(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_SharedFacesStore* store,
    int64_t key)
{
    struct ToriDraw_SharedFaces* faces;
    struct ToriDraw_WireIn past;
    size_t total;
    size_t bucket;

    assert(in);
    assert(store);
    faces = TORIDRAW_CALLOC(1, sizeof(*faces));
    assert(faces);
    past = *in;
    total = shared_faces_wire_read(&past, faces, NULL);
    if( shared_faces_find(store, key) )
    {
        /* The store already lends a set under this key: an earlier part of
         * the same world named it (each part names its keys again; the keys
         * are per world, World_ArenaKey). Placements borrow that one. */
        TORIDRAW_FREE(faces);
        *in = past;
        return;
    }
    faces->face_block = TORIDRAW_MALLOC(total > 0 ? total : 8u);
    assert(faces->face_block);
    assert(TORIDRAW_VERTEX_ARRAY_ALIGNED(faces->face_block));
    (void)shared_faces_wire_read(in, faces, faces->face_block);
    assert(in->at == past.at);
    /* Installed with no lender: the placement that named it lends it next
     * (ToriDraw_WireLentGet), before anything could release it. */
    bucket = shared_model_bucket(key);
    faces->store = store;
    faces->key = key;
    faces->lenders = 0;
    faces->next = store->buckets[bucket];
    store->buckets[bucket] = faces;
    store->count++;
}

/* ---- a lent placement on its own ---------------------------------------------- */

uint64_t
ToriDraw_ModelLentColoursName(struct ToriDraw_ModelLentFaces const* lent)
{
    assert(lent);
    return lent->colours && lent->colours->store ? lent->colours->hash : 0u;
}

void
ToriDraw_WireLitColoursPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_ModelLentFaces const* lent)
{
    struct ToriDraw_LitColours const* const lc = lent->colours;

    assert(lc);
    assert(lc->store);
    ToriDraw_WirePutI32(out, lc->face_count);
    ToriDraw_WirePut(out, lc->colours, 3u * (size_t)lc->face_count * sizeof(hsl16_t));
}

struct ToriDraw_LitColours*
ToriDraw_WireLitColoursGet(
    struct ToriDraw_WireIn* in,
    size_t size,
    struct ToriDraw_LitColoursStore* store,
    uint64_t name,
    int64_t salt)
{
    struct ToriDraw_LitColours* hit;
    int face_count;
    size_t part;
    uint8_t const* a;

    assert(in);
    assert(store);
    assert(name != 0u);
    face_count = ToriDraw_WireGetI32(in);
    part = (size_t)face_count * sizeof(hsl16_t);
    assert(size == sizeof(int32_t) + 3u * part);
    (void)size;
    a = ToriDraw_WireTake(in, 3u * part);
    for( hit = store->buckets[name % TORIDRAW_LIT_COLOURS_BUCKETS]; hit; hit = hit->next )
        if( hit->hash == name && hit->salt == salt &&
            lit_colours_same(hit, a, a + part, a + 2u * part, face_count) )
        {
            hit->refs++;
            return hit;
        }
    hit = lit_colours_new(face_count, a, a + part, a + 2u * part);
    lit_colours_enter(store, hit, name, salt);
    return hit;
}

enum
{
    /* The template's vertices, and its face types. */
    LENT_WIRE_VERTICES = 1,
    LENT_WIRE_INFOS = 2,
};

/* Its types are still the template's own words, or as good as. */
static bool
lent_has_template_infos(struct ToriDraw_ModelLentFaces const* lent)
{
    struct ToriDraw_SharedFaces const* const faces = lent->faces;

    return faces->has_template && lent->base.face_infos.words == faces->template_face_infos.words &&
           (lent->base.face_infos.flags & TORIDRAW_FACEINFOS_ANY_MASK) ==
               (faces->template_face_infos.flags & TORIDRAW_FACEINFOS_ANY_MASK);
}

void
ToriDraw_WireLentPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_ModelLentFaces const* lent)
{
    struct ToriDraw_Model const* const m = &lent->base;
    size_t const vb = (size_t)m->vertex_count * sizeof(vertexint_t);
    size_t const cb = (size_t)m->face_count * sizeof(hsl16_t);
    struct ToriDraw_Model head;
    int shared = 0;

    assert(out);
    assert(lent);
    assert(lent->faces);
    assert(!lent->colours_in_scratch);
    memcpy(&head, m, sizeof(head));
#define LENT_WIRE_CLEAR(field) head.field = NULL;
    TORIDRAW_SHARED_FACE_FIELDS(LENT_WIRE_CLEAR)
#undef LENT_WIRE_CLEAR
    head.vertices_x = head.vertices_y = head.vertices_z = NULL;
    head.face_colors_a = head.face_colors_b = head.face_colors_c = NULL;
    head.face_infos = ToriDraw_FaceInfosZero(0);
    head.cold = NULL;
    head.arrays_block = NULL;
    if( lent->faces->has_template && m->vertices_x == lent->faces->template_vertices_x )
        shared |= LENT_WIRE_VERTICES;
    if( lent_has_template_infos(lent) )
        shared |= LENT_WIRE_INFOS;
    ToriDraw_WirePut(out, &head, sizeof(head));
    ToriDraw_WirePutI32(out, shared);
    if( !(shared & LENT_WIRE_VERTICES) )
    {
        ToriDraw_WirePut(out, m->vertices_x, vb);
        ToriDraw_WirePut(out, m->vertices_y, vb);
        ToriDraw_WirePut(out, m->vertices_z, vb);
    }
    if( !(shared & LENT_WIRE_INFOS) )
        ToriDraw_WireFaceInfosPut(out, m->face_infos);
    /* Its colours have a name, or are its own. */
    if( ToriDraw_ModelLentColoursName(lent) == 0u )
    {
        ToriDraw_WirePutArray(out, m->face_colors_a, cb);
        ToriDraw_WirePutArray(out, m->face_colors_b, cb);
        ToriDraw_WirePutArray(out, m->face_colors_c, cb);
    }
    ToriDraw_WireColdPut(out, m);
}

struct ToriDraw_ModelHandle
ToriDraw_WireLentGet(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_SharedFacesStore* store,
    int64_t key,
    struct ToriDraw_LitColours* colours)
{
    size_t const head = shared_faces_slice(sizeof(struct ToriDraw_ModelLentFaces));
    struct ToriDraw_SharedFaces* faces;
    struct ToriDraw_ModelLentFaces* lent;
    struct ToriDraw_Model base;
    size_t vb;
    size_t cb;
    int shared;

    assert(in);
    assert(store);
    faces = shared_faces_find(store, key);
    assert(faces && "a lent placement names faces that did not come");
    ToriDraw_WireGet(in, &base, sizeof(base));
    shared = ToriDraw_WireGetI32(in);
    assert(faces->face_count == base.face_count);
    assert(faces->textured_face_count == base.textured_face_count);
    vb = (size_t)base.vertex_count * sizeof(vertexint_t);
    cb = (size_t)base.face_count * sizeof(hsl16_t);
    /* This and its own vertices are one block, as a clone's are. */
    lent = TORIDRAW_MALLOC(head + (shared & LENT_WIRE_VERTICES ? 0u : 3u * shared_faces_slice(vb)));
    assert(lent);
    memset(lent, 0, sizeof(*lent));
    lent->base = base;
    lent->record = true;
    if( shared & LENT_WIRE_VERTICES )
    {
        assert(faces->has_template);
        lent->base.vertices_x = faces->template_vertices_x;
        lent->base.vertices_y = faces->template_vertices_y;
        lent->base.vertices_z = faces->template_vertices_z;
    }
    else
    {
        unsigned char* const at = (unsigned char*)lent + head;

        lent->base.vertices_x = (vertexint_t*)(void*)at;
        lent->base.vertices_y = (vertexint_t*)(void*)(at + shared_faces_slice(vb));
        lent->base.vertices_z = (vertexint_t*)(void*)(at + 2u * shared_faces_slice(vb));
        ToriDraw_WireGet(in, lent->base.vertices_x, vb);
        ToriDraw_WireGet(in, lent->base.vertices_y, vb);
        ToriDraw_WireGet(in, lent->base.vertices_z, vb);
    }
    if( shared & LENT_WIRE_INFOS )
    {
        assert(faces->has_template);
        lent->base.face_infos = ToriDraw_FaceInfosShare(faces->template_face_infos);
        lent->base.face_infos.count = (uint32_t)base.face_count;
    }
    else
        lent->base.face_infos = ToriDraw_WireFaceInfosGet(in);
    lent->colours = colours;
    if( colours )
    {
        assert(colours->face_count == base.face_count);
        lent->base.face_colors_a = lit_colours_a(colours);
        lent->base.face_colors_b = lit_colours_b(colours);
        lent->base.face_colors_c = lit_colours_c(colours);
    }
    else
    {
        lent->base.face_colors_a = ToriDraw_WireGetArray(in, cb);
        lent->base.face_colors_b = ToriDraw_WireGetArray(in, cb);
        lent->base.face_colors_c = ToriDraw_WireGetArray(in, cb);
    }
#define LENT_WIRE_LEND(field) lent->base.field = faces->field;
    TORIDRAW_SHARED_FACE_FIELDS(LENT_WIRE_LEND)
#undef LENT_WIRE_LEND
    ToriDraw_WireColdGet(in, &lent->base);
    faces->lenders++;
    lent->faces = faces;
    return ToriDraw_ModelHandleLentFaces(lent);
}
