/*
 * The cache of a LostCity build from before on-demand (225). See
 * platform_x_io_jag.h for what is answered and in which shape.
 *
 * Everything here is a transcription of the 225 client's own readers
 * (LostCity_JavaClient branch 225): Model.unpack and the Model(int)
 * constructor for the model streams, AnimBase.unpack / AnimFrame.unpack for
 * the animation streams, client.read() packets 237 / 132 / 220 / 80 / 20 and
 * client.buildScene() for the map files. The index built at New is the
 * reference's Metadata table and nothing more: per model, where its slice of
 * each stream starts and how long it is, so a model is cut out of the
 * streams when it is asked for, not decoded up front.
 */
#include "platform_x_io_jag.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/* The streams the `models` archive carries, in the order this file names
 * them. */
enum
{
    JAG_OB_HEAD = 0,
    JAG_OB_FACE1, /* face colours, g2 each */
    JAG_OB_FACE2, /* face infos */
    JAG_OB_FACE3, /* face priorities */
    JAG_OB_FACE4, /* face alphas */
    JAG_OB_FACE5, /* face labels */
    JAG_OB_POINT1, /* vertex flags */
    JAG_OB_POINT2, /* vertex x, smart deltas */
    JAG_OB_POINT3, /* vertex y */
    JAG_OB_POINT4, /* vertex z */
    JAG_OB_POINT5, /* vertex labels */
    JAG_OB_VERTEX1, /* face indices, smart deltas */
    JAG_OB_VERTEX2, /* face index compression types */
    JAG_OB_AXIS, /* textured faces, 3 x g2 each */
    JAG_FRAME_HEAD,
    JAG_FRAME_TRAN1,
    JAG_FRAME_TRAN2,
    JAG_FRAME_DEL,
    JAG_BASE_HEAD,
    JAG_BASE_TYPE,
    JAG_BASE_LABEL,
    JAG_STREAM_COUNT,
};

static char const* const k_stream_names[JAG_STREAM_COUNT] = {
    "ob_head.dat",    "ob_face1.dat",    "ob_face2.dat",    "ob_face3.dat",  "ob_face4.dat",
    "ob_face5.dat",   "ob_point1.dat",   "ob_point2.dat",   "ob_point3.dat", "ob_point4.dat",
    "ob_point5.dat",  "ob_vertex1.dat",  "ob_vertex2.dat",  "ob_axis.dat",   "frame_head.dat",
    "frame_tran1.dat", "frame_tran2.dat", "frame_del.dat",  "base_head.dat", "base_type.dat",
    "base_label.dat",
};

/* One model: the reference's Metadata, with the lengths its constructor
 * learns by reading (the smart streams), which is what lets the model be
 * copied out as one file. -1 = the stream is absent for this model. */
struct JagModel
{
    int present;
    int vertex_count;
    int face_count;
    int textured_count;
    int has_info;
    int priority;
    int has_alpha;
    int has_face_labels;
    int has_vertex_labels;
    int point1;
    int point2, point2_len;
    int point3, point3_len;
    int point4, point4_len;
    int point5;
    int vertex1, vertex1_len;
    int vertex2;
    int face1;
    int face2;
    int face3;
    int face4;
    int face5;
    int axis;
};

/* One animation frame, in frame_head order. */
struct JagFrame
{
    int id;
    int base;
    int group_count;
    int tran1;
    int tran2, tran2_len;
    int del;
};

/* One animation base: its slices of base_type and base_label, and the
 * frames built on it (a run of `frame_order`). */
struct JagBase
{
    int present;
    int length;
    int type;
    int label, label_len;
    int frame_first;
    int frame_count;
};

/* One table-2 archive: a run of one base's frames, `count` from `first` in
 * the base's run of `frame_order`. A base whose frames would overflow the
 * archive layout's u16 section lengths is cut into several (225's base 4 has
 * 2111 frames). */
struct JagAnimArchive
{
    int base;
    int first;
    int count;
};

/* A map file on its way, or arrived. */
struct JagMapFile
{
    int kind;
    int map_x;
    int map_z;
    int32_t crc;
    uint8_t* data;
    int total;
    int done;
};

struct PlatformXIOJag
{
    /* The decoded `models` archive; the streams point into it. */
    struct RSCache_FileListDat* archive;
    uint8_t const* stream[JAG_STREAM_COUNT];
    int stream_size[JAG_STREAM_COUNT];

    struct JagModel* models;
    int model_cap;

    struct JagFrame* frames;
    int frame_count;
    /* Frame indices grouped by base (counting sort), each base a run. */
    int* frame_order;
    struct JagBase* bases;
    int base_cap;
    struct JagAnimArchive* anim_archives;
    int anim_archive_count;

    /* The versionlist, encoded once: a jag archive's bytes. */
    uint8_t* versionlist;
    int versionlist_size;

    struct RSCache_MapSquares map_squares;
    int map_squares_cap;
    struct JagMapFile* map_files;
    int map_file_count;
    int map_file_cap;
};

/* --- stream readers ------------------------------------------------------ */

/* A cursor over one stream. Every read is bounds-checked: the streams are the
 * server's data, and a short one is reported, not trusted. */
struct JagCursor
{
    uint8_t const* data;
    int size;
    int pos;
    int overrun;
};

static void
cur_init(
    struct JagCursor* c,
    struct PlatformXIOJag const* jag,
    int stream)
{
    c->data = jag->stream[stream];
    c->size = jag->stream_size[stream];
    c->pos = 0;
    c->overrun = 0;
}

static int
cur_g1(struct JagCursor* c)
{
    if( c->pos + 1 > c->size )
    {
        c->overrun = 1;
        return 0;
    }
    return c->data[c->pos++];
}

static int
cur_g2(struct JagCursor* c)
{
    int hi = cur_g1(c);
    return (hi << 8) | cur_g1(c);
}

/* Skip one smart (Packet.gsmart / gsmarts: one byte below 0x80, else two). */
static void
cur_skip_smart(struct JagCursor* c)
{
    if( c->pos >= c->size )
    {
        c->overrun = 1;
        return;
    }
    c->pos += c->data[c->pos] < 128 ? 1 : 2;
    if( c->pos > c->size )
        c->overrun = 1;
}

static void
put_g1(
    uint8_t* out,
    int* at,
    int v)
{
    out[(*at)++] = (uint8_t)v;
}

static void
put_g2(
    uint8_t* out,
    int* at,
    int v)
{
    out[(*at)++] = (uint8_t)(v >> 8);
    out[(*at)++] = (uint8_t)v;
}

static void
put_bytes(
    uint8_t* out,
    int* at,
    struct PlatformXIOJag const* jag,
    int stream,
    int offset,
    int length)
{
    assert(offset >= 0);
    assert(length >= 0);
    assert(offset + length <= jag->stream_size[stream]);
    memcpy(out + *at, jag->stream[stream] + offset, (size_t)length);
    *at += length;
}

/* --- index ---------------------------------------------------------------- */

/* Model.unpack: walk ob_head, and the smart streams alongside it to learn
 * each model's slice lengths. 0 when a stream ran short. */
static int
index_models(struct PlatformXIOJag* jag)
{
    struct JagCursor head, point1, point2, point3, point4, vertex1, vertex2;
    int count;
    int max_id = -1;
    int face1 = 0, face2 = 0, face3 = 0, face4 = 0, face5 = 0, point5 = 0, axis = 0;

    cur_init(&head, jag, JAG_OB_HEAD);
    count = cur_g2(&head);
    /* Each entry is twelve bytes and starts with its id: the largest sizes
     * the table before the walk. */
    for( int i = 0; i < count; i++ )
    {
        int at = 2 + i * 12;
        int id;

        if( at + 2 > head.size )
            return 0;
        id = (head.data[at] << 8) | head.data[at + 1];
        if( id > max_id )
            max_id = id;
    }
    jag->model_cap = max_id + 1;
    jag->models = ToriMem_Calloc(ToriMem_Assets(), (size_t)(jag->model_cap > 0 ? jag->model_cap : 1),
                                 sizeof(*jag->models));
    assert(jag->models);

    cur_init(&point1, jag, JAG_OB_POINT1);
    cur_init(&point2, jag, JAG_OB_POINT2);
    cur_init(&point3, jag, JAG_OB_POINT3);
    cur_init(&point4, jag, JAG_OB_POINT4);
    cur_init(&vertex1, jag, JAG_OB_VERTEX1);
    cur_init(&vertex2, jag, JAG_OB_VERTEX2);

    for( int i = 0; i < count; i++ )
    {
        int id = cur_g2(&head);
        struct JagModel* m = &jag->models[id];

        m->present = 1;
        m->vertex_count = cur_g2(&head);
        m->face_count = cur_g2(&head);
        m->textured_count = cur_g1(&head);
        m->point1 = point1.pos;
        m->point2 = point2.pos;
        m->point3 = point3.pos;
        m->point4 = point4.pos;
        m->vertex1 = vertex1.pos;
        m->vertex2 = vertex2.pos;
        m->has_info = cur_g1(&head);
        m->priority = cur_g1(&head);
        m->has_alpha = cur_g1(&head);
        m->has_face_labels = cur_g1(&head);
        m->has_vertex_labels = cur_g1(&head);

        for( int v = 0; v < m->vertex_count; v++ )
        {
            int flags = cur_g1(&point1);

            if( flags & 0x1 )
                cur_skip_smart(&point2);
            if( flags & 0x2 )
                cur_skip_smart(&point3);
            if( flags & 0x4 )
                cur_skip_smart(&point4);
        }
        for( int f = 0; f < m->face_count; f++ )
        {
            if( cur_g1(&vertex2) == 1 )
            {
                cur_skip_smart(&vertex1);
                cur_skip_smart(&vertex1);
            }
            cur_skip_smart(&vertex1);
        }
        m->point2_len = point2.pos - m->point2;
        m->point3_len = point3.pos - m->point3;
        m->point4_len = point4.pos - m->point4;
        m->vertex1_len = vertex1.pos - m->vertex1;

        m->face1 = face1;
        face1 += m->face_count * 2;
        m->face2 = m->has_info == 1 ? face2 : -1;
        if( m->has_info == 1 )
            face2 += m->face_count;
        m->face3 = m->priority == 255 ? face3 : -1;
        if( m->priority == 255 )
            face3 += m->face_count;
        m->face4 = m->has_alpha == 1 ? face4 : -1;
        if( m->has_alpha == 1 )
            face4 += m->face_count;
        m->face5 = m->has_face_labels == 1 ? face5 : -1;
        if( m->has_face_labels == 1 )
            face5 += m->face_count;
        m->point5 = m->has_vertex_labels == 1 ? point5 : -1;
        if( m->has_vertex_labels == 1 )
            point5 += m->vertex_count;
        m->axis = axis;
        axis += m->textured_count * 6;
    }

    if( head.overrun || point1.overrun || point2.overrun || point3.overrun || point4.overrun ||
        vertex1.overrun || vertex2.overrun || face1 > jag->stream_size[JAG_OB_FACE1] ||
        face2 > jag->stream_size[JAG_OB_FACE2] || face3 > jag->stream_size[JAG_OB_FACE3] ||
        face4 > jag->stream_size[JAG_OB_FACE4] || face5 > jag->stream_size[JAG_OB_FACE5] ||
        point5 > jag->stream_size[JAG_OB_POINT5] || axis > jag->stream_size[JAG_OB_AXIS] )
        return 0;
    return 1;
}

/* AnimBase.unpack and AnimFrame.unpack, as an index: each base's slices and
 * each frame's, then the frames grouped by base. 0 when a stream ran short. */
static int
index_anims(struct PlatformXIOJag* jag)
{
    struct JagCursor bhead, btype, blabel, fhead, tran1, tran2, del;
    int base_count;
    int frame_count;
    int* fill;

    cur_init(&bhead, jag, JAG_BASE_HEAD);
    cur_init(&btype, jag, JAG_BASE_TYPE);
    cur_init(&blabel, jag, JAG_BASE_LABEL);
    base_count = cur_g2(&bhead);
    jag->base_cap = cur_g2(&bhead) + 1;
    jag->bases = ToriMem_Calloc(ToriMem_Assets(), (size_t)jag->base_cap, sizeof(*jag->bases));
    assert(jag->bases);
    for( int i = 0; i < base_count; i++ )
    {
        int id = cur_g2(&bhead);
        int length = cur_g1(&bhead);
        struct JagBase* b;

        if( id >= jag->base_cap )
            return 0;
        b = &jag->bases[id];
        b->present = 1;
        b->length = length;
        b->type = btype.pos;
        btype.pos += length;
        b->label = blabel.pos;
        for( int g = 0; g < length; g++ )
            blabel.pos += 1 + (blabel.pos < blabel.size ? blabel.data[blabel.pos] : 0);
        b->label_len = blabel.pos - b->label;
    }
    if( bhead.overrun || btype.pos > btype.size || blabel.pos > blabel.size )
        return 0;

    cur_init(&fhead, jag, JAG_FRAME_HEAD);
    cur_init(&tran1, jag, JAG_FRAME_TRAN1);
    cur_init(&tran2, jag, JAG_FRAME_TRAN2);
    cur_init(&del, jag, JAG_FRAME_DEL);
    frame_count = cur_g2(&fhead);
    (void)cur_g2(&fhead); /* the largest frame id */
    jag->frame_count = frame_count;
    jag->frames =
        ToriMem_Calloc(ToriMem_Assets(), (size_t)(frame_count > 0 ? frame_count : 1), sizeof(*jag->frames));
    assert(jag->frames);
    for( int i = 0; i < frame_count; i++ )
    {
        struct JagFrame* f = &jag->frames[i];

        f->id = cur_g2(&fhead);
        f->del = del.pos++;
        f->base = cur_g2(&fhead);
        f->group_count = cur_g1(&fhead);
        f->tran1 = tran1.pos;
        f->tran2 = tran2.pos;
        for( int g = 0; g < f->group_count; g++ )
        {
            int flags = cur_g1(&tran1);

            if( flags <= 0 )
                continue;
            for( int bit = 1; bit <= 4; bit <<= 1 )
                if( flags & bit )
                    cur_skip_smart(&tran2);
        }
        f->tran2_len = tran2.pos - f->tran2;
        if( f->base >= jag->base_cap || !jag->bases[f->base].present )
            return 0;
        jag->bases[f->base].frame_count++;
    }
    if( fhead.overrun || tran1.overrun || tran2.overrun || del.pos > del.size )
        return 0;

    /* Group by base, keeping frame_head order inside each group. */
    jag->frame_order =
        ToriMem_Alloc(ToriMem_Assets(), (size_t)(frame_count > 0 ? frame_count : 1) * sizeof(int));
    assert(jag->frame_order);
    fill = ToriMem_Calloc(ToriMem_Assets(), (size_t)jag->base_cap, sizeof(int));
    assert(fill);
    for( int b = 0, at = 0; b < jag->base_cap; b++ )
    {
        jag->bases[b].frame_first = at;
        at += jag->bases[b].frame_count;
    }
    for( int i = 0; i < frame_count; i++ )
    {
        struct JagBase* b = &jag->bases[jag->frames[i].base];

        jag->frame_order[b->frame_first + fill[jag->frames[i].base]++] = i;
    }
    ToriMem_Free(ToriMem_Assets(), fill);

    /* The archives: each base's frames in runs whose sections fit u16
     * lengths. At most one archive per frame, so frame_count bounds them. */
    jag->anim_archives = ToriMem_Alloc(
        ToriMem_Assets(),
        (size_t)(frame_count > 0 ? frame_count : 1) * sizeof(*jag->anim_archives));
    assert(jag->anim_archives);
    jag->anim_archive_count = 0;
    for( int b = 0; b < jag->base_cap; b++ )
    {
        struct JagBase const* base = &jag->bases[b];
        int at = 0;

        while( at < base->frame_count )
        {
            struct JagAnimArchive* a = &jag->anim_archives[jag->anim_archive_count++];
            int tran1 = 0;
            int tran2 = 0;

            a->base = b;
            a->first = at;
            a->count = 0;
            while( at < base->frame_count )
            {
                struct JagFrame const* f = &jag->frames[jag->frame_order[base->frame_first + at]];

                if( a->count > 0 && ((a->count + 1) * 3 > 0xFFFF || tran1 + f->group_count > 0xFFFF ||
                                        tran2 + f->tran2_len > 0xFFFF) )
                    break;
                tran1 += f->group_count;
                tran2 += f->tran2_len;
                a->count++;
                at++;
            }
        }
    }
    return 1;
}

/* The versionlist this era lacks: `anim_version`, 1 for every animation
 * archive (the sequence loader's directory of them). */
static int
build_versionlist(struct PlatformXIOJag* jag)
{
    struct RSCache_FileListDat list;
    char* files[1];
    int sizes[1];
    int hashes[1];
    uint8_t* versions;
    uint32_t bound;
    uint32_t written;

    versions = ToriMem_Calloc(
        ToriMem_Assets(), (size_t)(jag->anim_archive_count > 0 ? jag->anim_archive_count : 1), 2);
    assert(versions);
    for( int a = 0; a < jag->anim_archive_count; a++ )
        versions[a * 2 + 1] = 1;

    files[0] = (char*)versions;
    sizes[0] = jag->anim_archive_count * 2;
    hashes[0] = RSCache_ArchiveNameHashDat("anim_version");
    list.files = files;
    list.file_sizes = sizes;
    list.file_name_hashes = hashes;
    list.file_count = 1;

    bound = RSCache_FileListDatEncodeBound(&list);
    jag->versionlist = ToriMem_Alloc(ToriMem_Assets(), bound);
    assert(jag->versionlist);
    written = RSCache_FileListDatEncode(&list, false, jag->versionlist, bound);
    ToriMem_Free(ToriMem_Assets(), versions);
    if( written == 0 )
        return 0;
    jag->versionlist_size = (int)written;
    return 1;
}

/* --- api ------------------------------------------------------------------ */

struct PlatformXIOJag*
PlatformXIOJag_New(
    char* models_jag,
    int models_jag_size)
{
    struct PlatformXIOJag* jag;

    assert(models_jag);
    assert(models_jag_size > 0);

    jag = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*jag));
    assert(jag);
    jag->archive = RSCache_FileListDatNewFromDecode(models_jag, models_jag_size);
    if( !jag->archive )
    {
        TORIRS_ERR("jag: the models archive did not decode (%d bytes)\n", models_jag_size);
        PlatformXIOJag_Free(jag);
        return NULL;
    }
    for( int s = 0; s < JAG_STREAM_COUNT; s++ )
    {
        int idx = RSCache_FileListDatFindFileByName(jag->archive, k_stream_names[s]);

        if( idx < 0 )
        {
            TORIRS_ERR("jag: the models archive has no %s\n", k_stream_names[s]);
            PlatformXIOJag_Free(jag);
            return NULL;
        }
        jag->stream[s] = (uint8_t const*)jag->archive->files[idx];
        jag->stream_size[s] = jag->archive->file_sizes[idx];
    }
    if( !index_models(jag) || !index_anims(jag) || !build_versionlist(jag) )
    {
        TORIRS_ERR("jag: the models archive's streams do not agree with their heads\n");
        PlatformXIOJag_Free(jag);
        return NULL;
    }
    TORIRS_LOG("jag: %d models, %d animation frames on %d bases in %d archives\n",
        jag->model_cap,
        jag->frame_count,
        jag->base_cap,
        jag->anim_archive_count);
    return jag;
}

void
PlatformXIOJag_Free(struct PlatformXIOJag* jag)
{
    if( !jag )
        return;
    if( jag->archive )
        RSCache_FileListDatFree(jag->archive);
    for( int i = 0; i < jag->map_file_count; i++ )
        ToriMem_Free(ToriMem_Net(), jag->map_files[i].data);
    ToriMem_Free(ToriMem_Net(), jag->map_files);
    ToriMem_Free(ToriMem_Net(), jag->map_squares.squares);
    ToriMem_Free(ToriMem_Assets(), jag->versionlist);
    ToriMem_Free(ToriMem_Assets(), jag->models);
    ToriMem_Free(ToriMem_Assets(), jag->frames);
    ToriMem_Free(ToriMem_Assets(), jag->frame_order);
    ToriMem_Free(ToriMem_Assets(), jag->bases);
    ToriMem_Free(ToriMem_Assets(), jag->anim_archives);
    ToriMem_Free(ToriMem_Assets(), jag);
}

/* An answer in the disk layer's shape: lib:rscache's, freed by
 * RSCache_Dat1DiskArchiveFree. Takes `data` (RSCACHE_MALLOC'd). */
static struct RSCache_Dat1DiskArchive*
jag_archive(
    int table_id,
    int archive_id,
    uint8_t* data,
    int size,
    enum RSCache_ArchiveFormat format)
{
    struct RSCache_Dat1DiskArchive* archive = RSCACHE_CALLOC(1, sizeof(*archive));

    assert(archive);
    archive->data = (char*)data;
    archive->data_size = size;
    archive->archive_id = archive_id;
    archive->table_id = table_id;
    archive->format = format;
    return archive;
}

struct RSCache_Dat1DiskArchive*
PlatformXIOJag_VersionList(struct PlatformXIOJag* jag)
{
    uint8_t* data;

    assert(jag);
    data = RSCACHE_MALLOC((size_t)jag->versionlist_size);
    assert(data);
    memcpy(data, jag->versionlist, (size_t)jag->versionlist_size);
    return jag_archive(
        RSCACHE_DAT1_DISK_TABLE_CONFIGS,
        RSCACHE_DAT1_CONFIG_VERSION_LIST,
        data,
        jag->versionlist_size,
        RSCACHE_ARCHIVE_FORMAT_DAT_MULTIFILE);
}

/*
 * The classic one-file model (what the later builds store in idx1, and what
 * the dat1 decoder's ob2 arm reads): the model's slice of each stream, in the
 * file's section order, then the 18-byte trailer.
 */
struct RSCache_Dat1DiskArchive*
PlatformXIOJag_Model(
    struct PlatformXIOJag* jag,
    int model_id)
{
    struct JagModel const* m;
    int vc, fc, tc;
    int size;
    int at = 0;
    uint8_t* out;

    assert(jag);
    assert(model_id >= 0);
    if( model_id >= jag->model_cap || !jag->models[model_id].present )
        return NULL;
    m = &jag->models[model_id];
    vc = m->vertex_count;
    fc = m->face_count;
    tc = m->textured_count;

    size = vc + fc + (m->priority == 255 ? fc : 0) + (m->has_face_labels == 1 ? fc : 0) +
           (m->has_info == 1 ? fc : 0) + (m->has_vertex_labels == 1 ? vc : 0) +
           (m->has_alpha == 1 ? fc : 0) + m->vertex1_len + fc * 2 + tc * 6 + m->point2_len +
           m->point3_len + m->point4_len + 18;
    out = RSCACHE_MALLOC((size_t)size);
    assert(out);

    put_bytes(out, &at, jag, JAG_OB_POINT1, m->point1, vc);
    put_bytes(out, &at, jag, JAG_OB_VERTEX2, m->vertex2, fc);
    if( m->priority == 255 )
        put_bytes(out, &at, jag, JAG_OB_FACE3, m->face3, fc);
    if( m->has_face_labels == 1 )
        put_bytes(out, &at, jag, JAG_OB_FACE5, m->face5, fc);
    if( m->has_info == 1 )
        put_bytes(out, &at, jag, JAG_OB_FACE2, m->face2, fc);
    if( m->has_vertex_labels == 1 )
        put_bytes(out, &at, jag, JAG_OB_POINT5, m->point5, vc);
    if( m->has_alpha == 1 )
        put_bytes(out, &at, jag, JAG_OB_FACE4, m->face4, fc);
    put_bytes(out, &at, jag, JAG_OB_VERTEX1, m->vertex1, m->vertex1_len);
    put_bytes(out, &at, jag, JAG_OB_FACE1, m->face1, fc * 2);
    put_bytes(out, &at, jag, JAG_OB_AXIS, m->axis, tc * 6);
    put_bytes(out, &at, jag, JAG_OB_POINT2, m->point2, m->point2_len);
    put_bytes(out, &at, jag, JAG_OB_POINT3, m->point3, m->point3_len);
    put_bytes(out, &at, jag, JAG_OB_POINT4, m->point4, m->point4_len);

    put_g2(out, &at, vc);
    put_g2(out, &at, fc);
    put_g1(out, &at, tc);
    put_g1(out, &at, m->has_info);
    put_g1(out, &at, m->priority);
    put_g1(out, &at, m->has_alpha);
    put_g1(out, &at, m->has_face_labels);
    put_g1(out, &at, m->has_vertex_labels);
    put_g2(out, &at, m->point2_len);
    put_g2(out, &at, m->point3_len);
    put_g2(out, &at, m->point4_len);
    put_g2(out, &at, m->vertex1_len);
    assert(at == size);

    return jag_archive(
        RSCACHE_DAT1_DISK_TABLE_MODELS, model_id, out, size, RSCACHE_ARCHIVE_FORMAT_DAT);
}

/*
 * One base and its frames in the on-demand archive layout
 * (RSCache_Dat1AnimBaseFramesNewDecode): head (u16 count, then per frame u16
 * id and u8 group count), the frames' tran1 slices, their tran2 slices, their
 * delays, the base (u8 length, the types, each group's u8 count and labels),
 * then the four section lengths -- the head's without its leading count.
 */
struct RSCache_Dat1DiskArchive*
PlatformXIOJag_AnimBase(
    struct PlatformXIOJag* jag,
    int archive_id)
{
    struct JagAnimArchive const* a;
    struct JagBase const* b;
    int tran1_len = 0;
    int tran2_len = 0;
    int head_len;
    int size;
    int at = 0;
    uint8_t* out;

    assert(jag);
    assert(archive_id >= 0);
    if( archive_id >= jag->anim_archive_count )
        return NULL;
    a = &jag->anim_archives[archive_id];
    b = &jag->bases[a->base];
    for( int i = 0; i < a->count; i++ )
    {
        struct JagFrame const* f = &jag->frames[jag->frame_order[b->frame_first + a->first + i]];

        tran1_len += f->group_count;
        tran2_len += f->tran2_len;
    }
    head_len = a->count * 3;
    /* Cut to fit at index (index_anims); a single frame bigger than a u16
     * section is not a frame this layout can carry. */
    assert(head_len <= 0xFFFF);
    assert(tran1_len <= 0xFFFF);
    assert(tran2_len <= 0xFFFF);
    size = 2 + head_len + tran1_len + tran2_len + a->count + 1 + b->length + b->label_len + 8;
    out = RSCACHE_MALLOC((size_t)size);
    assert(out);

    put_g2(out, &at, a->count);
    for( int i = 0; i < a->count; i++ )
    {
        struct JagFrame const* f = &jag->frames[jag->frame_order[b->frame_first + a->first + i]];

        put_g2(out, &at, f->id);
        put_g1(out, &at, f->group_count);
    }
    for( int i = 0; i < a->count; i++ )
    {
        struct JagFrame const* f = &jag->frames[jag->frame_order[b->frame_first + a->first + i]];

        put_bytes(out, &at, jag, JAG_FRAME_TRAN1, f->tran1, f->group_count);
    }
    for( int i = 0; i < a->count; i++ )
    {
        struct JagFrame const* f = &jag->frames[jag->frame_order[b->frame_first + a->first + i]];

        put_bytes(out, &at, jag, JAG_FRAME_TRAN2, f->tran2, f->tran2_len);
    }
    for( int i = 0; i < a->count; i++ )
    {
        struct JagFrame const* f = &jag->frames[jag->frame_order[b->frame_first + a->first + i]];

        put_bytes(out, &at, jag, JAG_FRAME_DEL, f->del, 1);
    }
    put_g1(out, &at, b->length);
    put_bytes(out, &at, jag, JAG_BASE_TYPE, b->type, b->length);
    put_bytes(out, &at, jag, JAG_BASE_LABEL, b->label, b->label_len);
    put_g2(out, &at, head_len);
    put_g2(out, &at, tran1_len);
    put_g2(out, &at, tran2_len);
    put_g2(out, &at, a->count);
    assert(at == size);

    return jag_archive(
        RSCACHE_DAT1_DISK_TABLE_ANIMATIONS, archive_id, out, size, RSCACHE_ARCHIVE_FORMAT_DAT);
}

/* --- map squares ---------------------------------------------------------- */

struct RSCache_MapSquares*
PlatformXIOJag_MapSquares(struct PlatformXIOJag* jag)
{
    assert(jag);
    return &jag->map_squares;
}

static struct JagMapFile*
map_file_find(
    struct PlatformXIOJag* jag,
    int kind,
    int map_x,
    int map_z)
{
    for( int i = 0; i < jag->map_file_count; i++ )
    {
        struct JagMapFile* f = &jag->map_files[i];

        if( f->kind == kind && f->map_x == map_x && f->map_z == map_z )
            return f;
    }
    return NULL;
}

int
PlatformXIOJag_MapExpect(
    struct PlatformXIOJag* jag,
    int count,
    int32_t const* squares,
    int32_t const* crcs,
    int32_t* out_kind,
    int32_t* out_x,
    int32_t* out_z,
    int cap)
{
    struct JagMapFile* next;
    int next_count = 0;
    int asks = 0;

    assert(jag);
    assert(count >= 0);
    if( count == 0 )
    {
        jag->map_squares.squares_count = 0;
        return 0;
    }
    assert(squares);
    assert(crcs);
    assert(out_kind);
    assert(out_x);
    assert(out_z);

    if( count > jag->map_squares_cap )
    {
        jag->map_squares.squares = ToriMem_Realloc(
            ToriMem_Net(), jag->map_squares.squares, (size_t)count * sizeof(*jag->map_squares.squares));
        assert(jag->map_squares.squares);
        jag->map_squares_cap = count;
    }
    next = ToriMem_Calloc(ToriMem_Net(), (size_t)count * 2, sizeof(*next));
    assert(next);

    for( int i = 0; i < count; i++ )
    {
        int map_x = squares[i] >> 8;
        int map_z = squares[i] & 0xFF;
        struct RSCache_MapSquare* sq = &jag->map_squares.squares[i];

        sq->map_id = RSCache_MapSquareId(map_x, map_z);
        sq->members = false;
        sq->terrain_archive_id = -1;
        sq->loc_archive_id = -1;
        for( int kind = 0; kind < 2; kind++ )
        {
            int32_t crc = crcs[i * 2 + kind];
            struct JagMapFile* held;
            struct JagMapFile* f;

            if( crc == 0 )
                continue;
            if( kind == 0 )
                sq->terrain_archive_id = (sq->map_id << 1) + kind;
            else
                sq->loc_archive_id = (sq->map_id << 1) + kind;

            f = &next[next_count++];
            held = map_file_find(jag, kind, map_x, map_z);
            if( held && held->done && held->crc == crc )
            {
                /* Kept: the square has not changed since it arrived. */
                *f = *held;
                held->data = NULL;
                continue;
            }
            f->kind = kind;
            f->map_x = map_x;
            f->map_z = map_z;
            f->crc = crc;
            if( asks < cap )
            {
                out_kind[asks] = kind;
                out_x[asks] = map_x;
                out_z[asks] = map_z;
                asks++;
            }
            else
                TORIRS_ERR("jag: more map files than one REBUILD_GETMAPS names (%d)\n", cap);
        }
    }
    jag->map_squares.squares_count = count;

    for( int i = 0; i < jag->map_file_count; i++ )
        ToriMem_Free(ToriMem_Net(), jag->map_files[i].data);
    ToriMem_Free(ToriMem_Net(), jag->map_files);
    jag->map_files = next;
    jag->map_file_count = next_count;
    jag->map_file_cap = count * 2;
    return asks;
}

void
PlatformXIOJag_MapChunk(
    struct PlatformXIOJag* jag,
    int kind,
    int map_x,
    int map_z,
    int offset,
    int total,
    uint8_t const* data,
    int data_length)
{
    struct JagMapFile* f;

    assert(jag);
    assert(data_length >= 0);
    /* The reference drops a chunk for a square the last rebuild did not name
     * (client.read() 132 / 220: `if (var7 != -1)`): a late answer to an older
     * request. */
    f = map_file_find(jag, kind, map_x, map_z);
    if( !f )
        return;
    if( offset < 0 || total <= 0 || offset + data_length > total )
    {
        TORIRS_ERR("jag: map %s %d_%d chunk %d+%d outside its %d bytes; dropped\n",
            kind ? "loc" : "land",
            map_x,
            map_z,
            offset,
            data_length,
            total);
        return;
    }
    if( !f->data || f->total != total )
    {
        ToriMem_Free(ToriMem_Net(), f->data);
        f->data = ToriMem_Alloc(ToriMem_Net(), (size_t)total);
        assert(f->data);
        f->total = total;
        f->done = 0;
    }
    if( data_length > 0 )
    {
        assert(data);
        memcpy(f->data + offset, data, (size_t)data_length);
    }
}

void
PlatformXIOJag_MapDone(
    struct PlatformXIOJag* jag,
    int kind,
    int map_x,
    int map_z)
{
    struct JagMapFile* f;
    int32_t crc;

    assert(jag);
    f = map_file_find(jag, kind, map_x, map_z);
    if( !f || !f->data )
        return;
    f->done = 1;
    crc = (int32_t)RSCache_Crc32Buffer(f->data, (size_t)f->total);
    if( crc != f->crc )
        TORIRS_ERR("jag: map %s %d_%d arrived with crc %d, the rebuild said %d\n",
            kind ? "loc" : "land",
            map_x,
            map_z,
            (int)crc,
            (int)f->crc);
}

int
PlatformXIOJag_MapPoll(
    struct PlatformXIOJag* jag,
    int archive_id,
    struct RSCache_Dat1DiskArchive** out)
{
    struct JagMapFile* f;
    int map_id = archive_id >> 1;
    int kind = archive_id & 1;
    int length;
    uint8_t* data;
    uint32_t got;

    assert(jag);
    assert(archive_id >= 0);
    assert(out);
    *out = NULL;
    f = map_file_find(jag, kind, map_id >> 8, map_id & 0xFF);
    if( !f )
        return 1;
    if( !f->done )
        return 0;
    /* The stored file: its unpacked length, then headerless bzip2
     * (client.buildScene: `g4`, then BZip2.read from offset 4). */
    if( f->total < 4 )
        return 1;
    length = (f->data[0] << 24) | (f->data[1] << 16) | (f->data[2] << 8) | f->data[3];
    if( length <= 0 )
        return 1;
    data = RSCACHE_MALLOC((size_t)length);
    assert(data);
    got = RSCache_CompressionBzipDecompress(data, length, f->data + 4, f->total - 4);
    if( (int)got != length )
    {
        TORIRS_ERR("jag: map %s square %d did not unpack (%u of %d bytes)\n",
            kind ? "loc" : "land",
            map_id,
            got,
            length);
        RSCACHE_FREE(data);
        return 1;
    }
    *out = jag_archive(RSCACHE_DAT1_DISK_TABLE_MAPS, archive_id, data, length, RSCACHE_ARCHIVE_FORMAT_DAT);
    return 1;
}
