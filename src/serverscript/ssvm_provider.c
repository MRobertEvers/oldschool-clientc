#include "ssvm_provider.h"
#include <assert.h>

#include "ss_meta.h"
#include "mem/torirs_mem.h"

#include "rsprot_buf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static uint64_t
hash_name(const char* s)
{
    /* FNV-1a. The index binary-searches on this and then confirms with strcmp,
     * so a collision costs a comparison rather than a wrong answer. */
    uint64_t h = 1469598103934665603ull;

    while( *s )
    {
        h ^= (uint64_t)(unsigned char)*s++;
        h *= 1099511628211ull;
    }
    return h;
}

static int
cmp_name_entry(const void* a, const void* b)
{
    const struct SSVM_NameEntry* x = (const struct SSVM_NameEntry*)a;
    const struct SSVM_NameEntry* y = (const struct SSVM_NameEntry*)b;

    if( x->hash < y->hash )
        return -1;
    if( x->hash > y->hash )
        return 1;
    return (x->id > y->id) - (x->id < y->id);
}

static int
cmp_key_entry(const void* a, const void* b)
{
    const struct SSVM_KeyEntry* x = (const struct SSVM_KeyEntry*)a;
    const struct SSVM_KeyEntry* y = (const struct SSVM_KeyEntry*)b;

    if( x->key < y->key )
        return -1;
    if( x->key > y->key )
        return 1;
    return (x->id > y->id) - (x->id < y->id);
}

static uint8_t*
read_whole_file(const char* path, size_t* out_length)
{
    FILE* f;
    long size;
    uint8_t* data;

    *out_length = 0;

    f = fopen(path, "rb");
    if( !f )
        return NULL;

    if( fseek(f, 0, SEEK_END) != 0 )
    {
        fclose(f);
        return NULL;
    }
    size = ftell(f);
    if( size < 0 )
    {
        fclose(f);
        return NULL;
    }
    rewind(f);

    data = (uint8_t*)ToriMem_Alloc(ToriMem_ServerScripts(), (size_t)size + 1);
    if( size > 0 && fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        ToriMem_Free(ToriMem_ServerScripts(), data);
        fclose(f);
        return NULL;
    }
    fclose(f);

    *out_length = (size_t)size;
    return data;
}

/* ------------------------------------------------------------------ */
/* Load                                                                */
/* ------------------------------------------------------------------ */

static void
build_indices(struct SSVM_Provider* provider)
{
    int32_t i;

    if( provider->loaded == 0 )
        return;

    provider->by_name = (struct SSVM_NameEntry*)ToriMem_Calloc(
        ToriMem_ServerScripts(), (size_t)provider->loaded, sizeof(*provider->by_name));
    provider->by_key = (struct SSVM_KeyEntry*)ToriMem_Calloc(
        ToriMem_ServerScripts(), (size_t)provider->loaded, sizeof(*provider->by_key));

    for( i = 0; i < provider->count; i++ )
    {
        const struct SSVM_Script* script = &provider->scripts[i];

        if( script->op_count == 0 )
            continue;

        if( script->name )
        {
            struct SSVM_NameEntry* e = &provider->by_name[provider->by_name_count++];
            e->hash = hash_name(script->name);
            e->id = script->id;
        }

        /* Name-addressed scripts carry -1 and must stay out of the trigger
         * index. The reference tests `lookupKey !== 0xffffffff` against a value
         * it read signed, which is always true, so all ~4,000 of them land
         * under key -1 and clobber each other — and any trigger miss can then
         * return whichever one happened to be last. Skipping them is both
         * correct and what the reference meant. */
        if( script->lookup_key >= 0 )
        {
            struct SSVM_KeyEntry* e = &provider->by_key[provider->by_key_count++];

            /* Zero-extended, not re-packed. The on-disk field is an i32 and
             * SSVM_LookupKey's layout puts the subject at bit 10, so a stored
             * key can only ever describe a subject below 2^21 — anything larger
             * cannot be compiled in the first place. Keeping the index 64-bit
             * therefore does not recover information the format lost; what it
             * buys is that a *lookup* computed from an oversized subject (a
             * packed rev-230 component uid, say) lands on no entry at all
             * instead of aliasing onto some unrelated script's key. Finding
             * nothing is debuggable; finding the wrong dialogue is not. */
            e->key = (uint64_t)(uint32_t)script->lookup_key;
            e->id = script->id;
        }
    }

    qsort(provider->by_name, (size_t)provider->by_name_count, sizeof(*provider->by_name),
          cmp_name_entry);
    qsort(provider->by_key, (size_t)provider->by_key_count, sizeof(*provider->by_key),
          cmp_key_entry);

    for( i = 1; i < provider->by_key_count; i++ )
    {
        if( provider->by_key[i].key == provider->by_key[i - 1].key )
            provider->duplicate_keys++;
    }
}

/* The container's header: the entry count and the compiler version, checked
 * and the script array laid out. 1, or 0 through `err`. */
static int
provider_begin(
    struct SSVM_Provider* provider,
    int32_t entries,
    int32_t compiler_version,
    struct SSVM_Error* err)
{
    int32_t i;

    provider->compiler_version = compiler_version;
    if( provider->compiler_version != SSVM_COMPILER_VERSION_WIDE_IDS &&
        provider->compiler_version != SSVM_COMPILER_VERSION_LOSTCITY )
        return SSVM_ErrorSet(
            err, -1, 4, "scripts were compiled by version %d, this reader speaks %d and %d",
            provider->compiler_version, SSVM_COMPILER_VERSION_WIDE_IDS,
            SSVM_COMPILER_VERSION_LOSTCITY);
    if( entries < 0 )
        return SSVM_ErrorSet(err, -1, 0, "negative entry count %d", entries);
    provider->count = entries;
    if( entries > 0 )
    {
        provider->scripts = (struct SSVM_Script*)ToriMem_Calloc(
            ToriMem_ServerScripts(), (size_t)entries, sizeof(struct SSVM_Script));
    }
    for( i = 0; i < entries; i++ )
    {
        provider->scripts[i].id = i;
        provider->scripts[i].lookup_key = -1;
        provider->scripts[i].var_secondary_bit =
            SSVM_VarSecondaryBitFor(provider->compiler_version);
    }
    return 1;
}

/* One script's body into slot `id`. 1, or 0 through `err` (the provider is
 * freed). */
static int
provider_add(
    struct SSVM_Provider* provider,
    int32_t id,
    const uint8_t* body,
    size_t size,
    struct SSVM_Error* err)
{
    if( !SSVM_ScriptDecode(id, body, size, &provider->scripts[id], err) )
    {
        SSVM_ProviderFree(provider);
        return 0;
    }
    /* The decode zeroes the script first; the pack's operand layout goes
     * back on after it. */
    provider->scripts[id].var_secondary_bit = SSVM_VarSecondaryBitFor(provider->compiler_version);
    provider->loaded++;
    return 1;
}

int
SSVM_ProviderLoadMem(
    struct SSVM_Provider* provider,
    const uint8_t* dat,
    size_t dat_length,
    const uint8_t* idx,
    size_t idx_length,
    struct SSVM_Error* err)
{
    struct RsprotBuf dat_buf;
    struct RsprotBuf idx_buf;
    int32_t dat_entries;
    int32_t idx_entries;
    int32_t compiler_version;
    int32_t i;
    size_t offset;

    assert(provider);

    memset(provider, 0, sizeof(*provider));

    if( dat_length < 8 || idx_length < 4 )
        return SSVM_ErrorSet(
            err, -1, -1, "script container is truncated (dat %zu, idx %zu bytes)",
            dat_length, idx_length);
    assert(dat);
    assert(idx);

    rsprot_buf_wrap_read(&dat_buf, dat, (int32_t)dat_length);
    rsprot_buf_wrap_read(&idx_buf, idx, (int32_t)idx_length);

    dat_entries = rsprot_g4_1234(&dat_buf);
    compiler_version = rsprot_g4_1234(&dat_buf);
    idx_entries = rsprot_g4_1234(&idx_buf);

    if( compiler_version != SSVM_COMPILER_VERSION_WIDE_IDS &&
        compiler_version != SSVM_COMPILER_VERSION_LOSTCITY )
    {
        provider->compiler_version = compiler_version;
        return SSVM_ErrorSet(
            err, -1, 4, "scripts were compiled by version %d, this reader speaks %d and %d",
            compiler_version, SSVM_COMPILER_VERSION_WIDE_IDS, SSVM_COMPILER_VERSION_LOSTCITY);
    }

    if( dat_entries != idx_entries )
    {
        provider->compiler_version = compiler_version;
        return SSVM_ErrorSet(
            err, -1, -1, "dat declares %d entries, idx declares %d", dat_entries,
            idx_entries);
    }

    if( dat_entries < 0 )
    {
        provider->compiler_version = compiler_version;
        return SSVM_ErrorSet(err, -1, 0, "negative entry count %d", dat_entries);
    }

    /* The .idx is a fixed-stride table, so its length pins the entry count
     * exactly. Checking it here means a mismatched pair fails immediately
     * rather than as a confusing decode error hundreds of scripts in. */
    if( idx_length != 4 + ((size_t)dat_entries * 4) )
    {
        provider->compiler_version = compiler_version;
        return SSVM_ErrorSet(
            err, -1, -1, "idx is %zu bytes, %d entries need %zu", idx_length,
            dat_entries, 4 + ((size_t)dat_entries * 4));
    }

    if( !provider_begin(provider, dat_entries, compiler_version, err) )
        return 0;

    offset = (size_t)dat_buf.rpos;
    for( i = 0; i < dat_entries; i++ )
    {
        int32_t size = rsprot_g4_1234(&idx_buf);

        if( size == 0 )
            continue; /* no script compiled at this id */

        if( size < 0 || offset + (size_t)size > dat_length )
        {
            SSVM_ProviderFree(provider);
            return SSVM_ErrorSet(
                err, i, (long)offset, "size %d at offset %zu runs past the %zu byte dat",
                size, offset, dat_length);
        }

        if( !provider_add(provider, i, dat + offset, (size_t)size, err) )
            return 0;

        offset += (size_t)size;
    }

    /* The bodies are concatenated with no offsets of their own, so one wrong
     * size shifts every script after it — and each of those still decodes into
     * something plausible. Ending exactly at the end of the file is the only
     * evidence that never happened. */
    if( offset != dat_length )
    {
        SSVM_ProviderFree(provider);
        return SSVM_ErrorSet(
            err, -1, (long)offset,
            "script bodies consumed %zu of %zu bytes; the idx sizes do not match the dat",
            offset, dat_length);
    }

    build_indices(provider);
    return 1;
}

int
SSVM_ProviderLoadBlobs(
    struct SSVM_Provider* provider,
    int32_t entry_count,
    int32_t compiler_version,
    SSVM_ProviderBlobFn blob,
    void* context,
    struct SSVM_Error* err)
{
    int32_t i;

    assert(provider);
    assert(blob);
    memset(provider, 0, sizeof(*provider));
    if( !provider_begin(provider, entry_count, compiler_version, err) )
        return 0;
    for( i = 0; i < entry_count; i++ )
    {
        const uint8_t* body = NULL;
        size_t size = 0;
        int got = blob(context, i, &body, &size);

        if( got < 0 )
        {
            SSVM_ProviderFree(provider);
            return SSVM_ErrorSet(err, i, -1, "script %d: its blob does not read", i);
        }
        if( got == 0 )
            continue; /* no script compiled at this id */
        if( size == 0 )
        {
            SSVM_ProviderFree(provider);
            return SSVM_ErrorSet(err, i, -1, "script %d: an empty blob", i);
        }
        assert(body);
        if( !provider_add(provider, i, body, size, err) )
            return 0;
    }
    build_indices(provider);
    return 1;
}

int
SSVM_ProviderLoadDir(
    struct SSVM_Provider* provider,
    const char* dir,
    struct SSVM_Error* err)
{
    char dat_path[1024];
    char idx_path[1024];
    uint8_t* dat = NULL;
    uint8_t* idx = NULL;
    size_t dat_length = 0;
    size_t idx_length = 0;
    int ok;

    assert(provider);
    memset(provider, 0, sizeof(*provider));

    assert(dir);

    snprintf(dat_path, sizeof(dat_path), "%s/script.dat", dir);
    snprintf(idx_path, sizeof(idx_path), "%s/script.idx", dir);

    dat = read_whole_file(dat_path, &dat_length);
    if( !dat )
        return SSVM_ErrorSet(err, -1, -1, "cannot read %s", dat_path);

    idx = read_whole_file(idx_path, &idx_length);
    if( !idx )
    {
        ToriMem_Free(ToriMem_ServerScripts(), dat);
        return SSVM_ErrorSet(err, -1, -1, "cannot read %s", idx_path);
    }

    ok = SSVM_ProviderLoadMem(provider, dat, dat_length, idx, idx_length, err);

    ToriMem_Free(ToriMem_ServerScripts(), dat);
    ToriMem_Free(ToriMem_ServerScripts(), idx);
    if( ok )
    {
        char dbg_path[1024];
        uint8_t* dbg;
        size_t dbg_length = 0;

        /* Optional: only the debugger reads it, and a pack without one
         * (LostCity's, an older sscompile's) loads exactly as before. */
        snprintf(dbg_path, sizeof(dbg_path), "%s/script.dbg", dir);
        dbg = read_whole_file(dbg_path, &dbg_length);
        if( dbg )
        {
            SSVM_ProviderLoadLocalNames(provider, (const char*)dbg, dbg_length);
            ToriMem_Free(ToriMem_ServerScripts(), dbg);
        }
        /* Optional too: which build this is, and the hash of each source file
         * it compiled, so a breakpoint binds only where the file still is
         * what ran. */
        snprintf(dbg_path, sizeof(dbg_path), "%s/pack.manifest", dir);
        dbg = read_whole_file(dbg_path, &dbg_length);
        if( dbg )
        {
            SSVM_ProviderLoadManifest(provider, (const char*)dbg, dbg_length);
            ToriMem_Free(ToriMem_ServerScripts(), dbg);
        }
    }
    return ok;
}

int
SSVM_ProviderLoadManifest(
    struct SSVM_Provider* provider,
    const char* text,
    size_t length)
{
    size_t pos = 0;
    int32_t cap = provider->unit_count;

    assert(provider);
    assert(text);
    while( pos < length )
    {
        char line[2048];
        size_t end = pos;
        size_t n;
        char* fields[7];
        int field_count = 0;

        while( end < length && text[end] != '\n' )
            end++;
        n = end - pos;
        if( n >= sizeof(line) )
            n = sizeof(line) - 1;
        memcpy(line, text + pos, n);
        line[n] = '\0';
        pos = end + 1;
        if( n && line[n - 1] == '\r' )
            line[n - 1] = '\0';

        /* Space-separated. A line of another shape (a path with a space in
         * it) is skipped: that file's breakpoints bind as if unhashed. */
        for( char* c = line; *c && field_count < 7; )
        {
            fields[field_count++] = c;
            while( *c && *c != ' ' )
                c++;
            while( *c == ' ' )
                *c++ = '\0';
        }
        if( field_count == 2 && strcmp(fields[0], "generation") == 0 )
        {
            provider->generation = (uint32_t)strtoul(fields[1], NULL, 10);
            continue;
        }
        if( (field_count != 4 && field_count != 6) || strcmp(fields[0], "unit") != 0 )
            continue;
        if( provider->unit_count == cap )
        {
            cap = cap ? cap * 2 : 256;
            provider->units = (struct SSVM_UnitHash*)ToriMem_Realloc(
                ToriMem_ServerScripts(), provider->units, (size_t)cap * sizeof(*provider->units));
            assert(provider->units);
        }
        {
            /* sscompile's: unit <size> <mtime> <hash> <rev> <path>; the
             * cache's stored copy: unit <size> <hash> <path>. */
            const char* hash = field_count == 6 ? fields[3] : fields[2];
            const char* path = field_count == 6 ? fields[5] : fields[3];
            struct SSVM_UnitHash* unit = &provider->units[provider->unit_count++];
            size_t path_length = strlen(path);

            unit->hash = (uint64_t)strtoull(hash, NULL, 16);
            unit->path = (char*)ToriMem_Alloc(ToriMem_ServerScripts(), path_length + 1);
            assert(unit->path);
            memcpy(unit->path, path, path_length + 1);
        }
    }
    return provider->unit_count;
}

int
SSVM_ProviderUnitHash(
    const struct SSVM_Provider* provider,
    const char* source_path,
    uint64_t* out_hash)
{
    assert(provider);
    assert(source_path);
    assert(out_hash);
    for( int32_t i = 0; i < provider->unit_count; i++ )
        if( strcmp(provider->units[i].path, source_path) == 0 )
        {
            *out_hash = provider->units[i].hash;
            return 1;
        }
    return 0;
}

int
SSVM_ProviderLoadLocalNames(
    struct SSVM_Provider* provider,
    const char* text,
    size_t length)
{
    size_t pos = 0;
    int attached = 0;
    static const char header[] = "torirs-script-dbg 1\n";

    assert(provider);
    assert(text);
    if( length < sizeof(header) - 1 || memcmp(text, header, sizeof(header) - 1) != 0 )
        return 0;
    pos = sizeof(header) - 1;
    while( pos < length )
    {
        const char* line = text + pos;
        const char* nl = memchr(line, '\n', length - pos);
        size_t line_length = nl ? (size_t)(nl - line) : length - pos;
        char* end = NULL;
        long id;

        pos += line_length + 1;
        id = strtol(line, &end, 10);
        if( end == line || *end != '\t' || id < 0 || id >= provider->count )
            continue;
        if( provider->scripts[id].op_count == 0 )
            continue;
        /* A body another provider holds keeps the names it came with. */
        if( provider->shares && provider->shares[id] )
            continue;
        end++;
        attached += SSVM_ScriptLocalNamesParse(ToriMem_ServerScripts(), &provider->scripts[id], end,
                                               line_length - (size_t)(end - line));
    }
    return attached;
}

int
SSVM_ProviderDerive(
    struct SSVM_Provider* out,
    struct SSVM_Provider* from,
    int32_t entry_count,
    int32_t compiler_version,
    const int32_t* ids,
    const char* removed,
    int count,
    SSVM_ProviderBlobFn blob,
    void* context,
    struct SSVM_Error* err)
{
    int at = 0;

    assert(out);
    assert(from);
    assert(out != from);
    assert(ids || count == 0);
    assert(removed || count == 0);
    assert(blob);
    memset(out, 0, sizeof(*out));
    if( compiler_version != from->compiler_version )
        return SSVM_ErrorSet(err, -1, 4, "scripts compiled by version %d cannot be derived from a table of %d",
                             compiler_version, from->compiler_version);
    if( !provider_begin(out, entry_count, compiler_version, err) )
        return 0;
    if( entry_count > 0 )
    {
        out->shares = (int32_t**)ToriMem_Calloc(ToriMem_ServerScripts(), (size_t)entry_count, sizeof(*out->shares));
        assert(out->shares);
    }
    if( from->count > 0 && !from->shares )
    {
        from->shares = (int32_t**)ToriMem_Calloc(ToriMem_ServerScripts(), (size_t)from->count, sizeof(*from->shares));
        assert(from->shares);
    }
    for( int32_t i = 0; i < entry_count; i++ )
    {
        while( at < count && ids[at] < i )
            at++;
        if( at < count && ids[at] == i )
        {
            const uint8_t* body = NULL;
            size_t size = 0;
            int got;

            if( removed[at] )
                continue;
            got = blob(context, i, &body, &size);
            if( got < 0 )
            {
                SSVM_ProviderFree(out);
                return SSVM_ErrorSet(err, i, -1, "script %d: its blob does not read", i);
            }
            if( got == 0 )
                continue;
            if( size == 0 )
            {
                SSVM_ProviderFree(out);
                return SSVM_ErrorSet(err, i, -1, "script %d: an empty blob", i);
            }
            if( !provider_add(out, i, body, size, err) )
                return 0;
            continue;
        }
        if( i >= from->count || from->scripts[i].op_count == 0 )
            continue;
        /* Shared: the same body, one more holder. */
        if( !from->shares[i] )
        {
            from->shares[i] = (int32_t*)ToriMem_Calloc(ToriMem_ServerScripts(), 1, sizeof(int32_t));
            assert(from->shares[i]);
            *from->shares[i] = 1;
        }
        __atomic_add_fetch(from->shares[i], 1, __ATOMIC_ACQ_REL);
        out->shares[i] = from->shares[i];
        out->scripts[i] = from->scripts[i];
        out->loaded++;
    }
    build_indices(out);
    return 1;
}

void
SSVM_ProviderFree(struct SSVM_Provider* provider)
{
    int32_t i;

    if( !provider )
        return;

    if( provider->scripts )
    {
        for( i = 0; i < provider->count; i++ )
        {
            /* A shared body: freed by its last holder. */
            if( provider->shares && provider->shares[i] )
            {
                if( __atomic_sub_fetch(provider->shares[i], 1, __ATOMIC_ACQ_REL) > 0 )
                    continue;
                ToriMem_Free(ToriMem_ServerScripts(), provider->shares[i]);
            }
            SSVM_ScriptFree(&provider->scripts[i]);
        }
    }
    ToriMem_Free(ToriMem_ServerScripts(), provider->shares);
    ToriMem_Free(ToriMem_ServerScripts(), provider->scripts);
    ToriMem_Free(ToriMem_ServerScripts(), provider->by_name);
    ToriMem_Free(ToriMem_ServerScripts(), provider->by_key);
    for( i = 0; i < provider->unit_count; i++ )
        ToriMem_Free(ToriMem_ServerScripts(), provider->units[i].path);
    ToriMem_Free(ToriMem_ServerScripts(), provider->units);
    memset(provider, 0, sizeof(*provider));
}

/* ------------------------------------------------------------------ */
/* Lookup                                                              */
/* ------------------------------------------------------------------ */

const struct SSVM_Script*
SSVM_ProviderGet(
    const struct SSVM_Provider* provider,
    int32_t id)
{
    assert(provider);
    if( !provider->scripts || id < 0 || id >= provider->count )
        return NULL;
    if( provider->scripts[id].op_count == 0 )
        return NULL;
    return &provider->scripts[id];
}

const struct SSVM_Script*
SSVM_ProviderGetByName(
    const struct SSVM_Provider* provider,
    const char* name)
{
    uint64_t hash;
    int32_t lo;
    int32_t hi;

    assert(provider);
    if( !provider->by_name )
        return NULL;
    assert(name);

    hash = hash_name(name);

    lo = 0;
    hi = provider->by_name_count - 1;
    while( lo <= hi )
    {
        int32_t mid = lo + ((hi - lo) / 2);

        if( provider->by_name[mid].hash < hash )
        {
            lo = mid + 1;
        }
        else if( provider->by_name[mid].hash > hash )
        {
            hi = mid - 1;
        }
        else
        {
            /* Walk back to the first entry with this hash, then compare names.
             * Two distinct names can hash alike; the strcmp is what makes the
             * index exact rather than probabilistic. */
            int32_t i = mid;

            while( i > 0 && provider->by_name[i - 1].hash == hash )
                i--;
            for( ; i < provider->by_name_count && provider->by_name[i].hash == hash; i++ )
            {
                const struct SSVM_Script* s = &provider->scripts[provider->by_name[i].id];

                if( s->name && strcmp(s->name, name) == 0 )
                    return s;
            }
            return NULL;
        }
    }
    return NULL;
}

static const struct SSVM_Script*
find_by_key(
    const struct SSVM_Provider* provider,
    uint64_t key)
{
    int32_t lo = 0;
    int32_t hi;

    assert(provider);
    if( !provider->by_key )
        return NULL;

    hi = provider->by_key_count - 1;
    while( lo <= hi )
    {
        int32_t mid = lo + ((hi - lo) / 2);

        if( provider->by_key[mid].key < key )
            lo = mid + 1;
        else if( provider->by_key[mid].key > key )
            hi = mid - 1;
        else
        {
            /* Duplicates are a content error (the same trigger+subject declared
             * twice). Return the lowest id so the choice is at least stable. */
            while( mid > 0 && provider->by_key[mid - 1].key == key )
                mid--;
            return &provider->scripts[provider->by_key[mid].id];
        }
    }
    return NULL;
}

const struct SSVM_Script*
SSVM_ProviderGetByTrigger(
    const struct SSVM_Provider* provider,
    int trigger,
    int32_t type,
    int32_t category)
{
    const struct SSVM_Script* script;

    script = find_by_key(provider, SSVM_LookupKey(trigger, SS_LOOKUP_TYPE, type));
    if( script )
        return script;

    script = find_by_key(provider, SSVM_LookupKey(trigger, SS_LOOKUP_CATEGORY, category));
    if( script )
        return script;

    return find_by_key(provider, SSVM_LookupKey(trigger, SS_LOOKUP_GLOBAL, 0));
}

const struct SSVM_Script*
SSVM_ProviderGetByTriggerSpecific(
    const struct SSVM_Provider* provider,
    int trigger,
    int32_t type,
    int32_t category)
{
    if( type != -1 )
        return find_by_key(provider, SSVM_LookupKey(trigger, SS_LOOKUP_TYPE, type));
    if( category != -1 )
        return find_by_key(provider, SSVM_LookupKey(trigger, SS_LOOKUP_CATEGORY, category));
    return find_by_key(provider, SSVM_LookupKey(trigger, SS_LOOKUP_GLOBAL, 0));
}
