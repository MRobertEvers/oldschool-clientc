/*
 * Differential test: the model forms (src/forms/model/) against the pre-forms
 * codec they replaced.
 *
 * THE ORACLE. test/test_model_forms_oracle.inc is src/datatypes/model.c as it
 * stood at d77a438d, before the migration, with two marked edits (see its
 * header). It is #included below with every public symbol renamed
 * RSCache_Model* -> Oracle_Model*, and with the four raw `*At` readers it uses
 * routed through wrappers that record a read outside the input instead of
 * performing it. The library under test is linked as usual, so one binary
 * holds both codecs and compares them on the same bytes. Built by the generic
 * test rule; nothing extra:
 *
 *     make -C 3rd/rscache BUILD=build test        # or:
 *     make -C 3rd/rscache build/test_model_forms
 *     (cd 3rd/rscache && ./build/test_model_forms ../../cache254.lostcity)
 *
 *   Under the sanitizers, in a build dir of its own (CFLAGS on the command line
 *   replaces the makefile's, so pass the full set):
 *
 *     make -C 3rd/rscache BUILD=build_model_asan \
 *         CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined" \
 *         LDLIBS="-lm -fsanitize=address,undefined" build_model_asan/test_model_forms
 *
 * The oracle always runs in a forked child: the pre-forms decoders do no bounds
 * checking and assert on data, so a corrupted input may crash or abort them.
 * The child copies the input to the end of a page followed by a PROT_NONE
 * guard page, decodes, encodes, and streams a serialized record back over a
 * pipe. The parent builds the same record with the forms and compares.
 *
 * Every input is classified by what the OLD code did with it:
 *   model   the new code must produce an identical record (decoded model, every
 *           array; provenance; re-encode with the provenance; encode without one
 *           in each of the four formats; profile-driven encodes);
 *   NULL    the new code must reject;
 *   UB      the old code read outside the input, crashed or asserted: the new
 *           code must reject (it bounds every read the old one made).
 *
 * Parts:
 *   (a) every model in the dat1 cache named on the command line (skipped when
 *       absent), plus byte-exact re-encode with provenance;
 *   (b) pseudo-random models (fixed seed) encoded by the OLD encoder in all four
 *       formats, including OB3/V3 complex texture triangles with synthetic
 *       mapping tails and OB3 version bytes 1, 12, 13, 14, 15 and 16; and the
 *       ext_v1 / mat_v1 forms, which no pre-forms codec matches, checked for
 *       byte-exact round trip against their v2 siblings;
 *   (c) corruption: byte flips, truncations and stamp forgeries of a sample of
 *       (a) and (b).
 */

#define _GNU_SOURCE
#include "rscache.h"
#include "rscache_revs.h"
#include "rscache_alloc.h"
#include "rscache_test.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/* ======================================================= the oracle, renamed === */

static const uint8_t* g_oracle_base = NULL;
static int g_oracle_size = 0;
static int g_oracle_oob = 0;

static int
oracle_in_bounds(
    const uint8_t* data,
    int offset,
    int width)
{
    if( data != g_oracle_base )
        return 1;
    if( offset < 0 || offset + width > g_oracle_size )
    {
        g_oracle_oob = 1;
        return 0;
    }
    return 1;
}

static int
oracle_g1(
    const uint8_t* data,
    int* offset)
{
    if( !oracle_in_bounds(data, *offset, 1) )
    {
        *offset += 1;
        return 0;
    }
    return RSCache_BufferG1_at(data, offset);
}

static int
oracle_g2(
    const uint8_t* data,
    int* offset)
{
    if( !oracle_in_bounds(data, *offset, 2) )
    {
        *offset += 2;
        return 0;
    }
    return RSCache_BufferG2_12_at(data, offset);
}

static int
oracle_g4(
    const uint8_t* data,
    int* offset)
{
    if( !oracle_in_bounds(data, *offset, 4) )
    {
        *offset += 4;
        return 0;
    }
    return RSCache_BufferG4_1234_at(data, offset);
}

static int
oracle_gsmart(
    const uint8_t* data,
    int* offset)
{
    /* A shortsmart is one or two bytes; its first byte says which. */
    if( !oracle_in_bounds(data, *offset, 1) )
    {
        *offset += 1;
        return 0;
    }
    if( data[*offset] >= 128 && !oracle_in_bounds(data, *offset, 2) )
    {
        *offset += 2;
        return 0;
    }
    return RSCache_BufferGsmart1or2s_at(data, offset);
}

#define RSCache_BufferG1_at oracle_g1
#define RSCache_BufferG2_12_at oracle_g2
#define RSCache_BufferG4_1234_at oracle_g4
#define RSCache_BufferGsmart1or2s_at oracle_gsmart

#define RSCache_ModelBonesNewDecode Oracle_ModelBonesNewDecode
#define RSCache_ModelNewFromArchive Oracle_ModelNewFromArchive
#define RSCache_ModelNewFromDatArchive Oracle_ModelNewFromDatArchive
#define RSCache_ModelNewDecode Oracle_ModelNewDecode
#define RSCache_ModelProvenanceFree Oracle_ModelProvenanceFree
#define RSCache_ModelNewDecodeProvenance Oracle_ModelNewDecodeProvenance
#define RSCache_ModelEncodeBound Oracle_ModelEncodeBound
#define RSCache_ModelEncodeFormat Oracle_ModelEncodeFormat
#define RSCache_ModelCodecVersion Oracle_ModelCodecVersion
#define RSCache_ModelEncode Oracle_ModelEncode
#define RSCache_ModelNewCopy Oracle_ModelNewCopy
#define RSCache_ModelNewMerge Oracle_ModelNewMerge
#define RSCache_ModelBonesFree Oracle_ModelBonesFree
#define RSCache_ModelFree Oracle_ModelFree

struct RSCache_ModelBones* Oracle_ModelBonesNewDecode(const uint8_t*, int);
struct RSCache_Model* Oracle_ModelNewFromArchive(struct RSCache_Dat2DiskArchive*, int);
struct RSCache_Model* Oracle_ModelNewFromDatArchive(struct RSCache_Dat2DiskArchive*, int);
struct RSCache_Model* Oracle_ModelNewDecode(uint8_t*, int);
void Oracle_ModelProvenanceFree(struct RSCache_ModelProvenance*);
struct RSCache_Model*
Oracle_ModelNewDecodeProvenance(uint8_t*, int, struct RSCache_ModelProvenance**);
uint32_t Oracle_ModelEncodeBound(const struct RSCache_Model*, const struct RSCache_ModelProvenance*);
uint32_t Oracle_ModelEncodeFormat(
    const struct RSCache_Model*,
    const struct RSCache_ModelProvenance*,
    int,
    uint8_t*,
    uint32_t);
int Oracle_ModelCodecVersion(const struct RSCache*);
uint32_t Oracle_ModelEncode(
    const struct RSCache*,
    const struct RSCache_Model*,
    const struct RSCache_ModelProvenance*,
    uint8_t*,
    uint32_t);
struct RSCache_Model* Oracle_ModelNewCopy(struct RSCache_Model*);
struct RSCache_Model* Oracle_ModelNewMerge(struct RSCache_Model**, int);
void Oracle_ModelBonesFree(struct RSCache_ModelBones*);
void Oracle_ModelFree(struct RSCache_Model*);

/* The oracle is verbatim, warts included: its RSCache_ModelFree carries the
 * misleading indentation the library has since fixed. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include "test_model_forms_oracle.inc"
#pragma GCC diagnostic pop

#undef RSCache_BufferG1_at
#undef RSCache_BufferG2_12_at
#undef RSCache_BufferG4_1234_at
#undef RSCache_BufferGsmart1or2s_at
#undef RSCache_ModelBonesNewDecode
#undef RSCache_ModelNewFromArchive
#undef RSCache_ModelNewFromDatArchive
#undef RSCache_ModelNewDecode
#undef RSCache_ModelProvenanceFree
#undef RSCache_ModelNewDecodeProvenance
#undef RSCache_ModelEncodeBound
#undef RSCache_ModelEncodeFormat
#undef RSCache_ModelCodecVersion
#undef RSCache_ModelEncode
#undef RSCache_ModelNewCopy
#undef RSCache_ModelNewMerge
#undef RSCache_ModelBonesFree
#undef RSCache_ModelFree

/* ============================================================== the records === */

/* A record is a sequence of (tag, length, bytes) fields. Comparing two records
 * byte for byte compares everything; on a mismatch the walk below names the
 * first field that differs. */
struct rec
{
    uint8_t* data;
    size_t size;
    size_t cap;
};

static void
rec_bytes(
    struct rec* r,
    const void* p,
    size_t n)
{
    if( r->size + n > r->cap )
    {
        size_t cap = r->cap ? r->cap : 4096;
        while( cap < r->size + n )
            cap *= 2;
        r->data = realloc(r->data, cap);
        assert(r->data);
        r->cap = cap;
    }
    if( n )
        memcpy(r->data + r->size, p, n);
    r->size += n;
}

/* `p == NULL` is recorded distinctly from an empty array. */
static void
rec_field(
    struct rec* r,
    const char* tag,
    const void* p,
    size_t n)
{
    uint8_t len = (uint8_t)strlen(tag);
    rec_bytes(r, &len, 1);
    rec_bytes(r, tag, len);
    int64_t size = p ? (int64_t)n : -1;
    rec_bytes(r, &size, sizeof(size));
    if( p )
        rec_bytes(r, p, n);
}

static void
rec_int(
    struct rec* r,
    const char* tag,
    long long v)
{
    int64_t x = v;
    rec_field(r, tag, &x, sizeof(x));
}

static void
rec_free(struct rec* r)
{
    free(r->data);
    memset(r, 0, sizeof(*r));
}

#define REC_ARRAY(r, tag, p, count) \
    rec_field((r), (tag), (p), (p) ? (size_t)(count) * sizeof(*(p)) : 0)

static void
rec_model(
    struct rec* r,
    const struct RSCache_Model* m)
{
    /* null-sentinel: NULL is "the decoder rejected the file", recorded as such */
    if( !m )
    {
        rec_int(r, "model", 0);
        return;
    }
    rec_int(r, "model", 1);
    int vc = m->vertex_count > 0 ? m->vertex_count : 0;
    int fc = m->face_count > 0 ? m->face_count : 0;
    int tc = m->textured_face_count > 0 ? m->textured_face_count : 0;
    rec_int(r, "vertex_count", m->vertex_count);
    rec_int(r, "face_count", m->face_count);
    rec_int(r, "textured_face_count", m->textured_face_count);
    REC_ARRAY(r, "vertices_x", m->vertices_x, vc);
    REC_ARRAY(r, "vertices_y", m->vertices_y, vc);
    REC_ARRAY(r, "vertices_z", m->vertices_z, vc);
    REC_ARRAY(r, "vertex_bone_map", m->vertex_bone_map, vc);
    REC_ARRAY(r, "face_bone_map", m->face_bone_map, fc);
    REC_ARRAY(r, "face_indices_a", m->face_indices_a, fc);
    REC_ARRAY(r, "face_indices_b", m->face_indices_b, fc);
    REC_ARRAY(r, "face_indices_c", m->face_indices_c, fc);
    REC_ARRAY(r, "face_alphas", m->face_alphas, fc);
    REC_ARRAY(r, "face_infos", m->face_infos, fc);
    REC_ARRAY(r, "face_priorities", m->face_priorities, fc);
    REC_ARRAY(r, "face_colors", m->face_colors, fc);
    rec_int(r, "model_priority", m->model_priority);
    REC_ARRAY(r, "textured_p", m->textured_p_coordinate, tc);
    REC_ARRAY(r, "textured_m", m->textured_m_coordinate, tc);
    REC_ARRAY(r, "textured_n", m->textured_n_coordinate, tc);
    REC_ARRAY(r, "face_textures", m->face_textures, fc);
    REC_ARRAY(r, "face_texture_coords", m->face_texture_coords, fc);
    REC_ARRAY(r, "texture_render_types", m->texture_render_types, tc);
    REC_ARRAY(r, "texture_scale_x", m->texture_scale_x, tc);
    REC_ARRAY(r, "texture_scale_y", m->texture_scale_y, tc);
    REC_ARRAY(r, "texture_scale_z", m->texture_scale_z, tc);
    REC_ARRAY(r, "texture_rotation", m->texture_rotation, tc);
    REC_ARRAY(r, "texture_direction", m->texture_direction, tc);
    REC_ARRAY(r, "texture_speed", m->texture_speed, tc);
    REC_ARRAY(r, "texture_trans_u", m->texture_trans_u, tc);
    REC_ARRAY(r, "texture_trans_v", m->texture_trans_v, tc);
    rec_int(r, "rotated", m->rotated);
    rec_int(r, "format_version", m->format_version);
    rec_int(r, "animaya_vertex_count", m->animaya_vertex_count);
    int avc = m->animaya_vertex_count > 0 ? m->animaya_vertex_count : 0;
    REC_ARRAY(r, "animaya_group_counts", m->animaya_group_counts, avc);
    rec_int(r, "animaya_groups_present", m->animaya_groups != NULL);
    rec_int(r, "animaya_scales_present", m->animaya_scales != NULL);
    for( int i = 0; m->animaya_group_counts && i < avc; i++ )
    {
        int n = m->animaya_group_counts[i];
        if( m->animaya_groups )
            REC_ARRAY(r, "animaya_groups[i]", m->animaya_groups[i], n);
        if( m->animaya_scales )
            REC_ARRAY(r, "animaya_scales[i]", m->animaya_scales[i], n);
    }
    REC_ARRAY(r, "face_z_offsets", m->face_z_offsets, fc);
}

/* `form` is deliberately not recorded: the oracle predates it. */
static void
rec_prov(
    struct rec* r,
    const struct RSCache_ModelProvenance* p)
{
    /* null-sentinel: NULL is "no provenance came back", recorded as such */
    if( !p )
    {
        rec_int(r, "prov", 0);
        return;
    }
    rec_int(r, "prov", 1);
    rec_int(r, "prov.format", p->format);
    rec_int(r, "prov.header_flag_count", p->header_flag_count);
    rec_field(r, "prov.header_flags", p->header_flags, (size_t)p->header_flag_count);
    rec_int(r, "prov.vertex_count", p->vertex_count);
    rec_int(r, "prov.face_count", p->face_count);
    rec_int(r, "prov.textured_face_count", p->textured_face_count);
    int fc = p->face_count > 0 ? p->face_count : 0;
    REC_ARRAY(r, "prov.face_index_types", p->face_index_types, fc);
    REC_ARRAY(r, "prov.face_info_bytes", p->face_info_bytes, fc);
    rec_int(r, "prov.tail_size", p->tail_size);
    REC_ARRAY(r, "prov.tail", p->tail, p->tail_size > 0 ? p->tail_size : 0);
}

/** Name the first field at which two records part. */
static void
rec_diff(
    const struct rec* a,
    const struct rec* b,
    char* out,
    size_t out_size)
{
    size_t i = 0;
    while( i < a->size && i < b->size )
    {
        uint8_t len = a->data[i];
        char tag[256];
        memcpy(tag, a->data + i + 1, len);
        tag[len] = 0;
        int64_t sa, sb;
        memcpy(&sa, a->data + i + 1 + len, sizeof(sa));
        if( i + 1 + len + sizeof(sb) > b->size )
            break;
        memcpy(&sb, b->data + i + 1 + len, sizeof(sb));
        size_t na = 1 + len + sizeof(sa) + (sa > 0 ? (size_t)sa : 0);
        size_t nb = 1 + len + sizeof(sb) + (sb > 0 ? (size_t)sb : 0);
        if( na != nb || i + na > b->size || memcmp(a->data + i, b->data + i, na) != 0 )
        {
            snprintf(out, out_size, "%s (old len %lld, new len %lld)", tag, (long long)sa, (long long)sb);
            return;
        }
        i += na;
    }
    snprintf(out, out_size, "record lengths differ (%zu vs %zu)", a->size, b->size);
}

/* ============================================================== the profiles === */

static struct RSCache g_lc254;
static struct RSCache g_osrs184;
static struct RSCache g_osrs230;
static struct RSCache g_osrs239;
static struct RSCache g_rs643;

/* The profiles whose no-provenance RSCache_ModelEncode is compared old vs new.
 * osrs230 is excluded on purpose: it authors ext_v1 now (no faceZOffsets gate),
 * the old code wrote V2 with the gate -- checked separately. */
static const struct RSCache* g_encode_profiles[4];

/* ================================================================ one record === */

/**
 * Everything one codec does with `data`: decode with provenance, re-encode
 * through it, encode without it in each format, and encode through profiles.
 * `old` selects the oracle.
 */
static void
record_codec(
    struct rec* r,
    uint8_t* data,
    int size,
    int old)
{
    struct RSCache_ModelProvenance* prov = NULL;
    struct RSCache_Model* m = old ? Oracle_ModelNewDecodeProvenance(data, size, &prov)
                                  : RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, data, size, &prov);
    rec_model(r, m);
    rec_prov(r, prov);
    if( !m )
        return;

    uint32_t cap = (old ? Oracle_ModelEncodeBound(m, prov) : RSCache_ModelEncodeBound(m, prov)) +
                   (uint32_t)size + 64u;
    uint8_t* out = malloc(cap);
    assert(out);

    uint32_t n = old ? Oracle_ModelEncodeFormat(m, prov, prov->format, out, cap)
                     : RSCache_ModelEncodeFormat(m, prov, prov->format, out, cap);
    rec_field(r, "encode(prov)", out, n);

    for( int f = RSCACHE_MODEL_FORMAT_OB2; f <= RSCACHE_MODEL_FORMAT_V3; f++ )
    {
        n = old ? Oracle_ModelEncodeFormat(m, NULL, f, out, cap)
                : RSCache_ModelEncodeFormat(m, NULL, f, out, cap);
        rec_field(r, "encode(no prov, format)", out, n);
    }
    for( int i = 0; i < 4; i++ )
    {
        n = old ? Oracle_ModelEncode(g_encode_profiles[i], m, NULL, out, cap)
                : RSCache_ModelEncode(g_encode_profiles[i], m, NULL, out, cap);
        rec_field(r, "encode(profile, no prov)", out, n);
    }
    n = old ? Oracle_ModelEncode(&g_lc254, m, prov, out, cap)
            : RSCache_ModelEncode(&g_lc254, m, prov, out, cap);
    rec_field(r, "encode(profile, prov)", out, n);

    free(out);
    if( old )
    {
        Oracle_ModelFree(m);
        Oracle_ModelProvenanceFree(prov);
    }
    else
    {
        RSCache_ModelFree(m);
        RSCache_ModelProvenanceFree(prov);
    }
}

/*
 * The oracle child's allocator: every block ends flush against a PROT_NONE
 * page, so the old decoders' reads past one of their own arrays (a texture
 * coordinate index past the triangles, say) fault instead of reading the
 * malloc slack. Child-only; never installed in the parent.
 */
struct guard_head
{
    void* map;
    size_t map_size;
    size_t size;
};

static void*
guard_malloc(
    size_t size,
    void* user)
{
    (void)user;
    long page = sysconf(_SC_PAGESIZE);
    size_t need = size + sizeof(struct guard_head);
    size_t span = (need + (size_t)page - 1) / (size_t)page * (size_t)page;
    uint8_t* map = mmap(NULL, span + (size_t)page, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if( map == MAP_FAILED )
        return NULL;
    mprotect(map + span, (size_t)page, PROT_NONE);
    uint8_t* block = map + span - size;
    struct guard_head head = { map, span + (size_t)page, size };
    memcpy(block - sizeof(head), &head, sizeof(head));
    return block;
}

static void
guard_free(
    void* ptr,
    void* user)
{
    (void)user;
    if( !ptr )
        return;
    struct guard_head head;
    memcpy(&head, (uint8_t*)ptr - sizeof(head), sizeof(head));
    munmap(head.map, head.map_size);
}

static void*
guard_calloc(
    size_t count,
    size_t size,
    void* user)
{
    void* p = guard_malloc(count * size, user);
    if( p )
        memset(p, 0, count * size);
    return p;
}

static void*
guard_realloc(
    void* ptr,
    size_t size,
    void* user)
{
    void* p = guard_malloc(size, user);
    if( p && ptr )
    {
        struct guard_head head;
        memcpy(&head, (uint8_t*)ptr - sizeof(head), sizeof(head));
        memcpy(p, ptr, head.size < size ? head.size : size);
        guard_free(ptr, user);
    }
    return p;
}

static const struct RSCache_Allocator g_guard_allocator = {
    guard_malloc, guard_calloc, guard_realloc, guard_free, NULL
};

enum old_outcome
{
    OLD_MODEL,
    OLD_NULL,
    OLD_UB
};

/** Run the oracle on `data` in a child; fill `r` with its record. `ob2_only`:
 *  the record is just the old OB2 decoder's model and provenance (no stamp
 *  dispatch, no face-alpha fill) -- what the OB2 retry would have produced. */
static enum old_outcome
record_old(
    struct rec* r,
    const uint8_t* data,
    int size,
    char* why,
    size_t why_size,
    int ob2_only)
{
    int fds[2];
    if( pipe(fds) != 0 )
    {
        perror("pipe");
        exit(2);
    }
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if( pid < 0 )
    {
        perror("fork");
        exit(2);
    }
    if( pid == 0 )
    {
        close(fds[0]);
        /* The old decoders may crash; the sanitizers' reports would only be
         * noise here -- the outcome is what is compared. */
        int devnull = open("/dev/null", O_WRONLY);
        if( devnull >= 0 )
            dup2(devnull, 2);

        /* Input at the very end of a page, a PROT_NONE page after it, so an
         * unwrapped overread (model_read_medium, prov_bytes) faults. */
        long page = sysconf(_SC_PAGESIZE);
        size_t span = ((size_t)size + (size_t)page - 1) / (size_t)page * (size_t)page;
        if( span == 0 )
            span = (size_t)page;
        uint8_t* map = mmap(NULL, span + (size_t)page, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if( map == MAP_FAILED )
            _exit(3);
        mprotect(map + span, (size_t)page, PROT_NONE);
        uint8_t* in = map + span - (size_t)size;
        memcpy(in, data, (size_t)size);

        RSCache_SetAllocator(&g_guard_allocator);
        g_oracle_base = in;
        g_oracle_size = size;
        g_oracle_oob = 0;
        struct rec mine = { 0 };
        if( ob2_only )
        {
            struct RSCache_ModelProvenance* p = calloc(1, sizeof(*p));
            assert(p);
            struct RSCache_Model* m = decode_ob2(in, size, p);
            rec_model(&mine, m);
            rec_prov(&mine, m ? p : NULL);
        }
        else
        {
            record_codec(&mine, in, size, 1);
        }
        uint8_t status = g_oracle_oob ? 2 : 0;
        if( write(fds[1], &status, 1) != 1 )
            _exit(4);
        size_t off = 0;
        while( off < mine.size )
        {
            ssize_t w = write(fds[1], mine.data + off, mine.size - off);
            if( w <= 0 )
                _exit(4);
            off += (size_t)w;
        }
        close(fds[1]);
        /* _exit: no atexit handlers, no leak report for the oracle's leaks. */
        _exit(0);
    }

    close(fds[1]);
    uint8_t status = 0xFF;
    int have_status = 0;
    uint8_t buf[65536];
    for( ;; )
    {
        ssize_t got = read(fds[0], buf, sizeof(buf));
        if( got < 0 && errno == EINTR )
            continue;
        if( got <= 0 )
            break;
        size_t from = 0;
        if( !have_status )
        {
            status = buf[0];
            have_status = 1;
            from = 1;
        }
        rec_bytes(r, buf + from, (size_t)got - from);
    }
    close(fds[0]);
    int ws = 0;
    while( waitpid(pid, &ws, 0) < 0 && errno == EINTR )
        ;
    if( WIFSIGNALED(ws) )
    {
        snprintf(why, why_size, "old code died, signal %d", WTERMSIG(ws));
        return OLD_UB;
    }
    if( !WIFEXITED(ws) || WEXITSTATUS(ws) != 0 || !have_status )
    {
        snprintf(why, why_size, "old code exited %d (sanitizer report?)", WEXITSTATUS(ws));
        return OLD_UB;
    }
    if( status == 2 )
    {
        snprintf(why, why_size, "old code read outside the input");
        return OLD_UB;
    }
    /* The record leads with the "model" field: 1 or 0. */
    int64_t present = 0;
    memcpy(&present, r->data + 1 + 5 + sizeof(int64_t), sizeof(present));
    return present ? OLD_MODEL : OLD_NULL;
}

/* =============================================================== comparison === */

struct tally
{
    int inputs;
    int old_model;
    int old_null;
    int old_ub;
    int agree;
    int disagree;
    int byte_exact;
    int ub_new_rejected;
    int ub_new_accepted;
    int ub_rescued;
};

static int g_verbose_budget = 20;

static struct RSCache_Model* form_decode(
    const struct RSCache_ModelForm* form,
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance** out_prov);

/** Compare old and new on one input; returns 1 if the new code accepted it. */
static int
compare_one(
    struct tally* t,
    const char* label,
    const uint8_t* data,
    int size,
    int require_byte_exact)
{
    t->inputs++;
    uint8_t* copy = malloc(size > 0 ? (size_t)size : 1);
    assert(copy);
    memcpy(copy, data, (size_t)size);

    struct rec old_rec = { 0 };
    struct rec new_rec = { 0 };
    char why[256] = "";
    enum old_outcome oc = record_old(&old_rec, data, size, why, sizeof(why), 0);
    record_codec(&new_rec, copy, size, 0);

    int new_accepted = 0;
    const char* new_form = "-";
    {
        struct RSCache_ModelProvenance* p = NULL;
        struct RSCache_Model* m = RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, copy, size, &p);
        new_accepted = m != NULL;
        if( p && p->form )
            new_form = p->form->name;
        RSCache_ModelFree(m);
        RSCache_ModelProvenanceFree(p);
    }

    /* The profile-driven decode reads the same set for OSRS (and, for an
     * unstamped file, for dat1) as the sniffing set: same answer. */
    {
        struct RSCache_ModelProvenance* p1 = NULL;
        struct RSCache_ModelProvenance* p2 = NULL;
        struct RSCache_Model* m1 = RSCache_ModelNewDecodeProfileProvenance(&g_osrs239, copy, size, &p1);
        struct RSCache_Model* m2 = RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, copy, size, &p2);
        struct rec r1 = { 0 }, r2 = { 0 };
        rec_model(&r1, m1);
        rec_prov(&r1, p1);
        rec_model(&r2, m2);
        rec_prov(&r2, p2);
        RSCACHE_CHECK(r1.size == r2.size && memcmp(r1.data, r2.data, r1.size) == 0);
        int stamped = size >= 2 && copy[size - 2] == 0xFF &&
                      (copy[size - 1] == 0xFF || copy[size - 1] == 0xFE || copy[size - 1] == 0xFD);
        if( !stamped )
        {
            struct RSCache_ModelProvenance* p3 = NULL;
            struct RSCache_Model* m3 =
                RSCache_ModelNewDecodeProfileProvenance(&g_lc254, copy, size, &p3);
            struct rec r3 = { 0 };
            rec_model(&r3, m3);
            rec_prov(&r3, p3);
            RSCACHE_CHECK(r3.size == r2.size && memcmp(r3.data, r2.data, r3.size) == 0);
            rec_free(&r3);
            RSCache_ModelFree(m3);
            RSCache_ModelProvenanceFree(p3);
        }
        rec_free(&r1);
        rec_free(&r2);
        RSCache_ModelFree(m1);
        RSCache_ModelProvenanceFree(p1);
        RSCache_ModelFree(m2);
        RSCache_ModelProvenanceFree(p2);
    }

    if( oc == OLD_UB )
    {
        t->old_ub++;
        rscache_test_checks++;
        /* The one way the new code may accept what the old code could not read:
         * the stamped form rejects (the old stamped decoder ran off the input),
         * and the OB2 retry -- dead code before, since the old stamped decoders
         * never returned NULL -- decodes the file. Then the result must be what
         * the old OB2 decoder makes of the same bytes. */
        int rescued = 0;
        int stamp = RSCACHE_MODEL_STAMP_NONE;
        if( size >= 2 && copy[size - 2] == 0xFF )
            stamp = copy[size - 1] == 0xFF   ? RSCACHE_MODEL_STAMP_FFFF
                    : copy[size - 1] == 0xFE ? RSCACHE_MODEL_STAMP_FFFE
                    : copy[size - 1] == 0xFD ? RSCACHE_MODEL_STAMP_FFFD
                                             : RSCACHE_MODEL_STAMP_NONE;
        if( new_accepted && stamp != RSCACHE_MODEL_STAMP_NONE )
        {
            const struct RSCache_ModelForm* stamped =
                RSCACHE_MODEL_SET_SNIFF.by_stamp[stamp];
            struct RSCache_Model* sm = stamped->new_decode(copy, size, NULL);
            if( !sm )
            {
                struct rec o = { 0 }, n = { 0 };
                char why2[256] = "";
                enum old_outcome o2 = record_old(&o, data, size, why2, sizeof(why2), 1);
                struct RSCache_ModelProvenance* p = NULL;
                struct RSCache_Model* m = form_decode(&RSCACHE_MODEL_FORM_OB2_V1, copy, size, &p);
                rec_model(&n, m);
                rec_prov(&n, p);
                rescued = o2 == OLD_MODEL && o.size == n.size && memcmp(o.data, n.data, o.size) == 0;
                RSCache_ModelFree(m);
                RSCache_ModelProvenanceFree(p);
                rec_free(&o);
                rec_free(&n);
            }
            RSCache_ModelFree(sm);
        }
        if( strncmp(label, "random", 6) == 0 && g_verbose_budget-- > 0 )
            printf("   NOTE %s: the old encoder wrote a file the old decoder cannot read (%s); "
                   "new %s\n", label, why, new_accepted ? "accepts" : "rejects");
        if( rescued )
        {
            t->ub_rescued++;
        }
        else if( new_accepted )
        {
            t->ub_new_accepted++;
            if( g_verbose_budget-- > 0 )
                printf("   NOTE %s: %s, but the new code accepted it (as %s)\n", label, why, new_form);
        }
        else
        {
            t->ub_new_rejected++;
        }
    }
    else
    {
        if( oc == OLD_MODEL )
            t->old_model++;
        else
            t->old_null++;
        rscache_test_checks++;
        if( old_rec.size == new_rec.size && memcmp(old_rec.data, new_rec.data, old_rec.size) == 0 )
        {
            t->agree++;
        }
        else
        {
            t->disagree++;
            rscache_test_failures++;
            char diff[512];
            rec_diff(&old_rec, &new_rec, diff, sizeof(diff));
            /* MODEL_FORMS_DUMP=<dir>: keep the input for a closer look. */
            const char* dump = getenv("MODEL_FORMS_DUMP");
            if( dump )
            {
                char path[512];
                snprintf(path, sizeof(path), "%s/disagree_%d.bin", dump, t->inputs);
                FILE* f = fopen(path, "wb");
                if( f )
                {
                    fwrite(copy, 1, (size_t)size, f);
                    fclose(f);
                }
            }
            if( g_verbose_budget-- > 0 )
                printf("   FAIL %s (size %d): old and new differ at %s; new decoded as %s, stamp %02x%02x\n", label, size, diff, new_form, size >= 2 ? copy[size - 2] : 0, size >= 2 ? copy[size - 1] : 0);
        }
    }

    if( require_byte_exact && new_accepted )
    {
        struct RSCache_ModelProvenance* prov = NULL;
        struct RSCache_Model* m = RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, copy, size, &prov);
        uint32_t cap = RSCache_ModelEncodeBound(m, prov) + 64u;
        uint8_t* out = malloc(cap);
        assert(out);
        uint32_t n = RSCache_ModelEncode(&g_lc254, m, prov, out, cap);
        int exact = n == (uint32_t)size && memcmp(out, copy, (size_t)size) == 0;
        RSCACHE_CHECK(exact);
        if( exact )
            t->byte_exact++;
        free(out);
        RSCache_ModelFree(m);
        RSCache_ModelProvenanceFree(prov);
    }

    rec_free(&old_rec);
    rec_free(&new_rec);
    free(copy);
    return new_accepted;
}

static void
tally_print(
    const char* name,
    const struct tally* t)
{
    printf(
        "   %s: %d inputs; old: %d model, %d null, %d UB | agree %d, disagree %d | "
        "UB: new rejected %d, rescued by the OB2 retry %d, new accepted %d | byte-exact %d\n",
        name, t->inputs, t->old_model, t->old_null, t->old_ub, t->agree, t->disagree,
        t->ub_new_rejected, t->ub_rescued, t->ub_new_accepted, t->byte_exact);
}

/* ========================================================== sample corpus === */

struct sample
{
    uint8_t* data;
    int size;
};

static struct sample* g_samples = NULL;
static int g_sample_count = 0;
static int g_sample_cap = 0;

static void
sample_keep(
    const uint8_t* data,
    int size)
{
    if( g_sample_count == g_sample_cap )
    {
        g_sample_cap = g_sample_cap ? g_sample_cap * 2 : 256;
        g_samples = realloc(g_samples, (size_t)g_sample_cap * sizeof(*g_samples));
        assert(g_samples);
    }
    g_samples[g_sample_count].data = malloc((size_t)size);
    assert(g_samples[g_sample_count].data);
    memcpy(g_samples[g_sample_count].data, data, (size_t)size);
    g_samples[g_sample_count].size = size;
    g_sample_count++;
}

/* ====================================================================== rng === */

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;

static uint32_t
rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 11);
}

static int
rnd_range(
    int lo,
    int hi)
{
    return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}

/* ========================================================== (a) lostcity === */

static void
part_a(const char* dir)
{
    RSCACHE_TEST_GROUP("(a) every model in the dat1 cache: old == new, byte-exact");
    struct RSCache_Dat1Disk* disk = dir ? RSCache_Dat1DiskNewFromDirectory(dir) : NULL;
    if( !disk )
    {
        printf("   SKIP: no dat1 cache at %s\n", dir ? dir : "(none)");
        return;
    }
    struct tally t = { 0 };
    char label[64];
    for( int id = 0; id < 4096; id++ )
    {
        struct RSCache_Dat1DiskArchive* a = RSCache_Dat1DiskArchiveNewLoad(disk, 1, id);
        if( !a )
            continue;
        if( a->data_size > 0 )
        {
            snprintf(label, sizeof(label), "model %d", id);
            compare_one(&t, label, (const uint8_t*)a->data, a->data_size, 1);
            if( id % 9 == 0 )
                sample_keep((const uint8_t*)a->data, a->data_size);
        }
        RSCache_Dat1DiskArchiveFree(a);
    }
    RSCache_Dat1DiskFree(disk);
    tally_print("lostcity", &t);
    RSCACHE_CHECK(t.inputs > 0);
    RSCACHE_CHECK_EQ(t.old_model, t.inputs);
    RSCACHE_CHECK_EQ(t.byte_exact, t.inputs);
}

/* =========================================================== (b) random === */

static void*
gen_alloc(size_t n)
{
    void* p = RSCACHE_CALLOC(n ? n : 1, 1);
    assert(p);
    return p;
}

/**
 * A model the old encoder can be asked to write in `format`. Nothing here has to
 * be meaningful: the bytes the old encoder produces are what both decoders are
 * then compared on.
 */
static struct RSCache_Model*
gen_model(
    int format,
    int complex_textures)
{
    struct RSCache_Model* m = gen_alloc(sizeof(*m));
    int vc = rnd_range(1, 40);
    int fc = rnd_range(0, 9) == 0 ? 0 : rnd_range(1, 40);
    int ob3_family = format == RSCACHE_MODEL_FORMAT_OB3 || format == RSCACHE_MODEL_FORMAT_V3;
    int animaya_family = format == RSCACHE_MODEL_FORMAT_V2 || format == RSCACHE_MODEL_FORMAT_V3;

    m->vertex_count = vc;
    m->face_count = fc;
    m->vertices_x = gen_alloc((size_t)vc * sizeof(int));
    m->vertices_y = gen_alloc((size_t)vc * sizeof(int));
    m->vertices_z = gen_alloc((size_t)vc * sizeof(int));
    for( int i = 0; i < vc; i++ )
    {
        m->vertices_x[i] = rnd_range(-400, 400);
        m->vertices_y[i] = rnd_range(-400, 400);
        m->vertices_z[i] = rnd_range(-400, 400);
    }
    if( rnd() % 2 )
    {
        m->vertex_bone_map = gen_alloc((size_t)vc);
        for( int i = 0; i < vc; i++ )
            m->vertex_bone_map[i] = (uint8_t)rnd();
    }

    m->face_indices_a = gen_alloc((size_t)fc * sizeof(int) + 1);
    m->face_indices_b = gen_alloc((size_t)fc * sizeof(int) + 1);
    m->face_indices_c = gen_alloc((size_t)fc * sizeof(int) + 1);
    m->face_colors = gen_alloc((size_t)fc * sizeof(uint16_t) + 1);
    for( int i = 0; i < fc; i++ )
    {
        m->face_indices_a[i] = rnd_range(0, vc - 1);
        m->face_indices_b[i] = rnd_range(0, vc - 1);
        m->face_indices_c[i] = rnd_range(0, vc - 1);
        m->face_colors[i] = (uint16_t)rnd();
    }
    if( fc > 0 && rnd() % 2 )
    {
        m->face_infos = gen_alloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_infos[i] = (uint8_t)(rnd() % 4);
    }
    int prio = rnd() % 3;
    m->model_priority = (uint8_t)rnd_range(0, 11);
    if( fc > 0 && prio == 1 )
    {
        m->face_priorities = gen_alloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_priorities[i] = (uint8_t)rnd_range(0, 11);
    }
    else if( fc > 0 && prio == 2 )
    {
        m->face_priorities = gen_alloc((size_t)fc);
        memset(m->face_priorities, m->model_priority, (size_t)fc);
    }
    if( fc > 0 && rnd() % 3 == 0 )
    {
        m->face_bone_map = gen_alloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_bone_map[i] = (uint8_t)rnd();
    }
    if( fc > 0 && rnd() % 2 )
    {
        m->face_alphas = gen_alloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_alphas[i] = (uint8_t)rnd();
        m->face_alphas[0] |= 1;
    }

    if( fc > 0 && (complex_textures || rnd() % 2) )
    {
        int tc = rnd_range(1, 5);
        m->textured_face_count = tc;
        m->textured_p_coordinate = gen_alloc((size_t)tc * sizeof(uint16_t));
        m->textured_m_coordinate = gen_alloc((size_t)tc * sizeof(uint16_t));
        m->textured_n_coordinate = gen_alloc((size_t)tc * sizeof(uint16_t));
        for( int k = 0; k < tc; k++ )
        {
            m->textured_p_coordinate[k] = (uint16_t)rnd_range(0, vc - 1);
            m->textured_m_coordinate[k] = (uint16_t)rnd_range(0, vc - 1);
            m->textured_n_coordinate[k] = (uint16_t)rnd_range(0, vc - 1);
        }
        if( ob3_family )
        {
            m->texture_render_types = gen_alloc((size_t)tc);
            for( int k = 0; k < tc; k++ )
                m->texture_render_types[k] = complex_textures ? (uint8_t)rnd_range(0, 3) : 0;
        }
        m->face_textures = gen_alloc((size_t)fc * sizeof(int16_t));
        m->face_texture_coords = gen_alloc((size_t)fc * sizeof(int16_t));
        for( int i = 0; i < fc; i++ )
        {
            m->face_textures[i] = rnd() % 3 == 0 ? (int16_t)rnd_range(0, 120) : -1;
            m->face_texture_coords[i] = -1;
        }
        m->face_textures[0] = (int16_t)rnd_range(0, 120);
        for( int i = 0; i < fc; i++ )
        {
            if( m->face_textures[i] != -1 && rnd() % 4 != 0 )
                m->face_texture_coords[i] = (int16_t)rnd_range(0, tc - 1);
        }
        if( m->face_texture_coords[0] == -1 && rnd() % 2 )
            m->face_texture_coords[0] = 0;
    }

    if( animaya_family && rnd() % 2 )
    {
        m->animaya_vertex_count = vc;
        m->animaya_group_counts = gen_alloc((size_t)vc);
        m->animaya_groups = gen_alloc((size_t)vc * sizeof(uint8_t*));
        m->animaya_scales = gen_alloc((size_t)vc * sizeof(uint8_t*));
        for( int i = 0; i < vc; i++ )
        {
            int n = rnd_range(0, 3);
            m->animaya_group_counts[i] = (uint8_t)n;
            m->animaya_groups[i] = gen_alloc((size_t)n);
            m->animaya_scales[i] = gen_alloc((size_t)n);
            for( int j = 0; j < n; j++ )
            {
                m->animaya_groups[i][j] = (uint8_t)rnd();
                m->animaya_scales[i][j] = (uint8_t)rnd();
            }
        }
    }
    if( animaya_family && fc > 0 && rnd() % 2 )
    {
        m->face_z_offsets = gen_alloc((size_t)fc);
        for( int i = 0; i < fc; i++ )
            m->face_z_offsets[i] = (int8_t)rnd_range(-3, 3);
    }
    return m;
}

/**
 * A provenance that makes the old encoder write OB3/V3 complex mapping data:
 * header flags as the encoder would derive them (plus, for OB3, bit 3 and a
 * version byte), and a tail holding the complex/cube blocks the layout sizes,
 * the trailing flag block, and the version byte.
 */
static struct RSCache_ModelProvenance*
gen_complex_provenance(
    const struct RSCache_Model* m,
    int format,
    int version)
{
    struct RSCache_ModelProvenance* p = gen_alloc(sizeof(*p));
    p->format = format;
    p->vertex_count = m->vertex_count;
    p->face_count = m->face_count;
    p->textured_face_count = m->textured_face_count;
    int f = 0;
    p->header_flags[f++] = (uint8_t)((m->face_infos ? 1 : 0) | (version ? 8 : 0));
    p->header_flags[f++] = m->face_priorities ? 255 : m->model_priority;
    p->header_flags[f++] = m->face_alphas ? 1 : 0;
    p->header_flags[f++] = m->face_bone_map ? 1 : 0;
    p->header_flags[f++] = m->face_textures ? 1 : 0;
    p->header_flags[f++] = m->vertex_bone_map ? 1 : 0;
    if( format == RSCACHE_MODEL_FORMAT_V3 )
        p->header_flags[f++] = m->animaya_group_counts ? 1 : 0;
    p->header_flag_count = f;

    int complex = 0;
    int cube = 0;
    for( int k = 0; k < m->textured_face_count; k++ )
    {
        int t = m->texture_render_types ? m->texture_render_types[k] : 0;
        if( t >= 1 && t <= 3 )
            complex++;
        if( t == 2 )
            cube++;
    }
    int scale = version == 14 ? 7 : (version >= 15 ? 9 : 6);
    int mapping = format == RSCACHE_MODEL_FORMAT_OB3 ? complex * (6 + scale + 3) + cube * 2
                                                     : complex * 17 + cube * 2;
    int trailing = rnd() % 4 == 0;
    int size = mapping + 1 + (trailing ? 10 : 0) + (version ? 1 : 0);
    p->tail = gen_alloc((size_t)size);
    p->tail_size = size;
    int at = 0;
    for( ; at < mapping; at++ )
        p->tail[at] = (uint8_t)rnd();
    p->tail[at++] = (uint8_t)trailing;
    for( int i = 0; trailing && i < 10; i++ )
        p->tail[at++] = (uint8_t)rnd();
    if( version )
        p->tail[at++] = (uint8_t)version;
    assert(at == size);
    return p;
}

/** The record of one form's decode of `data` (model and provenance). */
static struct RSCache_Model*
form_decode(
    const struct RSCache_ModelForm* form,
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance** out_prov)
{
    struct RSCache_ModelProvenance* p = RSCACHE_CALLOC(1, sizeof(*p));
    assert(p);
    struct RSCache_Model* m = form->new_decode(data, size, p);
    if( !m )
    {
        RSCache_ModelProvenanceFree(p);
        p = NULL;
    }
    *out_prov = p;
    return m;
}

/**
 * ext_v1 against ext_v2 (and mat_v1 against mat_v2) on one stamped file: the v1
 * form accepts the same files, decodes the same model less face_z_offsets, and
 * re-encodes byte-exact through its own provenance (the faceZOffsets bytes ride
 * in its tail).
 */
static void
check_v1_sibling(
    const struct RSCache_ModelForm* v1,
    const struct RSCache_ModelForm* v2,
    const uint8_t* data,
    int size,
    int* exact)
{
    struct RSCache_ModelProvenance* p1 = NULL;
    struct RSCache_ModelProvenance* p2 = NULL;
    struct RSCache_Model* m1 = form_decode(v1, data, size, &p1);
    struct RSCache_Model* m2 = form_decode(v2, data, size, &p2);
    RSCACHE_CHECK((m1 != NULL) == (m2 != NULL));
    if( m1 && m2 )
    {
        int8_t* z = m2->face_z_offsets;
        m2->face_z_offsets = NULL;
        struct rec r1 = { 0 }, r2 = { 0 };
        rec_model(&r1, m1);
        rec_model(&r2, m2);
        m2->face_z_offsets = z;
        RSCACHE_CHECK(r1.size == r2.size && memcmp(r1.data, r2.data, r1.size) == 0);
        rec_free(&r1);
        rec_free(&r2);

        uint32_t cap = RSCache_ModelEncodeBound(m1, p1) + 64u;
        uint8_t* out = malloc(cap);
        assert(out);
        uint32_t n = v1->encode(m1, p1, out, cap);
        int ok = n == (uint32_t)size && memcmp(out, data, (size_t)size) == 0;
        RSCACHE_CHECK(ok);
        *exact += ok;
        free(out);
    }
    RSCache_ModelFree(m1);
    RSCache_ModelProvenanceFree(p1);
    RSCache_ModelFree(m2);
    RSCache_ModelProvenanceFree(p2);
}

static void
part_b(void)
{
    RSCACHE_TEST_GROUP("(b) random models through the old encoder: old == new");
    static const char* names[] = { "ob2", "ob3", "v2", "v3" };
    static const int versions[] = { 0, 1, 12, 13, 14, 15, 16 };
    struct tally t = { 0 };
    int refused[4] = { 0 };
    int written[4] = { 0 };
    int complex_written = 0;
    int v1_exact = 0;
    int v1_checked = 0;
    int author230_ok = 0;
    int author230_checked = 0;
    char label[96];

    for( int iter = 0; iter < 2400; iter++ )
    {
        int format = iter % 4;
        int ob3_family = format == RSCACHE_MODEL_FORMAT_OB3 || format == RSCACHE_MODEL_FORMAT_V3;
        int complex = ob3_family && rnd() % 3 == 0;
        struct RSCache_Model* m = gen_model(format, complex);
        struct RSCache_ModelProvenance* p = NULL;
        int version = 0;
        if( complex )
        {
            version = format == RSCACHE_MODEL_FORMAT_OB3 ? versions[rnd() % 7] : 0;
            p = gen_complex_provenance(m, format, version);
        }

        uint32_t cap = Oracle_ModelEncodeBound(m, p) + 64u;
        uint8_t* out = malloc(cap);
        assert(out);
        uint32_t n = Oracle_ModelEncodeFormat(m, p, format, out, cap);

        /* The forms' encoder, same model, same provenance: same bytes. */
        uint8_t* out_new = malloc(cap);
        assert(out_new);
        uint32_t n_new = RSCache_ModelEncodeFormat(m, p, format, out_new, cap);
        RSCACHE_CHECK_EQ(n_new, n);
        RSCACHE_CHECK(n_new != n || memcmp(out, out_new, n) == 0);

        if( n == 0 )
        {
            refused[format]++;
        }
        else
        {
            written[format]++;
            complex_written += complex;
            snprintf(label, sizeof(label), "random %s #%d%s v%d", names[format], iter,
                     complex ? " complex" : "", version);
            compare_one(&t, label, out, (int)n, 0);
            if( iter % 3 == 0 )
                sample_keep(out, (int)n);

            if( format == RSCACHE_MODEL_FORMAT_V2 )
            {
                v1_checked++;
                check_v1_sibling(&RSCACHE_MODEL_FORM_EXT_V1, &RSCACHE_MODEL_FORM_EXT_V2, out,
                                 (int)n, &v1_exact);
            }
            if( format == RSCACHE_MODEL_FORMAT_V3 )
            {
                v1_checked++;
                check_v1_sibling(&RSCACHE_MODEL_FORM_MAT_V1, &RSCACHE_MODEL_FORM_MAT_V2, out,
                                 (int)n, &v1_exact);
            }
        }

        /* osrs230 authors ext_v1: the V2 layout without the faceZOffsets gate.
         * (The old code wrote V2 with the gate; this is the one intended
         * difference, and no caller encodes for osrs230 without a provenance.) */
        if( !p )
        {
            uint8_t* a = malloc(cap);
            uint8_t* b = malloc(cap);
            assert(a);
            assert(b);
            uint32_t na = RSCache_ModelEncode(&g_osrs230, m, NULL, a, cap);
            uint32_t nb = RSCACHE_MODEL_FORM_EXT_V1.encode(m, NULL, b, cap);
            author230_checked++;
            int ok = na == nb && memcmp(a, b, na) == 0;
            RSCACHE_CHECK(ok);
            author230_ok += ok;
            free(a);
            free(b);
        }

        free(out);
        free(out_new);
        RSCache_ModelFree(m);
        RSCache_ModelProvenanceFree(p);
    }
    tally_print("random", &t);
    printf("   old encoder wrote ob2 %d, ob3 %d, v2 %d, v3 %d (refused %d/%d/%d/%d); "
           "%d with complex texture triangles\n",
           written[0], written[1], written[2], written[3], refused[0], refused[1], refused[2],
           refused[3], complex_written);
    printf("   ext_v1/mat_v1 byte-exact through their own provenance: %d of %d\n", v1_exact,
           v1_checked);
    printf("   osrs230 authors ext_v1: %d of %d\n", author230_ok, author230_checked);
    RSCACHE_CHECK_EQ(t.disagree, 0);
    RSCACHE_CHECK(complex_written > 0);
    for( int f = 0; f < 4; f++ )
        RSCACHE_CHECK(written[f] > 100);
}

/* ======================================================= (c) corruption === */

static void
part_c(void)
{
    RSCACHE_TEST_GROUP("(c) corrupted and truncated inputs: old and new agree");
    struct tally t = { 0 };
    char label[96];
    int per_sample = 6;
    int budget = 6000;
    int step = g_sample_count * per_sample > budget ? (g_sample_count * per_sample) / budget + 1 : 1;

    for( int s = 0; s < g_sample_count; s += step )
    {
        const struct sample* sm = &g_samples[s];
        uint8_t* buf = malloc((size_t)sm->size + 2);
        assert(buf);
        for( int k = 0; k < per_sample; k++ )
        {
            int size = sm->size;
            memcpy(buf, sm->data, (size_t)size);
            const char* what = "";
            switch( k )
            {
            case 0: /* flip bytes anywhere */
            case 1:
            {
                int flips = rnd_range(1, 4);
                for( int i = 0; i < flips; i++ )
                    buf[rnd() % (uint32_t)size] ^= (uint8_t)(1u << (rnd() % 8));
                what = "flip";
                break;
            }
            case 2: /* flip bytes in the trailer, where the counts and flags live */
            {
                int tr = size < 26 ? size : 26;
                int flips = rnd_range(1, 3);
                for( int i = 0; i < flips; i++ )
                    buf[size - 1 - (int)(rnd() % (uint32_t)tr)] = (uint8_t)rnd();
                what = "trailer";
                break;
            }
            case 3: /* truncate */
                size = rnd_range(0, size - 1);
                what = "truncate";
                break;
            case 4: /* drop body bytes, keep the trailer */
            {
                int cut = rnd_range(1, size > 40 ? 16 : 1);
                if( size > cut + 26 )
                {
                    int at = rnd_range(0, size - 26 - cut);
                    memmove(buf + at, buf + at + cut, (size_t)(size - at - cut));
                    size -= cut;
                }
                what = "cut";
                break;
            }
            default: /* forge a stamp: the OB2 retry's case */
            {
                static const uint8_t stamps[3] = { 0xFF, 0xFE, 0xFD };
                if( size >= 2 )
                {
                    buf[size - 2] = 0xFF;
                    buf[size - 1] = stamps[rnd() % 3];
                }
                what = "stamp";
                break;
            }
            }
            snprintf(label, sizeof(label), "sample %d %s", s, what);
            compare_one(&t, label, buf, size, 0);
        }
        free(buf);
    }
    tally_print("corrupt", &t);
    RSCACHE_CHECK_EQ(t.disagree, 0);
    RSCACHE_CHECK_EQ(t.ub_new_accepted, 0);
}

/* ======================================================= (d) the sets === */

static void
part_sets(void)
{
    RSCACHE_TEST_GROUP("model sets: author per profile matches the pre-forms codec choice");
    const struct RSCache* profiles[] = { &g_lc254, &g_osrs184, &g_osrs230, &g_osrs239, &g_rs643 };
    for( int i = 0; i < 5; i++ )
    {
        const struct RSCache_ModelForm* author = RSCache_ModelAuthorForm(profiles[i]);
        RSCACHE_CHECK(author != NULL);
        RSCACHE_CHECK_EQ(RSCache_ModelCodecVersion(profiles[i]), Oracle_ModelCodecVersion(profiles[i]));
    }
    RSCACHE_CHECK(RSCache_ModelAuthorForm(&g_osrs230) == &RSCACHE_MODEL_FORM_EXT_V1);
    RSCACHE_CHECK(RSCache_ModelAuthorForm(&g_osrs239) == &RSCACHE_MODEL_FORM_EXT_V2);
    RSCACHE_CHECK(RSCache_ModelAuthorForm(&g_rs643) == &RSCACHE_MODEL_FORM_OB3_V1);
    RSCACHE_CHECK(RSCache_ModelAuthorForm(&g_lc254) == &RSCACHE_MODEL_FORM_OB2_V1);

    /* Every listed revision authors in the format the pre-forms ladder chose
     * for its identity. */
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* t = rscache_revs[i];
        struct RSCache p = RSCache_ProfileForIdentity(t->game, t->epoch, t->revision, t->quirks);
        RSCACHE_CHECK(p.rev == t);
        RSCACHE_CHECK(RSCache_ModelSetFor(&p) == t->model.models);
        RSCACHE_CHECK(RSCache_ModelAuthorForm(&p) == t->model.models->author);
        RSCACHE_CHECK_EQ(RSCache_ModelCodecVersion(&p), Oracle_ModelCodecVersion(&p));
    }
}

int
main(
    int argc,
    char** argv)
{
    /* The oracle's children must not inherit buffered output. */
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);

    int ok = RSCache_ProfileByName("lc254", &g_lc254) && RSCache_ProfileByName("osrs184", &g_osrs184) &&
             RSCache_ProfileByName("osrs230", &g_osrs230) &&
             RSCache_ProfileByName("osrs239", &g_osrs239) && RSCache_ProfileByName("643", &g_rs643);
    if( !ok )
    {
        printf("FAIL: a named profile is missing\n");
        return 1;
    }
    g_encode_profiles[0] = &g_lc254;
    g_encode_profiles[1] = &g_osrs184;
    g_encode_profiles[2] = &g_osrs239;
    g_encode_profiles[3] = &g_rs643;

    part_sets();
    part_a(argc > 1 ? argv[1] : NULL);
    part_b();
    part_c();

    for( int i = 0; i < g_sample_count; i++ )
        free(g_samples[i].data);
    free(g_samples);

    return rscache_test_report("model_forms");
}
