#ifndef TORIDRAW_SHARED_MODEL_H
#define TORIDRAW_SHARED_MODEL_H

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * One built model standing in for every placement of the same thing.
 *
 * A scene puts the same fence, tree or crate down hundreds of times, and for a
 * loc whose geometry does not depend on where it stands the built, lit result
 * is identical at every one of them. Giving each placement its own copy made
 * the model arrays the largest pool in the process by a wide margin.
 *
 * `struct ToriDraw_SharedModel` is the owner of such a model and the only
 * owner it has. It is deliberately opaque and deliberately unreachable except
 * through this store: nothing outside can construct one, count its holders, or
 * free the model out from under the scene. A placement never holds a
 * ToriDraw_SharedModel either -- it holds the plain
 * `struct ToriDraw_Model*` it always held, whose `shared_owner` points back
 * here. That back-pointer is what makes the arrangement safe rather than
 * merely economical:
 *
 *   - ToriDraw_ModelFree on a borrowed model drops a holder instead of freeing
 *     geometry the rest of the scene is still drawing;
 *   - ToriDraw_ModelAssertWritable refuses an in-place write to it, so the one
 *     class of bug this design can cause -- every fence in the county moving,
 *     fading or animating together -- aborts at its cause in a debug build
 *     rather than surfacing as a rendering mystery;
 *   - ToriDraw_SceneElementModelForWrite is the single door that legitimately
 *     writes to a placed model, and it un-borrows first.
 *
 * The store holds no models of its own: an entry lives exactly as long as some
 * placement holds it, and drops out when the last one lets go. There is
 * therefore no budget to tune and nothing retained across a rebuild that the
 * rebuild does not re-place.
 */
struct ToriDraw_SharedModel;
struct ToriDraw_SharedModelStore;

struct ToriDraw_SharedModelStore*
ToriDraw_SharedModelStoreNew(void);

/** Frees the store. Every model it lends must have been released first. */
void
ToriDraw_SharedModelStoreFree(struct ToriDraw_SharedModelStore* store);

/**
 * Borrow the model published under `key`, as a handle that says it is shared.
 *
 * A handle and not a bare pointer, because "shared" is the only interesting
 * thing about what comes back and a `struct ToriDraw_Model*` cannot carry it:
 * the result reads and places exactly like a model the caller built, and the
 * one thing the caller must not do to it -- write -- looks identical in the
 * source either way. The returned handle is TORIDRAWMO_SHARED, so every
 * accessor that gates a write refuses it and
 * ToriDraw_SceneElementSetModel cannot be told otherwise.
 *
 * TORIDRAWMK_NONE when there is no such key. The caller becomes a holder and
 * must eventually ToriDraw_ModelFree the model (a scene element does this for
 * itself when the element is removed).
 */
struct ToriDraw_ModelHandle
ToriDraw_SharedModelStoreAcquire(
    struct ToriDraw_SharedModelStore* store,
    int64_t key);

/**
 * Hand `model` to the store under `key` and borrow it straight back.
 *
 * Takes ownership, which is why it takes a handle that OWNS: only
 * TORIDRAWMK_MODEL can be handed over, and the caller's handle is spent on
 * return. What comes back addresses the same geometry as a
 * TORIDRAWMK_MODEL_SHARED, with the caller as its first holder -- from this
 * call on it is a reader of geometry it no longer owns.
 *
 * `key` must not already be published; a caller publishes only after Acquire
 * came back TORIDRAWMK_NONE.
 */
struct ToriDraw_ModelHandle
ToriDraw_SharedModelStorePublish(
    struct ToriDraw_SharedModelStore* store,
    int64_t key,
    struct ToriDraw_ModelHandle owned);

/**
 * The lendable face buffers, as a thing that can be owned.
 *
 * For the locs that CANNOT share a whole model. A tree contoured to the ground
 * or a wall lit from its neighbour gets its own vertices and its own per-corner
 * colours at every placement, but the faces indexing those vertices are
 * identical -- and the faces are the larger half of a built loc model.
 *
 * This used to be a `struct ToriDraw_Model` with `vertex_count == 0` standing
 * in as a donor, which is a model that would be a corrupt answer to every
 * question a model is asked. It is its own type now, and an opaque one: the
 * arrays it owns are named in its definition and reached nowhere else. A
 * borrowing placement carries plain aliases to them, as it always did, so the
 * render path is unchanged.
 *
 * Note which arrays these are: TORIDRAW_SHARED_FACE_FIELDS, which excludes
 * face_infos on purpose. See that macro for why.
 */
struct ToriDraw_SharedFaces;
struct ToriDraw_SharedFacesStore;

struct ToriDraw_SharedFacesStore*
ToriDraw_SharedFacesStoreNew(void);

/** Frees the store. Every buffer set it lends must have been released first. */
void
ToriDraw_SharedFacesStoreFree(struct ToriDraw_SharedFacesStore* store);

/** Live buffer sets, for the world-build census. */
int
ToriDraw_SharedFacesStoreCount(const struct ToriDraw_SharedFacesStore* store);

/**
 * Point `model` at the face buffers published under `key`, or publish its own
 * and become the first lender.
 *
 * Nothing is copied either way. The first placement has its face arrays moved
 * into a buffer set that the store owns and keeps aliases to them; every later
 * one frees the arrays its own build just produced and adopts the published
 * ones. The build runs in full regardless, because it is the build that decides
 * what the topology IS -- the saving is in what is kept, not in what is done.
 *
 * Takes a handle that OWNS and spends it: what comes back is a
 * TORIDRAWMK_MODEL_LENT_FACES addressing the same vertices, which is the
 * half-shared permission -- write the vertices, the per-corner colours and
 * face_infos, not the thirteen arrays now on loan.
 */
struct ToriDraw_ModelHandle
ToriDraw_SharedFacesStoreBorrow(
    struct ToriDraw_SharedFacesStore* store,
    int64_t key,
    struct ToriDraw_ModelHandle owned);

/**
 * A placement of `key` built from the set's own template, or a NONE handle
 * when there is no set for that key (or its first lender carried something the
 * template does not describe).
 *
 * The saving the loan could not make. ToriDraw_SharedFacesStoreBorrow dedups
 * the face arrays AFTER every placement has built its own; this reproduces the
 * placement without building it -- seven array copies against a convert of
 * every source model, a merge, and the recolour/retexture/mirror/resize pass.
 * What comes back is the same TORIDRAWMK_MODEL_LENT_FACES a Borrow returns and
 * is byte-identical to what the build would have produced, which is what the
 * world builder's lighting checksum holds it to.
 */
struct ToriDraw_ModelHandle
ToriDraw_SharedFacesStoreClone(
    struct ToriDraw_SharedFacesStore* store,
    int64_t key,
    bool own_vertices);

/*
 * `own_vertices`: the placement will have its vertices written (contoured to
 * the ground), so it gets its own copy inside its one allocation. Otherwise
 * it draws the template's vertices, which are byte-identical to the copy a
 * build would make, and must never write them.
 */

/*
 * Lit colours, shared by content.
 *
 * A lent placement's three per-corner colour arrays live in one
 * ToriDraw_LitColours block. A clone starts on its template's block (a
 * reference, no allocation). Its lighting pass writes into the caller's
 * scratch instead (ToriDraw_LitColoursBeginWrite), and
 * ToriDraw_LitColoursIntern then points it at an identical block already in
 * the store, or makes the one block for a result nobody else has. A lender's
 * own arrays are lit in place and moved into a block the same way. Nothing
 * writes a placement's colours after its lighting, so an interned block is
 * read-only. A block is shared only between placements of the same `salt`
 * (the world whose arena holds it: World_ArenaKey(world, 0)). Released with
 * the placement (ToriDraw_ModelLentFacesFree).
 */
struct ToriDraw_LitColours;
struct ToriDraw_LitColoursStore;

struct ToriDraw_LitColoursStore*
ToriDraw_LitColoursStoreNew(void);

/** Frees the store; every block in it must have been released. */
void
ToriDraw_LitColoursStoreFree(struct ToriDraw_LitColoursStore* store);

/** Interned blocks, for the census. */
int
ToriDraw_LitColoursStoreCount(const struct ToriDraw_LitColoursStore* store);

/*
 * Before lighting a lent placement: point its colour arrays at `scratch`
 * (3 * scratch_faces entries, scratch_faces >= its face count), seeded with
 * its current colours. Nothing for a lender (lit in place) or another kind.
 * The scratch must outlive the matching ToriDraw_LitColoursIntern.
 */
void
ToriDraw_LitColoursBeginWrite(
    struct ToriDraw_ModelHandle hnd,
    hsl16_t* scratch,
    int scratch_faces);

/*
 * After the placement's lighting: share its colours. A lender's own arrays
 * are moved into a block first (from the calling scope). False when the
 * placement's colours cannot be (a carved block, or none).
 */
bool
ToriDraw_LitColoursIntern(
    struct ToriDraw_LitColoursStore* store,
    struct ToriDraw_ModelHandle hnd,
    int64_t salt);

/** Drop one holder, freeing the block at the last. */
void
ToriDraw_LitColoursRelease(struct ToriDraw_LitColours* colours);

/** Are this placement's colours interned -- read-only, possibly another
 *  placement's too? A lighting pass asserts they are not before it writes. */
bool
ToriDraw_LitColoursIsInterned(struct ToriDraw_ModelHandle hnd);

/**
 * Drop one lender of a buffer set, freeing it at the last.
 *
 * Callers reach this through ToriDraw_ModelFree, which routes any model
 * carrying a `shared_faces` here; it is exposed for that one use.
 */
void
ToriDraw_SharedFacesRelease(struct ToriDraw_SharedFaces* faces);

/** Whether an Acquire of `key` would be answered, taking nothing. */
bool
ToriDraw_SharedModelStoreHas(
    const struct ToriDraw_SharedModelStore* store,
    int64_t key);

/** Whether a Clone of `key` would be. */
bool
ToriDraw_SharedFacesStoreHasTemplate(
    struct ToriDraw_SharedFacesStore* store,
    int64_t key);

/** Live entries, for the world-build census. */
int
ToriDraw_SharedModelStoreCount(const struct ToriDraw_SharedModelStore* store);

/**
 * Drop one holder of a borrowed model, freeing it at the last.
 *
 * Callers reach this through ToriDraw_ModelFree, which routes any model
 * carrying a `shared_owner` here; it is exposed for that one use.
 */
void
ToriDraw_SharedModelRelease(struct ToriDraw_SharedModel* shared);

/* ---- scene parts (toridraw_wire.h) ---------------------------------------- */

struct ToriDraw_WireOut;
struct ToriDraw_WireIn;
struct ToriDraw_ModelLentFaces;

/* The key a lent placement's faces are stored under. */
int64_t
ToriDraw_ModelLentFacesKey(struct ToriDraw_ModelLentFaces const* lent);

/* A read view of the set `lent` borrows from: its thirteen face arrays, and
 * the clone template's rest vertices and face types where it has one (NULL
 * where not). No colours: those are each placement's. Good while the set
 * lives. */
void
ToriDraw_ModelLentFacesTemplate(
    struct ToriDraw_ModelLentFaces const* lent,
    struct ToriDraw_Model* view);

/* Write the face set `lent` borrows, and its clone template. */
void
ToriDraw_WireSharedFacesPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_ModelLentFaces const* lent);

/* Read a face set ToriDraw_WireSharedFacesPut wrote and install it in
 * `store` under `key` -- unless the store already holds one there, which then
 * stands (the read copy is freed). A set installed here has no lender until
 * the next ToriDraw_WireLentGet of its key. */
void
ToriDraw_WireSharedFacesGet(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_SharedFacesStore* store,
    int64_t key);

/*
 * A lent placement as its own bytes: what is not its set's, its template's or
 * its colours'. Lit colours that placements share have a NAME, the same for the
 * same colours wherever they were lit, 0 for a placement with its own: they are
 * written where a stream first names them (ToriDraw_WireLitColoursPut), and are
 * the reader's store's from then on, in its `salt` (the world they are of).
 */
uint64_t
ToriDraw_ModelLentColoursName(struct ToriDraw_ModelLentFaces const* lent);

void
ToriDraw_WireLitColoursPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_ModelLentFaces const* lent);

/* `size` bytes of them, or the store's own when it has the same. A reference, for
 * ToriDraw_WireLentGet to take. */
struct ToriDraw_LitColours*
ToriDraw_WireLitColoursGet(
    struct ToriDraw_WireIn* in,
    size_t size,
    struct ToriDraw_LitColoursStore* store,
    uint64_t name,
    int64_t salt);

void
ToriDraw_WireLentPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_ModelLentFaces const* lent);

/* It, borrowing the faces `store` has under `key`. `colours` (taken): those it
 * was written as naming, or NULL. */
struct ToriDraw_ModelHandle
ToriDraw_WireLentGet(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_SharedFacesStore* store,
    int64_t key,
    struct ToriDraw_LitColours* colours);

#endif /* TORIDRAW_SHARED_MODEL_H */
