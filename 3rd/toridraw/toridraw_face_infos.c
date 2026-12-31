#include "toridraw_face_infos.h"

#include "toridraw_alloc.h"

#include <string.h>

/* The flag a type contributes. */
static uint32_t
face_infos_type_flag(uint32_t type)
{
    if( type == 1u )
        return TORIDRAW_FACEINFOS_ANY_FLAT;
    if( type == 2u )
        return TORIDRAW_FACEINFOS_ANY_HIDDEN;
    if( type == 3u )
        return TORIDRAW_FACEINFOS_ANY_TYPE3;
    return 0u;
}

static uint32_t*
face_infos_words_new(uint32_t count)
{
    size_t const bytes = (size_t)ToriDraw_FaceInfosWordCount(count) * sizeof(uint32_t);
    uint32_t* words = TORIDRAW_MALLOC(bytes > 0 ? bytes : sizeof(uint32_t));

    assert(words);
    memset(words, 0, bytes > 0 ? bytes : sizeof(uint32_t));
    return words;
}

/* Pack `count` already-clamped types read through `type_at`. */
#define FACE_INFOS_PACK_BODY(clamped_type_expr)                                                    \
    struct ToriDraw_FaceInfos fi = ToriDraw_FaceInfosZero(count);                                  \
    uint32_t any = 0u;                                                                             \
    uint32_t* words;                                                                               \
    int i;                                                                                         \
                                                                                                   \
    for( i = 0; i < count; i++ )                                                                   \
    {                                                                                              \
        uint32_t const t = (clamped_type_expr);                                                    \
        any |= face_infos_type_flag(t);                                                            \
    }                                                                                              \
    if( !any )                                                                                     \
        return fi;                                                                                 \
    words = face_infos_words_new((uint32_t)count);                                                 \
    for( i = 0; i < count; i++ )                                                                   \
    {                                                                                              \
        uint32_t const t = (clamped_type_expr);                                                    \
        words[i >> 4] |= t << ((i & 15) * 2);                                                      \
    }                                                                                              \
    fi.words = words;                                                                              \
    fi.flags = any;                                                                                \
    return fi;

struct ToriDraw_FaceInfos
ToriDraw_FaceInfosPack(
    const uint8_t* types,
    int count)
{
    assert(types);
    assert(count >= 0);
    FACE_INFOS_PACK_BODY(types[i] > 3u ? 2u : (uint32_t)types[i])
}

struct ToriDraw_FaceInfos
ToriDraw_FaceInfosPackInts(
    const int* types,
    int count)
{
    assert(types);
    assert(count >= 0);
    FACE_INFOS_PACK_BODY(types[i] < 0 || types[i] > 3 ? 2u : (uint32_t)types[i])
}

#undef FACE_INFOS_PACK_BODY

struct ToriDraw_FaceInfos
ToriDraw_FaceInfosCopy(struct ToriDraw_FaceInfos src)
{
    struct ToriDraw_FaceInfos fi = src;
    uint32_t* words;

    fi.flags &= ~TORIDRAW_FACEINFOS_SHARED;
    if( !src.words )
        return fi;
    words = face_infos_words_new(src.count);
    memcpy(words, src.words, (size_t)ToriDraw_FaceInfosWordCount(src.count) * sizeof(uint32_t));
    fi.words = words;
    return fi;
}

void
ToriDraw_FaceInfosMakeOwn(struct ToriDraw_FaceInfos* fi)
{
    assert(fi);
    if( ToriDraw_FaceInfosOwned(*fi) )
        return;
    if( fi->words )
        *fi = ToriDraw_FaceInfosCopy(*fi);
    else
    {
        fi->words = face_infos_words_new(fi->count);
        fi->flags &= ~TORIDRAW_FACEINFOS_SHARED;
    }
}

void
ToriDraw_FaceInfosSet(
    struct ToriDraw_FaceInfos* fi,
    int face,
    int type)
{
    uint32_t* words;
    uint32_t const shift = (uint32_t)(face & 15) * 2u;

    assert(fi);
    assert(ToriDraw_FaceInfosOwned(*fi));
    assert((uint32_t)face < fi->count);
    assert(type >= 0);
    assert(type <= 3);

    words = (uint32_t*)fi->words;
    words[face >> 4] = (words[face >> 4] & ~(3u << shift)) | ((uint32_t)type << shift);
    fi->flags |= face_infos_type_flag((uint32_t)type);
}

void
ToriDraw_FaceInfosCopyInto(
    struct ToriDraw_FaceInfos* dst,
    int dst_face,
    struct ToriDraw_FaceInfos src)
{
    uint32_t f;

    assert(dst);
    assert(dst_face >= 0);
    assert((uint32_t)dst_face + src.count <= dst->count);
    if( !src.words )
        return;
    ToriDraw_FaceInfosMakeOwn(dst);
    for( f = 0; f < src.count; f++ )
    {
        uint32_t const t = (src.words[f >> 4] >> ((f & 15u) * 2u)) & 3u;

        if( t )
            ToriDraw_FaceInfosSet(dst, dst_face + (int)f, (int)t);
    }
}

bool
ToriDraw_FaceInfosEqual(
    struct ToriDraw_FaceInfos a,
    struct ToriDraw_FaceInfos b)
{
    uint32_t const n = ToriDraw_FaceInfosWordCount(a.count);
    uint32_t w;

    if( a.count != b.count )
        return false;
    if( a.words == b.words )
        return true;
    for( w = 0; w < n; w++ )
    {
        uint32_t const wa = a.words ? a.words[w] : 0u;
        uint32_t const wb = b.words ? b.words[w] : 0u;

        if( wa != wb )
            return false;
    }
    return true;
}

void
ToriDraw_FaceInfosFree(struct ToriDraw_FaceInfos* fi)
{
    if( !fi )
        return;
    if( ToriDraw_FaceInfosOwned(*fi) )
        TORIDRAW_FREE((void*)fi->words);
    fi->words = NULL;
    fi->flags = 0;
}
