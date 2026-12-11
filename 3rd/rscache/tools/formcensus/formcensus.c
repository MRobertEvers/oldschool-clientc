/*
 * formcensus -- one line per real record, so two builds of rscache can be diffed.
 *
 *   formcensus --cache DIR --rev NAME [--types a,b,...] [--forms]
 *
 * For every record of every type it prints
 *
 *   <type> <id> size=<bytes> dec=<ok|fail> cons=<bytes consumed|-> dh=<hash|-> eh=<hash|-> ex=<0|1|->
 *
 * dh hashes a canonical dump of the decoded value (types whose struct is dumped
 * here: model, map terrain, map locs, song, patch); eh hashes the re-encoded
 * bytes; ex says whether they equal the source bytes. The SAME source compiles
 * against the pre-forms tree (2ca10299) and the current one: the current tree is
 * recognised by src/forms/parts/opstream.h, and the few API differences
 * (profile-taking model decode, the clientscript trailer form, the BAS encoder)
 * are #if'd on that. Diff the two outputs: any line that differs is a record the
 * two builds decode or encode differently.
 *
 * --forms (current tree only) adds, per record of every type whose revision
 * table names an opcode-stream form, a `form` line: the form's name, why the
 * stream ended, bytes consumed against the record's size, and the first code the
 * form did not list. A record "fits" its form when it ends on its terminator at
 * exactly its last byte with no unlisted code (fit=1). This is the direct test
 * that each table names the right form. For models it prints the provenance the
 * form recorded (format, faceZ gate, tail bytes); for map terrain the bytes left
 * after the tile stream.
 *
 * See README.md beside this file for the old-vs-new run.
 */

#include <rscache.h>

#include "dat2disk.h"
#include "datatypes/clientscript.h"
#include "datatypes/dat2_component.h"
#include "datatypes/dat2_config_bas.h"
#include "datatypes/maps.h"
#include "datatypes/model.h"
#include "datatypes/music_patch.h"
#include "datatypes/music_song.h"
#include "datatypes/sound_synth.h"
#include "filelist.h"
#include "opcode_codec.h"
#include "reference_table.h"
#include "revisions/revisions.h"
#include "rscache_profile.h"
#include "rsbuffer.h"
#include "xtea_config.h"

#if __has_include("forms/parts/opstream.h")
#define CENSUS_NEW 1
#include "forms/parts/opstream.h"
#include "rscache_rev.h"
#include "rscache_revs.h"
#else
#define CENSUS_NEW 0
#endif

/* RS2 BAS records (config group 32) have no RSCache_Type of their own since
 * the revision ladder went (d8e76d44f); walk_config addresses them itself, so
 * the census names them with a private value no RSCache_Type takes. */
#define CENSUS_TYPE_BAS ((enum RSCache_Type)-2)

#include <assert.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- hashing -------------------------------------------------------------- */

typedef uint64_t hash_t;
#define HASH_INIT 1469598103934665603ull

static hash_t
hbytes(
    hash_t h,
    const void* p,
    size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    for( size_t i = 0; i < n; i++ )
    {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

static hash_t
hint(
    hash_t h,
    long long v)
{
    return hbytes(h, &v, sizeof(v));
}

/* An array: presence, then its elements. */
static hash_t
harr(
    hash_t h,
    const void* p,
    long long count,
    size_t elem)
{
    h = hint(h, p != NULL);
    if( p && count > 0 )
        h = hbytes(h, p, (size_t)count * elem);
    return h;
}

/* ---- output --------------------------------------------------------------- */

/* Bytes the last encoder wrote (-1 for an abort), for `line`. */
static long long g_last_w = -1;

static void
line(
    const char* type,
    long long id,
    int size,
    bool decoded,
    int consumed,
    bool have_dh,
    hash_t dh,
    bool have_eh,
    hash_t eh,
    int exact)
{
    printf("%s %lld size=%d dec=%s", type, id, size, decoded ? "ok" : "fail");
    if( consumed >= 0 )
        printf(" cons=%d", consumed);
    else
        printf(" cons=-");
    if( have_dh )
        printf(" dh=%016llx", (unsigned long long)dh);
    else
        printf(" dh=-");
    if( have_eh )
        printf(" eh=%016llx ew=%lld", (unsigned long long)eh, g_last_w);
    else
        printf(" eh=- ew=-");
    g_last_w = -1;
    if( exact >= 0 )
        printf(" ex=%d\n", exact);
    else
        printf(" ex=-\n");
}


/* ---- encode results ------------------------------------------------------- */

/*
 * An encoder that asserts on a real record (both trees have some) would end the
 * census at that record. The census catches the abort, reports `eh=abort` for
 * the record and goes on: the same record aborting in both builds is the same
 * answer.
 */
static sigjmp_buf g_jmp;
static volatile sig_atomic_t g_guard;

static void
on_abort(int sig)
{
    if( g_guard )
    {
        g_guard = 0;
        siglongjmp(g_jmp, 1);
    }
    signal(SIGABRT, SIG_DFL);
    raise(sig);
}

#define ENCODE_ABORTED UINT32_MAX
#define GUARDED(w, expr)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( sigsetjmp(g_jmp, 1) == 0 )                                                             \
        {                                                                                          \
            g_guard = 1;                                                                           \
            (w) = (expr);                                                                          \
            g_guard = 0;                                                                           \
        }                                                                                          \
        else                                                                                       \
            (w) = ENCODE_ABORTED;                                                                  \
    } while( 0 )

static const char* g_dump_type;
static long long g_dump_id = -1;

static void
hex(
    const char* label,
    const uint8_t* p,
    uint32_t n)
{
    printf("  %s(%u)=", label, n);
    for( uint32_t i = 0; i < n; i++ )
        printf("%02x", p[i]);
    printf("\n");
}

/* Hash of what an encoder wrote and whether it is the source; --dump TYPE:ID
 * prints both. */
static void
encoded(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    const uint8_t* out,
    uint32_t w,
    hash_t* eh,
    int* exact)
{
    g_last_w = w == ENCODE_ABORTED ? -1 : (long long)w;
    if( w == ENCODE_ABORTED )
    {
        *eh = 0xABABABABABABABABull;
        *exact = 0;
        return;
    }
    *eh = hbytes(hint(HASH_INIT, w), out, w);
    *exact = (w && w == (uint32_t)size && memcmp(out, data, (size_t)size) == 0) ? 1 : 0;
    if( g_dump_type && strcmp(g_dump_type, type) == 0 && (g_dump_id < 0 || g_dump_id == id) )
    {
        printf("dump %s %lld\n", type, id);
        hex("src", data, (uint32_t)size);
        hex("enc", out, w);
    }
}

/* ---- cache walking -------------------------------------------------------- */

static struct RSCache_Dat2Disk* g_disk;
static struct RSCache g_profile;

typedef void (*record_fn)(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx);

static struct RSCache_ReferenceTable*
table_for(int role)
{
    int table_id = RSCache_Dat2DiskTableId(g_disk, (enum RSCache_Dat2Table)role);
    if( table_id < 0 || table_id >= 256 )
        return NULL;
    return RSCache_Dat2DiskReferenceTable(g_disk, table_id);
}

/* Every file of every archive of a table: id = (archive << shift) | file, or
 * the archive id for single-file archives when `shift` is 0 and `whole` set. */
static void
walk_table(
    const char* type,
    int role,
    int only_group,
    int shift,
    bool whole,
    record_fn fn,
    void* ctx)
{
    int table_id = RSCache_Dat2DiskTableId(g_disk, (enum RSCache_Dat2Table)role);
    if( table_id < 0 || table_id >= 256 )
        return;
    struct RSCache_ReferenceTable* rt = RSCache_Dat2DiskReferenceTable(g_disk, table_id);
    if( !rt )
        return;
    for( int a = 0; a < rt->id_count; a++ )
    {
        int archive_id = rt->ids[a];
        if( only_group >= 0 && archive_id != only_group )
            continue;
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(g_disk, table_id, archive_id);
        if( !archive )
        {
            printf("%s archive %d load=fail\n", type, archive_id);
            continue;
        }
        RSCache_Dat2DiskArchiveInitMetadata(g_disk, archive);
        if( whole && archive->file_count <= 1 )
        {
            fn(type, archive_id, (const uint8_t*)archive->data, archive->data_size, ctx);
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        if( whole )
        {
            /* One record per archive, but the archive is a group (a 239+ sound
             * effect pairs its synth program, file 0, with a BCV sample): the
             * record is file 0, as the library's own readers take it. */
            struct RSCache_FileList* files = RSCache_FileListNewFromDecode(
                archive->data, archive->data_size, archive->file_count);
            if( files && files->file_count > 0 && files->file_sizes[0] > 0 )
                fn(type, archive_id, (const uint8_t*)files->files[0], files->file_sizes[0], ctx);
            else
                printf("%s archive %d filelist=fail\n", type, archive_id);
            RSCache_FileListFree(files);
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        struct RSCache_FileList* files =
            RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( files )
        {
            for( int f = 0; f < files->file_count; f++ )
            {
                int file_id = archive->file_ids ? archive->file_ids[f] : f;
                long long id = shift ? (((long long)archive_id << shift) | file_id) : file_id;
                if( files->file_sizes[f] <= 0 )
                    continue;
                fn(type, id, (const uint8_t*)files->files[f], files->file_sizes[f], ctx);
            }
            RSCache_FileListFree(files);
        }
        RSCache_Dat2DiskArchiveFree(archive);
    }
}

/* The records of a config type, wherever this cache keeps them. */
static void
walk_config(
    const char* type,
    enum RSCache_Type t,
    record_fn fn,
    void* ctx)
{
    if( t == CENSUS_TYPE_BAS )
    {
        /* RS2 config group 32 (OldSchool's hitsplat group). */
        walk_table(type, RSCACHE_DAT2_TABLE_CONFIGS, 32, 0, false, fn, ctx);
        return;
    }
    struct RSCache_RecordAddress addr = RSCache_RecordAddressFor(&g_profile, t);
    if( addr.group_shift )
        walk_table(type, addr.table, -1, addr.group_shift, false, fn, ctx);
    else if( addr.group >= 0 )
        walk_table(type, addr.table, addr.group, 0, false, fn, ctx);
}

/* ---- configs, through the opcode codec both trees share ------------------- */

static void
rec_config(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    const struct RSCache_OpcodeCodec* codec = (const struct RSCache_OpcodeCodec*)ctx;
    int consumed = -1;
    void* rec = RSCache_OpcodeCodecRecordDecode(codec, &g_profile, data, size, &consumed);
    if( !rec )
    {
        line(type, id, size, false, -1, false, 0, false, 0, -1);
        return;
    }
    hash_t eh = 0;
    int exact = -1;
    bool have_eh = false;
    if( RSCache_OpcodeCodecCanEncode(codec) )
    {
        uint32_t cap = codec->encode_bound(rec) + 64u;
        uint8_t* out = malloc(cap);
        assert(out);
        uint32_t w;
        GUARDED(w, codec->encode(&g_profile, rec, out, cap));
        have_eh = true;
        encoded(type, id, data, size, out, w, &eh, &exact);
        free(out);
    }
    line(type, id, size, true, consumed, false, 0, have_eh, eh, exact);
    RSCache_OpcodeCodecRecordFree(codec, rec);
}

struct cfg_type
{
    const char* name;
    enum RSCache_Type type;
};

static const struct cfg_type k_cfg_types[] = {
    { "obj", RSCACHE_TYPE_OBJ },           { "npc", RSCACHE_TYPE_NPC },
    { "loc", RSCACHE_TYPE_LOC },           { "seq", RSCACHE_TYPE_SEQUENCE },
    { "spotanim", RSCACHE_TYPE_SPOTANIM }, { "idk", RSCACHE_TYPE_IDK },
    { "underlay", RSCACHE_TYPE_UNDERLAY }, { "overlay", RSCACHE_TYPE_OVERLAY },
    { "enum", RSCACHE_TYPE_ENUM },         { "struct", RSCACHE_TYPE_STRUCT },
    { "param", RSCACHE_TYPE_PARAM },       { "mapelement", RSCACHE_TYPE_MAPELEMENT },
    { "dbrow", RSCACHE_TYPE_DBROW },       { "dbtable", RSCACHE_TYPE_DBTABLE },
    { "varbit", RSCACHE_TYPE_VARBIT },     { "varp", RSCACHE_TYPE_VARPLAYER },
    { "varc", RSCACHE_TYPE_VARCLIENT },    { "inv", RSCACHE_TYPE_INV },
    { "hitsplat", RSCACHE_TYPE_HITSPLAT }, { "healthbar", RSCACHE_TYPE_HEALTHBAR },
};

static void
census_configs(bool (*want)(const char*))
{
    for( size_t i = 0; i < sizeof(k_cfg_types) / sizeof(k_cfg_types[0]); i++ )
    {
        const struct cfg_type* ct = &k_cfg_types[i];
        if( !want(ct->name) )
            continue;
        /* RS2 group 32 is BAS, not hitsplats (the bas census reads it). */
        if( ct->type == RSCACHE_TYPE_HITSPLAT && RSCache_IsRs2Dat2(&g_profile) )
            continue;
        const struct RSCache_OpcodeCodec* codec = RSCache_OpcodeCodecFor(&g_profile, ct->type);
        if( !codec )
        {
            printf("%s nocodec\n", ct->name);
            continue;
        }
        walk_config(ct->name, ct->type, rec_config, (void*)codec);
    }
}

/* ---- bas (RS2) ------------------------------------------------------------ */

static void
rec_bas(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    struct RSCache_Dat2ConfigBas* bas =
        RSCache_Dat2ConfigBasNewDecodeProfile(&g_profile, (char*)data, size);
    if( !bas )
    {
        line(type, id, size, false, -1, false, 0, false, 0, -1);
        return;
    }
    uint32_t cap = RSCache_Dat2ConfigBasEncodeBound(bas) + 64u;
    uint8_t* out = malloc(cap);
    assert(out);
    uint32_t w;
#if CENSUS_NEW
    GUARDED(w, RSCache_Dat2ConfigBasEncodeProfile(&g_profile, bas, out, cap));
#else
    GUARDED(w, RSCache_Dat2ConfigBasEncode(bas, out, cap));
#endif
    hash_t eh;
    int exact;
    encoded(type, id, data, size, out, w, &eh, &exact);
    line(type, id, size, true, bas->_consumed, false, 0, true, eh, exact);
    free(out);
    RSCache_Dat2ConfigBasFree(bas);
}

/* ---- models ---------------------------------------------------------------- */

static hash_t
model_hash(const struct RSCache_Model* m)
{
    hash_t h = HASH_INIT;
    int vc = m->vertex_count, fc = m->face_count, tc = m->textured_face_count;
    h = hint(h, vc);
    h = hint(h, fc);
    h = hint(h, tc);
    h = hint(h, m->model_priority);
    h = hint(h, m->rotated);
    h = hint(h, m->format_version);
    h = harr(h, m->vertices_x, vc, sizeof(int));
    h = harr(h, m->vertices_y, vc, sizeof(int));
    h = harr(h, m->vertices_z, vc, sizeof(int));
    h = harr(h, m->vertex_bone_map, vc, 1);
    h = harr(h, m->face_bone_map, fc, 1);
    h = harr(h, m->face_indices_a, fc, sizeof(int));
    h = harr(h, m->face_indices_b, fc, sizeof(int));
    h = harr(h, m->face_indices_c, fc, sizeof(int));
    h = harr(h, m->face_alphas, fc, 1);
    h = harr(h, m->face_infos, fc, 1);
    h = harr(h, m->face_priorities, fc, 1);
    h = harr(h, m->face_colors, fc, 2);
    h = harr(h, m->textured_p_coordinate, tc, 2);
    h = harr(h, m->textured_m_coordinate, tc, 2);
    h = harr(h, m->textured_n_coordinate, tc, 2);
    h = harr(h, m->face_textures, fc, 2);
    h = harr(h, m->face_texture_coords, fc, 2);
    h = harr(h, m->texture_render_types, tc, 1);
    h = harr(h, m->texture_scale_x, tc, 4);
    h = harr(h, m->texture_scale_y, tc, 4);
    h = harr(h, m->texture_scale_z, tc, 4);
    h = harr(h, m->texture_rotation, tc, 1);
    h = harr(h, m->texture_direction, tc, 1);
    h = harr(h, m->texture_speed, tc, 1);
    h = harr(h, m->texture_trans_u, tc, 1);
    h = harr(h, m->texture_trans_v, tc, 1);
    h = harr(h, m->face_z_offsets, fc, 1);
    h = hint(h, m->animaya_group_counts != NULL);
    if( m->animaya_group_counts )
    {
        int avc = m->animaya_vertex_count;
        h = hint(h, avc);
        h = harr(h, m->animaya_group_counts, avc, 1);
        for( int i = 0; i < avc; i++ )
        {
            int c = m->animaya_group_counts[i];
            if( c <= 0 )
                continue;
            h = harr(h, m->animaya_groups ? m->animaya_groups[i] : NULL, c, 1);
            h = harr(h, m->animaya_scales ? m->animaya_scales[i] : NULL, c, 1);
        }
    }
    return h;
}

static bool g_forms;
static bool g_allforms;

static void
rec_model(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    struct RSCache_ModelProvenance* prov = NULL;
#if CENSUS_NEW
    struct RSCache_Model* m =
        RSCache_ModelNewDecodeProfileProvenance(&g_profile, data, size, &prov);
#else
    struct RSCache_Model* m = RSCache_ModelNewDecodeProvenance((uint8_t*)data, size, &prov);
#endif
    if( !m )
    {
        line(type, id, size, false, -1, false, 0, false, 0, -1);
        if( g_forms )
            printf("form model %lld size=%d decode=fail\n", id, size);
        RSCache_ModelProvenanceFree(prov);
        return;
    }
    hash_t dh = model_hash(m);
    uint32_t cap = RSCache_ModelEncodeBound(m, prov) + 4096u;
    uint8_t* out = malloc(cap);
    assert(out);
    uint32_t w;
    GUARDED(w, RSCache_ModelEncode(&g_profile, m, prov, out, cap));
    hash_t eh;
    int exact;
    encoded(type, id, data, size, out, w, &eh, &exact);
    line(type, id, size, true, -1, true, dh, true, eh, exact);
#if CENSUS_NEW
    if( g_forms && prov )
    {
        /* The last two bytes are the format magic for ext/mat/OB3 (FF FE, FF FD,
         * FF FF); an OB3 version byte sits before them. */
        int ver = -1;
        if( size >= 3 && data[size - 2] == 0xFF && data[size - 1] == 0xFF )
            ver = data[size - 3];
        printf(
            "form model %lld size=%d form=%s format=%d gate=%d tail=%d mapping=%d ob3ver=%d "
            "magic=%02x%02x\n",
            id,
            size,
            prov->form ? prov->form->name : "-",
            prov->format,
            prov->face_z_gate,
            prov->tail_size,
            prov->mapping_size,
            ver,
            size >= 2 ? data[size - 2] : 0,
            size >= 1 ? data[size - 1] : 0);
    }
#endif
    free(out);
    RSCache_ModelProvenanceFree(prov);
    RSCache_ModelFree(m);
}

/* ---- maps ----------------------------------------------------------------- */

static uint32_t
name_hash(const char* s)
{
    uint32_t h = 0;
    for( ; *s; s++ )
        h = h * 31u + (uint8_t)*s;
    return h;
}

struct name_entry
{
    uint32_t hash;
    int archive_id;
};

static int
name_entry_cmp(
    const void* a,
    const void* b)
{
    uint32_t x = ((const struct name_entry*)a)->hash, y = ((const struct name_entry*)b)->hash;
    return x < y ? -1 : x > y;
}

/* Archive whose name hashes to `hash`, or -1. */
static int
by_name_find(
    const struct name_entry* table,
    int count,
    uint32_t hash)
{
    int lo = 0, hi = count - 1;
    while( lo <= hi )
    {
        int mid = (lo + hi) / 2;
        if( table[mid].hash == hash )
            return table[mid].archive_id;
        if( table[mid].hash < hash )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

static hash_t
terrain_hash(const struct RSCache_MapTerrain* t)
{
    hash_t h = HASH_INIT;
    int n = RSCACHE_MAP_TERRAIN_X * RSCACHE_MAP_TERRAIN_Z * RSCACHE_MAP_TERRAIN_LEVELS;
    for( int i = 0; i < n; i++ )
    {
        const struct RSCache_MapFloor* f = &t->tiles_xyz[i];
        h = hint(h, f->overlay_id);
        h = hint(h, f->underlay_id);
        h = hint(h, f->height);
        h = hint(h, f->attr_opcode);
        h = hint(h, f->settings);
        h = hint(h, f->shape);
        h = hint(h, f->rotation);
        h = hint(h, f->height_authored);
        h = hint(h, f->authored_height);
    }
    h = harr(h, t->trailing, t->trailing_size, 1);
    return h;
}

static hash_t
locs_hash(const struct RSCache_MapLocs* l)
{
    hash_t h = HASH_INIT;
    h = hint(h, l->locs_count);
    for( int i = 0; i < l->locs_count; i++ )
    {
        const struct RSCache_MapLoc* m = &l->locs[i];
        h = hint(h, m->loc_id);
        h = hint(h, m->shape_select);
        h = hint(h, m->orientation);
        h = hint(h, m->chunk_pos_x);
        h = hint(h, m->chunk_pos_z);
        h = hint(h, m->chunk_pos_level);
    }
    return h;
}

/* Payload of one half of a square: the whole archive, or file 0 (terrain) /
 * file 1 (locs) of a grouped one. Returns a malloc'd copy. */
static uint8_t*
square_payload(
    struct RSCache_Dat2DiskArchive* archive,
    int which,
    int* out_size)
{
    RSCache_Dat2DiskArchiveInitMetadata(g_disk, archive);
    if( archive->file_count < 2 )
    {
        uint8_t* p = malloc((size_t)archive->data_size + 1);
        assert(p);
        memcpy(p, archive->data, (size_t)archive->data_size);
        *out_size = archive->data_size;
        return p;
    }
    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files || files->file_count <= which )
    {
        RSCache_FileListFree(files);
        return NULL;
    }
    uint8_t* p = malloc((size_t)files->file_sizes[which] + 1);
    assert(p);
    memcpy(p, files->files[which], (size_t)files->file_sizes[which]);
    *out_size = files->file_sizes[which];
    RSCache_FileListFree(files);
    return p;
}

static void
census_maps(
    bool terrain,
    bool locs)
{
    int table_id = RSCache_Dat2DiskTableId(g_disk, RSCACHE_DAT2_TABLE_MAPS);
    struct RSCache_ReferenceTable* rt = RSCache_Dat2DiskReferenceTable(g_disk, table_id);
    if( !rt )
        return;
    bool encrypted = RSCache_MapLocsEncrypted(&g_profile);
    int tflags = RSCache_MapTerrainFlags(&g_profile);
    struct name_entry* by_name = malloc(sizeof(*by_name) * (size_t)(rt->id_count + 1));
    assert(by_name);
    for( int a = 0; a < rt->id_count; a++ )
    {
        by_name[a].hash = (uint32_t)RSCache_ReferenceTableIdentifier(rt, rt->ids[a]);
        by_name[a].archive_id = rt->ids[a];
    }
    qsort(by_name, (size_t)rt->id_count, sizeof(*by_name), name_entry_cmp);
    bool named_squares = false;
    for( int x = 0; x < 256 && !named_squares; x++ )
    {
        for( int z = 0; z < 256 && !named_squares; z++ )
        {
            char name[32];
            snprintf(name, sizeof(name), "m%d_%d", x, z);
            named_squares = by_name_find(by_name, rt->id_count, name_hash(name)) >= 0;
        }
    }
    for( int x = 0; x < 256; x++ )
    {
        for( int z = 0; z < 256; z++ )
        {
            for( int half = 0; half < 2; half++ )
            {
                if( (half == 0 && !terrain) || (half == 1 && !locs) )
                    continue;
                char name[32];
                snprintf(name, sizeof(name), "%c%d_%d", half ? 'l' : 'm', x, z);
                int archive_id = by_name_find(by_name, rt->id_count, name_hash(name));
                bool grouped = false;
                if( archive_id < 0 && !named_squares )
                {
                    /* OldSchool 237 on: one archive per square, id (x << 8) | z,
                     * terrain file 0 and locs file 1, stored plain. Only where
                     * the table names no square at all: in a named table that id
                     * is some other square's archive. */
                    int region = (x << 8) | z;
                    if( RSCache_ReferenceTableHasArchive(rt, region) )
                    {
                        archive_id = region;
                        grouped = true;
                    }
                }
                if( archive_id < 0 )
                    continue;
                long long id = (x << 8) | z;
                const char* type = half ? "maplocs" : "mapterrain";
                struct RSCache_Dat2DiskArchive* archive = NULL;
                if( half == 1 && encrypted && !grouped )
                {
                    uint32_t* key = RSCache_Dat2DiskArchiveXteaKey(g_disk, table_id, archive_id);
                    if( !key )
                    {
                        printf("%s %lld nokey\n", type, id);
                        continue;
                    }
                    archive = RSCache_Dat2DiskArchiveNewLoadDecrypted(
                        g_disk, table_id, archive_id, key);
                }
                else
                    archive = RSCache_Dat2DiskArchiveNewLoad(g_disk, table_id, archive_id);
                if( !archive )
                {
                    printf("%s %lld load=fail\n", type, id);
                    continue;
                }
                int size = 0;
                uint8_t* data = square_payload(archive, half, &size);
                RSCache_Dat2DiskArchiveFree(archive);
                if( !data )
                {
                    printf("%s %lld split=fail\n", type, id);
                    continue;
                }
                if( half == 0 )
                {
                    struct RSCache_MapTerrain* t =
                        RSCache_MapTerrainNewFromDecodeFlags((char*)data, size, x, z, tflags);
                    if( !t )
                        line(type, id, size, false, -1, false, 0, false, 0, -1);
                    else
                    {
                        hash_t dh = terrain_hash(t);
                        uint32_t cap = RSCache_MapTerrainEncodeBoundFor(t, tflags) + 64u;
                        uint8_t* out = malloc(cap);
                        assert(out);
                        uint32_t w;
                        GUARDED(w, RSCache_MapTerrainEncode(t, tflags, out, cap));
                        hash_t eh;
                        int ex;
                        encoded(type, id, data, size, out, w, &eh, &ex);
                        line(type, id, size, true, size - t->trailing_size, true, dh, true, eh, ex);
                        if( g_forms )
                            printf("form mapterrain %lld size=%d trailing=%d\n", id, size,
                                   t->trailing_size);
                        free(out);
                        RSCache_MapTerrainFree(t);
                    }
                }
                else
                {
                    struct RSCache_MapLocs* l = RSCache_MapLocsNewDecode((char*)data, size);
                    if( !l )
                        line(type, id, size, false, -1, false, 0, false, 0, -1);
                    else
                    {
                        hash_t dh = locs_hash(l);
                        uint32_t cap = RSCache_MapLocsEncodeBound(l) + 64u;
                        uint8_t* out = malloc(cap);
                        assert(out);
                        uint32_t w;
                        GUARDED(w, RSCache_MapLocsEncode(l, out, cap));
                        hash_t eh;
                        int ex;
                        encoded(type, id, data, size, out, w, &eh, &ex);
                        line(type, id, size, true, -1, true, dh, true, eh, ex);
                        free(out);
                        RSCache_MapLocsFree(l);
                    }
                }
                free(data);
            }
        }
    }
    free(by_name);
}

/* ---- interface components ------------------------------------------------- */

static int g_component_index_rev;

static void
rec_component(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    struct RSCache_Dat2ComponentDecodeRev rev =
        RSCache_Dat2ComponentDecodeRevFromProfile(&g_profile, g_component_index_rev);
    struct RSCache_Dat2Component* c = calloc(1, sizeof(*c));
    assert(c);
    struct RSCache_Buffer buf;
    RSCache_BufferInit(&buf, (uint8_t*)data, (uint32_t)size);
    RSCache_Dat2ComponentInit(c);
    c->id = (int)id;
    bool if3 = data[0] == 0xFF;
    if( if3 )
        RSCache_Dat2ComponentDecodeIf3(c, &buf, rev);
    else
        RSCache_Dat2ComponentDecodeIf1(c, &buf, rev);
    int consumed = (int)buf.position;
    uint32_t cap = RSCache_Dat2ComponentEncodeIf3Bound(c) + 4096u;
    uint8_t* out = malloc(cap);
    assert(out);
    uint32_t w;
    GUARDED(w, RSCache_Dat2ComponentEncodeIf3(c, rev, out, cap));
    hash_t eh;
    int exact;
    encoded(type, id, data, size, out, w, &eh, &exact);
    line(type, id, size, true, consumed, false, 0, true, eh, exact);
#if CENSUS_NEW
    if( g_forms )
        printf("form component %lld size=%d if%d consumed=%d short=%d\n", id, size, if3 ? 3 : 1,
               consumed, buf.short_read ? 1 : 0);
#endif
    free(out);
    RSCache_Dat2ComponentFree(c);
    free(c);
}

static void
census_components(void)
{
    struct RSCache_ReferenceTable* rt = table_for(RSCACHE_DAT2_TABLE_INTERFACES);
    if( !rt )
        return;
    g_component_index_rev = rt->version;
    walk_table("component", RSCACHE_DAT2_TABLE_INTERFACES, -1, 16, false, rec_component, NULL);
}

/* ---- clientscripts -------------------------------------------------------- */

static void
rec_clientscript(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
#if CENSUS_NEW
    struct RSCache_ClientScript* s = RSCache_ClientScriptNewFromDecodeForm(
        (int)id, data, size, RSCache_ClientScriptProfileForm(&g_profile), true);
#else
    struct RSCache_ClientScript* s = RSCache_ClientScriptNewFromDecodeFlags(
        (int)id, data, size, RSCache_ClientScriptFlags(&g_profile));
#endif
    if( !s )
    {
        line(type, id, size, false, -1, false, 0, false, 0, -1);
        return;
    }
    uint32_t cap = RSCache_ClientScriptEncodeBound(s) + 4096u;
    uint8_t* out = malloc(cap);
    assert(out);
    uint32_t w;
    GUARDED(w, RSCache_ClientScriptEncode(&g_profile, s, out, cap));
    hash_t eh;
    int exact;
    encoded(type, id, data, size, out, w, &eh, &exact);
    line(type, id, size, true, -1, false, 0, true, eh, exact);
    free(out);
    RSCache_ClientScriptFree(s);
}

/* ---- sound effects -------------------------------------------------------- */

static void
rec_sound(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    if( RSCache_SoundIsSampleBlob((const char*)data, size) )
    {
        printf("%s %lld size=%d sampleblob\n", type, id, size);
        return;
    }
    struct RSCache_SoundEffect* e =
        RSCache_SoundEffectNewDecode(&g_profile, (char*)data, size);
    if( !e )
    {
        line(type, id, size, false, -1, false, 0, false, 0, -1);
        return;
    }
    uint32_t cap = RSCache_SoundEffectEncodeBound(e) + 4096u;
    uint8_t* out = malloc(cap);
    assert(out);
    uint32_t w;
    GUARDED(w, RSCache_SoundEffectEncode(&g_profile, e, out, cap));
    hash_t eh;
    int exact;
    encoded(type, id, data, size, out, w, &eh, &exact);
    line(type, id, size, true, e->_consumed, false, 0, true, eh, exact);
    free(out);
    RSCache_SoundEffectFree(e);
}

/* ---- music ---------------------------------------------------------------- */

static void
rec_song(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    struct RSCache_MusicSong* s = RSCache_MusicSongNewDecode((const char*)data, size);
    if( !s )
    {
        line(type, id, size, false, -1, false, 0, false, 0, -1);
        return;
    }
    hash_t h = HASH_INIT;
    h = hint(h, s->track_count);
    h = hint(h, s->division);
    h = harr(h, s->midi, s->midi_size, 1);
    h = hint(h, s->patch_count);
    for( int i = 0; i < s->patch_count; i++ )
    {
        h = hint(h, s->patches[i].patch_id);
        h = hint(h, s->patches[i].first_tick);
        h = hbytes(h, s->patches[i].notes, sizeof(s->patches[i].notes));
    }
    line(type, id, size, true, -1, true, h, false, 0, -1);
    RSCache_MusicSongFree(s);
}

static void
rec_patch(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    struct RSCache_MusicPatch* p = RSCache_MusicPatchNewDecode((const char*)data, size);
    if( !p )
    {
        line(type, id, size, false, -1, false, 0, false, 0, -1);
        return;
    }
    hash_t h = HASH_INIT;
    h = hint(h, p->volume_scale);
    h = hbytes(h, p->sample_ref, sizeof(p->sample_ref));
    h = hbytes(h, p->pitch_offset, sizeof(p->pitch_offset));
    h = hbytes(h, p->volume, sizeof(p->volume));
    h = hbytes(h, p->pan, sizeof(p->pan));
    h = hbytes(h, p->envelope_index, sizeof(p->envelope_index));
    h = hbytes(h, p->note_group, sizeof(p->note_group));
    h = hint(h, p->envelope_count);
    for( int i = 0; i < p->envelope_count; i++ )
    {
        const struct RSCache_MusicPatchEnvelope* e = &p->envelopes[i];
        h = harr(h, e->amplitude, e->amplitude_len, 1);
        h = harr(h, e->release, e->release_len, 1);
        h = hint(h, e->decay);
        h = hint(h, e->amplitude_rate);
        h = hint(h, e->release_rate);
        h = hint(h, e->decay_rate);
        h = hint(h, e->vibrato_speed);
        h = hint(h, e->vibrato_depth);
        h = hint(h, e->vibrato_delay);
    }
    line(type, id, size, true, p->_consumed, true, h, false, 0, -1);
    RSCache_MusicPatchFree(p);
}

/* ---- forms: does each record fit the form its table names? ---------------- */

#if CENSUS_NEW
static int g_unknown_first;
static int g_unknown_count;
static bool (*g_unknown_orig)(void*, struct RSCache_Buffer*, struct RSCache_OpState*);

static bool
census_unknown(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    if( g_unknown_count++ == 0 )
        g_unknown_first = state->code;
    if( g_unknown_orig )
        return g_unknown_orig(record, buffer, state);
    return false;
}

static const char* const k_end_names[] = { "term", "exhausted", "unknown", "rejected" };

/* --allforms: per form, how many records fit, instead of a line per record. */
struct form_tally
{
    int records;
    int fit;
    long long first_unfit;
    int first_end;
    int first_code;
    int first_left;
};
static struct form_tally* g_tally;

static void
rec_form(
    const char* type,
    long long id,
    const uint8_t* data,
    int size,
    void* ctx)
{
    const struct RSCache_OpForm* orig = (const struct RSCache_OpForm*)ctx;
    struct RSCache_OpForm form = *orig;
    g_unknown_orig = orig->unknown;
    form.unknown = census_unknown;
    g_unknown_first = -1;
    g_unknown_count = 0;

    void* rec = calloc(1, form.record_size);
    assert(rec);
    struct RSCache_Buffer buf;
    RSCache_BufferInit(&buf, (uint8_t*)data, (uint32_t)size);
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(&form, rec, &buf);
    bool fit = end == RSCACHE_OP_END_TERMINATOR && buf.position == (uint32_t)size &&
               g_unknown_count == 0 && !buf.short_read;
    if( g_tally )
    {
        g_tally->records++;
        if( fit )
            g_tally->fit++;
        else if( g_tally->first_unfit < 0 )
        {
            g_tally->first_unfit = id;
            g_tally->first_end = (int)end;
            g_tally->first_code = g_unknown_first;
            g_tally->first_left = size - (int)buf.position;
        }
        free(rec);
        return;
    }
    printf(
        "form %s %lld size=%d form=%s end=%s cons=%u left=%d unknown=%d first_unknown=%d "
        "short=%d fit=%d\n",
        type,
        id,
        size,
        orig->name,
        k_end_names[end],
        buf.position,
        size - (int)buf.position,
        g_unknown_count,
        g_unknown_first,
        buf.short_read ? 1 : 0,
        fit ? 1 : 0);
    /* The record may own allocations; the census leaks them rather than guess
     * which free a form's record wants. Records are small. */
    free(rec);
}

static void
census_forms(bool (*want)(const char*))
{
    const struct RSCache_Rev* rev = RSCache_ProfileRev(&g_profile);
    struct
    {
        const char* name;
        enum RSCache_Type type;
        const struct RSCache_OpForm* form;
    } slots[] = {
        { "obj", RSCACHE_TYPE_OBJ, rev->obj.obj },
        { "npc", RSCACHE_TYPE_NPC, rev->npc.npc },
        { "loc", RSCACHE_TYPE_LOC, rev->loc.loc },
        { "seq", RSCACHE_TYPE_SEQUENCE, rev->seq.seq },
        { "bas", CENSUS_TYPE_BAS, rev->seq.bas },
        { "idk", RSCACHE_TYPE_IDK, rev->misc.idk },
        { "hitsplat", RSCACHE_TYPE_HITSPLAT, rev->misc.hitsplat },
        { "underlay", RSCACHE_TYPE_UNDERLAY, rev->misc.underlay },
        { "overlay", RSCACHE_TYPE_OVERLAY, rev->misc.overlay },
        { "spotanim", RSCACHE_TYPE_SPOTANIM, rev->misc.spotanim },
    };
    for( size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); i++ )
    {
        if( !want(slots[i].name) )
            continue;
        if( !slots[i].form )
        {
            printf("form %s none\n", slots[i].name);
            continue;
        }
        if( slots[i].type == CENSUS_TYPE_BAS && !RSCache_IsRs2Dat2(&g_profile) )
            continue;
        if( slots[i].type == RSCACHE_TYPE_HITSPLAT && RSCache_IsRs2Dat2(&g_profile) )
        {
            printf("form hitsplat rs2 form=%s (group 32 is bas)\n", slots[i].form->name);
            continue;
        }
        walk_config(slots[i].name, slots[i].type, rec_form, (void*)slots[i].form);
    }
}

/*
 * --allforms: every form any revision table names for a type, tried on this
 * cache's records of that type. The table's own form should fit them all; a
 * form that also fits them all is one the table could name instead, and the
 * boundary between them is unproven by this cache.
 */
static const struct RSCache_OpForm*
slot_form(
    const struct RSCache_Rev* rev,
    int slot)
{
    switch( slot )
    {
    case 0: return rev->obj.obj;
    case 1: return rev->npc.npc;
    case 2: return rev->loc.loc;
    case 3: return rev->seq.seq;
    case 4: return rev->seq.bas;
    case 5: return rev->misc.idk;
    case 6: return rev->misc.hitsplat;
    case 7: return rev->misc.underlay;
    case 8: return rev->misc.overlay;
    default: return rev->misc.spotanim;
    }
}

static void
census_allforms(bool (*want)(const char*))
{
    static const struct
    {
        const char* name;
        enum RSCache_Type type;
    } k_slots[] = {
        { "obj", RSCACHE_TYPE_OBJ },          { "npc", RSCACHE_TYPE_NPC },
        { "loc", RSCACHE_TYPE_LOC },          { "seq", RSCACHE_TYPE_SEQUENCE },
        { "bas", CENSUS_TYPE_BAS },          { "idk", RSCACHE_TYPE_IDK },
        { "hitsplat", RSCACHE_TYPE_HITSPLAT }, { "underlay", RSCACHE_TYPE_UNDERLAY },
        { "overlay", RSCACHE_TYPE_OVERLAY },  { "spotanim", RSCACHE_TYPE_SPOTANIM },
    };
    const struct RSCache_Rev* own = RSCache_ProfileRev(&g_profile);
    for( int slot = 0; slot < 10; slot++ )
    {
        if( !want(k_slots[slot].name) )
            continue;
        if( k_slots[slot].type == CENSUS_TYPE_BAS && !RSCache_IsRs2Dat2(&g_profile) )
            continue;
        if( k_slots[slot].type == RSCACHE_TYPE_HITSPLAT && RSCache_IsRs2Dat2(&g_profile) )
            continue;
        const struct RSCache_OpForm* seen[64];
        int seen_count = 0;
        for( int r = 0; r < rscache_revs_count; r++ )
        {
            const struct RSCache_OpForm* f = slot_form(rscache_revs[r], slot);
            if( !f || rscache_revs[r]->epoch != RSCACHE_EPOCH_DAT2 )
                continue;
            int k;
            for( k = 0; k < seen_count && seen[k] != f; k++ )
                ;
            if( k < seen_count || seen_count == 64 )
                continue;
            seen[seen_count++] = f;
            struct form_tally tally = { 0, 0, -1, 0, -1, 0 };
            g_tally = &tally;
            walk_config(k_slots[slot].name, k_slots[slot].type, rec_form, (void*)f);
            g_tally = NULL;
            printf("allforms %s %s%s fit=%d/%d", k_slots[slot].name, f->name,
                   f == slot_form(own, slot) ? "*" : "", tally.fit, tally.records);
            if( tally.first_unfit >= 0 )
                printf(" first_unfit=%lld end=%s unknown=%d left=%d", tally.first_unfit,
                       k_end_names[tally.first_end], tally.first_code, tally.first_left);
            printf("\n");
        }
    }
}
#endif

/* ---- main ----------------------------------------------------------------- */

static const char* g_types;

static bool
want(const char* name)
{
    if( !g_types )
        return true;
    size_t n = strlen(name);
    const char* p = g_types;
    while( *p )
    {
        const char* comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        if( len == n && strncmp(p, name, n) == 0 )
            return true;
        if( len == 6 && strncmp(p, "config", 6) == 0 )
        {
            for( size_t i = 0; i < sizeof(k_cfg_types) / sizeof(k_cfg_types[0]); i++ )
                if( strcmp(k_cfg_types[i].name, name) == 0 )
                    return true;
        }
        if( !comma )
            break;
        p = comma + 1;
    }
    return false;
}

int
main(
    int argc,
    char** argv)
{
    const char* cache_dir = NULL;
    const char* rev_name = NULL;
    for( int i = 1; i < argc; i++ )
    {
        if( strcmp(argv[i], "--cache") == 0 && i + 1 < argc )
            cache_dir = argv[++i];
        else if( strcmp(argv[i], "--rev") == 0 && i + 1 < argc )
            rev_name = argv[++i];
        else if( strcmp(argv[i], "--types") == 0 && i + 1 < argc )
            g_types = argv[++i];
        else if( strcmp(argv[i], "--forms") == 0 )
            g_forms = true;
        else if( strcmp(argv[i], "--allforms") == 0 )
            g_allforms = true;
        else if( strcmp(argv[i], "--dump") == 0 && i + 1 < argc )
        {
            /* TYPE or TYPE:ID: hex of source and re-encoded bytes. */
            static char spec[64];
            snprintf(spec, sizeof(spec), "%s", argv[++i]);
            char* colon = strchr(spec, ':');
            if( colon )
            {
                *colon = '\0';
                g_dump_id = atoll(colon + 1);
            }
            g_dump_type = spec;
        }
        else
        {
            fprintf(stderr,
                    "usage: formcensus --cache DIR --rev NAME [--types a,b] [--forms] [--allforms] [--dump TYPE[:ID]]\n"
                    "types: config (all config types) or obj,npc,...; bas model "
                    "mapterrain maplocs component clientscript sound song jingle patch\n");
            return 2;
        }
    }
    if( !cache_dir || !rev_name )
    {
        fprintf(stderr, "formcensus: --cache and --rev are required\n");
        return 2;
    }
    if( !RSCache_ProfileByName(rev_name, &g_profile) )
    {
        fprintf(stderr, "formcensus: unknown revision %s\n", rev_name);
        return 2;
    }
#if !CENSUS_NEW
    if( g_forms || g_allforms )
    {
        fprintf(stderr, "formcensus: --forms/--allforms need the revision-table tree\n");
        return 2;
    }
#endif
    g_disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !g_disk )
    {
        fprintf(stderr, "formcensus: cannot open %s\n", cache_dir);
        return 1;
    }
    RSCache_Dat2DiskSetProfile(g_disk, &g_profile);
    signal(SIGABRT, on_abort);

    char keys[1200];
    snprintf(keys, sizeof(keys), "%s/xteas.json", cache_dir);
    RSCache_XteaConfigLoadKeys(keys);

#if CENSUS_NEW
    if( g_allforms )
    {
        census_allforms(want);
        RSCache_Dat2DiskFree(g_disk);
        return 0;
    }
#endif
    census_configs(want);
    if( want("bas") && RSCache_IsRs2Dat2(&g_profile) )
        walk_config("bas", CENSUS_TYPE_BAS, rec_bas, NULL);
#if CENSUS_NEW
    if( g_forms )
        census_forms(want);
#endif
    if( want("model") )
        walk_table("model", RSCACHE_DAT2_TABLE_MODELS, -1, 0, true, rec_model, NULL);
    if( want("mapterrain") || want("maplocs") )
        census_maps(want("mapterrain"), want("maplocs"));
    if( want("component") )
        census_components();
    if( want("clientscript") )
        walk_table("clientscript", RSCACHE_DAT2_TABLE_CLIENTSCRIPT, -1, 0, true,
                   rec_clientscript, NULL);
    if( want("sound") )
        walk_table("sound", RSCACHE_DAT2_TABLE_SOUND_EFFECTS, -1, 0, true, rec_sound, NULL);
    if( want("song") )
        walk_table("song", RSCACHE_DAT2_TABLE_MUSIC_TRACKS, -1, 0, true, rec_song, NULL);
    if( want("jingle") )
        walk_table("jingle", RSCACHE_DAT2_TABLE_MUSIC_JINGLES, -1, 0, true, rec_song, NULL);
    if( want("patch") )
        walk_table("patch", RSCACHE_DAT2_TABLE_MUSIC_PATCHES, -1, 0, true, rec_patch, NULL);

    RSCache_Dat2DiskFree(g_disk);
    return 0;
}
