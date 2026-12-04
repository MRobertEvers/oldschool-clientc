#ifndef TORIDRAW_FACE_INFOS_H
#define TORIDRAW_FACE_INFOS_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * A model's per-face render types, two bits a face, sixteen faces a word.
 *
 * Every value a kernel acts on fits in two bits:
 *
 *   0  gouraud            1  flat
 *   2  hidden             3  the alpha special (cache alpha 254: flat black)
 *
 * The cache stores the type as a byte, and every kernel has always dropped a
 * face whose byte was outside 0..3 exactly as it drops a 2. So the byte is
 * clamped ONCE, when it is packed (anything above 3 becomes 2), and nothing
 * past the pack range-checks again. This used to be an int per face: four
 * bytes for two bits, and every cloned placement copied the array even though
 * only its seam-hidden faces ever differ from the loc it was cloned from.
 *
 * ## Absence is a per-model fact
 *
 * `words == NULL` means every face is type 0, which is most models. The flags
 * say which types occur at all (they may over-claim after a Set overwrites a
 * face, never under-claim), so a kernel asks once per model whether it can
 * meet a hidden face and, if not, runs its face loop without reading this at
 * all: ToriDraw_FaceInfosHiddenWords answers the words to test, or NULL.
 *
 * ## Shared until written
 *
 * A placement cloned from a loc's template points at the template's words
 * with TORIDRAW_FACEINFOS_SHARED set; it neither owns nor frees them. The one
 * per-placement write -- sharelight hiding a seam face -- goes through
 * ToriDraw_FaceInfosMakeOwn first, which copies the words (or makes zeroed
 * ones, for a model that had none) into the calling scope's memory. Most
 * placements never take that write and never own words.
 *
 * Words are 4-byte aligned and the array is padded to a whole word, so a
 * word-at-a-time reader never reads past the end and no reader needs a
 * special case for the last, partial word.
 */

/* Which types occur. Conservative: a flag may be set with no such face left. */
#define TORIDRAW_FACEINFOS_ANY_FLAT ((uint32_t)1u << 0)
#define TORIDRAW_FACEINFOS_ANY_HIDDEN ((uint32_t)1u << 1)
#define TORIDRAW_FACEINFOS_ANY_TYPE3 ((uint32_t)1u << 2)
/* The words are someone else's (a template's): never freed, never written. */
#define TORIDRAW_FACEINFOS_SHARED ((uint32_t)1u << 3)

#define TORIDRAW_FACEINFOS_ANY_MASK                                                                \
    (TORIDRAW_FACEINFOS_ANY_FLAT | TORIDRAW_FACEINFOS_ANY_HIDDEN | TORIDRAW_FACEINFOS_ANY_TYPE3)

/*
 * One bit per face of a word, at the face's high bit, set where the face's
 * type is 2 (binary 10): 16 faces tested with three operations and no unpack.
 */
#define TORIDRAW_FACEINFOS_HIDDEN_MASK(w)                                                          \
    (((uint32_t)(w) & 0xAAAAAAAAu) & ~(((uint32_t)(w) & 0x55555555u) << 1))

struct ToriDraw_FaceInfos
{
    /* NULL: every face is type 0 (the common case). */
    const uint32_t* words;
    /* Faces described. */
    uint32_t count;
    /* TORIDRAW_FACEINFOS_ANY_* and TORIDRAW_FACEINFOS_SHARED. */
    uint32_t flags;
};

/* Words for `count` faces, padded to a whole word. */
static inline uint32_t
ToriDraw_FaceInfosWordCount(uint32_t count)
{
    return (count + 15u) >> 4;
}

/* The type of `face`, for a reader that has already tested `words` once per
 * model (a kernel). Never call this on absent words. */
static inline int
ToriDraw_FaceInfosType(
    struct ToriDraw_FaceInfos fi,
    int face)
{
    assert(fi.words);
    assert((uint32_t)face < fi.count);
    return (int)((fi.words[face >> 4] >> ((face & 15) * 2)) & 3u);
}

/* The type of `face`, 0 when the model has no words: for build-time readers
 * (lighting, normals) and the GPU paths' per-face loops. */
static inline int
ToriDraw_FaceInfosTypeAt(
    struct ToriDraw_FaceInfos fi,
    int face)
{
    if( !fi.words )
        return 0;
    assert((uint32_t)face < fi.count);
    return (int)((fi.words[face >> 4] >> ((face & 15) * 2)) & 3u);
}

/* Sixteen faces at once (faces 16*word .. 16*word+15, face 0 in bits 0-1). */
static inline uint32_t
ToriDraw_FaceInfosWord(
    struct ToriDraw_FaceInfos fi,
    int word)
{
    assert(fi.words);
    assert((uint32_t)word < ToriDraw_FaceInfosWordCount(fi.count));
    return fi.words[word];
}

static inline bool
ToriDraw_FaceInfosAnyHidden(struct ToriDraw_FaceInfos fi)
{
    return fi.words && (fi.flags & TORIDRAW_FACEINFOS_ANY_HIDDEN) != 0;
}

/* The per-model test: the words to test faces against for "hidden", or NULL
 * when no face can be (no words, or no type 2 among them). */
static inline const uint32_t*
ToriDraw_FaceInfosHiddenWords(struct ToriDraw_FaceInfos fi)
{
    return ToriDraw_FaceInfosAnyHidden(fi) ? fi.words : NULL;
}

/* Is `face` hidden, given the non-NULL words ToriDraw_FaceInfosHiddenWords
 * answered for its model. */
static inline bool
ToriDraw_FaceInfosWordsHidden(
    const uint32_t* hidden_words,
    int face)
{
    return ((hidden_words[face >> 4] >> ((face & 15) * 2)) & 3u) == 2u;
}

/* Does the model own its words (may write them, must free them). */
static inline bool
ToriDraw_FaceInfosOwned(struct ToriDraw_FaceInfos fi)
{
    return fi.words && (fi.flags & TORIDRAW_FACEINFOS_SHARED) == 0;
}

/* Bytes of words this one owns: the census's view (shared words are the
 * owner's). */
static inline uint32_t
ToriDraw_FaceInfosOwnedBytes(struct ToriDraw_FaceInfos fi)
{
    return ToriDraw_FaceInfosOwned(fi) ? ToriDraw_FaceInfosWordCount(fi.count) * 4u : 0u;
}

/* All faces type 0, nothing allocated. */
static inline struct ToriDraw_FaceInfos
ToriDraw_FaceInfosZero(int count)
{
    struct ToriDraw_FaceInfos fi;

    assert(count >= 0);
    fi.words = NULL;
    fi.count = (uint32_t)count;
    fi.flags = 0;
    return fi;
}

/*
 * Pack the cache's bytes, clamping anything above 3 to 2. Words come from
 * the installed allocator (the calling scope's memory) and are owned; a model
 * whose bytes are all 0 gets no words at all. `types` may not be NULL: "the
 * model has none" is the caller's ToriDraw_FaceInfosZero.
 */
struct ToriDraw_FaceInfos
ToriDraw_FaceInfosPack(
    const uint8_t* types,
    int count);

/* The same, from ints (tests, tools): anything outside 0..3 becomes 2. */
struct ToriDraw_FaceInfos
ToriDraw_FaceInfosPackInts(
    const int* types,
    int count);

/* An owned copy (absent words stay absent). */
struct ToriDraw_FaceInfos
ToriDraw_FaceInfosCopy(struct ToriDraw_FaceInfos src);

/* A view of `src`'s words that does not own them. `src` must outlive it. */
static inline struct ToriDraw_FaceInfos
ToriDraw_FaceInfosShare(struct ToriDraw_FaceInfos src)
{
    struct ToriDraw_FaceInfos fi = src;

    if( fi.words )
        fi.flags |= TORIDRAW_FACEINFOS_SHARED;
    return fi;
}

/*
 * Before a write: make the words this model's own. Shared words are copied,
 * absent ones made zeroed, owned ones left alone. Allocates from the calling
 * scope (a placed model's: the world's arena).
 */
void
ToriDraw_FaceInfosMakeOwn(struct ToriDraw_FaceInfos* fi);

/* Write one face's type (0..3). The words must be owned (MakeOwn first). */
void
ToriDraw_FaceInfosSet(
    struct ToriDraw_FaceInfos* fi,
    int face,
    int type);

/*
 * Model merge: copy every face of `src` into `dst` starting at `dst_face`.
 * `dst` must be owned and large enough; absent `src` words write nothing (the
 * destination's faces there are already zero).
 */
void
ToriDraw_FaceInfosCopyInto(
    struct ToriDraw_FaceInfos* dst,
    int dst_face,
    struct ToriDraw_FaceInfos src);

/* Same faces, same types (flags not compared). */
bool
ToriDraw_FaceInfosEqual(
    struct ToriDraw_FaceInfos a,
    struct ToriDraw_FaceInfos b);

/* Release owned words; shared or absent ones are left. Resets to zero faces'
 * worth of nothing (count kept). */
void
ToriDraw_FaceInfosFree(struct ToriDraw_FaceInfos* fi);

#endif /* TORIDRAW_FACE_INFOS_H */
