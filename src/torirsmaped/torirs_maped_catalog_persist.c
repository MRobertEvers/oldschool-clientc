/*
 * The catalog's saved index (torirs_maped_catalog.h, "The saved index").
 *
 * BUILD NOTE: compiled INTO torirs_maped_catalog.c (an #include at its end),
 * which is itself compiled into torirs_maped.c: the statics are the
 * catalog's. Never put this file on a link line.
 *
 * One file per session: <session>/catalog/index.bin (never in the content
 * tree). It holds every source's parse (its path, mtime, size, the moment
 * that stat was taken, its contributions and string pool, a square's colour
 * histogram, an area file's areas and claims) and the merge built from them
 * (records, refs, areas, the atlas), so a start reads one file and answers
 * at once; then the tree is swept in the background like any freshness sweep
 * and only what differs is parsed again.
 *
 * Safety rules -- any doubt is a rebuild, never a crash or a stale answer:
 *   - a header with a magic, the format version and the schema hash
 *     (cat_persist_schema: this build's struct sizes, kind names, source
 *     types, merge order, field whitelists and CAT_PERSIST_SCHEMA, which a
 *     change to what any cat_parse_* records must bump); a mismatch is a
 *     rebuild from nothing;
 *   - every section checksummed (cat_persist_sum), the section table and the
 *     header too, the file's length stated; every offset, count and index in
 *     it range-checked before anything is built from it;
 *   - the content root, its revision's pack and maps folders and the active
 *     world must be the ones the file was written for;
 *   - written to a temporary file and renamed over the old one (a crash
 *     leaves the old index or a stray temporary file, never half of one);
 *   - the racy rule the packers use (docs/PACK_REVCONFIG.md, "A build that follows another"):
 *   a source whose mtime was not at least 2 s older than the moment
 *     its stat was taken is written with an mtime no file has
 *     (CAT_MTIME_SMUDGED, git's "smudge"), so the validation reads its bytes
 *     again; every other source is trusted while its size and mtime are equal
 *     (inequality, never "newer than");
 *   - the validation sweep also re-reads whatever a parse depends on beyond
 *     its own file (cat_context_check) and drops sources whose files went;
 *   - TORIRSMAPED_CATALOG_PERSIST_VERIFY (torirsmaped --verify-catalog)
 *     builds the index from nothing on a worker thread once the served one is
 *     validated and logs every difference between their canonical dumps.
 */

#define CAT_PERSIST_MAGIC "TRSCATIX"
#define CAT_PERSIST_FORMAT 1u
/** Bump when any cat_parse_* changes what it records for the same bytes, or
 *  the merge changes what it builds from the same contributions: a saved
 *  index from before is then rebuilt rather than trusted. */
/* b: mtimes are the listing's full resolution on Windows (TRDir), were whole seconds.
 * 2026-12-16: the record, script and spawn sources are the files the world's
 * lists name (the area, then the world), never a folder walked for them.
 * 2026-12-16b: no server-overlay source; every listed record file is one.
 * 2026-12-16c: the stats and combat ledgers are no source; a record view is its
 * block alone. */
#define CAT_PERSIST_SCHEMA "torirs-catalog-schema 2026-12-16c"
#define CAT_PERSIST_FILE "index.bin"
/** git's racy margin: whole-second file systems, 2 s on FAT/exFAT. */
#define CAT_RACY_NS 2000000000LL
/** Write behind: a change is saved once nothing has changed for this long. */
#define CAT_PERSIST_COALESCE_MS 1500.0

enum cat_persist_section
{
    CAT_SEC_META = 1,
    CAT_SEC_STRINGS,
    CAT_SEC_STORAGES,
    CAT_SEC_SOURCES,
    CAT_SEC_CONTRIBS,
    CAT_SEC_POOLS,
    CAT_SEC_HIST,
    CAT_SEC_AREA_SRCS,
    CAT_SEC_CLAIMS,
    CAT_SEC_RECORDS,
    CAT_SEC_REFS,
    CAT_SEC_AREAS,
    CAT_SEC_SQUARES,
    CAT_SEC_SQUARE_AREAS,
    CAT_SEC_REGION_HEADS,
    CAT_SEC_REGION_NODES,
    CAT_SEC_SPAWN_COUNTS,
    CAT_SEC_COUNT_PLUS1,
};
#define CAT_SEC_COUNT (CAT_SEC_COUNT_PLUS1 - 1)

struct cat_disk_header
{
    char magic[8];
    uint32_t format;
    uint32_t section_count;
    uint64_t schema;
    uint64_t file_size;
    uint64_t table_sum;
    /** Over the header with this field 0. */
    uint64_t header_sum;
};

struct cat_disk_section
{
    uint32_t id;
    uint32_t pad;
    uint64_t offset;
    uint64_t size;
    uint64_t sum;
};

struct cat_disk_meta
{
    char content_dir[CAT_PATH_MAX];
    char pack_rel[CAT_PATH_MAX];
    char tree_maps[CAT_PATH_MAX];
    char world[64];
    uint64_t context_fp;
    int64_t saved_ns;
    int32_t source_count;
    int32_t record_count;
    int32_t ref_count;
    int32_t area_count;
    int32_t square_count;
    int32_t square_area_count;
    int32_t region_node_count;
    int32_t storage_count;
    uint32_t hash_slots;
    uint32_t pad;
};

struct cat_disk_source
{
    uint64_t path_off;
    uint64_t contrib_at;
    uint64_t pool_at;
    uint64_t pool_len;
    uint64_t hist_at;
    int64_t mtime_ns;
    int64_t size;
    int64_t stamp_ns;
    int32_t type;
    int32_t kind;
    int32_t contrib_count;
    int32_t hist_count;
    int32_t has_locs;
    int32_t loc_count;
    int32_t area_at;
    int32_t area_count;
    int32_t claim_at;
    int32_t claim_count;
};

/** A string of the merge, as the source pool it lies in. */
struct cat_disk_str
{
    int32_t source;
    uint32_t off;
};

struct cat_disk_record
{
    struct cat_disk_str name;
    struct cat_disk_str display;
    int32_t id;
    uint32_t prov;
    uint16_t kind;
    uint16_t flags;
    int32_t users;
    int32_t square;
    int32_t first_ref;
    int32_t last_ref;
};

struct cat_disk_area
{
    struct cat_disk_str internal;
    struct cat_disk_str external;
    int32_t is_main;
    int32_t claimed;
};

static void cat_persist_validated(struct ToriRSMapEdCatalog* catalog, const struct ToriRSMapEdCatalogStats* stats);

/* ---- checksums and the schema --------------------------------------------- */

/** A checksum of `size` bytes, eight at a time (the index is ~100 MB: a byte
 *  loop was a tenth of a second of the load). Not cryptographic: it catches
 *  a torn or damaged file. */
static uint64_t
cat_persist_sum(
    const void* data,
    size_t size)
{
    const unsigned char* p = data;
    uint64_t lane[4] = { 0x9E3779B97F4A7C15ull ^ (uint64_t)size, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull,
        0x27D4EB2F165667C5ull };
    uint64_t h;
    size_t i = 0;
    /* Four independent lanes: one lane's multiply chain ran at ~2 GB/s. */
    for( ; i + 32 <= size; i += 32 )
    {
        for( int k = 0; k < 4; k++ )
        {
            uint64_t w;
            memcpy(&w, p + i + (size_t)k * 8, 8);
            lane[k] ^= w;
            lane[k] *= 0xFF51AFD7ED558CCDull;
            lane[k] ^= lane[k] >> 29;
        }
    }
    h = lane[0] ^ (lane[1] * 31) ^ (lane[2] * 131) ^ (lane[3] * 1031);
    for( ; i < size; i++ )
    {
        h ^= p[i];
        h *= 0xC4CEB9FE1A85EC53ull;
    }
    h ^= h >> 33;
    return h;
}

static uint64_t
cat_persist_schema(void)
{
    /* TORIRS_CATALOG_SCHEMA_SALT: a test's stand-in for a server whose
     * parsers record something else. */
    const char* salt = getenv("TORIRS_CATALOG_SCHEMA_SALT");
    uint64_t schema;
    uint64_t fp;
    uint32_t sizes[] = { (uint32_t)sizeof(struct cat_contrib), (uint32_t)sizeof(struct cat_area_src),
        (uint32_t)sizeof(struct cat_claim), (uint32_t)sizeof(struct cat_ref), (uint32_t)sizeof(struct cat_square),
        (uint32_t)sizeof(struct cat_disk_meta), (uint32_t)sizeof(struct cat_disk_source),
        (uint32_t)sizeof(struct cat_disk_record), (uint32_t)sizeof(struct cat_disk_area), CAT_PATH_MAX,
        CAT_REGION_SPAN, CAT_LOC_SHAPES, TORIRSMAPED_CATALOG_KIND_COUNT, CAT_SRC_PENDING, CAT_MERGE_PASSES };

    fp = cat_fp_mix(1469598103934665603ull, CAT_PERSIST_SCHEMA, sizeof(CAT_PERSIST_SCHEMA));
    if( salt && salt[0] )
        fp = cat_fp_mix(fp, salt, strlen(salt));
    fp = cat_fp_mix(fp, sizes, sizeof(sizes));
    fp = cat_fp_mix(fp, k_cat_merge_order, sizeof(k_cat_merge_order));
    for( uint32_t kind = 0; kind < TORIRSMAPED_CATALOG_KIND_COUNT; kind++ )
    {
        const char* name = ToriRSMapEdCatalog_KindName(kind);
        const char* counted = cat_counted_family((int)kind);
        fp = cat_fp_mix(fp, name, strlen(name) + 1);
        for( const char* const* list = cat_whitelist((int)kind); *list; list++ )
            fp = cat_fp_mix(fp, *list, strlen(*list) + 1);
        if( counted )
            fp = cat_fp_mix(fp, counted, strlen(counted) + 1);
    }
    schema = fp ? fp : 1;
    return schema;
}

/* ---- threads (the writer and the verify build) ----------------------------- */

#if CAT_WARM_THREAD
struct cat_thread_start
{
    void (*fn)(void*);
    void* arg;
};

#ifdef _WIN32
static unsigned __stdcall
cat_thread_main(void* arg)
{
    struct cat_thread_start start = *(struct cat_thread_start*)arg;
    ToriMem_Free(ToriMem_Editor(), arg);
    start.fn(start.arg);
    ToriMem_ThreadExit();
    return 0;
}
#else
static void*
cat_thread_main(void* arg)
{
    struct cat_thread_start start = *(struct cat_thread_start*)arg;
    ToriMem_Free(ToriMem_Editor(), arg);
    start.fn(start.arg);
    ToriMem_ThreadExit();
    return NULL;
}
#endif

/** 1 when `fn(arg)` runs on a thread of its own (`*out` joins it). */
static int
cat_thread_spawn(
    void (*fn)(void*),
    void* arg,
    cat_warm_thread_t* out)
{
    struct cat_thread_start* start = ToriMem_Alloc(ToriMem_Editor(), sizeof(*start));
    assert(start);
    start->fn = fn;
    start->arg = arg;
#ifdef _WIN32
    {
        uintptr_t const handle = _beginthreadex(NULL, 0, cat_thread_main, start, 0, NULL);
        if( handle == 0 )
        {
            ToriMem_Free(ToriMem_Editor(), start);
            return 0;
        }
        *out = (HANDLE)handle;
    }
#else
    if( pthread_create(out, NULL, cat_thread_main, start) != 0 )
    {
        ToriMem_Free(ToriMem_Editor(), start);
        return 0;
    }
#endif
    return 1;
}

static void
cat_thread_join(cat_warm_thread_t thread)
{
#ifdef _WIN32
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
#else
    pthread_join(thread, NULL);
#endif
}
#endif

/* ---- files ---------------------------------------------------------------- */

static void
cat_persist_mkdirs(const char* dir)
{
    char path[CAT_PATH_MAX];
    snprintf(path, sizeof(path), "%s", dir);
    for( char* p = path + 1; *p; p++ )
    {
        if( *p != '/' && *p != '\\' )
            continue;
        *p = '\0';
#ifdef _WIN32
        (void)_mkdir(path);
#else
        (void)mkdir(path, 0755);
#endif
        *p = '/';
    }
#ifdef _WIN32
    (void)_mkdir(path);
#else
    (void)mkdir(path, 0755);
#endif
}

/** Write `data` to `path` through a temporary file and a rename: a reader
 *  sees the old file or the new one, never a part. 1 on success. */
static int
cat_persist_write_file(
    const char* path,
    const char* data,
    size_t size,
    char* why,
    size_t why_size)
{
    char temp[CAT_PATH_MAX + 64];
    FILE* f;
    size_t wrote;
    int closed;

    snprintf(temp, sizeof(temp), "%s.%ld.tmp", path, (long)getpid());
    f = fopen(temp, "wb");
    if( !f )
    {
        snprintf(why, why_size, "cannot write %s: %s", temp, strerror(errno));
        return 0;
    }
    wrote = fwrite(data, 1, size, f);
    closed = fclose(f) == 0;
    if( wrote != size || !closed )
    {
        snprintf(why, why_size, "short write to %s", temp);
        (void)remove(temp);
        return 0;
    }
#ifdef _WIN32
    if( !MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) )
    {
        snprintf(why, why_size, "cannot rename %s over %s (error %lu)", temp, path, (unsigned long)GetLastError());
        (void)remove(temp);
        return 0;
    }
#else
    if( rename(temp, path) != 0 )
    {
        snprintf(why, why_size, "cannot rename %s over %s: %s", temp, path, strerror(errno));
        (void)remove(temp);
        return 0;
    }
#endif
    return 1;
}

/* ---- writing --------------------------------------------------------------- */

struct cat_persist_out
{
    char* data;
    size_t size;
    size_t cap;
};

static size_t
cat_out_reserve(
    struct cat_persist_out* out,
    size_t size)
{
    size_t at = (out->size + 15u) & ~(size_t)15u;
    if( at + size > out->cap )
    {
        size_t cap = out->cap ? out->cap : (1u << 20);
        while( cap < at + size )
            cap *= 2;
        out->data = ToriMem_Realloc(ToriMem_Editor(), out->data, cap);
        assert(out->data);
        out->cap = cap;
    }
    memset(out->data + out->size, 0, at - out->size);
    out->size = at + size;
    return at;
}

/** Where `text` (a string of the merge) lies: the pool of one of the
 *  sources record `r`'s refs name, else of any WMA source (an area's names).
 *  0 when no pool holds it. */
static int
cat_persist_locate(
    const struct ToriRSMapEdCatalog* catalog,
    int32_t first_ref,
    const char* text,
    struct cat_disk_str* out)
{
    out->source = -1;
    out->off = 0;
    if( !text )
        return 1;
    for( int32_t r = first_ref; r >= 0; r = catalog->refs[r].next )
    {
        const struct cat_source* src = &catalog->sources[catalog->refs[r].source];
        if( src->pool && text >= src->pool && text < src->pool + src->pool_len )
        {
            out->source = catalog->refs[r].source;
            out->off = (uint32_t)(text - src->pool);
            return 1;
        }
    }
    for( int s = 0; s < catalog->source_count; s++ )
    {
        const struct cat_source* src = &catalog->sources[s];
        if( src->pool && text >= src->pool && text < src->pool + src->pool_len )
        {
            out->source = s;
            out->off = (uint32_t)(text - src->pool);
            return 1;
        }
    }
    return 0;
}

/** Whether the index can be written now: built, no job, no thread, and no
 *  record that only the authority holds (an unsaved copy is not the tree's). */
static int
cat_persist_writable(const struct ToriRSMapEdCatalog* catalog)
{
    if( !catalog->built || catalog->job.thread_live || catalog->job.phase != CAT_JOB_IDLE )
        return 0;
    for( int s = 0; s < catalog->source_count; s++ )
    {
        if( catalog->sources[s].type == CAT_SRC_PENDING || catalog->sources[s].dirty )
            return 0;
    }
    return 1;
}

/** The whole index as the file's bytes into `out` (owned by the caller).
 *  0 when it cannot be written (a merge string in no pool: never expected). */
static int
cat_persist_serialize(
    const struct ToriRSMapEdCatalog* catalog,
    struct cat_persist_out* out)
{
    struct cat_disk_section table[CAT_SEC_COUNT];
    size_t header_at;
    size_t table_at;
    size_t at;
    struct cat_disk_meta* meta;
    int64_t const now = cat_wall_ns();
    size_t strings = 0;
    size_t storages = 0;
    size_t contribs = 0;
    size_t pools = 0;
    size_t hists = 0;
    size_t area_srcs = 0;
    size_t claims = 0;

    memset(out, 0, sizeof(*out));
    memset(table, 0, sizeof(table));
    for( int s = 0; s < catalog->source_count; s++ )
    {
        const struct cat_source* src = &catalog->sources[s];
        strings += strlen(src->path) + 1;
        contribs += (size_t)src->contrib_count;
        pools += src->pool_len;
        hists += (size_t)src->hist_count * 2;
        area_srcs += (size_t)src->area_count;
        claims += (size_t)src->claim_count;
    }
    for( int i = 0; i < catalog->storage_count; i++ )
        storages += strlen(catalog->storages[i]) + 1;

    header_at = cat_out_reserve(out, sizeof(struct cat_disk_header));
    table_at = cat_out_reserve(out, sizeof(table));

#define CAT_SECTION(id_, size_)                                                                                       \
    do                                                                                                                \
    {                                                                                                                 \
        at = cat_out_reserve(out, (size_));                                                                           \
        table[(id_) - 1].id = (id_);                                                                                  \
        table[(id_) - 1].offset = at;                                                                                 \
        table[(id_) - 1].size = (size_);                                                                              \
    } while( 0 )

    CAT_SECTION(CAT_SEC_META, sizeof(struct cat_disk_meta));
    meta = (struct cat_disk_meta*)(out->data + at);
    snprintf(meta->content_dir, sizeof(meta->content_dir), "%s", catalog->content_dir);
    snprintf(meta->pack_rel, sizeof(meta->pack_rel), "%s", catalog->pack_rel);
    snprintf(meta->tree_maps, sizeof(meta->tree_maps), "%s", g_cat_tree_maps);
    snprintf(meta->world, sizeof(meta->world), "%s", g_cat_world);
    meta->context_fp = catalog->context_fp;
    meta->saved_ns = now;
    meta->source_count = catalog->source_count;
    meta->record_count = catalog->record_count;
    meta->ref_count = catalog->ref_count;
    meta->area_count = catalog->area_count;
    meta->square_count = catalog->square_count;
    meta->square_area_count = catalog->square_area_count;
    meta->region_node_count = catalog->region_node_count;
    meta->storage_count = catalog->storage_count;
    meta->hash_slots = catalog->hash_mask + 1;

    CAT_SECTION(CAT_SEC_STRINGS, strings);
    {
        char* p = out->data + at;
        for( int s = 0; s < catalog->source_count; s++ )
        {
            size_t const n = strlen(catalog->sources[s].path) + 1;
            memcpy(p, catalog->sources[s].path, n);
            p += n;
        }
    }
    CAT_SECTION(CAT_SEC_STORAGES, storages);
    {
        char* p = out->data + at;
        for( int i = 0; i < catalog->storage_count; i++ )
        {
            size_t const n = strlen(catalog->storages[i]) + 1;
            memcpy(p, catalog->storages[i], n);
            p += n;
        }
    }
    CAT_SECTION(CAT_SEC_SOURCES, (size_t)catalog->source_count * sizeof(struct cat_disk_source));
    {
        struct cat_disk_source* disk = (struct cat_disk_source*)(out->data + at);
        uint64_t path_off = 0;
        uint64_t contrib_at = 0;
        uint64_t pool_at = 0;
        uint64_t hist_at = 0;
        int32_t area_at = 0;
        int32_t claim_at = 0;
        for( int s = 0; s < catalog->source_count; s++ )
        {
            const struct cat_source* src = &catalog->sources[s];
            struct cat_disk_source* d = &disk[s];
            d->path_off = path_off;
            d->contrib_at = contrib_at;
            d->pool_at = pool_at;
            d->pool_len = src->pool_len;
            d->hist_at = hist_at;
            /* The racy rule: an mtime not 2 s older than its stat may hide a
             * same-size rewrite in its own tick; it is smudged, so the
             * validation reads the file again. */
            d->mtime_ns = src->mtime_ns + CAT_RACY_NS >= src->stamp_ns ? CAT_MTIME_SMUDGED : src->mtime_ns;
            d->size = src->size;
            d->stamp_ns = src->stamp_ns;
            d->type = src->type;
            d->kind = src->kind;
            d->contrib_count = src->contrib_count;
            d->hist_count = src->hist_count;
            d->has_locs = src->has_locs;
            d->loc_count = src->loc_count;
            d->area_at = area_at;
            d->area_count = src->area_count;
            d->claim_at = claim_at;
            d->claim_count = src->claim_count;
            path_off += strlen(src->path) + 1;
            contrib_at += (uint64_t)src->contrib_count;
            pool_at += src->pool_len;
            hist_at += (uint64_t)src->hist_count * 2;
            area_at += src->area_count;
            claim_at += src->claim_count;
        }
    }
    CAT_SECTION(CAT_SEC_CONTRIBS, contribs * sizeof(struct cat_contrib));
    {
        char* p = out->data + at;
        for( int s = 0; s < catalog->source_count; s++ )
        {
            size_t const n = (size_t)catalog->sources[s].contrib_count * sizeof(struct cat_contrib);
            if( n )
                memcpy(p, catalog->sources[s].contribs, n);
            p += n;
        }
    }
    CAT_SECTION(CAT_SEC_POOLS, pools);
    {
        char* p = out->data + at;
        for( int s = 0; s < catalog->source_count; s++ )
        {
            size_t const n = catalog->sources[s].pool_len;
            if( n )
                memcpy(p, catalog->sources[s].pool, n);
            p += n;
        }
    }
    CAT_SECTION(CAT_SEC_HIST, hists * sizeof(uint32_t));
    {
        char* p = out->data + at;
        for( int s = 0; s < catalog->source_count; s++ )
        {
            size_t const n = (size_t)catalog->sources[s].hist_count * 2 * sizeof(uint32_t);
            if( n )
                memcpy(p, catalog->sources[s].hist, n);
            p += n;
        }
    }
    CAT_SECTION(CAT_SEC_AREA_SRCS, area_srcs * sizeof(struct cat_area_src));
    {
        char* p = out->data + at;
        for( int s = 0; s < catalog->source_count; s++ )
        {
            size_t const n = (size_t)catalog->sources[s].area_count * sizeof(struct cat_area_src);
            if( n )
                memcpy(p, catalog->sources[s].areas, n);
            p += n;
        }
    }
    CAT_SECTION(CAT_SEC_CLAIMS, claims * sizeof(struct cat_claim));
    {
        char* p = out->data + at;
        for( int s = 0; s < catalog->source_count; s++ )
        {
            size_t const n = (size_t)catalog->sources[s].claim_count * sizeof(struct cat_claim);
            if( n )
                memcpy(p, catalog->sources[s].claims, n);
            p += n;
        }
    }
    CAT_SECTION(CAT_SEC_RECORDS, (size_t)catalog->record_count * sizeof(struct cat_disk_record));
    {
        struct cat_disk_record* disk = (struct cat_disk_record*)(out->data + at);
        for( int r = 0; r < catalog->record_count; r++ )
        {
            const struct cat_record* rec = &catalog->records[r];
            struct cat_disk_record* d = &disk[r];
            if( !cat_persist_locate(catalog, rec->first_ref, rec->name, &d->name)
                || !cat_persist_locate(catalog, rec->first_ref, rec->display, &d->display) )
            {
                TORIRS_ERR("torirsmaped: catalog: not saved: record %d's name lies in no source pool\n", r);
                ToriMem_Free(ToriMem_Editor(), out->data);
                memset(out, 0, sizeof(*out));
                return 0;
            }
            d->id = rec->id;
            d->prov = rec->prov;
            d->kind = rec->kind;
            d->flags = rec->flags;
            d->users = rec->users;
            d->square = rec->square;
            d->first_ref = rec->first_ref;
            d->last_ref = rec->last_ref;
        }
    }
    CAT_SECTION(CAT_SEC_REFS, (size_t)catalog->ref_count * sizeof(struct cat_ref));
    if( catalog->ref_count )
        memcpy(out->data + at, catalog->refs, (size_t)catalog->ref_count * sizeof(struct cat_ref));
    CAT_SECTION(CAT_SEC_AREAS, (size_t)catalog->area_count * sizeof(struct cat_disk_area));
    {
        struct cat_disk_area* disk = (struct cat_disk_area*)(out->data + at);
        for( int a = 0; a < catalog->area_count; a++ )
        {
            if( !cat_persist_locate(catalog, -1, catalog->areas[a].internal, &disk[a].internal)
                || !cat_persist_locate(catalog, -1, catalog->areas[a].external, &disk[a].external) )
            {
                TORIRS_ERR("torirsmaped: catalog: not saved: area %d's name lies in no source pool\n", a);
                ToriMem_Free(ToriMem_Editor(), out->data);
                memset(out, 0, sizeof(*out));
                return 0;
            }
            disk[a].is_main = catalog->areas[a].is_main;
            disk[a].claimed = catalog->areas[a].claimed;
        }
    }
    CAT_SECTION(CAT_SEC_SQUARES, (size_t)catalog->square_count * sizeof(struct cat_square));
    if( catalog->square_count )
        memcpy(out->data + at, catalog->squares, (size_t)catalog->square_count * sizeof(struct cat_square));
    CAT_SECTION(CAT_SEC_SQUARE_AREAS, (size_t)catalog->square_area_count * sizeof(int));
    if( catalog->square_area_count )
        memcpy(out->data + at, catalog->square_areas, (size_t)catalog->square_area_count * sizeof(int));
    CAT_SECTION(CAT_SEC_REGION_HEADS, catalog->region_heads ? (size_t)CAT_REGION_SPAN * CAT_REGION_SPAN * 4 : 0);
    if( catalog->region_heads )
        memcpy(out->data + at, catalog->region_heads, (size_t)CAT_REGION_SPAN * CAT_REGION_SPAN * 4);
    CAT_SECTION(CAT_SEC_REGION_NODES, (size_t)catalog->region_node_count * 2 * sizeof(int32_t));
    if( catalog->region_node_count )
        memcpy(out->data + at, catalog->region_nodes, (size_t)catalog->region_node_count * 2 * sizeof(int32_t));
    CAT_SECTION(CAT_SEC_SPAWN_COUNTS, catalog->spawn_counts ? (size_t)CAT_REGION_SPAN * CAT_REGION_SPAN * 4 : 0);
    if( catalog->spawn_counts )
        memcpy(out->data + at, catalog->spawn_counts, (size_t)CAT_REGION_SPAN * CAT_REGION_SPAN * 4);
#undef CAT_SECTION

    for( int i = 0; i < CAT_SEC_COUNT; i++ )
        table[i].sum = cat_persist_sum(out->data + table[i].offset, (size_t)table[i].size);
    memcpy(out->data + table_at, table, sizeof(table));
    {
        struct cat_disk_header header;
        memset(&header, 0, sizeof(header));
        memcpy(header.magic, CAT_PERSIST_MAGIC, 8);
        header.format = CAT_PERSIST_FORMAT;
        header.section_count = CAT_SEC_COUNT;
        header.schema = cat_persist_schema();
        header.file_size = out->size;
        header.table_sum = cat_persist_sum(table, sizeof(table));
        header.header_sum = cat_persist_sum(&header, sizeof(header));
        memcpy(out->data + header_at, &header, sizeof(header));
    }
    return 1;
}

/* ---- reading --------------------------------------------------------------- */

/** A C string at `off` of `base[0..size)`: it ends inside. */
static int
cat_persist_str_ok(
    const char* base,
    uint64_t size,
    uint64_t off)
{
    return off < size && memchr(base + off, '\0', (size_t)(size - off)) != NULL;
}

/** A contribution's or area's pool offset: CAT_NONE, or inside the pool.
 *  The pool's last byte is checked to be a NUL (cat_persist_check), so a
 *  string from any offset inside ends inside; a fields list
 *  ("k\0v\0...\0\0") is as the parser wrote it, which the checksum vouches
 *  for (walking every list was most of a 100 ms check). */
static int
cat_persist_pool_ok(
    const char* pool,
    uint64_t pool_len,
    uint32_t off,
    int list)
{
    (void)pool;
    (void)list;
    return off == CAT_NONE || off < pool_len;
}

/** Every check a loaded file must pass before anything is built from it.
 *  0 with the reason in `why`. */
static int
cat_persist_check(
    const struct ToriRSMapEdCatalog* catalog,
    const char* data,
    size_t size,
    const struct cat_disk_section** out_table,
    char* why,
    size_t why_size)
{
    struct cat_disk_header header;
    const struct cat_disk_section* table;
    const struct cat_disk_meta* meta;
    const struct cat_disk_source* sources;
    const char* strings;
    const char* pools;
    uint64_t total_contribs;
    uint64_t total_hist;
    uint64_t total_area_srcs;
    uint64_t total_claims;

#define CAT_REJECT(...)                                                                                               \
    do                                                                                                                \
    {                                                                                                                 \
        snprintf(why, why_size, __VA_ARGS__);                                                                         \
        return 0;                                                                                                     \
    } while( 0 )

    if( size < sizeof(header) + CAT_SEC_COUNT * sizeof(struct cat_disk_section) )
        CAT_REJECT("truncated (%zu bytes)", size);
    memcpy(&header, data, sizeof(header));
    if( memcmp(header.magic, CAT_PERSIST_MAGIC, 8) != 0 )
        CAT_REJECT("not a saved catalog index");
    {
        uint64_t const stated = header.header_sum;
        header.header_sum = 0;
        if( cat_persist_sum(&header, sizeof(header)) != stated )
            CAT_REJECT("its header is damaged");
    }
    if( header.format != CAT_PERSIST_FORMAT )
        CAT_REJECT("format %u, this server writes %u", header.format, CAT_PERSIST_FORMAT);
    if( header.schema != cat_persist_schema() )
        CAT_REJECT("written by a server with another catalog schema");
    if( header.section_count != CAT_SEC_COUNT )
        CAT_REJECT("%u sections, expected %d", header.section_count, CAT_SEC_COUNT);
    if( header.file_size != size )
        CAT_REJECT("%zu bytes where its header says %llu (truncated or grown)", size,
            (unsigned long long)header.file_size);
    table = (const struct cat_disk_section*)(data + ((sizeof(header) + 15u) & ~(size_t)15u));
    if( (const char*)(table + CAT_SEC_COUNT) > data + size )
        CAT_REJECT("truncated section table");
    if( cat_persist_sum(table, CAT_SEC_COUNT * sizeof(*table)) != header.table_sum )
        CAT_REJECT("its section table is damaged");
    for( int i = 0; i < CAT_SEC_COUNT; i++ )
    {
        if( table[i].id != (uint32_t)(i + 1) || table[i].offset % 16 != 0 || table[i].offset > size
            || table[i].size > size - table[i].offset )
            CAT_REJECT("section %d is out of the file", i + 1);
        if( cat_persist_sum(data + table[i].offset, (size_t)table[i].size) != table[i].sum )
            CAT_REJECT("section %d fails its checksum", i + 1);
    }
#define CAT_SEC(id_) (data + table[(id_) - 1].offset)
#define CAT_SECSIZE(id_) (table[(id_) - 1].size)
    if( CAT_SECSIZE(CAT_SEC_META) != sizeof(struct cat_disk_meta) )
        CAT_REJECT("its meta section has the wrong size");
    meta = (const struct cat_disk_meta*)CAT_SEC(CAT_SEC_META);
    if( !memchr(meta->content_dir, 0, sizeof(meta->content_dir)) || !memchr(meta->pack_rel, 0, sizeof(meta->pack_rel))
        || !memchr(meta->tree_maps, 0, sizeof(meta->tree_maps))
        || !memchr(meta->world, 0, sizeof(meta->world)) )
        CAT_REJECT("its meta section is damaged");
    if( strcmp(meta->content_dir, catalog->content_dir) != 0 )
        CAT_REJECT("written for the content tree %s", meta->content_dir);
    if( strcmp(meta->pack_rel, catalog->pack_rel) != 0 || strcmp(meta->tree_maps, g_cat_tree_maps) != 0 )
        CAT_REJECT("written for the tree's revision %s (now %s)", meta->pack_rel, catalog->pack_rel);
    if( strcmp(meta->world, g_cat_world) != 0 )
        CAT_REJECT("written for the world '%s' (now '%s')", meta->world, g_cat_world);
    if( meta->source_count < 0 || meta->record_count < 0 || meta->ref_count < 0 || meta->area_count < 0
        || meta->square_count < 0 || meta->square_area_count < 0 || meta->region_node_count < 0
        || meta->storage_count < 1 || meta->hash_slots < 1024 || (meta->hash_slots & (meta->hash_slots - 1)) != 0
        || meta->hash_slots > (1u << 28) )
        CAT_REJECT("its counts are damaged");
    if( CAT_SECSIZE(CAT_SEC_SOURCES) != (uint64_t)meta->source_count * sizeof(struct cat_disk_source)
        || CAT_SECSIZE(CAT_SEC_RECORDS) != (uint64_t)meta->record_count * sizeof(struct cat_disk_record)
        || CAT_SECSIZE(CAT_SEC_REFS) != (uint64_t)meta->ref_count * sizeof(struct cat_ref)
        || CAT_SECSIZE(CAT_SEC_AREAS) != (uint64_t)meta->area_count * sizeof(struct cat_disk_area)
        || CAT_SECSIZE(CAT_SEC_SQUARES) != (uint64_t)meta->square_count * sizeof(struct cat_square)
        || CAT_SECSIZE(CAT_SEC_SQUARE_AREAS) != (uint64_t)meta->square_area_count * sizeof(int)
        || CAT_SECSIZE(CAT_SEC_REGION_HEADS) != (uint64_t)CAT_REGION_SPAN * CAT_REGION_SPAN * 4
        || CAT_SECSIZE(CAT_SEC_REGION_NODES) != (uint64_t)meta->region_node_count * 8
        || CAT_SECSIZE(CAT_SEC_SPAWN_COUNTS) != (uint64_t)CAT_REGION_SPAN * CAT_REGION_SPAN * 4
        || CAT_SECSIZE(CAT_SEC_CONTRIBS) % sizeof(struct cat_contrib) != 0
        || CAT_SECSIZE(CAT_SEC_HIST) % 8 != 0 || CAT_SECSIZE(CAT_SEC_AREA_SRCS) % sizeof(struct cat_area_src) != 0
        || CAT_SECSIZE(CAT_SEC_CLAIMS) % sizeof(struct cat_claim) != 0 )
        CAT_REJECT("its sections disagree with its counts");
    /* The storages: "maps", then worlds, NUL-separated, as many as said. */
    {
        const char* p = CAT_SEC(CAT_SEC_STORAGES);
        uint64_t const n = CAT_SECSIZE(CAT_SEC_STORAGES);
        uint64_t off = 0;
        for( int i = 0; i < meta->storage_count; i++ )
        {
            if( !cat_persist_str_ok(p, n, off) )
                CAT_REJECT("its storage list is damaged");
            off += strlen(p + off) + 1;
        }
        if( strcmp(p, "maps") != 0 || off != n )
            CAT_REJECT("its storage list is damaged");
    }
    sources = (const struct cat_disk_source*)CAT_SEC(CAT_SEC_SOURCES);
    strings = CAT_SEC(CAT_SEC_STRINGS);
    pools = CAT_SEC(CAT_SEC_POOLS);
    total_contribs = CAT_SECSIZE(CAT_SEC_CONTRIBS) / sizeof(struct cat_contrib);
    total_hist = CAT_SECSIZE(CAT_SEC_HIST) / 4;
    total_area_srcs = CAT_SECSIZE(CAT_SEC_AREA_SRCS) / sizeof(struct cat_area_src);
    total_claims = CAT_SECSIZE(CAT_SEC_CLAIMS) / sizeof(struct cat_claim);
    for( int s = 0; s < meta->source_count; s++ )
    {
        const struct cat_disk_source* d = &sources[s];
        const struct cat_contrib* contribs;
        const char* pool;

        if( !cat_persist_str_ok(strings, CAT_SECSIZE(CAT_SEC_STRINGS), d->path_off)
            || strlen(strings + d->path_off) >= CAT_PATH_MAX || d->type < 0 || d->type >= CAT_SRC_PENDING
            || d->contrib_count < 0 || d->hist_count < 0 || d->area_count < 0 || d->claim_count < 0
            || d->area_at < 0 || d->claim_at < 0 || d->size < 0 || d->pool_len >= CAT_NONE
            || d->contrib_at + (uint64_t)d->contrib_count > total_contribs
            || d->pool_at > CAT_SECSIZE(CAT_SEC_POOLS) || d->pool_len > CAT_SECSIZE(CAT_SEC_POOLS) - d->pool_at
            || d->hist_at + (uint64_t)d->hist_count * 2 > total_hist
            || (uint64_t)d->area_at + (uint64_t)d->area_count > total_area_srcs
            || (uint64_t)d->claim_at + (uint64_t)d->claim_count > total_claims
            || (d->pool_len > 0 && pools[d->pool_at + d->pool_len - 1] != '\0') )
            CAT_REJECT("source %d is damaged", s);
        if( s > 0 && strcmp(strings + sources[s - 1].path_off, strings + d->path_off) >= 0 )
            CAT_REJECT("its sources are out of order");
        contribs = (const struct cat_contrib*)CAT_SEC(CAT_SEC_CONTRIBS) + d->contrib_at;
        pool = pools + d->pool_at;
        for( int c = 0; c < d->contrib_count; c++ )
        {
            if( !cat_persist_pool_ok(pool, d->pool_len, contribs[c].name, 0)
                || !cat_persist_pool_ok(pool, d->pool_len, contribs[c].display, 0)
                || !cat_persist_pool_ok(pool, d->pool_len, contribs[c].fields, 1)
                || contribs[c].kind >= TORIRSMAPED_CATALOG_KIND_COUNT )
                CAT_REJECT("a contribution of %s is damaged", strings + d->path_off);
        }
        for( int a = 0; a < d->area_count; a++ )
        {
            const struct cat_area_src* area = (const struct cat_area_src*)CAT_SEC(CAT_SEC_AREA_SRCS) + d->area_at + a;
            if( area->internal == CAT_NONE || area->external == CAT_NONE
                || !cat_persist_pool_ok(pool, d->pool_len, area->internal, 0)
                || !cat_persist_pool_ok(pool, d->pool_len, area->external, 0) )
                CAT_REJECT("an area of %s is damaged", strings + d->path_off);
        }
        for( int c = 0; c < d->claim_count; c++ )
        {
            const struct cat_claim* claim = (const struct cat_claim*)CAT_SEC(CAT_SEC_CLAIMS) + d->claim_at + c;
            if( claim->area == CAT_NONE || !cat_persist_pool_ok(pool, d->pool_len, claim->area, 0) )
                CAT_REJECT("a claim of %s is damaged", strings + d->path_off);
        }
    }
    /* The merge: every index in range, every string in its source's pool. */
    {
        const struct cat_disk_record* records = (const struct cat_disk_record*)CAT_SEC(CAT_SEC_RECORDS);
        const struct cat_ref* refs = (const struct cat_ref*)CAT_SEC(CAT_SEC_REFS);
        const struct cat_disk_area* areas = (const struct cat_disk_area*)CAT_SEC(CAT_SEC_AREAS);
        const struct cat_square* squares = (const struct cat_square*)CAT_SEC(CAT_SEC_SQUARES);
        const int* square_areas = (const int*)CAT_SEC(CAT_SEC_SQUARE_AREAS);
        const int32_t* heads = (const int32_t*)CAT_SEC(CAT_SEC_REGION_HEADS);
        const int32_t* nodes = (const int32_t*)CAT_SEC(CAT_SEC_REGION_NODES);

#define CAT_STR_OK(str_, need_)                                                                                       \
    ((str_).source == -1 ? !(need_)                                                                                   \
                         : ((str_).source >= 0 && (str_).source < meta->source_count                                  \
                               && (uint64_t)(str_).off < sources[(str_).source].pool_len))
        for( int r = 0; r < meta->record_count; r++ )
        {
            const struct cat_disk_record* d = &records[r];
            if( !CAT_STR_OK(d->name, 1) || !CAT_STR_OK(d->display, 0) || d->kind >= TORIRSMAPED_CATALOG_KIND_COUNT
                || d->first_ref < -1 || d->first_ref >= meta->ref_count || d->last_ref < -1
                || d->last_ref >= meta->ref_count || d->square < -1 || d->square >= meta->square_count )
                CAT_REJECT("record %d is damaged", r);
        }
        for( int i = 0; i < meta->ref_count; i++ )
        {
            if( refs[i].source < 0 || refs[i].source >= meta->source_count || refs[i].contrib < 0
                || refs[i].contrib >= sources[refs[i].source].contrib_count || refs[i].next < -1
                || refs[i].next >= meta->ref_count )
                CAT_REJECT("ref %d is damaged", i);
        }
        for( int a = 0; a < meta->area_count; a++ )
        {
            if( !CAT_STR_OK(areas[a].internal, 1) || !CAT_STR_OK(areas[a].external, 1) )
                CAT_REJECT("area %d is damaged", a);
        }
#undef CAT_STR_OK
        for( int q = 0; q < meta->square_count; q++ )
        {
            const struct cat_square* sq = &squares[q];
            if( sq->storage < 0 || sq->storage >= meta->storage_count || sq->record < 0
                || sq->record >= meta->record_count || sq->area_first < 0 || sq->area_n < 0
                || (int64_t)sq->area_first + sq->area_n > meta->square_area_count || sq->primary_area < -1
                || sq->primary_area >= meta->area_count )
                CAT_REJECT("square %d is damaged", q);
        }
        for( int i = 0; i < meta->square_area_count; i++ )
        {
            if( square_areas[i] < 0 || square_areas[i] >= meta->area_count )
                CAT_REJECT("a square's area list is damaged");
        }
        for( int i = 0; i < CAT_REGION_SPAN * CAT_REGION_SPAN; i++ )
        {
            if( heads[i] < -1 || heads[i] >= meta->region_node_count )
                CAT_REJECT("the region table is damaged");
        }
        for( int i = 0; i < meta->region_node_count; i++ )
        {
            if( nodes[i * 2] < 0 || nodes[i * 2] >= meta->area_count || nodes[i * 2 + 1] < -1
                || nodes[i * 2 + 1] >= meta->region_node_count )
                CAT_REJECT("the region table is damaged");
        }
    }
#undef CAT_REJECT
    *out_table = table;
    return 1;
}

/** Build the index from a checked file, taking `data` (the sources borrow
 *  it; freed with the catalog). The catalog is empty and idle. */
static void
cat_persist_adopt(
    struct ToriRSMapEdCatalog* catalog,
    char* data,
    size_t size,
    const struct cat_disk_section* table)
{
    const struct cat_disk_meta* meta = (const struct cat_disk_meta*)CAT_SEC(CAT_SEC_META);
    const struct cat_disk_source* disk = (const struct cat_disk_source*)CAT_SEC(CAT_SEC_SOURCES);
    const char* strings = CAT_SEC(CAT_SEC_STRINGS);
    char* pools = (char*)CAT_SEC(CAT_SEC_POOLS);
    struct cat_contrib* contribs = (struct cat_contrib*)CAT_SEC(CAT_SEC_CONTRIBS);
    uint32_t* hist = (uint32_t*)CAT_SEC(CAT_SEC_HIST);
    struct cat_area_src* area_srcs = (struct cat_area_src*)CAT_SEC(CAT_SEC_AREA_SRCS);
    struct cat_claim* claims = (struct cat_claim*)CAT_SEC(CAT_SEC_CLAIMS);

    assert(catalog->source_count == 0);
    catalog->persist.blob = data;
    catalog->persist.blob_size = size;
    catalog->sources = cat_grow(catalog->sources, &catalog->source_cap, meta->source_count + 1,
        sizeof(*catalog->sources));
    for( int s = 0; s < meta->source_count; s++ )
    {
        const struct cat_disk_source* d = &disk[s];
        struct cat_source* src = &catalog->sources[s];
        memset(src, 0, sizeof(*src));
        src->path = ToriMem_Strdup(ToriMem_Editor(), strings + d->path_off);
        assert(src->path);
        src->hash = cat_hash_bytes(src->path);
        src->type = d->type;
        src->kind = d->kind;
        src->mtime_ns = d->mtime_ns;
        src->size = d->size;
        src->stamp_ns = d->stamp_ns;
        src->borrowed = 1;
        src->contribs = d->contrib_count ? contribs + d->contrib_at : NULL;
        src->contrib_count = d->contrib_count;
        src->pool = d->pool_len ? pools + d->pool_at : NULL;
        src->pool_len = d->pool_len;
        src->hist = d->hist_count ? hist + d->hist_at : NULL;
        src->hist_count = d->hist_count;
        src->has_locs = d->has_locs;
        src->loc_count = d->loc_count;
        src->areas = d->area_count ? area_srcs + d->area_at : NULL;
        src->area_count = d->area_count;
        src->claims = d->claim_count ? claims + d->claim_at : NULL;
        src->claim_count = d->claim_count;
    }
    catalog->source_count = meta->source_count;
    cat_path_index_rebuild(catalog);
    {
        const char* p = CAT_SEC(CAT_SEC_STORAGES);
        char** storages = NULL;
        int count = 0;
        int cap = 0;
        for( int i = 0; i < meta->storage_count; i++ )
        {
            cat_storages_add(&storages, &count, &cap, p);
            p += strlen(p) + 1;
        }
        cat_storages_free(catalog->storages, catalog->storage_count);
        catalog->storages = storages;
        catalog->storage_count = count;
    }

    cat_index_reset(catalog, meta->record_count + 1, meta->hash_slots);
    {
        const struct cat_disk_record* records = (const struct cat_disk_record*)CAT_SEC(CAT_SEC_RECORDS);
        for( int r = 0; r < meta->record_count; r++ )
        {
            const struct cat_disk_record* d = &records[r];
            struct cat_record* rec = &catalog->records[r];
            memset(rec, 0, sizeof(*rec));
            rec->name = catalog->sources[d->name.source].pool + d->name.off;
            rec->display = d->display.source >= 0 ? catalog->sources[d->display.source].pool + d->display.off : NULL;
            rec->id = d->id;
            rec->prov = d->prov;
            rec->kind = d->kind;
            rec->flags = d->flags;
            rec->users = d->users;
            rec->square = d->square;
            rec->first_ref = d->first_ref;
            rec->last_ref = d->last_ref;
        }
        catalog->record_count = meta->record_count;
    }
    if( meta->ref_count + 1 > catalog->refs_cap )
        catalog->refs = cat_grow(catalog->refs, &catalog->refs_cap, meta->ref_count + 1, sizeof(*catalog->refs));
    memcpy(catalog->refs, CAT_SEC(CAT_SEC_REFS), (size_t)meta->ref_count * sizeof(struct cat_ref));
    catalog->ref_count = meta->ref_count;
    /* The chains in record order, as cat_merge links them. */
    cat_index_rehash(catalog, meta->hash_slots);

    {
        const struct cat_disk_area* areas = (const struct cat_disk_area*)CAT_SEC(CAT_SEC_AREAS);
        ToriMem_Free(ToriMem_Editor(), catalog->areas);
        catalog->areas = NULL;
        if( meta->area_count )
        {
            catalog->areas = ToriMem_Alloc(ToriMem_Editor(), (size_t)meta->area_count * sizeof(*catalog->areas));
            assert(catalog->areas);
        }
        for( int a = 0; a < meta->area_count; a++ )
        {
            catalog->areas[a].internal = catalog->sources[areas[a].internal.source].pool + areas[a].internal.off;
            catalog->areas[a].external = catalog->sources[areas[a].external.source].pool + areas[a].external.off;
            catalog->areas[a].is_main = areas[a].is_main;
            catalog->areas[a].claimed = areas[a].claimed;
        }
        catalog->area_count = meta->area_count;
    }
#define CAT_COPY(field_, id_, count_)                                                                                 \
    do                                                                                                                \
    {                                                                                                                 \
        ToriMem_Free(ToriMem_Editor(), (field_));                                                                     \
        (field_) = NULL;                                                                                              \
        if( CAT_SECSIZE(id_) )                                                                                        \
        {                                                                                                             \
            (field_) = ToriMem_Alloc(ToriMem_Editor(), (size_t)CAT_SECSIZE(id_));                                     \
            assert(field_);                                                                                           \
            memcpy((field_), CAT_SEC(id_), (size_t)CAT_SECSIZE(id_));                                                 \
        }                                                                                                             \
        (void)(count_);                                                                                               \
    } while( 0 )
    CAT_COPY(catalog->squares, CAT_SEC_SQUARES, meta->square_count);
    catalog->square_count = meta->square_count;
    CAT_COPY(catalog->square_areas, CAT_SEC_SQUARE_AREAS, meta->square_area_count);
    catalog->square_area_count = meta->square_area_count;
    CAT_COPY(catalog->region_heads, CAT_SEC_REGION_HEADS, 0);
    CAT_COPY(catalog->region_nodes, CAT_SEC_REGION_NODES, meta->region_node_count);
    catalog->region_node_count = meta->region_node_count;
    CAT_COPY(catalog->spawn_counts, CAT_SEC_SPAWN_COUNTS, 0);
#undef CAT_COPY
    catalog->context_fp = meta->context_fp;
    catalog->chains_live = 0;
    catalog->storages_changed = 0;
    catalog->built = 1;
    catalog->invalid = 0;
    catalog->last_refresh = time(NULL);
    catalog->kind_index_valid = 0;
    catalog->revision++;
    catalog->counters.merges++;
}
#undef CAT_SEC
#undef CAT_SECSIZE

/** Read `path` whole into a block of the editor group. NULL when it cannot
 *  be read (absent is the common case: a first open). */
static char*
cat_persist_slurp(
    const char* path,
    size_t* out_size)
{
    struct stat st;
    char* data;
    size_t got = 0;
    int fd = open(path, O_RDONLY | O_BINARY);
    if( fd < 0 )
        return NULL;
    if( fstat(fd, &st) != 0 || st.st_size <= 0 )
    {
        close(fd);
        return NULL;
    }
    data = ToriMem_Alloc(ToriMem_Editor(), (size_t)st.st_size + 16);
    assert(data);
    while( got < (size_t)st.st_size )
    {
        size_t const want = (size_t)st.st_size - got;
        ssize_t n = read(fd, data + got, (unsigned)(want > (1u << 30) ? (1u << 30) : want));
        if( n <= 0 )
            break;
        got += (size_t)n;
    }
    close(fd);
    *out_size = got;
    return data;
}

/** Load the saved index into an empty, idle catalog. 1 when it serves from
 *  it now; 0 (the reason logged and in `persist.why`) when it builds from
 *  nothing as before. */
static int
cat_persist_load(struct ToriRSMapEdCatalog* catalog)
{
    struct cat_persist* persist = &catalog->persist;
    double const t0 = cat_now_ms();
    double t_read;
    double t_check;
    const struct cat_disk_section* table = NULL;
    size_t size = 0;
    char* data;

    assert(!catalog->built);
    assert(catalog->source_count == 0);
    data = cat_persist_slurp(persist->path, &size);
    if( !data )
    {
        snprintf(persist->why, sizeof(persist->why), "no saved index at %s", persist->path);
        TORIRS_REPORT("torirsmaped: catalog: %s: building from nothing\n", persist->why);
        return 0;
    }
    t_read = cat_now_ms();
    /* What the file was written against: the world and the pack files. */
    cat_world_note(catalog);
    if( !cat_persist_check(catalog, data, size, &table, persist->why, sizeof(persist->why)) )
    {
        TORIRS_REPORT("torirsmaped: catalog: saved index %s not used (%s): building from nothing\n", persist->path,
            persist->why);
        ToriMem_Free(ToriMem_Editor(), data);
        persist->rejected++;
        return 0;
    }
    t_check = cat_now_ms();
    cat_persist_adopt(catalog, data, size, table);
    persist->loaded = 1;
    persist->validate = 1;
    persist->saved_revision = catalog->revision;
    persist->load_ms = cat_now_ms() - t0;
    persist->why[0] = '\0';
    FrameStats_Mark(FRAME_STATS_MARK_CATALOG_READY);
    TORIRS_REPORT("torirsmaped: catalog: saved index loaded in %.0f ms (read %.0f ms, %.1f MB; checks %.0f ms; "
               "build %.0f ms): %d sources, %d records, %d squares; validating against the tree\n",
        persist->load_ms, t_read - t0, (double)size / 1048576.0, t_check - t_read, cat_now_ms() - t_check,
        catalog->source_count, catalog->record_count, catalog->square_count);
    return 1;
}

/* ---- the write behind ------------------------------------------------------ */

static void
cat_persist_writer_run(void* arg)
{
    struct cat_persist* persist = arg;
    char why[256];
    why[0] = '\0';
    persist->writer_ok = cat_persist_write_file(persist->path, persist->out, persist->out_size, why, sizeof(why));
    snprintf(persist->writer_why, sizeof(persist->writer_why), "%s", why);
    __atomic_store_n(&persist->writer_done, 1, __ATOMIC_RELEASE);
}

/** A write's end: say how it went and give the bytes back. */
static void
cat_persist_writer_finish(struct cat_persist* persist)
{
    persist->writer_live = 0;
    if( persist->writer_ok )
    {
        persist->writes++;
        TORIRS_LOG("torirsmaped: catalog: saved the index (%.1f MB) to %s in %.0f ms\n",
            (double)persist->out_size / 1048576.0, persist->path, cat_now_ms() - persist->write_started_ms);
    }
    else
        TORIRS_ERR("torirsmaped: catalog: could not save the index: %s\n", persist->writer_why);
    ToriMem_Free(ToriMem_Editor(), persist->out);
    persist->out = NULL;
    persist->out_size = 0;
}

/** Take a finished writer back (`wait`: wait for one still writing). */
static void
cat_persist_writer_join(
    struct ToriRSMapEdCatalog* catalog,
    int wait)
{
    struct cat_persist* persist = &catalog->persist;
    if( !persist->writer_live )
        return;
    if( !wait && !__atomic_load_n(&persist->writer_done, __ATOMIC_ACQUIRE) )
        return;
#if CAT_WARM_THREAD
    cat_thread_join(persist->writer);
#endif
    cat_persist_writer_finish(persist);
}

/** Write the index now if it moved since the file was written. `wait`: on
 *  this thread, to its end (the close, a test); else on a writer thread.
 *  1 when a write was started (or done). */
static int
cat_persist_save(
    struct ToriRSMapEdCatalog* catalog,
    int wait)
{
    struct cat_persist* persist = &catalog->persist;
    struct cat_persist_out out;

    cat_persist_writer_join(catalog, 1);
    if( !persist->dir[0] || persist->saved_revision == catalog->revision || !cat_persist_writable(catalog) )
        return 0;
    persist->write_started_ms = cat_now_ms();
    if( !cat_persist_serialize(catalog, &out) )
    {
        persist->saved_revision = catalog->revision;
        return 0;
    }
    cat_persist_mkdirs(persist->dir);
    persist->out = out.data;
    persist->out_size = out.size;
    persist->saved_revision = catalog->revision;
    persist->dirty_since_ms = 0.0;
    persist->writer_done = 0;
    persist->writer_live = 1;
#if CAT_WARM_THREAD
    if( !wait && cat_thread_spawn(cat_persist_writer_run, persist, &persist->writer) )
        return 1;
#else
    (void)wait;
#endif
    /* On this thread: the close, a test, or no thread to be had. */
    cat_persist_writer_run(persist);
    cat_persist_writer_finish(persist);
    return 1;
}

/* ---- the canonical dump and the verify build ------------------------------- */

struct cat_text
{
    char* data;
    size_t size;
    size_t cap;
};

static void
cat_text_add(
    struct cat_text* text,
    const char* bytes,
    size_t length)
{
    if( text->size + length + 1 > text->cap )
    {
        size_t cap = text->cap ? text->cap : 65536;
        while( cap < text->size + length + 1 )
            cap *= 2;
        text->data = ToriMem_Realloc(ToriMem_Editor(), text->data, cap);
        assert(text->data);
        text->cap = cap;
    }
    memcpy(text->data + text->size, bytes, length);
    text->size += length;
    text->data[text->size] = '\0';
}

static void
cat_text_printf(
    struct cat_text* text,
    const char* format,
    ...)
{
    char line[4096];
    va_list args;
    int n;
    va_start(args, format);
    n = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if( n < 0 )
        return;
    if( (size_t)n >= sizeof(line) )
        n = (int)sizeof(line) - 1;
    cat_text_add(text, line, (size_t)n);
}

static const struct ToriRSMapEdCatalog* g_cat_dump_catalog;

static int
cat_dump_record_cmp(
    const void* a,
    const void* b)
{
    const struct ToriRSMapEdCatalog* catalog = g_cat_dump_catalog;
    const struct cat_record* x = &catalog->records[*(const int*)a];
    const struct cat_record* y = &catalog->records[*(const int*)b];
    int c;
    if( x->kind != y->kind )
        return x->kind < y->kind ? -1 : 1;
    c = strcmp(x->name, y->name);
    if( c )
        return c;
    if( x->id != y->id )
        return x->id < y->id ? -1 : 1;
    /* Trigger headers repeat: by where the first one is. */
    {
        const struct cat_ref* rx = x->first_ref >= 0 ? &catalog->refs[x->first_ref] : NULL;
        const struct cat_ref* ry = y->first_ref >= 0 ? &catalog->refs[y->first_ref] : NULL;
        if( rx && ry )
        {
            c = strcmp(catalog->sources[rx->source].path, catalog->sources[ry->source].path);
            if( c )
                return c;
            c = (int)catalog->sources[rx->source].contribs[rx->contrib].line
                - (int)catalog->sources[ry->source].contribs[ry->contrib].line;
            if( c )
                return c;
        }
    }
    return *(const int*)a - *(const int*)b;
}

/** Everything the index answers with, in an order that does not depend on
 *  how it was built (record numbers, chain order and source numbers are
 *  left out): records by (kind, name, id) with every contribution behind
 *  them, then the storages, the areas and the atlas. Two indexes over one
 *  tree are the same exactly when their dumps are. Not thread-safe (the
 *  sort's comparator reads one global): the callers are the main thread's. */
static void
cat_dump(
    const struct ToriRSMapEdCatalog* catalog,
    struct cat_text* text)
{
    int* order;

    memset(text, 0, sizeof(*text));
    cat_text_printf(text, "catalog %d records %d squares %d areas %d storages\n", catalog->record_count,
        catalog->square_count, catalog->area_count, catalog->storage_count);
    order = ToriMem_Alloc(ToriMem_Editor(), (size_t)(catalog->record_count + 1) * sizeof(*order));
    assert(order);
    for( int r = 0; r < catalog->record_count; r++ )
        order[r] = r;
    g_cat_dump_catalog = catalog;
    qsort(order, (size_t)catalog->record_count, sizeof(*order), cat_dump_record_cmp);
    g_cat_dump_catalog = NULL;
    for( int i = 0; i < catalog->record_count; i++ )
    {
        const struct cat_record* rec = &catalog->records[order[i]];
        cat_text_printf(text, "R %s %s id=%d display=%s prov=%u flags=%u users=%d square=%s\n",
            ToriRSMapEdCatalog_KindName(rec->kind), rec->name, rec->id, rec->display ? rec->display : "-",
            rec->prov, rec->flags, rec->users, rec->square >= 0 ? "yes" : "no");
        for( int32_t r = rec->first_ref; r >= 0; r = catalog->refs[r].next )
        {
            const struct cat_source* src = &catalog->sources[catalog->refs[r].source];
            const struct cat_contrib* c = &src->contribs[catalog->refs[r].contrib];
            cat_text_printf(text, "  S %s line=%u off=%u len=%u id=%d value=%d prov=%u\n", src->path, c->line, c->off,
                c->len, c->id, c->value, c->prov);
            if( c->fields != CAT_NONE )
            {
                for( const char* k = src->pool + c->fields; *k; )
                {
                    const char* v = k + strlen(k) + 1;
                    cat_text_printf(text, "    %s=%s\n", k, v);
                    k = v + strlen(v) + 1;
                }
            }
        }
    }
    ToriMem_Free(ToriMem_Editor(), order);
    for( int i = 0; i < catalog->storage_count; i++ )
        cat_text_printf(text, "D %s\n", catalog->storages[i]);
    for( int a = 0; a < catalog->area_count; a++ )
        cat_text_printf(text, "A %s external=%s main=%d claimed=%d\n", catalog->areas[a].internal,
            catalog->areas[a].external, catalog->areas[a].is_main, catalog->areas[a].claimed);
    /* Squares in storage then (x, z) order: the merge makes them in record
     * order, which depends on how the index was built. */
    {
        int* sq_order = ToriMem_Alloc(ToriMem_Editor(), (size_t)(catalog->square_count + 1) * sizeof(int));
        assert(sq_order);
        for( int q = 0; q < catalog->square_count; q++ )
            sq_order[q] = q;
        for( int i = 1; i < catalog->square_count; i++ )
        {
            int const q = sq_order[i];
            int j = i;
            const struct cat_square* a = &catalog->squares[q];
            while( j > 0 )
            {
                const struct cat_square* b = &catalog->squares[sq_order[j - 1]];
                long const ka = ((long)a->storage << 16) | (a->map_x << 8) | a->map_z;
                long const kb = ((long)b->storage << 16) | (b->map_x << 8) | b->map_z;
                if( kb <= ka )
                    break;
                sq_order[j] = sq_order[j - 1];
                j--;
            }
            sq_order[j] = q;
        }
        for( int i = 0; i < catalog->square_count; i++ )
        {
            const struct cat_square* sq = &catalog->squares[sq_order[i]];
            cat_text_printf(text, "Q %s m%d_%d flags=%u spawns=%d locs=%d rgb=%06X area=%s areas=",
                catalog->storages[sq->storage], sq->map_x, sq->map_z, sq->flags, sq->spawn_count, sq->loc_count,
                sq->rgb, sq->primary_area >= 0 ? catalog->areas[sq->primary_area].internal : "-");
            for( int k = 0; k < sq->area_n; k++ )
                cat_text_printf(text, "%s%s", k ? "," : "", catalog->areas[catalog->square_areas[sq->area_first + k]].internal);
            cat_text_add(text, "\n", 1);
        }
        ToriMem_Free(ToriMem_Editor(), sq_order);
    }
}

/** How many lines of `a` and `b` differ (by position, after the first
 *  difference: a count of the rest of the shorter dump plus the length
 *  difference is enough to say "they differ"); the first few into `out`. */
static int
cat_dump_compare(
    const char* a,
    const char* b,
    char* out,
    size_t out_size)
{
    int differ = 0;
    size_t used = 0;
    int line = 1;

    if( out_size )
        out[0] = '\0';
    while( *a || *b )
    {
        const char* ae = strchr(a, '\n');
        const char* be = strchr(b, '\n');
        size_t const al = ae ? (size_t)(ae - a) : strlen(a);
        size_t const bl = be ? (size_t)(be - b) : strlen(b);
        if( al != bl || memcmp(a, b, al) != 0 )
        {
            if( differ < 8 && used < out_size )
            {
                int const n = snprintf(out + used, out_size - used, "line %d: served \"%.*s\" / fresh \"%.*s\"\n", line,
                    (int)(al > 160 ? 160 : al), a, (int)(bl > 160 ? 160 : bl), b);
                if( n > 0 )
                    used += (size_t)n;
                if( used >= out_size )
                    used = out_size - 1;
            }
            differ++;
        }
        a += al + (ae ? 1 : 0);
        b += bl + (be ? 1 : 0);
        line++;
    }
    return differ;
}

/** The verify build's thread: a catalog over the same tree, built from
 *  nothing, dumped. */
static void
cat_verify_run(void* arg)
{
    struct cat_persist* persist = arg;
    struct ToriRSMapEdCatalog* fresh = ToriRSMapEdCatalog_Create(persist->verify_content);
    struct cat_text text;
    double const t0 = cat_now_ms();
    (void)ToriRSMapEdCatalog_Refresh(fresh, 1, NULL);
    persist->verify_build_ms = cat_now_ms() - t0;
    cat_dump(fresh, &text);
    persist->verify_dump = text.data;
    ToriRSMapEdCatalog_Free(fresh);
    __atomic_store_n(&persist->verify_done, 1, __ATOMIC_RELEASE);
}

/** Take the verify build back and compare (`wait`: wait for it). */
static void
cat_verify_join(
    struct ToriRSMapEdCatalog* catalog,
    int wait)
{
    struct cat_persist* persist = &catalog->persist;
    struct cat_text served;
    char diff[2048];
    if( !persist->verify_live )
        return;
    if( !wait && !__atomic_load_n(&persist->verify_done, __ATOMIC_ACQUIRE) )
        return;
#if CAT_WARM_THREAD
    cat_thread_join(persist->verify_thread);
#endif
    persist->verify_live = 0;
    cat_dump(catalog, &served);
    persist->verify_differences = cat_dump_compare(served.data, persist->verify_dump, diff, sizeof(diff));
    persist->verified++;
    if( persist->verify_differences == 0 )
        TORIRS_REPORT("torirsmaped: catalog: verify: the served index equals a fresh build (%d records; the fresh build "
                   "took %.0f ms)\n",
            catalog->record_count, persist->verify_build_ms);
    else
        TORIRS_REPORT("torirsmaped: catalog: verify: the served index DIFFERS from a fresh build in %d lines:\n%s",
            persist->verify_differences, diff);
    ToriMem_Free(ToriMem_Editor(), served.data);
    ToriMem_Free(ToriMem_Editor(), persist->verify_dump);
    persist->verify_dump = NULL;
}

static void
cat_verify_start(struct ToriRSMapEdCatalog* catalog)
{
    struct cat_persist* persist = &catalog->persist;
    assert(!persist->verify_live);
    snprintf(persist->verify_content, sizeof(persist->verify_content), "%s", catalog->content_dir);
    persist->verify_done = 0;
    persist->verify_live = 1;
#if CAT_WARM_THREAD
    if( cat_thread_spawn(cat_verify_run, persist, &persist->verify_thread) )
        return;
#endif
    cat_verify_run(persist);
    persist->verify_live = 0;
    {
        struct cat_text served;
        char diff[2048];
        cat_dump(catalog, &served);
        persist->verify_differences = cat_dump_compare(served.data, persist->verify_dump, diff, sizeof(diff));
        persist->verified++;
        TORIRS_REPORT("torirsmaped: catalog: verify: %d lines differ from a fresh build\n%s", persist->verify_differences,
            diff);
        ToriMem_Free(ToriMem_Editor(), served.data);
        ToriMem_Free(ToriMem_Editor(), persist->verify_dump);
        persist->verify_dump = NULL;
    }
}

/* ---- the service pass's part ------------------------------------------------ */

/** Every service pass: the validation of a loaded index (a sweep begun at
 *  once), the write behind, and the verify build. */
static void
cat_persist_service(struct ToriRSMapEdCatalog* catalog)
{
    struct cat_persist* persist = &catalog->persist;

    if( !persist->dir[0] )
        return;
    cat_persist_writer_join(catalog, 0);
    cat_verify_join(catalog, 0);
    if( catalog->job.thread_live || !catalog->built )
        return;
    if( persist->validate && catalog->job.phase == CAT_JOB_IDLE && !persist->verify_live )
    {
        /* cat_job_begin turns `validate` into `validating`. */
        cat_job_begin(catalog);
        if( catalog->job.phase == CAT_JOB_IDLE )
            cat_persist_validated(catalog, NULL);
        return;
    }
    if( catalog->job.phase != CAT_JOB_IDLE || persist->validating )
        return;
    if( persist->verify && !persist->verify_started && !persist->verify_live )
    {
        persist->verify_started = 1;
        cat_verify_start(catalog);
        return;
    }
    if( persist->saved_revision != catalog->revision && !persist->writer_live )
    {
        double const now = cat_now_ms();
        if( persist->dirty_since_ms == 0.0 )
            persist->dirty_since_ms = now;
        else if( now - persist->dirty_since_ms >= CAT_PERSIST_COALESCE_MS && cat_persist_writable(catalog) )
            (void)cat_persist_save(catalog, 0);
    }
}

/** The validation sweep of a loaded index ended (`stats`: what it did; NULL
 *  when it found the world list moved and rebuilt at once). */
static void
cat_persist_validated(
    struct ToriRSMapEdCatalog* catalog,
    const struct ToriRSMapEdCatalogStats* stats)
{
    struct cat_persist* persist = &catalog->persist;
    if( !persist->validating )
        return;
    persist->validating = 0;
    persist->validated++;
    persist->validate_parsed = stats ? stats->parsed : -1;
    persist->validate_removed = stats ? stats->removed : -1;
    persist->validate_ms = cat_now_ms() - persist->validate_started_ms;
    if( stats )
        TORIRS_REPORT("torirsmaped: catalog: saved index validated against the tree in %.0f ms (scan %.0f ms): %d "
                   "sources parsed again, %d gone\n",
            persist->validate_ms, stats->scan_ms, stats->parsed, stats->removed);
    else
        TORIRS_REPORT("torirsmaped: catalog: saved index validated: the world folders moved, rebuilt in %.0f ms\n",
            persist->validate_ms);
}

/* ---- the API ----------------------------------------------------------------- */

int
ToriRSMapEdCatalog_PersistIn(
    struct ToriRSMapEdCatalog* catalog,
    const char* dir,
    uint32_t flags)
{
    struct cat_persist* persist;
    assert(catalog);
    assert(dir);
    assert(dir[0]);
    persist = &catalog->persist;
    /* Before the first service pass: nothing has been read yet. */
    assert(!catalog->built);
    assert(catalog->job.phase == CAT_JOB_IDLE);
    assert(!catalog->job.thread_live);
    snprintf(persist->dir, sizeof(persist->dir), "%s", dir);
    snprintf(persist->path, sizeof(persist->path), "%s/%s", dir, CAT_PERSIST_FILE);
    persist->verify = (flags & TORIRSMAPED_CATALOG_PERSIST_VERIFY) != 0;
    if( flags & TORIRSMAPED_CATALOG_PERSIST_FRESH )
    {
        snprintf(persist->why, sizeof(persist->why), "asked to build from nothing");
        TORIRS_REPORT("torirsmaped: catalog: %s\n", persist->why);
        return 0;
    }
    return cat_persist_load(catalog);
}

int
ToriRSMapEdCatalog_PersistFlush(struct ToriRSMapEdCatalog* catalog)
{
    assert(catalog);
    if( catalog->job.thread_live && cat_warm_thread_done(catalog) )
        cat_warm_thread_join(catalog);
    return cat_persist_save(catalog, 1);
}

void
ToriRSMapEdCatalog_PersistState(
    const struct ToriRSMapEdCatalog* catalog,
    struct ToriRSMapEdCatalogPersistState* out)
{
    const struct cat_persist* persist;
    assert(catalog);
    assert(out);
    persist = &catalog->persist;
    memset(out, 0, sizeof(*out));
    out->loaded = persist->loaded;
    out->rejected = persist->rejected;
    out->validating = persist->validate || persist->validating;
    out->validated = persist->validated;
    out->validate_parsed = persist->validate_parsed;
    out->validate_removed = persist->validate_removed;
    out->writes = persist->writes;
    out->verified = persist->verified;
    out->verify_differences = persist->verify_differences;
    out->load_ms = persist->load_ms;
    out->validate_ms = persist->validate_ms;
    snprintf(out->why, sizeof(out->why), "%s", persist->why);
}

char*
ToriRSMapEdCatalog_Dump(
    struct ToriRSMapEdCatalog* catalog,
    size_t* out_length)
{
    struct cat_text text;
    assert(catalog);
    assert(out_length);
    cat_request_index(catalog);
    cat_dump(catalog, &text);
    *out_length = text.size;
    return text.data;
}

void
ToriRSMapEdCatalog_DumpFree(char* dump)
{
    ToriMem_Free(ToriMem_Editor(), dump);
}

int
ToriRSMapEdCatalog_VerifyNow(
    struct ToriRSMapEdCatalog* catalog,
    char* first_differences,
    size_t size)
{
    struct cat_persist* persist;
    struct cat_text served;
    int differ;

    assert(catalog);
    assert(first_differences);
    persist = &catalog->persist;
    cat_request_index(catalog);
    snprintf(persist->verify_content, sizeof(persist->verify_content), "%s", catalog->content_dir);
    cat_verify_run(persist);
    cat_dump(catalog, &served);
    differ = cat_dump_compare(served.data, persist->verify_dump, first_differences, size);
    ToriMem_Free(ToriMem_Editor(), served.data);
    ToriMem_Free(ToriMem_Editor(), persist->verify_dump);
    persist->verify_dump = NULL;
    return differ;
}

/* ---- old sessions' saved indexes ------------------------------------------------ */

int
ToriRSMapEdCatalog_PruneSessions(
    const char* sessions_dir,
    const char* own_dir,
    int days)
{
    struct TRDirList list;
    struct TRDirEntry entry;
    int64_t const now = cat_wall_ns();
    int64_t const age = (int64_t)days * 24 * 3600 * 1000000000LL;
    int removed = 0;

    assert(sessions_dir);
    assert(own_dir);
    assert(days > 0);
    if( !TRDir_Open(&list, sessions_dir) )
        return 0;
    while( TRDir_Next(&list, &entry) )
    {
        static const char* const stamps[] = { "ports.ini", "session.lock", "session.json", "catalog/index.bin",
            "catalog/links.bin" };
        static const char* const saved[] = { "catalog/index.bin", "catalog/links.bin" };
        char dir[CAT_PATH_MAX * 2];
        int64_t newest = 0;
        int64_t bytes = 0;
        int live = 0;
        int had = 0;

        if( entry.name[0] == '.' || entry.is_dir == 0 )
            continue;
        snprintf(dir, sizeof(dir), "%s/%s", sessions_dir, entry.name);
        if( strcmp(dir, own_dir) == 0 )
            continue;
        /* When the folder was last opened: its files' newest mtime. A
         * session that is open (session.json) is never touched. */
        for( size_t i = 0; i < sizeof(stamps) / sizeof(stamps[0]); i++ )
        {
            char path[CAT_PATH_MAX * 3];
            int64_t size;
            int64_t mtime;
            int is_dir;
            snprintf(path, sizeof(path), "%s/%s", dir, stamps[i]);
            if( !TRDir_Stat(path, &size, &mtime, &is_dir) )
                continue;
            if( strcmp(stamps[i], "session.json") == 0 )
                live = 1;
            if( mtime > newest )
                newest = mtime;
        }
        if( live || newest == 0 || now - newest < age )
            continue;
        for( size_t i = 0; i < sizeof(saved) / sizeof(saved[0]); i++ )
        {
            char path[CAT_PATH_MAX * 3];
            int64_t size;
            int64_t mtime;
            int is_dir;
            snprintf(path, sizeof(path), "%s/%s", dir, saved[i]);
            if( TRDir_Stat(path, &size, &mtime, &is_dir) && !is_dir && remove(path) == 0 )
            {
                bytes += size;
                had = 1;
            }
        }
        if( had )
        {
            removed++;
            TORIRS_REPORT("torirsmaped: catalog: removed the saved index of %s (%.1f MB; not opened for %lld days)\n",
                entry.name, (double)bytes / 1048576.0, (long long)((now - newest) / (24LL * 3600 * 1000000000LL)));
        }
    }
    TRDir_Close(&list);
    return removed;
}
